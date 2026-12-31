#include "SerialBLEInterface.h"
#include <stdio.h>
#include <string.h>
#include "ble_gap.h"
#include "ble_hci.h"
#include "../BleReasonStrings.h"   // #1070: shared disconnect-reason decode
#include "../../MeshLog.h"

// #1070: selective BLE diagnostics, the same event-level `[ble]` lines as the
// ESP32 interface (see its header comment): connect, secured, pairing result,
// disconnect with a decoded reason, advertising state, once-per-connection
// queue-full. MLOG_BOOT via mesh_log_line, so they survive any caplog level.
// The Bluefruit callbacks run in task context, where mesh_log_line is safe.

// Magic numbers came from actual testing
#define BLE_HEALTH_CHECK_INTERVAL  10000  // Advertising watchdog check every 10 seconds
#define BLE_RETRY_THROTTLE_MS      250    // Throttle retries to 250ms when queue buildup detected

// Connection parameters (units: interval=1.25ms, timeout=10ms)
#define BLE_MIN_CONN_INTERVAL      12     // 15ms
#define BLE_MAX_CONN_INTERVAL      24     // 30ms
#define BLE_SLAVE_LATENCY          4
#define BLE_CONN_SUP_TIMEOUT       200    // 2000ms

// Advertising parameters
#define BLE_ADV_INTERVAL_MIN       32     // 20ms (units: 0.625ms)
#define BLE_ADV_INTERVAL_MAX       244    // 152.5ms (units: 0.625ms)
#define BLE_ADV_FAST_TIMEOUT       30     // seconds

// RX drain buffer size for overflow protection
#define BLE_RX_DRAIN_BUF_SIZE      32

static SerialBLEInterface* instance = nullptr;

void SerialBLEInterface::onConnect(uint16_t connection_handle) {
  BLE_DEBUG_PRINTLN("SerialBLEInterface: connected handle=0x%04X", connection_handle);
  if (instance) {
    instance->_conn_handle = connection_handle;
    instance->_isDeviceConnected = false;
    instance->clearBuffers();
    instance->_recv_full_logged = instance->_send_full_logged = false;
    BLEConnection* conn = Bluefruit.Connection(connection_handle);
    if (conn != nullptr) {
      ble_gap_addr_t addr = conn->getPeerAddr();
      ble_reason::peerSuffix(addr.addr, instance->_peer, sizeof(instance->_peer));
    } else {
      ble_reason::peerSuffix(nullptr, instance->_peer, sizeof(instance->_peer));
    }
    mesh_log_line(MLOG_BOOT, "[ble] connect peer=%s handle=%u\n",
                  instance->_peer, (unsigned)connection_handle);
  }
}

