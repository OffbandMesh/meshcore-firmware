#pragma once

#include <RadioLib.h>
#include "MeshCore.h"
#include "RxActivityTimeout.h"

class CustomLR2021 : public LR2021 {
  bool _rx_boosted = false;
  // #2776: deadlines for a packet in flight, set from calcMaxPacketMillis() on every
  // setParams(). The defaults are the begin() settings' figures, used until the first one.
  uint32_t _preambleMillis = 66;
  uint32_t _maxPayloadMillis = 3934;
  offband::RxActivity _rxActivity;

  public:
    CustomLR2021(Module *mod) : LR2021(mod) { irqDioNum = LR2021_IRQ_DIO; }

    bool std_init(SPIClass* spi = NULL)
    {
      
  #ifdef LR2021_TCXO_VOLTAGE
      float tcxo = LR2021_TCXO_VOLTAGE;
  #else
      float tcxo = 1.6f;
  #endif

  #ifdef LORA_CR
      uint8_t cr = LORA_CR;
  #else
      uint8_t cr = 5;
  #endif

  #if defined(P_LORA_SCLK)
    #ifdef NRF52_PLATFORM
      if (spi) { spi->setPins(P_LORA_MISO, P_LORA_SCLK, P_LORA_MOSI); spi->begin(); }
    #elif defined(RP2040_PLATFORM)
      if (spi) {
        spi->setMISO(P_LORA_MISO);
        //spi->setCS(P_LORA_NSS); // Setting CS results in freeze
        spi->setSCK(P_LORA_SCLK);
        spi->setMOSI(P_LORA_MOSI);
        spi->begin();
      }
    #else
      if (spi) spi->begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
    #endif
  #endif
      int status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_LR2021_LORA_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo);
      // if radio init fails with -707/-706, try again with tcxo voltage set to 0.0f
      if (status == RADIOLIB_ERR_SPI_CMD_FAILED || status == RADIOLIB_ERR_SPI_CMD_INVALID) {
        tcxo = 0.0f;
        status = begin(LORA_FREQ, LORA_BW, LORA_SF, cr, RADIOLIB_LR2021_LORA_SYNC_WORD_PRIVATE, LORA_TX_POWER, 16, tcxo);
      }
      if (status != RADIOLIB_ERR_NONE) {
        Serial.print("ERROR: radio init failed: ");
        Serial.println(status);
        return false;  // fail
      }
    
      setCRC(2);
      explicitHeader();

      
    #ifdef LR2021_RX_BOOSTED_GAIN
      setRxBoostedGainMode(LR2021_RX_BOOSTED_GAIN);
    #endif

      return true;  // success
    }
    
    float getFreqMHz() const { return freqMHz; }

    bool getRxBoostedGainMode() const { return _rx_boosted; }

    // #2776: receive with the preamble-detected IRQ reported too, so isReceiving() can see a
    // packet starting. RadioLib's default set has header-valid but not preamble. The bit is
    // RadioLib's generic RADIOLIB_IRQ_PREAMBLE_DETECTED index, which LR2021 maps to its own
    // bit 5 -- not RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED, which is already a mask (upstream
    // fixed that exact mix-up in 974f00de).
    // Keep LR2021's other startReceive overloads callable on a CustomLR2021: declaring this
    // one would otherwise hide them (Epic B review).
    using LR2021::startReceive;
    int16_t startReceive() override {
      _rxActivity = offband::RxActivity{};
      return LR2021::startReceive(RADIOLIB_LR2021_RX_TIMEOUT_INF,
                                  RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED),
                                  RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
    }

    // #2776: busy while a packet is in flight, and never longer than the packet could take.
    // Before this, a preamble or header flag left set by a packet that never completed read
    // as "busy" indefinitely, and a node that thinks the channel is busy never transmits.
    // The rule is RxActivityTimeout.h, host-tested in test_lr2021_rx.
    bool isReceiving() {
      const uint32_t irq = getIrqStatus();
      const offband::RxVerdict v = offband::rxActivityStep(
          _rxActivity,
          (irq & RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED) != 0,
          (irq & RADIOLIB_LR2021_IRQ_LORA_HEADER_VALID) != 0,
          (irq & RADIOLIB_LR2021_IRQ_LORA_HDR_CRC_ERROR) != 0,
          millis(), _preambleMillis, _maxPayloadMillis);
      if (v.clear == offband::RxClear::All) {
        clearIrqFlags(RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED | RADIOLIB_LR2021_IRQ_LORA_HEADER_VALID |
                      RADIOLIB_LR2021_IRQ_LORA_HDR_CRC_ERROR);
        MESH_DEBUG_PRINTLN("LR2021: cleared a stuck header after %ums", _maxPayloadMillis);
      } else if (v.clear == offband::RxClear::Preamble) {
        clearIrqFlags(RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED);
        MESH_DEBUG_PRINTLN("LR2021: cleared a preamble with no header after %ums", _preambleMillis);
      }
      return v.receiving;
    }

    void setPreambleMillis(uint32_t ms) { _preambleMillis = ms; }
    void setMaxPayloadMillis(uint32_t ms) { _maxPayloadMillis = ms; }
    uint32_t getPreambleMillis() const { return _preambleMillis; }
    uint32_t getMaxPayloadMillis() const { return _maxPayloadMillis; }

    uint8_t getSpreadingFactor() const { return spreadingFactor; }
};