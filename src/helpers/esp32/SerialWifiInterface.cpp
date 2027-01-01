#include "SerialWifiInterface.h"
#include <WiFi.h>
#include <errno.h>
#include <lwip/sockets.h>

// Reads `n` bytes and drops them. False once a read fails: read() then returns -1 every
// time, and a loop that took that off the count would never end.
static bool skipBytes(WiFiClient& client, int n) {
  uint8_t skip;
  while (n > 0) {
    const int got = client.read(&skip, 1);
    if (got <= 0) return false;
    n -= got;
  }
  return true;
}

void SerialWifiInterface::begin(int port) {
  // wifi setup is handled outside of this class, only starts the server
  server.begin(port);
}

bool SerialWifiInterface::start(int port) {
  clearBuffers();
  resetReceivedFrameHeader();
  server.begin(port);
  if (server) return true;
  server.end();   // begin() keeps the socket when the bind or listen fails
  return false;
}

void SerialWifiInterface::stop() {
  dropClient();
  server.end();
  clearBuffers();
}

void SerialWifiInterface::dropClient() {
  client.stop();
  deviceConnected = false;
  resetReceivedFrameHeader();
  clearBuffers();   // what was queued for this client isn't the next one's
}

// #1942: never WiFiClient::write, which waits on a full socket for a slow client.
// Returns true while a frame is still going out.
bool SerialWifiInterface::sendPending() {
  if (offband::tcpSendDone(_tx)) {
    if (send_queue_len == 0) return false;
    const int len = send_queue[0].len;
    _tx_pkt[0] = '>';   // same header as the serial interface, so the client can delimit frames
    _tx_pkt[1] = (len & 0xFF);  // LSB
    _tx_pkt[2] = (len >> 8);    // MSB
    memcpy(&_tx_pkt[3], send_queue[0].buf, len);
    _tx = {(size_t)(3 + len), 0, (uint32_t)millis()};
    send_queue_len--;
    for (int i = 0; i < send_queue_len; i++) {   // delete top item from queue
      send_queue[i] = send_queue[i + 1];
    }
  }
  const ssize_t n = ::send(client.fd(), _tx_pkt + _tx.sent, _tx.total - _tx.sent, MSG_DONTWAIT);
  const bool would_block = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
  if (!offband::tcpSendAdvance(_tx, n, would_block, millis())) {
    WIFI_DEBUG_PRINTLN("Client stalled or failed, dropping it");
    dropClient();
    return false;
  }
  _last_write = millis();
  return !offband::tcpSendDone(_tx);
}

// ---------- public methods
void SerialWifiInterface::enable() { 
  if (_isEnabled) return;

  _isEnabled = true;
  clearBuffers();
}

void SerialWifiInterface::disable() {
  _isEnabled = false;
}

size_t SerialWifiInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    WIFI_DEBUG_PRINTLN("writeFrame(), frame too big, len=%d\n", len);
    return 0;
  }

  if (deviceConnected && len > 0) {
    if (send_queue_len >= FRAME_QUEUE_SIZE) {
      WIFI_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      return 0;
    }

    send_queue[send_queue_len].len = len;  // add to send queue
    memcpy(send_queue[send_queue_len].buf, src, len);
    send_queue_len++;

    return len;
  }
  return 0;
}

// The next writeFrame() would be refused.
bool SerialWifiInterface::isWriteBusy() const {
  return deviceConnected && send_queue_len >= FRAME_QUEUE_SIZE;
}

bool SerialWifiInterface::hasReceivedFrameHeader() {
  return received_frame_header.type != 0 && received_frame_header.length != 0;
}

void SerialWifiInterface::resetReceivedFrameHeader() {
  received_frame_header.type = 0;
  received_frame_header.length = 0;
}

size_t SerialWifiInterface::checkRecvFrame(uint8_t dest[]) {
  // check if new client connected
  auto newClient = server.available();
  if (newClient) {

    // disconnect existing client
    const bool replaced = deviceConnected;
    dropClient();

    // switch active connection to new client
    client = newClient;

    // One pass with nobody connected, so the app ends what the old client had going
    // and the new one doesn't inherit it.
    if (replaced) return 0;
  }

  if (client.connected()) {
    if (!deviceConnected) {
      WIFI_DEBUG_PRINTLN("Got connection");
      deviceConnected = true;
    }
  } else {
    if (deviceConnected) {
      dropClient();
      WIFI_DEBUG_PRINTLN("Disconnected");
    }
  }

  if (deviceConnected) {
    if (send_queue_len > 0 || !offband::tcpSendDone(_tx)) {   // first, check send queue
      sendPending();
    } else {

      // check if we are waiting for a frame header
      if(!hasReceivedFrameHeader()){

        // make sure we have received enough bytes for a frame header
        // 3 bytes frame header = (1 byte frame type) + (2 bytes frame length as unsigned 16-bit little endian)
        int frame_header_length = 3;
        if(client.available() >= frame_header_length){

          // read frame header
          client.readBytes(&received_frame_header.type, 1);
          client.readBytes((uint8_t*)&received_frame_header.length, 2);

        }

      }

      // check if we have received a frame header
      if(hasReceivedFrameHeader()){

        // make sure we have received enough bytes for the required frame length
        int available = client.available();
        int frame_type = received_frame_header.type;
        int frame_length = received_frame_header.length;
        if(frame_length > available){
          WIFI_DEBUG_PRINTLN("Waiting for %d more bytes", frame_length - available);
          return 0;
        }

        // skip frames that are larger than MAX_FRAME_SIZE
        if(frame_length > MAX_FRAME_SIZE){
          WIFI_DEBUG_PRINTLN("Skipping frame: length=%d is larger than MAX_FRAME_SIZE=%d", frame_length, MAX_FRAME_SIZE);
          if (!skipBytes(client, frame_length)) dropClient();
          resetReceivedFrameHeader();
          return 0;
        }

        // skip frames that are not expected type
        // '<' is 0x3c which indicates a frame sent from app to radio
        if(frame_type != '<'){
          WIFI_DEBUG_PRINTLN("Skipping frame: type=0x%x is unexpected", frame_type);
          if (!skipBytes(client, frame_length)) dropClient();
          resetReceivedFrameHeader();
          return 0;
        }

        // read frame data to provided buffer
        client.readBytes(dest, frame_length);

        // ready for next frame
        resetReceivedFrameHeader();
        return frame_length;

      }
      
    }
  }

  return 0;
}

bool SerialWifiInterface::isConnected() const {
  return deviceConnected;  //pServer != NULL && pServer->getConnectedCount() > 0;
}