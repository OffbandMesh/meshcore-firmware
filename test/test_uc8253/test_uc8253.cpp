// #2674 B1/B2 (#2914, #2915): the T-Deck Pro's e-paper driver on a shared bus.
// A fake panel records every byte with its command, and fails the test on the
// spot if anything is sent outside a bus hold or while the panel is busy.

#include <gtest/gtest.h>

#include <vector>

#include "helpers/gui/Uc8253.h"

using namespace offband::gui;

namespace {

struct Sent {
  uint8_t cmd;
  std::vector<uint8_t> data;
};

class FakePanel : public EinkBus {
public:
  std::vector<Sent> log;
  uint32_t now = 1000;
  uint32_t busy_until = 0;
  bool stuck_busy = false;
  bool ignore_refresh = false;   // DRF is lost: BUSY never rises
  int fail_acquire_at = -1;      // the nth acquire (0-based) fails
  int fail_write_at = -1;
  int acquires = 0, releases = 0, resets = 0, writes = 0;
  size_t max_write = 0;

  bool acquire() override {
    EXPECT_FALSE(_held) << "acquired twice";
    if (acquires++ == fail_acquire_at) return false;
    _held = true;
    _cmds_in_hold = 0;
    return true;
  }
  void release() override {
    EXPECT_TRUE(_held);
    EXPECT_FALSE(_selected) << "released with the chip select on";
    _held = false;
    releases++;
  }
  void select(bool data) override {
    EXPECT_TRUE(_held);
    EXPECT_FALSE(_selected);
    _selected = true;
    _data = data;
  }
  void deselect() override { _selected = false; }
  bool write(const uint8_t* b, size_t n) override {
    EXPECT_TRUE(_held) << "a write outside a bus hold";
    EXPECT_TRUE(_selected);
    EXPECT_FALSE(busy()) << "sent while the panel holds BUSY";
    if (n > max_write) max_write = n;
    if (writes++ == fail_write_at) return false;
    if (_data) {
      EXPECT_EQ(_cmds_in_hold, 1) << "data without its command in the same hold";
      log.back().data.insert(log.back().data.end(), b, b + n);
      return true;
    }
    EXPECT_EQ(n, 1u);
    _cmds_in_hold++;
    log.push_back({b[0], {}});
    if (b[0] == 0x04) busy_until = now + 45;
    if (b[0] == 0x12 && !ignore_refresh) busy_until = now + 650;
    return true;
  }
  bool busy() override { return stuck_busy || int32_t(busy_until - now) > 0; }
  void resetPulse() override {
    EXPECT_FALSE(_held);
    resets++;
    now += 22;
    busy_until = now;
  }
  uint32_t nowMs() override { return now; }
  void delayMs(uint32_t ms) override { now += ms; }

  bool held() const { return _held; }
  std::vector<uint8_t> cmds() const {
    std::vector<uint8_t> out;
    for (const Sent& s : log) out.push_back(s.cmd);
    return out;
  }
  const Sent* last(uint8_t cmd) const {
    for (size_t i = log.size(); i--;)
      if (log[i].cmd == cmd) return &log[i];
    return nullptr;
  }

private:
  bool _held = false, _selected = false, _data = false;
  int _cmds_in_hold = 0;
};

using Bytes = std::vector<uint8_t>;

struct Rig {
  FakePanel bus;
  Uc8253 uc{bus};
  uint8_t bounce[4096];
  uint8_t sent[kUcFrameBytes];
  uint8_t frame[kUcFrameBytes];

  explicit Rig(size_t bounce_len = sizeof(bounce)) {
    uc.attach(bounce, bounce_len, sent);
    memset(frame, 0xFF, sizeof frame);
  }
  Uc8253::Result finish(uint32_t step = 1, uint32_t max_ms = 30000) {
    const uint32_t t0 = bus.now;
    while (bus.now - t0 < max_ms) {
      const Uc8253::Result r = uc.poll();
      if (r != Uc8253::Result::Running) return r;
      bus.now += step;
    }
    return Uc8253::Result::Running;
  }
  void firstFull() {
    ASSERT_TRUE(uc.start(frame, true, kUcWhole));
    ASSERT_EQ(finish(), Uc8253::Result::Done);
    bus.log.clear();
  }
};

}  // namespace

