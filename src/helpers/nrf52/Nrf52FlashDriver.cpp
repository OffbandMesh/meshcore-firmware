// #2947: the one path to the nRF52's internal flash.
//
// InternalFS (identity, settings, pairings) and ExtraFS (contacts, channels) each lock
// themselves, but both write through one page buffer and wait on one completion signal.
// The framework's flash_nrf5x.c has no lock on either, so a pairing key saved from the
// Bluetooth task during a contacts save could overwrite the buffer mid-write and destroy
// both filesystems (#2063). Here one lock covers each whole operation, including the wait
// for the flash to finish.
//
// platformio.ini redirects the framework's calls here with the linker's --wrap option, so
// the pinned framework and CustomLFS stay unedited. An image that misses the redirect is
// caught by scripts/check_symbol_presence.py.
#if defined(NRF52_PLATFORM)

#include "Arduino.h"  // quoted, so the PC-side test can supply its own
#include "nrf_sdm.h"
#include "nrf_soc.h"
#include "rtos.h"
#include <string.h>

// The PC-side test maps board addresses onto its simulated flash.
#ifndef NRF52_FLASH_PTR
#define NRF52_FLASH_PTR(addr) ((const uint8_t*)(addr))
#endif

namespace {

constexpr uint32_t PAGE_SIZE = 4096;
constexpr uint32_t NO_PAGE = 0xFFFFFFFF;
constexpr int MAX_ATTEMPTS = 20;

#ifdef NRF52840_XXAA
constexpr uint32_t BOOTLOADER_START = 0xF4000;
#else
constexpr uint32_t BOOTLOADER_START = 0x74000;
#endif

SemaphoreHandle_t _lock = NULL;
SemaphoreHandle_t _op_done = NULL;
StaticSemaphore_t _lock_storage;
StaticSemaphore_t _op_done_storage;
volatile uint32_t _op_result = NRF_EVT_FLASH_OPERATION_SUCCESS;

uint8_t _page[PAGE_SIZE] __attribute__((aligned(4)));
uint32_t _page_addr = NO_PAGE;

class FlashLock {
public:
  FlashLock() {
    // Either task may be the first to get here.
    taskENTER_CRITICAL();
    if (_lock == NULL) {
      _op_done = xSemaphoreCreateBinaryStatic(&_op_done_storage);
      _lock = xSemaphoreCreateMutexStatic(&_lock_storage);
    }
    taskEXIT_CRITICAL();
    xSemaphoreTake(_lock, portMAX_DELAY);
  }
  ~FlashLock() { xSemaphoreGive(_lock); }
};

// Everything below runs with the lock held.

// With the SoftDevice on, a flash operation finishes later and reports through
// __wrap_flash_nrf5x_event_cb. With it off, the call has already done the work.
bool waitForFlash() {
  uint8_t sd_enabled = 0;
  (void)sd_softdevice_is_enabled(&sd_enabled);
  if (!sd_enabled) return true;
  xSemaphoreTake(_op_done, portMAX_DELAY);
  return _op_result == NRF_EVT_FLASH_OPERATION_SUCCESS;
}

bool erasePage(uint32_t addr) {
  for (int i = 0; i < MAX_ATTEMPTS; i++) {
    xSemaphoreTake(_op_done, 0);  // a leftover signal must not end this wait early
    if (sd_flash_page_erase(addr / PAGE_SIZE) == NRF_SUCCESS && waitForFlash()) return true;
    delay(1);
  }
  return false;
}

bool program(uint32_t addr, const uint8_t* src, uint32_t len) {
  for (int i = 0; i < MAX_ATTEMPTS; i++) {
    xSemaphoreTake(_op_done, 0);
    if (sd_flash_write((uint32_t*)(uintptr_t)addr, (const uint32_t*)src, len / 4) == NRF_SUCCESS &&
        waitForFlash()) {
      return true;
    }
    delay(1);
  }
  return false;
}

void flushPage() {
  if (_page_addr == NO_PAGE) return;
  if (memcmp(NRF52_FLASH_PTR(_page_addr), _page, PAGE_SIZE) != 0) {
    ledOn(LED_BUILTIN);
    // Half a page at a time: the SoftDevice can assert on a whole-page write.
    // https://devzone.nordicsemi.com/f/nordic-q-a/40088/sd_flash_write-cause-nrf_fault_id_sd_assert
    if (erasePage(_page_addr) && program(_page_addr, _page, PAGE_SIZE / 2)) {
      program(_page_addr + PAGE_SIZE / 2, _page + PAGE_SIZE / 2, PAGE_SIZE / 2);
    }
    ledOff(LED_BUILTIN);
  }
  _page_addr = NO_PAGE;
}

}  // namespace

extern "C" {

extern uint32_t __flash_arduino_start[];

// Called from the SoftDevice event task. It must not take the lock: the task that holds
// the lock is waiting for this signal.
void __wrap_flash_nrf5x_event_cb(uint32_t event) {
  if (_op_done == NULL) return;
  _op_result = event;
  xSemaphoreGive(_op_done);
}

void __wrap_flash_nrf5x_flush(void) {
  FlashLock lock;
  flushPage();
}

bool __wrap_flash_nrf5x_erase(uint32_t addr) {
  FlashLock lock;
  // Drop a buffered copy of this page, or a later flush would write it back.
  if (_page_addr == (addr & ~(PAGE_SIZE - 1))) _page_addr = NO_PAGE;
  return erasePage(addr);
}

int __wrap_flash_nrf5x_write(uint32_t dst, const void* src, uint32_t len) {
  // Never the SoftDevice below or the bootloader above.
  if (dst < (uint32_t)(uintptr_t)__flash_arduino_start) return -1;
  if (dst >= BOOTLOADER_START || len > BOOTLOADER_START - dst) return -1;

  FlashLock lock;
  const uint8_t* from = (const uint8_t*)src;
  uint32_t left = len;
  while (left > 0) {
    const uint32_t offset = dst % PAGE_SIZE;
    const uint32_t page = dst - offset;
    const uint32_t n = left < PAGE_SIZE - offset ? left : PAGE_SIZE - offset;
    if (page != _page_addr) {
      flushPage();
      memcpy(_page, NRF52_FLASH_PTR(page), PAGE_SIZE);
      _page_addr = page;
    }
    memcpy(_page + offset, from, n);
    from += n;
    dst += n;
    left -= n;
  }
  return (int)len;
}

int __wrap_flash_nrf5x_read(void* dst, uint32_t src, uint32_t len) {
  FlashLock lock;
  memcpy(dst, NRF52_FLASH_PTR(src), len);
  // The buffered page is newer than flash, so its bytes replace any that overlap.
  if (_page_addr != NO_PAGE && src < _page_addr + PAGE_SIZE && src + len > _page_addr) {
    const uint32_t from = src > _page_addr ? src : _page_addr;
    const uint32_t to = src + len < _page_addr + PAGE_SIZE ? src + len : _page_addr + PAGE_SIZE;
    memcpy((uint8_t*)dst + (from - src), _page + (from - _page_addr), to - from);
  }
  return (int)len;
}

}  // extern "C"

#endif
