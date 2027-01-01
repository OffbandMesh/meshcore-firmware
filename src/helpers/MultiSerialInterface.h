#pragma once

#include "BaseSerialInterface.h"

#ifndef MAX_INTERFACES
  // ble, usb, wifi, ethernet
  #define MAX_INTERFACES 4
#endif

enum class InterfaceType : uint8_t {
  NONE,
  Bluetooth,
  USB,
  WiFi,
  Ethernet,
  HardwareSerial
};

class MultiSerialInterface : public BaseSerialInterface {
private:

  struct RegisteredInterface {
    InterfaceType type = InterfaceType::NONE;
    BaseSerialInterface* instance = nullptr;
  };

  bool _enabled = false;
  RegisteredInterface _interfaces[MAX_INTERFACES] = {};
  // #1917: the slot whose frame checkRecvFrame() returned last, and the slot that
  // replies go to. kAllSources sends replies to every transport, as before.
  int _last_src = kAllSources;
  int _reply_to = kAllSources;

public:
  // #1917: the companion protocol's push codes (PUSH_CODE_*, 0x80-0xBF) are
  // notifications every client should see. Every other code is a reply to one
  // client's command: 0x00-0x7F, and Offband's replies at 0xC0 and up.
  static bool isPushCode(uint8_t code) { return code >= 0x80 && code <= 0xBF; }

  int lastSource() const override { return _last_src; }

  // A target outside the table, or one with no interface in it, means everyone.
  void setReplyTarget(int source) override {
    _reply_to = (source >= 0 && source < MAX_INTERFACES && _interfaces[source].instance)
                    ? source : kAllSources;
  }

  int replyTarget() const { return _reply_to; }

  // kAllSources (or a slot with nothing in it) asks about every transport.
  bool isSourceWriteBusy(int source) const override {
    if (source < 0 || source >= MAX_INTERFACES || !_interfaces[source].instance) return isWriteBusy();
    const BaseSerialInterface* iface = _interfaces[source].instance;
    return _enabled && iface->isEnabled() && iface->isWriteBusy();
  }

  // kAllSources asks whether anyone is connected.
  bool isSourceConnected(int source) const override {
    if (source < 0 || source >= MAX_INTERFACES) return isConnected();
    const BaseSerialInterface* iface = _interfaces[source].instance;
    return _enabled && iface && iface->isEnabled() && iface->isConnected();
  }

  bool addInterface(InterfaceType type, BaseSerialInterface* iface) {
    // make sure an interface was provided
    if(iface == nullptr){
      return false;
    }

    // put it in the first free slot
    for(int i = 0; i < MAX_INTERFACES; i++){
      if(_interfaces[i].instance == nullptr){
        _interfaces[i].instance = iface;
        _interfaces[i].type = type;
        return true;
      }
    }

    // no free slots available
    return false;
  }

  bool removeInterface(BaseSerialInterface* iface) {
    // make sure an interface was provided
    if(iface == nullptr){
      return false;
    }

    // find and remove interface
    for(int i = 0; i < MAX_INTERFACES; i++){
      if(_interfaces[i].instance == iface){
        _interfaces[i] = {};
        // #1917: a slot that no longer exists can't be a source or a target
        if (_reply_to == i) _reply_to = kAllSources;
        if (_last_src == i) _last_src = kAllSources;
        return true;
      }
    }

    // interface not found
    return false;
  }

  void enableBluetooth() {
    for(auto iface : _interfaces){
      if(iface.instance && iface.type == InterfaceType::Bluetooth){
        iface.instance->enable();
      }
    }
  }

  void disableBluetooth() {
    for(auto iface : _interfaces){
      if(iface.instance && iface.type == InterfaceType::Bluetooth){
        iface.instance->disable();
      }
    }
  }

  bool isBluetoothEnabled() {
    for(auto iface : _interfaces){
      if(iface.instance && iface.type == InterfaceType::Bluetooth){
        return iface.instance->isEnabled();
      }
    }
    return false;
  }

  // #1891: a phone is connected, as opposed to isConnected(), which is any client.
  bool isBluetoothConnected() const {
    if (!_enabled) return false;
    for (const auto& iface : _interfaces) {
      if (iface.instance && iface.type == InterfaceType::Bluetooth) {
        return iface.instance->isEnabled() && iface.instance->isConnected();
      }
    }
    return false;
  }

  // #2944: why Bluetooth didn't come on when it was last turned on.
  offband::BleOffReason bleOffReason() const override {
    for (const auto& iface : _interfaces) {
      if (iface.instance && iface.type == InterfaceType::Bluetooth) return iface.instance->bleOffReason();
    }
    return offband::BleOffReason::None;
  }

  // enable all interfaces
  void enable() override {
    _enabled = true;
    for(auto iface : _interfaces){
      if(iface.instance){
        iface.instance->enable();
      }
    }
  }

  // disable all interfaces
  void disable() override {
    _enabled = false;
    for(auto iface : _interfaces){
      if(iface.instance){
        iface.instance->disable();
      }
    }
  }

  bool isEnabled() const override { 
    return _enabled; 
  }