// --- where pixels and windows land ------------------------------------------

TEST(UcGeometry, APixelIsOneBitTopBitFirstInkIsZero) {
  uint8_t f[kUcFrameBytes];
  memset(f, 0xFF, sizeof f);
  ucSetPixel(f, 0, 0, 0, true);
  ucSetPixel(f, 0, 9, 1, true);
  EXPECT_EQ(f[0], 0x7F);
  EXPECT_EQ(f[kUcStride + 1], 0xBF);
  ucSetPixel(f, 0, 0, 0, false);
  EXPECT_EQ(f[0], 0xFF);
}

TEST(UcGeometry, EachTurnPutsTheGuisCornersOnThePanels) {
  int16_t x, y;
  ucRotate(0, 5, 7, &x, &y);
  EXPECT_EQ(x, 5);
  EXPECT_EQ(y, 7);
  ucRotate(90, 0, 0, &x, &y);   // landscape is 320 x 240
  EXPECT_EQ(x, 239);
  EXPECT_EQ(y, 0);
  ucRotate(90, 319, 239, &x, &y);
  EXPECT_EQ(x, 0);
  EXPECT_EQ(y, 319);
  ucRotate(270, 0, 0, &x, &y);
  EXPECT_EQ(x, 0);
  EXPECT_EQ(y, 319);
  ucRotate(270, 319, 239, &x, &y);
  EXPECT_EQ(x, 239);
  EXPECT_EQ(y, 0);
}

TEST(UcGeometry, OffThePanelDrawsNothing) {
  uint8_t f[kUcFrameBytes];
  memset(f, 0xFF, sizeof f);
  ucSetPixel(f, 0, -1, 0, true);
  ucSetPixel(f, 0, 240, 0, true);
  ucSetPixel(f, 0, 0, 320, true);
  ucSetPixel(f, 90, 320, 0, true);
  for (uint8_t b : f) ASSERT_EQ(b, 0xFF);
}

TEST(UcGeometry, AWindowWidensToEightsAndStaysOnThePanel) {
  UcWindow w;
  ASSERT_TRUE(ucWindowFor(0, 10, 20, 17, 30, &w));
  EXPECT_EQ(w.x1, 8);
  EXPECT_EQ(w.x2, 23);
  EXPECT_EQ(w.y1, 20);
  EXPECT_EQ(w.y2, 30);
  EXPECT_EQ(w.rowBytes(), 2u);
  ASSERT_TRUE(ucWindowFor(0, -5, -5, 500, 500, &w));
  EXPECT_EQ(w.x1, 0);
  EXPECT_EQ(w.y1, 0);
  EXPECT_EQ(w.x2, 239);
  EXPECT_EQ(w.y2, 319);
  EXPECT_FALSE(ucWindowFor(0, 240, 0, 250, 10, &w));
  EXPECT_FALSE(ucWindowFor(0, 10, 10, 5, 20, &w));
}

TEST(UcGeometry, EveryPixelDrawnIsInsideItsWindowInEveryTurn) {
  for (uint16_t rot : {0, 90, 270}) {
    uint8_t f[kUcFrameBytes];
    memset(f, 0xFF, sizeof f);
    for (int16_t y = 31; y <= 58; y++)
      for (int16_t x = 13; x <= 90; x++) ucSetPixel(f, rot, x, y, true);
    UcWindow w;
    ASSERT_TRUE(ucWindowFor(rot, 13, 31, 90, 58, &w));
    int inside = 0;
    for (int16_t py = 0; py < kUcHeight; py++)
      for (int16_t px = 0; px < kUcWidth; px++) {
        if (f[py * kUcStride + px / 8] & (0x80 >> (px & 7))) continue;
        ASSERT_TRUE(px >= w.x1 && px <= w.x2 && py >= w.y1 && py <= w.y2) << rot;
        inside++;
      }
    EXPECT_EQ(inside, 78 * 28) << rot;
  }
}

