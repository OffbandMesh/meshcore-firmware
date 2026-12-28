// Native tests for the LR2021 configuration fix (#2775).
//
// The LR2021 refuses configuration outside standby. A fake radio does the same, so the test
// shows the standby comes first, every refusal is reported rather than swallowed, and the
// frequency read-back catches a change that didn't take.

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "helpers/radiolib/LR2021Configure.h"

namespace {

constexpr int16_t kOk = 0;
constexpr int16_t kCmdInvalid = -706;   // RADIOLIB_ERR_SPI_CMD_INVALID

// Behaves like the chip: configuration commands outside standby are rejected.
struct FakeLr2021 {
  bool in_standby = false;
  bool standby_fails = false;
  int16_t freq_status_override = kOk;
  float freq = 869.525f;
  uint8_t sf = 11;
  float bw = 250.0f;
  uint8_t cr = 5;
  std::vector<std::string> calls;

  int16_t standby() {
    calls.push_back("standby");
    if (standby_fails) return -2;
    in_standby = true;
    return kOk;
  }
  int16_t gate() const { return in_standby ? kOk : kCmdInvalid; }
  int16_t setFrequency(float f) {
    calls.push_back("freq");
    if (freq_status_override != kOk) return freq_status_override;
    if (gate() != kOk) return gate();
    freq = f;
    return kOk;
  }
  int16_t setSpreadingFactor(uint8_t v) { calls.push_back("sf"); if (gate() != kOk) return gate(); sf = v; return kOk; }
  int16_t setBandwidth(float v) { calls.push_back("bw"); if (gate() != kOk) return gate(); bw = v; return kOk; }
  int16_t setCodingRate(uint8_t v) { calls.push_back("cr"); if (gate() != kOk) return gate(); cr = v; return kOk; }
};

struct Reports {
  std::vector<std::pair<std::string, int16_t>> got;
  auto fn() {
    return [this](const char* step, int16_t s) { got.emplace_back(step, s); };
  }
};

// The pre-#2775 setParams, for the negative case: setters straight from receive, results ignored.
void oldSetParams(FakeLr2021& r, float f, float bw, uint8_t sf, uint8_t cr) {
  r.setFrequency(f);
  r.setSpreadingFactor(sf);
  r.setBandwidth(bw);
  r.setCodingRate(cr);
}

}  // namespace

TEST(Lr2021Configure, TheOldCodeLeftEverySettingStaleFromReceive) {
  FakeLr2021 r;   // in receive
  oldSetParams(r, 910.525f, 62.5f, 7, 8);
  EXPECT_FLOAT_EQ(869.525f, r.freq);   // the app's change never reached the chip
  EXPECT_EQ(11, r.sf);
  EXPECT_FALSE(offband::lr2021FrequencyTook(910.525f, r.freq));   // the read-back catches it
}

TEST(Lr2021Configure, StandbyFirstThenEverySettingTakes) {
  FakeLr2021 r;
  Reports rep;
  EXPECT_TRUE(offband::lr2021ApplyParams(r, 910.525f, 62.5f, 7, 8, rep.fn()));
  EXPECT_EQ((std::vector<std::string>{"standby", "freq", "sf", "bw", "cr"}), r.calls);
  EXPECT_FLOAT_EQ(910.525f, r.freq);
  EXPECT_EQ(7, r.sf);
  EXPECT_FLOAT_EQ(62.5f, r.bw);
  EXPECT_EQ(8, r.cr);
  EXPECT_TRUE(rep.got.empty());
  EXPECT_TRUE(offband::lr2021FrequencyTook(910.525f, r.freq));
}

TEST(Lr2021Configure, AFailedStandbyIsReportedAndEveryRefusalWithIt) {
  FakeLr2021 r;
  r.standby_fails = true;
  Reports rep;
  EXPECT_FALSE(offband::lr2021ApplyParams(r, 910.525f, 62.5f, 7, 8, rep.fn()));
  ASSERT_EQ(5u, rep.got.size());
  EXPECT_EQ(offband::kLr2021StepStandby, rep.got[0].first);
  EXPECT_EQ(offband::kLr2021StepFrequency, rep.got[1].first);
  EXPECT_EQ(kCmdInvalid, rep.got[1].second);
  EXPECT_FALSE(offband::lr2021FrequencyTook(910.525f, r.freq));
}

TEST(Lr2021Configure, OneRefusedStepDoesNotStopTheRest) {
  FakeLr2021 r;
  r.freq_status_override = -12;   // RADIOLIB_ERR_INVALID_FREQUENCY
  Reports rep;
  EXPECT_FALSE(offband::lr2021ApplyParams(r, 2000.0f, 62.5f, 7, 8, rep.fn()));
  ASSERT_EQ(1u, rep.got.size());
  EXPECT_EQ(offband::kLr2021StepFrequency, rep.got[0].first);
  EXPECT_EQ(-12, rep.got[0].second);
  EXPECT_EQ(7, r.sf);   // the others still applied
  EXPECT_EQ(8, r.cr);
}

TEST(Lr2021Configure, TheReadBackToleranceIsUnderOneKilohertz) {
  EXPECT_TRUE(offband::lr2021FrequencyTook(869.525f, 869.525f));
  EXPECT_TRUE(offband::lr2021FrequencyTook(869.525f, 869.5254f));
  EXPECT_FALSE(offband::lr2021FrequencyTook(869.525f, 869.527f));
  EXPECT_FALSE(offband::lr2021FrequencyTook(869.525f, 869.0f));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
