
#define RADIOLIB_STATIC_ONLY 1
#include "RadioLibWrappers.h"
#include "NoiseFloorLog.h"
#include "TxPowerMaps.h"   // #1021: the board's TX power map, if it has one
#include "../TxPowerLimit.h"   // #2761: the board maximum, applied before the map
#include "../diagnostics/ResetTrace.h"   // #2263: a reset during a transmit is reported as one

using offband::noisefloor::shouldLog;
namespace noisefloor = offband::noisefloor;

#define STATE_IDLE       0
#define STATE_RX         1
#define STATE_TX_WAIT    3
#define STATE_TX_DONE    4
#define STATE_INT_READY 16

#define NUM_NOISE_FLOOR_SAMPLES  64
#define SAMPLING_THRESHOLD  14

static volatile uint8_t state = STATE_IDLE;

#ifdef OFFBAND_BUS_BASELINE
// #2674 A1 (#2713): how long a received packet waits for the loop, whether a
// refresh ran meanwhile, and whether the SX1262 takes packets the firmware never
// reads. T-Deck Pro GUI diag env only; see diagnostics/BusBaseline.h.
#ifndef USE_SX1262
  #error "OFFBAND_BUS_BASELINE reads the SX126x's GetStats: it is for SX1262 boards"
#endif
#include <MeshLog.h>
#include "../diagnostics/BusBaseline.h"

// Set by the interrupt for the first packet not yet read; a later interrupt
// while that one is still unread only counts.
static volatile uint32_t s_bus_irq_ms = 0;
static volatile uint32_t s_bus_irq_seq = 0;
static volatile bool s_bus_irq_refreshing = false;
static volatile uint32_t s_bus_irq_while_unread = 0;
static offband::busbase::RxWaitStats s_bus_waits;
static offband::busbase::RxCounts s_bus_prev;
static bool s_bus_have_prev = false;
static uint32_t s_bus_stats_ms = 0;
static uint32_t s_bus_irq_unread_logged = 0;
#endif

// this function is called when a complete packet
// is transmitted by the module
static
#if defined(ESP8266) || defined(ESP32)
  ICACHE_RAM_ATTR
#endif
void setFlag(void) {
#ifdef OFFBAND_BUS_BASELINE
  // Receive interrupts only: a transmit-done comes in STATE_TX_WAIT. A CAD-done
  // can come in STATE_RX; isChannelActive() then clears the flag, and the next
  // packet's interrupt finds it clear and stamps its own time.
  if ((state & ~STATE_INT_READY) != STATE_RX) {
    // not a receive
  } else if (state & STATE_INT_READY) {
    s_bus_irq_while_unread = s_bus_irq_while_unread + 1;
  } else {
    s_bus_irq_ms = millis();
    s_bus_irq_seq = offband::busbase::g_refresh_seq;
    s_bus_irq_refreshing = offband::busbase::g_refreshing;
  }
#endif
  // we sent a packet, set the flag
  state |= STATE_INT_READY;
}

void RadioLibWrapper::begin() {
  _radio->setPacketReceivedAction(setFlag);  // this is also SentComplete interrupt
  _preamble_sf = getSpreadingFactor();
  _radio->setPreambleLength(preambleLengthForSF(_preamble_sf)); // longer preamble for lower SF improves reliability
  state = STATE_IDLE;

  if (_board->getStartupReason() == BD_STARTUP_RX_PACKET) {  // received a LoRa packet (while in deep sleep)
    setFlag(); // LoRa packet is already received
  }

  _noise_floor = 0;
  _threshold = 0;
  _cad_enabled = false;
  resetNoiseFloorLog();    // #1275: first converged floor of a boot always logs

  // start average out some samples
  _num_floor_samples = 0;
  _floor_sample_sum = 0;
}

uint32_t RadioLibWrapper::getRngSeed() {
  return _radio->random(0x7FFFFFFF);
}

// #1021: every role reaches the radio's TX power through here, so the board's
// map is applied in this one place and the CLI and the app path cannot diverge.
// `dbm` is the user's setting as the caller saved it; it is limited to the board
// maximum here before it reaches the map or the radio.
void RadioLibWrapper::setTxPower(int8_t dbm) {
  // #2761 (A9): the board maximum, applied ahead of the map. The save paths cap
  // the value they store; this is the backstop for one that doesn't.
  const int8_t limited = offband::radioTxPower(dbm);
  if (limited != dbm) {
    MESH_DEBUG_PRINTLN("RadioLibWrapper: tx %d limited to %d", (int)dbm, (int)limited);
    dbm = limited;
  }
  const int8_t raw = offband::txmap::mapTxPower(dbm, OFFBAND_TX_POWER_MAP);
  int16_t err = _radio->setOutputPower(raw);
  if (OFFBAND_HAS_TX_POWER_MAP) {
    MESH_DEBUG_PRINTLN("RadioLibWrapper: tx %d -> raw %d (map)", (int)dbm, (int)raw);
  }
  if (err != RADIOLIB_ERR_NONE) {
    // Before #1021 this return was discarded, so a rejected value was saved as a
    // pref the radio never honored, with nothing on record.
    MESH_DEBUG_PRINTLN("RadioLibWrapper: error: setOutputPower(%d) for tx %d = %d",
                       (int)raw, (int)dbm, (int)err);
  }
}