// --- the sequence ------------------------------------------------------------

TEST(Uc8253, TheFirstRefreshResetsThePanelAndIsFull) {
  Rig r;
  r.frame[0] = 0x12;
  r.frame[kUcFrameBytes - 1] = 0x34;
  UcWindow small;
  ASSERT_TRUE(ucWindowFor(0, 0, 0, 7, 7, &small));
  ASSERT_TRUE(r.uc.start(r.frame, false, small));   // asked for partial
  EXPECT_TRUE(r.uc.lastWasFull());
  EXPECT_EQ(r.bus.resets, 1);
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
  EXPECT_EQ(r.bus.cmds(), (Bytes{0x00, 0x10, 0x13, 0xE0, 0xE5, 0x50, 0x04, 0x12, 0x00, 0x00, 0x10}));
  EXPECT_EQ(r.bus.log[0].data, (Bytes{0x1F, 0x0D}));
  const Bytes want(r.frame, r.frame + kUcFrameBytes);
  EXPECT_EQ(r.bus.log[1].data, want);
  EXPECT_EQ(r.bus.log[2].data, want);
  EXPECT_EQ(r.bus.log[3].data, Bytes{0x02});
  EXPECT_EQ(r.bus.log[4].data, Bytes{0x5A});
  EXPECT_EQ(r.bus.log[5].data, Bytes{0x97});
  EXPECT_EQ(r.bus.log[8].data, (Bytes{0x1E, 0x0D}));
  EXPECT_EQ(r.bus.log[9].data, (Bytes{0x1F, 0x0D}));
  EXPECT_EQ(r.bus.log[10].data, want);
}

TEST(Uc8253, APartialSendsOnlyItsWindowAndKeepsItAsPrevious) {
  Rig r;
  r.firstFull();
  for (size_t i = 0; i < kUcFrameBytes; i++) r.frame[i] = uint8_t(i * 7);
  UcWindow w;
  ASSERT_TRUE(ucWindowFor(0, 16, 258, 30, 260, &w));
  ASSERT_TRUE(r.uc.start(r.frame, false, w));
  EXPECT_FALSE(r.uc.lastWasFull());
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
  EXPECT_EQ(r.bus.cmds(), (Bytes{0x91, 0x90, 0x13, 0x92, 0x91, 0x90, 0xE0, 0xE5, 0x50, 0x04, 0x12, 0x92, 0x00, 0x00,
                                 0x91, 0x90, 0x10, 0x92}));
  EXPECT_EQ(r.bus.log[1].data, (Bytes{16, 31, 1, 2, 1, 4, 1}));   // rows 258-260
  Bytes want;
  for (int y = 258; y <= 260; y++)
    for (int b = 2; b <= 3; b++) want.push_back(r.frame[y * kUcStride + b]);
  EXPECT_EQ(r.bus.last(0x13)->data, want);
  EXPECT_EQ(r.bus.last(0x10)->data, want);
  EXPECT_EQ(r.bus.last(0xE5)->data, Bytes{0x79});
  EXPECT_EQ(r.bus.last(0x50)->data, Bytes{0xD7});
  EXPECT_EQ(r.bus.resets, 1);   // only the first refresh's
}

TEST(Uc8253, PreviousGetsTheImageThatWasSentNotWhatWasDrawnSince) {
  Rig r;
  r.firstFull();
  memset(r.frame, 0xA5, sizeof r.frame);
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  EXPECT_EQ(r.uc.poll(), Uc8253::Result::Running);
  memset(r.frame, 0x00, sizeof r.frame);   // the GUI draws on
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
  EXPECT_EQ(r.bus.last(0x13)->data, Bytes(kUcFrameBytes, 0xA5));
  EXPECT_EQ(r.bus.last(0x10)->data, Bytes(kUcFrameBytes, 0xA5));
}

