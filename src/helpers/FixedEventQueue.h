#pragma once

// Fixed-capacity FIFO for diagnostic event records (#2377).
//
// The pattern for logging from a task with little stack (the esp-mqtt event
// task, mqtt_worker, the Arduino WiFi event task): the producing task copies a
// fixed record in under a spinlock -- no formatting, no allocation, no strings
// -- and loopTask drains it, formats each record, and hands it to MeshLog.
//
// Lifted out of BrokerEventLog.h so the broker log and the station Wi-Fi event
// log share one implementation; BrokerEventQueue<N> is now an alias of this.
//
// push() may be called from any task; pop() and takeDropped() are called by the
// single drain on loopTask. A full queue drops the NEWEST record and counts it,
// so the order of what was already queued is preserved and the drain can report
// the count as its own line: a drop is never silent.
//
// Dependency-free apart from the ESP32 spinlock, so it builds under [env:native].

#include <cstddef>
#include <cstdint>

#if defined(ARDUINO) && defined(ESP_PLATFORM)
  #include <freertos/FreeRTOS.h>
#endif

namespace offband {

template <typename T, size_t N>
class FixedEventQueue {
    static_assert(N > 0 && N <= 255, "capacity must fit the uint8_t indices");

public:
    // Returns false and counts a drop when the queue is full.
    bool push(const T& e) {
        lock();
        bool ok = count_ < N;
        if (ok) {
            buf_[static_cast<uint8_t>((head_ + count_) % N)] = e;
            ++count_;
        } else if (dropped_ != UINT32_MAX) {
            ++dropped_;
        }
        unlock();
        return ok;
    }

    bool pop(T& out) {
        lock();
        bool ok = count_ > 0;
        if (ok) {
            out = buf_[head_];
            head_ = static_cast<uint8_t>((head_ + 1) % N);
            --count_;
        }
        unlock();
        return ok;
    }

    // Returns the drops accumulated since the last call and resets the count.
    uint32_t takeDropped() {
        lock();
        uint32_t d = dropped_;
        dropped_ = 0;
        unlock();
        return d;
    }

    static constexpr size_t capacity() { return N; }

private:
#if defined(ARDUINO) && defined(ESP_PLATFORM)
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
    void lock()   { portENTER_CRITICAL(&mux_); }
    void unlock() { portEXIT_CRITICAL(&mux_); }
#else
    void lock()   {}
    void unlock() {}
#endif

    T        buf_[N];
    uint8_t  head_    = 0;
    uint8_t  count_   = 0;
    uint32_t dropped_ = 0;
};

}  // namespace offband
