// #2946: a deterministic model of the parts of an nRF52 that matter to its flash driver.
//
//  - Two tasks. The Bluetooth callback task has the higher priority, as on the board
//    (TASK_PRIO_NORMAL against the loop's TASK_PRIO_LOW). Only one runs at a time, and
//    control changes hands only where the real code waits: a semaphore, a mutex, delay().
//  - One flash operation at a time. A second request is refused as busy. The result
//    arrives later, through the driver's event callback, as the SoftDevice does it.
//  - A write only clears bits and reads its source while it runs, so changing the buffer
//    during a write changes what lands in flash.
//  - Time moves only when no task can run, so every run repeats exactly.
//
// Include from exactly one .cpp per test program.
#pragma once

#include "sim_rtos.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

struct SimSem {
  bool is_mutex;
  bool available;
};

namespace flashsim {

constexpr uint32_t kBase = 0xD4000;   // ExtraFS start
constexpr uint32_t kEnd = 0xF4000;    // bootloader start
constexpr uint32_t kPage = 4096;
constexpr uint32_t kEraseTicks = 85;  // one page erase, in ms
constexpr uint32_t kWordsPerTick = 25;
constexpr uint32_t kStuckTicks = 20000;

struct Task {
  bool used = false;
  bool done = true;
  SimSem* wait_sem = nullptr;
  bool sleeping = false;
  uint32_t wake_at = 0;
  int start_after_waits = 0;  // start once the other task has waited this many times
};

struct Sim {
  std::vector<uint8_t> flash = std::vector<uint8_t>(kEnd - kBase, 0xFF);
  std::vector<SimSem*> sems;

  bool op_active = false;
  bool op_is_erase = false;
  uint32_t op_addr = 0;
  uint32_t const* op_src = nullptr;
  uint32_t op_words = 0;
  uint32_t op_done_words = 0;
  uint32_t op_ticks_left = 0;

  uint32_t now = 0;
  uint32_t idle_ticks = 0;
  int running = -1;
  int waits[2] = {0, 0};
  bool stuck = false;
  Task tasks[2];  // 0: main loop, 1: Bluetooth callback

  uint32_t page_erases = 0;
  uint32_t busy_refusals = 0;
  uint32_t bad_address_refusals = 0;
  uint32_t bad_address_reads = 0;
  uint32_t ops_started = 0;

  // Fault injection: fail every operation whose index is in [fail_from, fail_to).
  uint32_t fail_from = 0;
  uint32_t fail_to = 0;
  bool fail_this_op = false;
  // The same for refusing a request as busy, counted down one request at a time.
  uint32_t refuse_as_busy = 0;