void RadioLibWrapper::idle() {
  _radio->standby();
  state = STATE_IDLE;   // need another startReceive()
}

void RadioLibWrapper::triggerNoiseFloorCalibrate(int threshold) {
  _threshold = threshold;
  if (_num_floor_samples >= NUM_NOISE_FLOOR_SAMPLES) {  // ignore trigger if currently sampling
    _num_floor_samples = 0;
    _floor_sample_sum = 0;
  }
}

void RadioLibWrapper::doResetAGC() {
  _radio->sleep();  // warm sleep to reset analog frontend
}

void RadioLibWrapper::resetAGC() {
  // make sure we're not mid-receive of packet!
  if ((state & STATE_INT_READY) != 0 || isReceivingPacket()) return;

  doResetAGC();
  state = STATE_IDLE;   // trigger a startReceive()

  // Reset noise floor sampling so it reconverges from scratch.
  // Without this, a stuck _noise_floor of -120 makes the sampling threshold
  // too low (-106) to accept normal samples (~-105), self-reinforcing the
  // stuck value even after the receiver has recovered.
  // #1275: say that this happened. Without it a capture shows a run of -120,
  // then a gap, then a plausible floor, and a reader cannot tell a recovery
  // from a heartbeat or an RF shift. The reconverged value follows immediately
  // because resetNoiseFloorLog() re-arms the first-line rule.
  MESH_DEBUG_PRINTLN("RadioLibWrapper: AGC reset, noise floor reconverging (was %d)",
                     (int)_noise_floor);
  _noise_floor = 0;
  _num_floor_samples = 0;
  _floor_sample_sum = 0;
  resetNoiseFloorLog();
}

void RadioLibWrapper::loop() {
  if (state == STATE_RX && _num_floor_samples < NUM_NOISE_FLOOR_SAMPLES) {
    if (!isReceivingPacket()) {
      int rssi = getCurrentRSSI();
      if (rssi < _noise_floor + SAMPLING_THRESHOLD) {  // only consider samples below current floor + sampling THRESHOLD
        _num_floor_samples++;
        _floor_sample_sum += rssi;
      }
    }
  } else if (_num_floor_samples >= NUM_NOISE_FLOOR_SAMPLES && _floor_sample_sum != 0) {
    _noise_floor = _floor_sample_sum / NUM_NOISE_FLOOR_SAMPLES;
    if (_noise_floor < -120) {
      _noise_floor = -120;    // clamp to lower bound of -120dBi
    }
    _floor_sample_sum = 0;

    // #1275: the sampler completes about twice a second and this used to log
    // every set, which made ~90% of a tester's capture one line. Report a move
    // immediately, otherwise no faster than the [pwr]/[radio] tick.
    const uint32_t now_ms = millis();
    if (noisefloor::shouldLog(_noise_floor, _last_logged_floor, now_ms,
                              _last_floor_log_ms, _floor_logged)) {
      _last_logged_floor = _noise_floor;
      _last_floor_log_ms = now_ms;
      _floor_logged = true;
      MESH_DEBUG_PRINTLN("RadioLibWrapper: noise_floor = %d", (int)_noise_floor);
    }
  }
}

void RadioLibWrapper::startRecv() {
  #if defined(USE_LR2021)
  _radio->standby(); // without this LR2021 can throw -706 when calling startReceive after hardware CAD when side detectors are enabled
  #endif
  int err = _radio->startReceive();
  if (err == RADIOLIB_ERR_NONE) {
    state = STATE_RX;
  } else {
    MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startReceive(%d)", err);
  }
}

bool RadioLibWrapper::isInRecvMode() const {
  return (state & ~STATE_INT_READY) == STATE_RX;
}