  bool isConnected() const override {
    // not connected when disabled
    if(!_enabled){
      return false;
    }
    
    // check if any interface is connected
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isConnected()) {
        return true;
      }
    }

    // nothing connected
    return false;
  }

  // loop all interfaces
  void loop() override {
    for(auto iface : _interfaces){
      if(iface.instance){
        iface.instance->loop();
      }
    }
  }

  bool isWriteBusy() const override {
    // not busy when disabled
    if(!_enabled){
      return false;
    }

    // check if any interface is busy
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isEnabled() && iface.instance->isWriteBusy()){
        return true;
      }
    }

    // nothing busy
    return false;
  }

  // #711: MUST be overridden. Inheriting BaseSerialInterface's default returns
  // MAX_FRAME_SIZE unconditionally, so every caller asking this wrapper how big a
  // frame it may build got the frame-BUFFER size rather than what the transport
  // can actually deliver -- and the BLE interfaces' MTU-aware maxFrameSize() was
  // never consulted at all. companion_radio holds a MultiSerialInterface as its
  // `_serial`, so that made #453/#454 and both #711 attempts dead code on the
  // companion path. Introduced by the 1.17.0 port (#668).
  //
  // #1891: a reply goes to one client, so only that client's transport limits it.
  // With no target a frame goes to everyone, and the push size applies.
  size_t maxFrameSize() const override {
    if (_reply_to == kAllSources) return maxPushFrameSize();
    const size_t m = _interfaces[_reply_to].instance->maxFrameSize();
    return m < MAX_FRAME_SIZE ? m : MAX_FRAME_SIZE;
  }

  // writeFrame() fans a push out to every client, so the frame must fit the most
  // constrained one: the minimum is the only safe answer.
  //
  // #1891: a transport with nobody on it doesn't count. Bluetooth with no phone
  // reports its 20-byte floor, which would cut what a PC on Wi-Fi is sent. With
  // nobody anywhere, every enabled transport counts, as it did before.
  //
  // Nothing enabled -> writeFrame sends nothing, so the buffer bound is the honest
  // answer; returning 0 would surprise callers for no gain.
  size_t maxPushFrameSize() const override {
    const bool anyone = isConnected();
    size_t smallest = MAX_FRAME_SIZE;
    for (const auto& iface : _interfaces) {
      if (!iface.instance || !iface.instance->isEnabled()) continue;
      if (anyone && !iface.instance->isConnected()) continue;
      const size_t m = iface.instance->maxFrameSize();
      if (m < smallest) smallest = m;
    }
    return smallest;
  }

  // #2222: a new PIN goes to every Bluetooth interface, enabled or not, so it
  // is the one asked for when Bluetooth next pairs.
  void setPin(uint32_t pin) override {
    for (const auto& iface : _interfaces) {
      if (iface.instance && iface.type == InterfaceType::Bluetooth) iface.instance->setPin(pin);
    }
  }

  // #2924: only to that source's transport. A source with no transport, or one that's
  // off, gets nothing, and nobody else gets it instead.
  size_t writeFrameTo(int source, const uint8_t src[], size_t len) override {
    if (!_enabled || len == 0 || source < 0 || source >= MAX_INTERFACES) return 0;
    BaseSerialInterface* target = _interfaces[source].instance;
    if (!target || !target->isEnabled()) return 0;
    return target->writeFrame(src, len) == len ? len : 0;
  }

  size_t writeFrame(const uint8_t src[], size_t len) override {
    // don't write when disabled or nothing provided
    if(!_enabled || len == 0){
      return 0;
    }

    // #1917: a reply goes only to the client whose command it answers. If that
    // client's transport is off, the reply has nowhere to go.
    if (_reply_to != kAllSources && !isPushCode(src[0])) {
      return writeFrameTo(_reply_to, src, len);
    }

    // write frame to all enabled interfaces. #1891: one with nobody on it refuses every
    // frame, and that isn't a failure while another client took it: callers retry a
    // failed frame, so the client that had it would be sent it again and again.
    bool taken = false;
    bool refused = false;
    for(auto iface : _interfaces){
      if(iface.instance && iface.instance->isEnabled()){
        if(iface.instance->writeFrame(src, len) == len){
          taken = true;
        } else if(iface.instance->isConnected()){
          refused = true;
        }
      }
    }

    // report success if it was sent, and no client refused it
    return taken && !refused ? len : 0;
  }

  size_t checkRecvFrame(uint8_t dest[]) override {
    // don't read when disabled
    if(!_enabled){
      return 0;
    }

    // try to read a frame from any enabled interface. #1917: start after the slot
    // read last, so a client sending continuously can't starve the others.
    const int first = (_last_src == kAllSources) ? 0 : _last_src + 1;
    for (int n = 0; n < MAX_INTERFACES; n++) {
      const int i = (first + n) % MAX_INTERFACES;
      BaseSerialInterface* iface = _interfaces[i].instance;
      if (iface && iface->isEnabled()) {
        size_t frameSize = iface->checkRecvFrame(dest);
        if (frameSize > 0) {
          _last_src = i;
          return frameSize;
        }
      }
    }

    // no frame received
    return 0;
  }

};