  std::mutex m;
  std::condition_variable cv;
};

inline Sim& sim() {
  static Sim s;
  return s;
}

// The driver under test provides this.
extern "C" void flash_nrf5x_event_cb(uint32_t event);

inline bool inFlash(uintptr_t a) { return a >= kBase && a < kEnd; }

inline void finishOp() {
  Sim& s = sim();
  s.op_active = false;
  flash_nrf5x_event_cb(s.fail_this_op ? NRF_EVT_FLASH_OPERATION_ERROR
                                      : NRF_EVT_FLASH_OPERATION_SUCCESS);
}

inline void tick() {
  Sim& s = sim();
  s.now++;
  if (!s.op_active) return;
  if (s.op_is_erase) {
    if (--s.op_ticks_left == 0) {
      if (!s.fail_this_op) memset(&s.flash[s.op_addr - kBase], 0xFF, kPage);
      finishOp();
    }
    return;
  }
  for (uint32_t n = 0; n < kWordsPerTick && s.op_done_words < s.op_words; n++) {
    uint32_t v = s.op_src[s.op_done_words];
    uint8_t const* b = reinterpret_cast<uint8_t const*>(&v);
    uint32_t at = s.op_addr - kBase + s.op_done_words * 4;
    if (!s.fail_this_op) {
      for (int i = 0; i < 4; i++) s.flash[at + i] &= b[i];
    }
    s.op_done_words++;
  }
  if (s.op_done_words == s.op_words) finishOp();
}

inline bool runnable(int t) {
  Sim& s = sim();
  Task& k = s.tasks[t];
  if (!k.used || k.done) return false;
  if (k.start_after_waits > 0) {
    int other = 1 - t;
    if (s.waits[other] < k.start_after_waits && !s.tasks[other].done) return false;
    k.start_after_waits = 0;
  }
  if (k.wait_sem) return k.wait_sem->available;
  if (k.sleeping) return s.now >= k.wake_at;
  return true;
}

// Pick who runs next. Call with the lock held.
inline void reschedule() {
  Sim& s = sim();
  s.idle_ticks = 0;
  for (;;) {
    if (runnable(1)) { s.running = 1; break; }
    if (runnable(0)) { s.running = 0; break; }
    if ((!s.tasks[0].used || s.tasks[0].done) && (!s.tasks[1].used || s.tasks[1].done)) {
      s.running = -1;
      break;
    }
    tick();
    if (++s.idle_ticks > kStuckTicks) {
      // A task waited for a signal that never came. Record it and let the run finish.
      s.stuck = true;
      for (Task& k : s.tasks) {
        if (k.wait_sem) k.wait_sem->available = true;
      }
    }
  }
  s.cv.notify_all();
}

static thread_local int t_self = -1;

inline void waitForTurn(std::unique_lock<std::mutex>& lock) {
  Sim& s = sim();
  s.cv.wait(lock, [&] { return s.running == t_self; });
}

// Give up the processor; returns when this task is chosen again.
inline void yieldNow(std::unique_lock<std::mutex>& lock) {
  reschedule();
  waitForTurn(lock);
}

inline void taskBody(int id, std::function<void()> fn) {
  t_self = id;
  Sim& s = sim();
  {
    std::unique_lock<std::mutex> lock(s.m);
    waitForTurn(lock);
  }
  fn();
  std::unique_lock<std::mutex> lock(s.m);
  s.tasks[id].done = true;
  reschedule();
}

// Run the main loop's work, with the Bluetooth callback arriving when the main loop has
// waited `callback_after` times. An empty callback runs the main loop alone.
inline void run(std::function<void()> main_work, std::function<void()> callback = nullptr,
                int callback_after = 0) {
  Sim& s = sim();
  std::thread a, b;
  {
    std::unique_lock<std::mutex> lock(s.m);
    s.waits[0] = s.waits[1] = 0;
    s.tasks[0] = Task();
    s.tasks[1] = Task();
    s.tasks[0].used = true;
    s.tasks[0].done = false;
    if (callback) {
      s.tasks[1].used = true;
      s.tasks[1].done = false;
      s.tasks[1].start_after_waits = callback_after;
    }
    s.running = -1;
    a = std::thread(taskBody, 0, main_work);
    if (callback) b = std::thread(taskBody, 1, callback);
    reschedule();
  }
  a.join();
  if (b.joinable()) b.join();
}

// Blank flash and a clean record. Semaphores keep their identity because the driver
// holds on to them for the life of the program.
inline void reset() {
  Sim& s = sim();
  s.flash.assign(kEnd - kBase, 0xFF);
  s.op_active = false;
  s.stuck = false;
  s.page_erases = s.busy_refusals = s.ops_started = 0;
  s.bad_address_refusals = s.bad_address_reads = 0;
  s.fail_from = s.fail_to = s.refuse_as_busy = 0;
  for (SimSem* p : s.sems) p->available = p->is_mutex;
}

inline SimSem* newSem(bool is_mutex) {
  SimSem* p = new SimSem{is_mutex, is_mutex};
  sim().sems.push_back(p);
  return p;
}

inline uint32_t startOp(bool erase, uint32_t addr, uint32_t const* src, uint32_t words) {
  Sim& s = sim();
  // The SoftDevice refuses an address that is unaligned or outside flash.
  uint32_t len = erase ? kPage : words * 4;
  if (addr % 4 != 0 || addr < kBase || addr > kEnd - len) {
    s.bad_address_refusals++;
    return NRF_ERROR_INVALID_ADDR;
  }
  if (s.refuse_as_busy > 0) {
    s.refuse_as_busy--;
    return NRF_ERROR_BUSY;
  }
  if (s.op_active) {
    s.busy_refusals++;
    return NRF_ERROR_BUSY;
  }
  s.fail_this_op = s.ops_started >= s.fail_from && s.ops_started < s.fail_to;
  s.ops_started++;
  s.op_active = true;
  s.op_is_erase = erase;
  s.op_addr = addr;
  s.op_src = src;
  s.op_words = words;
  s.op_done_words = 0;
  s.op_ticks_left = kEraseTicks;
  if (erase) s.page_erases++;
  return NRF_SUCCESS;
}

}  // namespace flashsim