TEST(Uc8253, ASmallBounceBufferSendsTheSameBytes) {
  Rig big, small(64);
  for (size_t i = 0; i < kUcFrameBytes; i++) big.frame[i] = small.frame[i] = uint8_t(i ^ (i >> 5));
  ASSERT_TRUE(big.uc.start(big.frame, true, kUcWhole));
  ASSERT_TRUE(small.uc.start(small.frame, true, kUcWhole));
  EXPECT_EQ(big.finish(), Uc8253::Result::Done);
  EXPECT_EQ(small.finish(), Uc8253::Result::Done);
  EXPECT_LE(small.bus.max_write, 64u);
  EXPECT_LE(big.bus.max_write, 4096u);
  ASSERT_EQ(big.bus.cmds(), small.bus.cmds());
  for (size_t i = 0; i < big.bus.log.size(); i++) EXPECT_EQ(big.bus.log[i].data, small.bus.log[i].data) << i;
}

TEST(Uc8253, ASlowLoopStillFinishesARefresh) {
  Rig r;
  r.firstFull();
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  EXPECT_EQ(r.finish(900), Uc8253::Result::Done);   // each pass longer than any BUSY
}

TEST(Uc8253, TheBusIsFreeBetweenSteps) {
  Rig r;
  ASSERT_TRUE(r.uc.start(r.frame, true, kUcWhole));
  while (r.uc.poll() == Uc8253::Result::Running) {
    ASSERT_FALSE(r.bus.held());
    r.bus.now++;
  }
  EXPECT_EQ(r.bus.acquires, r.bus.releases);
}

TEST(Uc8253, OneRefreshAtATime) {
  Rig r;
  ASSERT_TRUE(r.uc.start(r.frame, true, kUcWhole));
  EXPECT_FALSE(r.uc.start(r.frame, true, kUcWhole));
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
  EXPECT_EQ(r.uc.poll(), Uc8253::Result::Idle);
  EXPECT_TRUE(r.uc.start(r.frame, false, kUcWhole));
}

TEST(Uc8253, SurvivesMillisWrap) {
  Rig r;
  r.firstFull();
  r.bus.now = 0xFFFFFF80u;
  r.bus.busy_until = r.bus.now;
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
}

// --- when it goes wrong ------------------------------------------------------

TEST(Uc8253Faults, NothingIsSentIntoABusyPanel) {
  Rig r;
  r.firstFull();
  r.bus.busy_until = r.bus.now + 400;   // still settling from something
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  EXPECT_EQ(r.uc.poll(), Uc8253::Result::Running);
  EXPECT_TRUE(r.bus.log.empty());
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
}

TEST(Uc8253Faults, BusyThatNeverDropsIsGivenUpAtTheLimit) {
  Rig r;
  r.firstFull();
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  EXPECT_EQ(r.uc.poll(), Uc8253::Result::Running);
  r.bus.stuck_busy = true;
  const uint32_t t0 = r.bus.now;
  EXPECT_EQ(r.finish(), Uc8253::Result::Failed);
  EXPECT_EQ(r.bus.now - t0, 10000u);
  EXPECT_EQ(r.uc.fault(), Uc8253::Fault::BusyTimeout);
  EXPECT_FALSE(r.uc.running());
  EXPECT_TRUE(r.uc.mustBeFull());
}

TEST(Uc8253Faults, AfterAFaultTheNextRefreshResetsAndIsFull) {
  Rig r;
  r.firstFull();
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  r.uc.poll();
  r.bus.stuck_busy = true;
  ASSERT_EQ(r.finish(), Uc8253::Result::Failed);
  r.bus.stuck_busy = false;
  r.bus.log.clear();
  UcWindow w;
  ASSERT_TRUE(ucWindowFor(0, 0, 0, 10, 10, &w));
  ASSERT_TRUE(r.uc.start(r.frame, false, w));
  EXPECT_TRUE(r.uc.lastWasFull());
  EXPECT_EQ(r.bus.resets, 2);
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
  EXPECT_FALSE(r.uc.mustBeFull());
  EXPECT_EQ(r.uc.fault(), Uc8253::Fault::None);
}