int RadioLibWrapper::recvRaw(uint8_t* bytes, int sz) {
  int len = 0;
  if (state & STATE_INT_READY) {
    len = _radio->getPacketLength();
    if (len > 0) {
      if (len > sz) { len = sz; }
      int err = _radio->readData(bytes, len);
      if (err != RADIOLIB_ERR_NONE) {
        MESH_DEBUG_PRINTLN("RadioLibWrapper: error: readData(%d)", err);
        len = 0;
        n_recv_errors++;
      } else {
      //  Serial.print("  readData() -> "); Serial.println(len);
        n_recv++;
      }
#ifdef OFFBAND_BUS_BASELINE
      busNoteRead();
#endif
    }
    #if defined(USE_LR2021)
    state = STATE_RX;     // LR2021 stays in Rx after readData, calling startReceive while still in Rx throws -706 errors
    #else
    state = STATE_IDLE;   // need another startReceive()
    #endif
  }

  if (state != STATE_RX) {
    int err = _radio->startReceive();
    if (err == RADIOLIB_ERR_NONE) {
      state = STATE_RX;
    } else {
      MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startReceive(%d)", err);
    }
  }
#ifdef OFFBAND_BUS_BASELINE
  // Only in plain receive: no packet pending, nothing being sent, none arriving.
  // GetStats in receive mode is no different from the RSSI read
  // isChannelActive() already makes there; the last test just keeps the read
  // out of a packet's way.
  if (state == STATE_RX && millis() - s_bus_stats_ms >= offband::busbase::kStatsPeriodMs && !isReceivingPacket())
    busStatsWindow();
#endif
  return len;
}

#ifdef OFFBAND_BUS_BASELINE
// A packet was just read (good or failed): how long it waited since its
// interrupt, and whether a refresh ran or started meanwhile.
void RadioLibWrapper::busNoteRead() {
  const uint32_t wait_ms = millis() - s_bus_irq_ms;
  const bool in_refresh = offband::busbase::waitedThroughRefresh(s_bus_irq_refreshing, s_bus_irq_seq,
                                                                 offband::busbase::g_refresh_seq);
  s_bus_waits.note(wait_ms, in_refresh);
  const uint32_t extra = s_bus_irq_while_unread - s_bus_irq_unread_logged;
  s_bus_irq_unread_logged = s_bus_irq_while_unread;
  if (wait_ms > offband::busbase::kRxWaitLogMs || extra) {
    mesh_log_line(MLOG_BOOT, "[bus] rx wait %lu ms%s, %lu more IRQ while unread\n", (unsigned long)wait_ms,
                  in_refresh ? " through a refresh" : "", (unsigned long)extra);
  }
}

// Every kStatsPeriodMs: the SX1262's own counts against the firmware's reads.
void RadioLibWrapper::busStatsWindow() {
  s_bus_stats_ms = millis();
  uint8_t b[6] = {0};
  const int16_t err = static_cast<SX126x*>(_radio)->getMod()->SPIreadStream(RADIOLIB_SX126X_CMD_GET_STATS, b, 6);
  if (err != RADIOLIB_ERR_NONE) {
    mesh_log_line(MLOG_BOOT, "[bus] GetStats failed (%d)\n", int(err));
    return;
  }
  offband::busbase::RxCounts now;
  now.chip_rx = uint16_t((b[0] << 8) | b[1]);
  now.chip_crc = uint16_t((b[2] << 8) | b[3]);
  now.chip_hdr = uint16_t((b[4] << 8) | b[5]);
  now.fw_ok = n_recv;
  now.fw_err = n_recv_errors;
  if (s_bus_have_prev) {
    const offband::busbase::RxWindow w = offband::busbase::rxWindow(s_bus_prev, now);
    mesh_log_line(MLOG_BOOT,
                  "[bus] 60s: chip rx %lu crc %lu hdr %lu%s | fw read %lu err %lu | chip-fw %ld | "
                  "rx waits %lu, >%lu ms %lu (%lu through a refresh), max %lu ms | IRQ while unread %lu\n",
                  (unsigned long)w.chip_rx, (unsigned long)w.chip_crc, (unsigned long)w.chip_hdr,
                  w.chip_reset ? " (chip counters reset)" : "", (unsigned long)w.fw_ok, (unsigned long)w.fw_err,
                  (long)w.unread, (unsigned long)s_bus_waits.count(), (unsigned long)offband::busbase::kRxWaitLogMs,
                  (unsigned long)s_bus_waits.over(), (unsigned long)s_bus_waits.overInRefresh(),
                  (unsigned long)s_bus_waits.maxMs(), (unsigned long)s_bus_irq_while_unread);
  } else {
    mesh_log_line(MLOG_BOOT, "[bus] stats start: chip rx %u crc %u hdr %u, fw read %lu err %lu\n",
                  unsigned(now.chip_rx), unsigned(now.chip_crc), unsigned(now.chip_hdr), (unsigned long)now.fw_ok,
                  (unsigned long)now.fw_err);
  }
  s_bus_prev = now;
  s_bus_have_prev = true;
  s_bus_waits.reset();
}
#endif