void SerialBLEInterface::onDisconnect(uint16_t connection_handle, uint8_t reason) {
  BLE_DEBUG_PRINTLN("SerialBLEInterface: disconnected handle=0x%04X reason=%u", connection_handle, reason);
  {
    // SoftDevice hands us the raw HCI code. Logged even for a handle that is
    // not ours: a stale-connection drop is itself worth seeing.
    const char* peer = (instance && instance->_conn_handle == connection_handle)
                           ? instance->_peer : "..??:??";
    ble_reason::Decoded d = ble_reason::fromHci(reason);
    // stack_free_min: this callback task's stack low-water mark, in bytes
    // (FreeRTOS reports words here; scaled by sizeof(StackType_t)). Measured
    // on the bench rather than assumed, as on ESP32.
    mesh_log_line(MLOG_BOOT,
                  "[ble] disconnect peer=%s handle=%u reason=0x%02X (%s) by=%s stack_free_min=%u\n",
                  peer, (unsigned)connection_handle, (unsigned)reason, d.name,
                  ble_reason::byName(d.by),
                  (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
  }
  if (instance) {
    if (instance->_conn_handle == connection_handle) {
      instance->_conn_handle = BLE_CONN_HANDLE_INVALID;
      instance->_isDeviceConnected = false;
      instance->clearBuffers();
    }
  }
}

void SerialBLEInterface::onSecured(uint16_t connection_handle) {
  BLE_DEBUG_PRINTLN("SerialBLEInterface: onSecured handle=0x%04X", connection_handle);
  if (instance) {
    if (instance->isValidConnection(connection_handle, true)) {
      instance->_isDeviceConnected = true;
      {
        // Fires on every encrypted link, including a bonded reconnect where no
        // pairing happens (so no pairing-complete line) -- this is that case.
        BLEConnection* conn = Bluefruit.Connection(connection_handle);
        mesh_log_line(MLOG_BOOT, "[ble] secured peer=%s handle=%u bonded=%d mtu=%u\n",
                      instance->_peer, (unsigned)connection_handle,
                      conn ? (int)conn->bonded() : -1, conn ? (unsigned)conn->getMtu() : 0u);
      }

      // Connection interval units: 1.25ms, supervision timeout units: 10ms
      // Apple: "The product will not read or use the parameters in the Peripheral Preferred Connection Parameters characteristic."
      // So we explicitly set it here to make Android & Apple match
      ble_gap_conn_params_t conn_params;
      conn_params.min_conn_interval = BLE_MIN_CONN_INTERVAL;
      conn_params.max_conn_interval = BLE_MAX_CONN_INTERVAL;
      conn_params.slave_latency = BLE_SLAVE_LATENCY;
      conn_params.conn_sup_timeout = BLE_CONN_SUP_TIMEOUT;
      
      uint32_t err_code = sd_ble_gap_conn_param_update(connection_handle, &conn_params);
      if (err_code == NRF_SUCCESS) {
        BLE_DEBUG_PRINTLN("Connection parameter update requested: %u-%ums interval, latency=%u, %ums timeout",
                         conn_params.min_conn_interval * 5 / 4,  // convert to ms (1.25ms units)
                         conn_params.max_conn_interval * 5 / 4,
                         conn_params.slave_latency,
                         conn_params.conn_sup_timeout * 10);  // convert to ms (10ms units)
      } else {
        BLE_DEBUG_PRINTLN("Failed to request connection parameter update: %lu", err_code);
      }
    } else {
      BLE_DEBUG_PRINTLN("onSecured: ignoring stale/duplicate callback");
    }
  }
}

bool SerialBLEInterface::onPairingPasskey(uint16_t connection_handle, uint8_t const passkey[6], bool match_request) {
  (void)connection_handle;
  (void)passkey;
  BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing passkey request match=%d", match_request);
  return true;
}

void SerialBLEInterface::onPairingComplete(uint16_t connection_handle, uint8_t auth_status) {
  BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing complete handle=0x%04X status=%u", connection_handle, auth_status);
  if (instance) {
    if (instance->isValidConnection(connection_handle)) {
      const bool ok = (auth_status == BLE_GAP_SEC_STATUS_SUCCESS);
      mesh_log_line(MLOG_BOOT, "[ble] auth peer=%s result=%s status=0x%02X\n",
                    instance->_peer, ok ? "ok" : "fail", (unsigned)auth_status);
      if (ok) {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing successful");
      } else {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: pairing failed, disconnecting");
        // #1070: explains the local-host-terminated (0x16) on the next line.
        mesh_log_line(MLOG_BOOT, "[ble] local-disconnect cause=pairing-failed handle=%u\n",
                      (unsigned)connection_handle);
        instance->disconnect();
      }
    } else {
      BLE_DEBUG_PRINTLN("onPairingComplete: ignoring stale callback");
    }
  }
}

void SerialBLEInterface::onBLEEvent(ble_evt_t* evt) {
  if (!instance) return;
  
  if (evt->header.evt_id == BLE_GAP_EVT_CONN_PARAM_UPDATE_REQUEST) {
    uint16_t conn_handle = evt->evt.gap_evt.conn_handle;
    if (instance->isValidConnection(conn_handle)) {
      BLE_DEBUG_PRINTLN("CONN_PARAM_UPDATE_REQUEST: handle=0x%04X, min_interval=%u, max_interval=%u, latency=%u, timeout=%u",
                       conn_handle,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.min_conn_interval,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.max_conn_interval,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.slave_latency,
                       evt->evt.gap_evt.params.conn_param_update_request.conn_params.conn_sup_timeout);
      
      uint32_t err_code = sd_ble_gap_conn_param_update(conn_handle, NULL);
      if (err_code == NRF_SUCCESS) {
        BLE_DEBUG_PRINTLN("Accepted CONN_PARAM_UPDATE_REQUEST (using PPCP)");
      } else {
        BLE_DEBUG_PRINTLN("ERROR: Failed to accept CONN_PARAM_UPDATE_REQUEST: 0x%08X", err_code);
      }
    } else {
      BLE_DEBUG_PRINTLN("CONN_PARAM_UPDATE_REQUEST: ignoring stale callback for handle=0x%04X", conn_handle);
    }
  }
}

// The static passkey's ASCII, for the life of the program. Bluefruit hands the
// SoftDevice a pointer to it (sd_ble_opt_set, BLE_GAP_OPT_PASSKEY) and copies
// nothing itself, so it isn't left on a stack that is gone by pairing time
// (#2222 review).
static char s_pin_ascii[20];

void SerialBLEInterface::begin(const char* prefix, char* name, uint32_t pin_code) {
  instance = this;

  char* charpin = s_pin_ascii;
  snprintf(charpin, sizeof(s_pin_ascii), "%lu", (unsigned long)pin_code);
  
  // #2889: Bluefruit's connection LED blinks LED_BLUE while advertising and holds it on while
  // connected, with digitalWrite from its own timer. Where the RGB status driver owns that pin
  // (plan #2873: one driver owns all three colors), those writes sit hidden under the driver's
  // PWM and land the moment the pins are released before SYSTEM_OFF: the X1 powered off with
  // blue lit. The driver is the pin's only writer, so the library's LED is switched off there.
  // Keyed on the pins themselves, the same test NRF52Board.h uses to define
  // OFFBAND_RGB_STATUS_LED: that header is not included here, so its flag would compile out.
#if defined(PIN_STATUS_LED_R) && defined(PIN_STATUS_LED_G) && defined(PIN_STATUS_LED_B) && defined(LED_BLUE)
  if (LED_BLUE == PIN_STATUS_LED_R || LED_BLUE == PIN_STATUS_LED_G || LED_BLUE == PIN_STATUS_LED_B) {
    Bluefruit.autoConnLed(false);
  }
#endif
  Bluefruit.configPrphBandwidth(BANDWIDTH_MAX);
  Bluefruit.begin();
 
  char dev_name[32+16];
  if (strcmp(name, "@@MAC") == 0) {
    ble_gap_addr_t addr;
    if (sd_ble_gap_addr_get(&addr) == NRF_SUCCESS) {
      sprintf(name, "%02X%02X%02X%02X%02X%02X",    // modify (IN-OUT param)
          addr.addr[5], addr.addr[4], addr.addr[3], addr.addr[2], addr.addr[1], addr.addr[0]);
    }
  }
  sprintf(dev_name, "%s%s", prefix, name);

  // Connection interval units: 1.25ms, supervision timeout units: 10ms
  ble_gap_conn_params_t ppcp_params;
  ppcp_params.min_conn_interval = BLE_MIN_CONN_INTERVAL;
  ppcp_params.max_conn_interval = BLE_MAX_CONN_INTERVAL;
  ppcp_params.slave_latency = BLE_SLAVE_LATENCY;
  ppcp_params.conn_sup_timeout = BLE_CONN_SUP_TIMEOUT;
  
  uint32_t err_code = sd_ble_gap_ppcp_set(&ppcp_params);
  if (err_code == NRF_SUCCESS) {
    BLE_DEBUG_PRINTLN("PPCP set: %u-%ums interval, latency=%u, %ums timeout",
                     ppcp_params.min_conn_interval * 5 / 4,  // convert to ms (1.25ms units)
                     ppcp_params.max_conn_interval * 5 / 4,
                     ppcp_params.slave_latency,
                     ppcp_params.conn_sup_timeout * 10);  // convert to ms (10ms units)
  } else {
    BLE_DEBUG_PRINTLN("Failed to set PPCP: %lu", err_code);
  }
  
  Bluefruit.setTxPower(BLE_TX_POWER);
  Bluefruit.setName(dev_name);

  Bluefruit.Security.setMITM(true);
  Bluefruit.Security.setPIN(charpin);
  Bluefruit.Security.setIOCaps(true, false, false);
  Bluefruit.Security.setPairPasskeyCallback(onPairingPasskey);
  Bluefruit.Security.setPairCompleteCallback(onPairingComplete);

  Bluefruit.Periph.setConnectCallback(onConnect);
  Bluefruit.Periph.setDisconnectCallback(onDisconnect);
  Bluefruit.Security.setSecuredCallback(onSecured);

  Bluefruit.setEventCallback(onBLEEvent);

  bleuart.setPermission(SECMODE_ENC_WITH_MITM, SECMODE_ENC_WITH_MITM);
  bleuart.begin();
  bleuart.setRxCallback(onBleUartRX);



  // Register DFU on the main BLE stack so paired clients can discover it
  // without switching the device into a separate OTA-only BLE mode first.
  bledfu.setPermission(SECMODE_ENC_WITH_MITM, SECMODE_ENC_WITH_MITM);
  bledfu.begin();

  Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
  Bluefruit.Advertising.addTxPower();
  Bluefruit.Advertising.addService(bleuart);

  Bluefruit.ScanResponse.addName();

  Bluefruit.Advertising.setInterval(BLE_ADV_INTERVAL_MIN, BLE_ADV_INTERVAL_MAX);
  Bluefruit.Advertising.setFastTimeout(BLE_ADV_FAST_TIMEOUT);

  Bluefruit.Advertising.restartOnDisconnect(true);

}

void SerialBLEInterface::clearBuffers() {
  send_queue_len = 0;
  recv_queue_len = 0;
  _last_retry_attempt = 0;
  bleuart.flush();
}

void SerialBLEInterface::shiftSendQueueLeft() {
  if (send_queue_len > 0) {
    send_queue_len--;
    for (uint8_t i = 0; i < send_queue_len; i++) {
      send_queue[i] = send_queue[i + 1];
    }
  }
}

void SerialBLEInterface::shiftRecvQueueLeft() {
  if (recv_queue_len > 0) {
    recv_queue_len--;
    for (uint8_t i = 0; i < recv_queue_len; i++) {
      recv_queue[i] = recv_queue[i + 1];
    }
  }
}

bool SerialBLEInterface::isValidConnection(uint16_t handle, bool requireWaitingForSecurity) const {
  if (_conn_handle != handle) {
    return false;
  }
  BLEConnection* conn = Bluefruit.Connection(handle);
  if (conn == nullptr || !conn->connected()) {
    return false;
  }
  if (requireWaitingForSecurity && _isDeviceConnected) {
    return false;
  }
  return true;
}

bool SerialBLEInterface::isAdvertising() const {
  ble_gap_addr_t adv_addr;
  uint32_t err_code = sd_ble_gap_adv_addr_get(0, &adv_addr);
  return (err_code == NRF_SUCCESS);
}

// #2222: the PIN the next pairing asks for, with no reboot. Bluefruit hands
// the SoftDevice a new static passkey, in the same legacy display-only mode
// begin() sets. Bonds are kept in Bluefruit's bond store, which this doesn't
// touch, so a phone already bonded stays bonded.
void SerialBLEInterface::setPin(uint32_t pin_code) {
  snprintf(s_pin_ascii, sizeof(s_pin_ascii), "%lu", (unsigned long)pin_code);
  const bool ok = Bluefruit.Security.setPIN(s_pin_ascii);
  Bluefruit.Security.setIOCaps(true, false, false);   // as begin(): display only
  BLE_DEBUG_PRINTLN("SerialBLEInterface: setPin() %s", ok ? "ok" : "REFUSED");
}

void SerialBLEInterface::enable() {
  if (_isEnabled) return;

  _isEnabled = true;
  clearBuffers();
  _last_health_check = millis();

  Bluefruit.Advertising.restartOnDisconnect(true);
  bool adv_ok = Bluefruit.Advertising.start(0);
  mesh_log_line(MLOG_BOOT, "[ble] adv start cause=enable ok=%d\n", (int)adv_ok);
}

void SerialBLEInterface::disconnect() {
  if (_conn_handle != BLE_CONN_HANDLE_INVALID) {
    sd_ble_gap_disconnect(_conn_handle, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
  }
}

void SerialBLEInterface::disable() {
  _isEnabled = false;
  BLE_DEBUG_PRINTLN("SerialBLEInterface: disable");

  Bluefruit.Advertising.restartOnDisconnect(false);
  Bluefruit.Advertising.stop();
  mesh_log_line(MLOG_BOOT, "[ble] adv stop cause=disable\n");
  if (_conn_handle != BLE_CONN_HANDLE_INVALID) {
    // #1070: explains the local-host-terminated (0x16) that follows.
    mesh_log_line(MLOG_BOOT, "[ble] local-disconnect cause=disabled handle=%u\n",
                  (unsigned)_conn_handle);
  }
  disconnect();
  _last_health_check = 0;
}

size_t SerialBLEInterface::maxFrameSize() const {
  // #453: a single BLE notification carries the negotiated ATT MTU - 3 (ATT header).
  // Cap to that, never above MAX_FRAME_SIZE. Fall back to the BLE minimum (23-3=20)
  // when not connected so a pre-negotiation frame is never clipped.
  //
  // #711: this deliberately shares ble_frame::deliverableFrame() with the ESP32 path
  // rather than keeping a second hand-written copy of the same arithmetic -- the
  // divergent copy is what let the ESP32 side regress unnoticed. The shared function is
  // unit-tested in test/test_frame_size.
  //
  // #711 RE-FIX: this path is now protected by the same hard ceiling as ESP32.
  // deliverableFrame() caps at MAX_FRAME_SIZE - 3 regardless of what getMtu() reports,
  // so a stack that over-reports here can no longer produce a clipped frame.
  //
  // The previous revision left this path deliberately unclamped, reasoning that
  // Bluefruit's conn->getMtu() is already the negotiated value and that inventing a
  // local MTU would shrink frames on healthy links. The Gemini review of #718 called
  // that a landmine; it was right and the carve-out was wrong. The cost of being wrong
  // was an entire board class (RAK4631, RAK3401, T1000-E, Wio Tracker, T114, T096,
  // XIAO nRF52) potentially unable to deliver a caplog at all -- and unlike ESP32,
  // nobody had a tester capture that would have surfaced it. The ceiling costs at most
  // 3 bytes per frame on a link that could carry more; that is the right trade, and it
  // needs no guessed local MTU.
  uint16_t mtu = ble_frame::MIN_ATT_MTU;
  BLEConnection* conn = (_conn_handle != BLE_CONN_HANDLE_INVALID)
                          ? Bluefruit.Connection(_conn_handle) : nullptr;
  if (conn != nullptr && conn->connected()) mtu = conn->getMtu();
  return ble_frame::deliverableFrame(mtu, MAX_FRAME_SIZE);
}

size_t SerialBLEInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    BLE_DEBUG_PRINTLN("writeFrame(), frame too big, len=%u", (unsigned)len);
    return 0;
  }

  bool connected = isConnected();
  if (connected && len > 0) {
    if (send_queue_len >= FRAME_QUEUE_SIZE) {
      BLE_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      if (!_send_full_logged) {
        _send_full_logged = true;
        mesh_log_line(MLOG_BOOT, "[ble] queue-full send depth=%d (once per connection)\n",
                      (int)FRAME_QUEUE_SIZE);
      }
      return 0;
    }

    send_queue[send_queue_len].len = len;
    memcpy(send_queue[send_queue_len].buf, src, len);
    send_queue_len++;
    
    return len;
  }
  return 0;
}

size_t SerialBLEInterface::checkRecvFrame(uint8_t dest[]) {
  if (send_queue_len > 0) {
    if (!isConnected()) {
      BLE_DEBUG_PRINTLN("writeBytes: connection invalid, clearing send queue");
      send_queue_len = 0;
    } else {
      unsigned long now = millis();
      bool throttle_active = (_last_retry_attempt > 0 && (now - _last_retry_attempt) < BLE_RETRY_THROTTLE_MS);

      if (!throttle_active) {
        Frame frame_to_send = send_queue[0];

        size_t written = bleuart.write(frame_to_send.buf, frame_to_send.len);
        if (written == frame_to_send.len) {
          BLE_DEBUG_PRINTLN("writeBytes: sz=%u, hdr=%u", (unsigned)frame_to_send.len, (unsigned)frame_to_send.buf[0]);
          _last_retry_attempt = 0;
          shiftSendQueueLeft();
        } else if (written > 0) {
          BLE_DEBUG_PRINTLN("writeBytes: partial write, sent=%u of %u, dropping corrupted frame", (unsigned)written, (unsigned)frame_to_send.len);
          _last_retry_attempt = 0;
          shiftSendQueueLeft();
        } else {
          if (!isConnected()) {
            BLE_DEBUG_PRINTLN("writeBytes failed: connection lost, dropping frame");
            _last_retry_attempt = 0;
            shiftSendQueueLeft();
          } else {
            BLE_DEBUG_PRINTLN("writeBytes failed (buffer full), keeping frame for retry");
            _last_retry_attempt = now;
          }
        }
      }
    }
  }
  
  if (recv_queue_len > 0) {
    size_t len = recv_queue[0].len;
    memcpy(dest, recv_queue[0].buf, len);
    
    BLE_DEBUG_PRINTLN("readBytes: sz=%u, hdr=%u", (unsigned)len, (unsigned)dest[0]);
    
    shiftRecvQueueLeft();
    return len;
  }
  
  // Advertising watchdog: periodically check if advertising is running, restart if not
  // Only run when truly disconnected (no connection handle), not during connection establishment
  unsigned long now = millis();
  if (_isEnabled && !isConnected() && _conn_handle == BLE_CONN_HANDLE_INVALID) {
    if (now - _last_health_check >= BLE_HEALTH_CHECK_INTERVAL) {
      _last_health_check = now;
      
      if (!isAdvertising()) {
        BLE_DEBUG_PRINTLN("SerialBLEInterface: advertising watchdog - advertising stopped, restarting");
        bool adv_ok = Bluefruit.Advertising.start(0);
        // Rare by design (every 10 s at most, only when advertising died), and
        // exactly the "board went invisible" case a tester cannot report.
        mesh_log_line(MLOG_BOOT, "[ble] adv restart cause=watchdog ok=%d\n", (int)adv_ok);
      }
    }
  }
  
  return 0;
}

void SerialBLEInterface::onBleUartRX(uint16_t conn_handle) {
  if (!instance) {
    return;
  }
  
  if (instance->_conn_handle != conn_handle || !instance->isConnected()) {
    while (instance->bleuart.available() > 0) {
      instance->bleuart.read();
    }
    return;
  }
  
  while (instance->bleuart.available() > 0) {
    if (instance->recv_queue_len >= FRAME_QUEUE_SIZE) {
      while (instance->bleuart.available() > 0) {
        instance->bleuart.read();
      }
      BLE_DEBUG_PRINTLN("onBleUartRX: recv queue full, dropping data");
      if (!instance->_recv_full_logged) {
        instance->_recv_full_logged = true;
        mesh_log_line(MLOG_BOOT, "[ble] queue-full recv depth=%d (once per connection)\n",
                      (int)FRAME_QUEUE_SIZE);
      }
      break;
    }
    
    int avail = instance->bleuart.available();
    
    if (avail > MAX_FRAME_SIZE) {
      BLE_DEBUG_PRINTLN("onBleUartRX: WARN: BLE RX overflow, avail=%d, draining all", avail);
      uint8_t drain_buf[BLE_RX_DRAIN_BUF_SIZE];
      while (instance->bleuart.available() > 0) {
        int chunk = instance->bleuart.available() > BLE_RX_DRAIN_BUF_SIZE ? BLE_RX_DRAIN_BUF_SIZE : instance->bleuart.available();
        instance->bleuart.readBytes(drain_buf, chunk);
      }
      continue;
    }
    
    int read_len = avail;
    instance->recv_queue[instance->recv_queue_len].len = read_len;
    instance->bleuart.readBytes(instance->recv_queue[instance->recv_queue_len].buf, read_len);
    instance->recv_queue_len++;
  }
}

bool SerialBLEInterface::isConnected() const {
  return _isDeviceConnected && Bluefruit.connected() > 0;
}

bool SerialBLEInterface::isWriteBusy() const {
  return send_queue_len >= (FRAME_QUEUE_SIZE * 2 / 3);
}