TEST(Uc8253Faults, ARefreshThatNeverStartedIsNotReportedDone) {
  Rig r;
  r.firstFull();
  r.bus.ignore_refresh = true;
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  EXPECT_EQ(r.finish(), Uc8253::Result::Failed);
  EXPECT_EQ(r.uc.fault(), Uc8253::Fault::NotSeen);
  EXPECT_EQ(r.bus.last(0x10), nullptr) << "previous must not claim an image the glass never showed";
}

TEST(Uc8253Faults, ABusThatCantBeTakenFailsAndHoldsNothing) {
  for (int nth = 0; nth < 11; nth++) {
    Rig r;
    r.bus.fail_acquire_at = nth;
    ASSERT_TRUE(r.uc.start(r.frame, true, kUcWhole));
    EXPECT_EQ(r.finish(), Uc8253::Result::Failed) << nth;
    EXPECT_EQ(r.uc.fault(), Uc8253::Fault::Bus);
    EXPECT_FALSE(r.bus.held());
    EXPECT_EQ(r.bus.releases, r.bus.acquires - 1);   // the failed one is not released
  }
}

TEST(Uc8253Faults, AFailedWriteStillGivesTheBusBack) {
  for (int nth = 0; nth < 20; nth++) {
    Rig r;
    r.bus.fail_write_at = nth;
    ASSERT_TRUE(r.uc.start(r.frame, true, kUcWhole));
    EXPECT_EQ(r.finish(), Uc8253::Result::Failed) << nth;
    EXPECT_FALSE(r.bus.held()) << nth;
    EXPECT_EQ(r.bus.releases, r.bus.acquires) << nth;
  }
}

TEST(Uc8253Faults, NothingStartsWithoutItsBuffers) {
  FakePanel bus;
  Uc8253 uc(bus);
  uint8_t frame[kUcFrameBytes] = {};
  EXPECT_FALSE(uc.start(frame, true, kUcWhole));
  EXPECT_FALSE(uc.sleep());
  EXPECT_EQ(bus.acquires, 0);
}

// --- sleep and wake ----------------------------------------------------------

TEST(Uc8253Sleep, SleepSendsTheCheckCodeAndTheWakeIsFull) {
  Rig r;
  r.firstFull();
  EXPECT_TRUE(r.uc.sleep());
  ASSERT_EQ(r.bus.log.size(), 1u);
  EXPECT_EQ(r.bus.log[0].cmd, 0x07);
  EXPECT_EQ(r.bus.log[0].data, Bytes{0xA5});
  EXPECT_EQ(r.bus.resets, 1);   // an idle panel isn't reset to sleep it
  EXPECT_TRUE(r.uc.mustBeFull());
  UcWindow w;
  ASSERT_TRUE(ucWindowFor(0, 0, 0, 10, 10, &w));
  ASSERT_TRUE(r.uc.start(r.frame, false, w));
  EXPECT_EQ(r.bus.resets, 2);   // only a reset wakes it
  EXPECT_TRUE(r.uc.lastWasFull());
  EXPECT_EQ(r.finish(), Uc8253::Result::Done);
}

TEST(Uc8253Sleep, SleepDuringARefreshResetsRatherThanSendIntoIt) {
  Rig r;
  r.firstFull();
  ASSERT_TRUE(r.uc.start(r.frame, false, kUcWhole));
  r.uc.poll();
  ASSERT_TRUE(r.bus.busy());
  EXPECT_TRUE(r.uc.sleep());   // the fake fails the test on a write while busy
  EXPECT_EQ(r.bus.resets, 2);
  EXPECT_FALSE(r.uc.running());
  EXPECT_EQ(r.bus.last(0x07)->data, Bytes{0xA5});
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