uint32_t RadioLibWrapper::getEstAirtimeFor(int len_bytes) {
  return _radio->getTimeOnAir(len_bytes) / 1000;
}

bool RadioLibWrapper::startSendRaw(const uint8_t* bytes, int len) {
  // #2263: from here to onSendFinished() the PA may be drawing its peak
  // current; a reset in that window says so on the next boot.
  offband::resetTraceLoraTx(true);
  _board->onBeforeTransmit();
  int err = _radio->startTransmit((uint8_t *) bytes, len);
  if (err == RADIOLIB_ERR_NONE) {
    state = STATE_TX_WAIT;
    return true;
  }
  MESH_DEBUG_PRINTLN("RadioLibWrapper: error: startTransmit(%d)", err);
  idle();   // trigger another startRecv()
  _board->onAfterTransmit();
  offband::resetTraceLoraTx(false);
  return false;
}

bool RadioLibWrapper::isSendComplete() {
  if (state & STATE_INT_READY) {
    state = STATE_IDLE;
    n_sent++;
    return true;
  }
  return false;
}

void RadioLibWrapper::onSendFinished() {
  _radio->finishTransmit();
  _board->onAfterTransmit();
  state = STATE_IDLE;
  offband::resetTraceLoraTx(false);
}

int16_t RadioLibWrapper::performChannelScan() {
  return _radio->scanChannel();
}

bool RadioLibWrapper::isChannelActive() {
  // int.thresh: RSSI-based interference detection (relative to noise floor)
  if (_threshold != 0 && getCurrentRSSI() > _noise_floor + _threshold) return true;

  // cad: hardware channel activity detection
  if (_cad_enabled) {
    int16_t result = performChannelScan();
    // scanChannel() triggers DIO interrupt (CAD done) which sets STATE_INT_READY
    // via setFlag() ISR. Clear it before restarting RX so recvRaw() doesn't
    // try to read a non-existent packet and count a spurious recv error.
    state = STATE_IDLE;
    startRecv();
    if (result != RADIOLIB_CHANNEL_FREE) return true;
  }

  return false;
}

float RadioLibWrapper::getLastRSSI() const {
  return _radio->getRSSI();
}
float RadioLibWrapper::getLastSNR() const {
  return _radio->getSNR();
}

// Approximate SNR threshold per SF for successful reception (based on Semtech datasheets)
static float snr_threshold[] = {
    -7.5,  // SF7 needs at least -7.5 dB SNR
    -10,   // SF8 needs at least -10 dB SNR
    -12.5, // SF9 needs at least -12.5 dB SNR
    -15,  // SF10 needs at least -15 dB SNR
    -17.5,// SF11 needs at least -17.5 dB SNR
    -20   // SF12 needs at least -20 dB SNR
};
  
float RadioLibWrapper::packetScoreInt(float snr, int sf, int packet_len) {
  if (sf < 7) return 0.0f;
  
  if (snr < snr_threshold[sf - 7]) return 0.0f;    // Below threshold, no chance of success

  auto success_rate_based_on_snr = (snr - snr_threshold[sf - 7]) / 10.0;
  auto collision_penalty = 1 - (packet_len / 256.0);   // Assuming max packet of 256 bytes

  return max(0.0, min(1.0, success_rate_based_on_snr * collision_penalty));
}

PacketMillis RadioLibWrapper::calcMaxPacketMillis(uint8_t sf, float bw, uint8_t cr, uint8_t preambleSymbols) {
  // based on RadioLib's calculateTimeOnAir()
  uint32_t tsym_us = ((uint32_t)10000 << sf) / (bw * 10);
  uint32_t sfCoeff1_x4 = (sf == 5 || sf == 6) ? 25 : 17; // 6.25 : 4.25, semtech magic numbers to account for sync word + sfd

  // preamble + syncword + sfd + header
  uint32_t preamble_us = (((preambleSymbols + 8) * 4 + sfCoeff1_x4) * tsym_us) / 4;
  
  // airtime for max packet at current radio settings
  uint32_t total_us   = _radio->getTimeOnAir(MAX_TRANS_UNIT);
  // airtime for payload only (no preamble, header or SOF)
  uint32_t payload_us = total_us > preamble_us ? total_us - preamble_us : 4000 - preamble_us; // fallback to 4 secs at worst case
  // rescale payload_us for max possible CR
  if (cr >= 5 && cr < 8) { payload_us = (payload_us * 8) / cr; }

  return PacketMillis {(preamble_us + 999) / 1000, (payload_us + 999) / 1000};
}