extern "C" {

SemaphoreHandle_t xSemaphoreCreateBinary(void) { return flashsim::newSem(false); }
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t*) { return flashsim::newSem(false); }
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t*) { return flashsim::newSem(true); }

int xSemaphoreTake(SemaphoreHandle_t sem, uint32_t ticks) {
  using namespace flashsim;
  Sim& s = sim();
  std::unique_lock<std::mutex> lock(s.m);
  if (!sem->available) {
    if (ticks == 0) return pdFALSE;
    s.tasks[t_self].wait_sem = sem;
    s.waits[t_self]++;
    yieldNow(lock);
    s.tasks[t_self].wait_sem = nullptr;
  }
  sem->available = false;
  return pdTRUE;
}

int xSemaphoreGive(SemaphoreHandle_t sem) {
  using namespace flashsim;
  if (!sem->is_mutex) {  // from the event callback, with the lock already held
    sem->available = true;
    return pdTRUE;
  }
  Sim& s = sim();
  std::unique_lock<std::mutex> lock(s.m);
  sem->available = true;
  yieldNow(lock);  // a higher-priority task waiting for it runs at once
  return pdTRUE;
}

void delay(uint32_t ms) {
  using namespace flashsim;
  Sim& s = sim();
  std::unique_lock<std::mutex> lock(s.m);
  s.tasks[t_self].sleeping = true;
  s.tasks[t_self].wake_at = s.now + ms;
  s.waits[t_self]++;
  yieldNow(lock);
  s.tasks[t_self].sleeping = false;
}

uint32_t millis(void) { return flashsim::sim().now; }

uint32_t sd_softdevice_is_enabled(uint8_t* enabled) {
  *enabled = 1;
  return NRF_SUCCESS;
}

uint32_t sd_flash_page_erase(uint32_t page) {
  return flashsim::startOp(true, page * flashsim::kPage, nullptr, 0);
}

uint32_t sd_flash_write(uint32_t* dst, uint32_t const* src, uint32_t words) {
  return flashsim::startOp(false, (uint32_t)(uintptr_t)dst, src, words);
}

// The driver passes these a board address as `src` and `a`. One outside flash is counted
// and reads as blank; on the board it could be a crash.
void* sim_memcpy(void* dst, void const* src, size_t len) {
  uintptr_t a = (uintptr_t)src;
  if (!flashsim::inFlash(a) || a + len > flashsim::kEnd) {
    flashsim::sim().bad_address_reads++;
    return memset(dst, 0xFF, len);
  }
  return memcpy(dst, &flashsim::sim().flash[a - flashsim::kBase], len);
}

int sim_memcmp(void const* a, void const* b, size_t len) {
  uintptr_t p = (uintptr_t)a;
  if (!flashsim::inFlash(p) || p + len > flashsim::kEnd) {
    flashsim::sim().bad_address_reads++;
    return 1;
  }
  return memcmp(&flashsim::sim().flash[p - flashsim::kBase], b, len);
}

uint32_t (*sim_flash_arduino_start(void))[] {
  return reinterpret_cast<uint32_t(*)[]>((uintptr_t)0x26000);
}

}  // extern "C"
