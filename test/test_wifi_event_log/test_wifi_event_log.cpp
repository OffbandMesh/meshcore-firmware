// Native tests for the station Wi-Fi event line (#2232,
// src/helpers/wifi_telemetry/WifiEventLog.h). Pure logic, no Arduino.

#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include "helpers/wifi_telemetry/WifiEventLog.h"
#include "helpers/wifi_observer/BrokerEventLog.h"   // #2377: shares FixedEventQueue

#include <type_traits>

using namespace offband;

static std::string fmt(WifiEv ev, uint32_t now, const WifiEventTrack& t, uint8_t reason = 0, int rssi = 0) {
  char b[200];
  formatWifiEvent(b, sizeof(b), ev, now, t, reason, rssi);
  return b;
}

TEST(WifiEventLog, StationLeavingIsNamed) {
  // The router's reason for every R2-SAW leave: the station left on its own.
  EXPECT_STREQ("ASSOC_LEAVE", wifiDisconnectReasonName(8));
  EXPECT_STREQ("AUTH_LEAVE", wifiDisconnectReasonName(3));
  EXPECT_STREQ("4WAY_HANDSHAKE_TIMEOUT", wifiDisconnectReasonName(15));
  EXPECT_STREQ("BEACON_TIMEOUT", wifiDisconnectReasonName(200));
}

TEST(WifiEventLog, TheLineUsesTheSharedReasonTable) {
  // #2377: one table. Every code the shared table names appears in the line
  // under exactly that name, so the line and `wifi status` cannot disagree.
  WifiEventTrack t;
  for (int code = 0; code <= 255; code++) {
    const char* nm = wifiDisconnectReasonName((uint8_t)code);
    const std::string s = fmt(WifiEv::Disconnected, 5000, t, (uint8_t)code);
    if (nm != nullptr) {
      EXPECT_NE(std::string::npos, s.find("(" + std::string(nm) + ")")) << code << ": " << s;
    } else {
      EXPECT_EQ(std::string::npos, s.find("reason=" + std::to_string(code) + "(")) << s;
    }
  }
}

TEST(WifiEventLog, UnknownReasonPrintsNumberOnly) {
  EXPECT_EQ(nullptr, wifiDisconnectReasonName(99));
  EXPECT_EQ(nullptr, wifiDisconnectReasonName(0));
  EXPECT_EQ(nullptr, wifiDisconnectReasonName(255));
  WifiEventTrack t;
  const std::string s = fmt(WifiEv::Disconnected, 5000, t, 99);
  EXPECT_NE(std::string::npos, s.find(" reason=99 ")) << s;
  EXPECT_EQ(std::string::npos, s.find("reason=99(")) << s;
}

TEST(WifiEventLog, SubSecondSessionIsCountedShort) {
  WifiEventTrack t;
  t.begin_ms = 1000;
  wifiEventApply(t, WifiEv::StaConnected, 1500);
  wifiEventApply(t, WifiEv::GotIp, 1900);
  wifiEventApply(t, WifiEv::Disconnected, 2300);
  EXPECT_EQ(1u, t.joins);
  EXPECT_EQ(1u, t.short_sessions);
  const std::string s = fmt(WifiEv::Disconnected, 2300, t, 8);
  EXPECT_EQ("[WIFI] disconnected reason=8(ASSOC_LEAVE) since_begin=1300ms since_end=none "
            "since_assoc=800ms since_ip=400ms joins=1 short=1", s);
}

TEST(WifiEventLog, NormalBurstIsNotShort) {
  WifiEventTrack t;
  wifiEventApply(t, WifiEv::StaConnected, 10000);
  wifiEventApply(t, WifiEv::Disconnected, 16000);
  EXPECT_EQ(0u, t.short_sessions);
  // A disconnect exactly at the threshold is not short.
  wifiEventApply(t, WifiEv::StaConnected, 20000);
  wifiEventApply(t, WifiEv::Disconnected, 20000 + kShortSessionMs);
  EXPECT_EQ(0u, t.short_sessions);
  EXPECT_EQ(2u, t.joins);
}

TEST(WifiEventLog, DisconnectWithoutAssociationIsNotShort) {
  // A failed join never associated, so it has no session to be short.
  WifiEventTrack t;
  wifiEventApply(t, WifiEv::Disconnected, 3000);
  EXPECT_EQ(0u, t.short_sessions);
  EXPECT_NE(std::string::npos, fmt(WifiEv::Disconnected, 3000, t, 201).find("since_assoc=none"));
}

TEST(WifiEventLog, OurOwnTeardownShowsSinceEnd) {
  // A leave right after end() reads as ours; one with since_end=none or a large
  // since_end did not come from the teardown.
  WifiEventTrack t;
  t.end_ms = 7000;
  wifiEventApply(t, WifiEv::StaConnected, 1000);
  EXPECT_NE(std::string::npos, fmt(WifiEv::Disconnected, 7012, t, 8).find(" since_end=12ms "));
}

TEST(WifiEventLog, AssocCarriesRssi) {
  WifiEventTrack t;
  t.begin_ms = 100;
  wifiEventApply(t, WifiEv::StaConnected, 900);
  EXPECT_EQ("[WIFI] assoc rssi=-57 since_begin=800ms since_end=none joins=1 short=0",
            fmt(WifiEv::StaConnected, 900, t, 0, -57));
}

TEST(WifiEventLog, TruncatesSafelyInATinyBuffer) {
  WifiEventTrack t;
  char b[12];
  memset(b, 'x', sizeof(b));
  const int n = formatWifiEvent(b, sizeof(b), WifiEv::Disconnected, 5, t, 8, 0);
  EXPECT_GT(n, (int)sizeof(b));          // reports the full length it wanted
  EXPECT_EQ('\0', b[sizeof(b) - 1]);     // and stays terminated
  EXPECT_EQ(0, formatWifiEvent(nullptr, 10, WifiEv::GotIp, 0, t, 0, 0));
  EXPECT_EQ(0, formatWifiEvent(b, 0, WifiEv::GotIp, 0, t, 0, 0));
}

// ---- #2377: the queued record -------------------------------------------

TEST(WifiEventRecord, CaptureAppliesTheEventAndSnapshotsTheTrack) {
  WifiEventTrack live;
  live.begin_ms = 1000;
  const WifiEventRecord r = wifiEventCapture(live, WifiEv::StaConnected, 1500, 0, -61);
  EXPECT_EQ(1u, live.joins);            // the live track moved
  EXPECT_EQ(1u, r.track.joins);         // and the record holds that state
  EXPECT_EQ(1500u, r.at_ms);
  EXPECT_EQ(-61, r.rssi);
}

TEST(WifiEventRecord, ALaterBeginDoesNotChangeAQueuedLine) {
  // The record is formatted on loopTask a pass later. A begin() in between
  // must not rewrite the timings of an event that happened before it.
  WifiEventTrack live;
  live.begin_ms = 1000;
  const WifiEventRecord r = wifiEventCapture(live, WifiEv::Disconnected, 1800, 8, 0);
  live.begin_ms = 9000;   // the next session starts before the drain
  char b[200];
  formatWifiEventRecord(b, sizeof(b), r);
  const std::string s = b;
  EXPECT_NE(std::string::npos, s.find("since_begin=800ms")) << s;
  EXPECT_NE(std::string::npos, s.find("reason=8(ASSOC_LEAVE)")) << s;
}

TEST(WifiEventRecord, RecordFormatsTheSameAsTheDirectLine) {
  WifiEventTrack live;
  live.begin_ms = 100;
  live.end_ms = 50;
  const WifiEventRecord r = wifiEventCapture(live, WifiEv::GotIp, 700, 0, 0);
  char a[200], b[200];
  formatWifiEventRecord(a, sizeof(a), r);
  formatWifiEvent(b, sizeof(b), WifiEv::GotIp, 700, live, 0, 0);
  EXPECT_STREQ(b, a);
}

TEST(WifiEventRecord, QueueingDelayIsReportedOnlyWhenItMatters) {
  // mesh_log_line() stamps the drain time. A record drained promptly reports
  // nothing; a late one reports how late, so the event time can be recovered.
  EXPECT_EQ(0u, wifiEventQueuedMs(1000, 1000));
  EXPECT_EQ(0u, wifiEventQueuedMs(1050, 1000));      // at the threshold: not reported
  EXPECT_EQ(51u, wifiEventQueuedMs(1051, 1000));
  EXPECT_EQ(0u, wifiEventQueuedMs(1000, 1003));      // stamped after the drain sampled now
  EXPECT_EQ(100u, wifiEventQueuedMs(40, 0xFFFFFFFFu - 59));   // across the millis() wrap
}

TEST(WifiEventRecord, RssiOutsideInt8IsClampedNotWrapped) {
  WifiEventTrack t;
  EXPECT_EQ(-128, wifiEventCapture(t, WifiEv::StaConnected, 1, 0, -300).rssi);
  EXPECT_EQ(127, wifiEventCapture(t, WifiEv::StaConnected, 2, 0, 300).rssi);
}

TEST(WifiEventQueue, HoldsThreeSessionsAndCountsTheOverflow) {
  WifiEventQueue q;
  WifiEventTrack t;
  // Five events a session: start, assoc, address, leave, stop.
  const WifiEv session[] = {WifiEv::StaStart, WifiEv::StaConnected, WifiEv::GotIp,
                            WifiEv::Disconnected, WifiEv::StaStop};
  uint32_t now = 0;
  for (int s = 0; s < 3; s++)
    for (WifiEv e : session) EXPECT_TRUE(q.push(wifiEventCapture(t, e, ++now, 8, -60)));
  EXPECT_TRUE(q.push(wifiEventCapture(t, WifiEv::StaStart, ++now, 0, 0)));   // 16th fits
  EXPECT_FALSE(q.push(wifiEventCapture(t, WifiEv::StaConnected, ++now, 0, 0)));
  EXPECT_FALSE(q.push(wifiEventCapture(t, WifiEv::GotIp, ++now, 0, 0)));
  EXPECT_EQ(2u, q.takeDropped());   // the drain reports this as its own line
  EXPECT_EQ(0u, q.takeDropped());   // and only once
  WifiEventRecord r;
  ASSERT_TRUE(q.pop(r));
  EXPECT_EQ(1u, r.at_ms);           // oldest first; the newest were the ones dropped
  EXPECT_EQ(WifiEv::StaStart, r.ev);
}

TEST(WifiEventLog, ARefusalIsTheNetworksReasonForThisJoin) {
  // #2117: what a GUI board tells the person at the screen comes from this.
  WifiEventTrack t;
  EXPECT_EQ(15, wifiRefusalOf(wifiEventCapture(t, WifiEv::Disconnected, 1500, 15, 0), 1000));
  EXPECT_EQ(201, wifiRefusalOf(wifiEventCapture(t, WifiEv::Disconnected, 1000, 201, 0), 1000));
  EXPECT_EQ(1, wifiRefusalOf(wifiEventCapture(t, WifiEv::Disconnected, 1500, 0, 0), 1000));   // no reason given
}

TEST(WifiEventLog, WhatIsNotARefusal) {
  WifiEventTrack t;
  // Our own leave, an event from the join before this one, and any other event.
  EXPECT_EQ(0, wifiRefusalOf(wifiEventCapture(t, WifiEv::Disconnected, 1500, 8, 0), 1000));
  EXPECT_EQ(0, wifiRefusalOf(wifiEventCapture(t, WifiEv::Disconnected, 999, 15, 0), 1000));
  EXPECT_EQ(0, wifiRefusalOf(wifiEventCapture(t, WifiEv::StaConnected, 1500, 0, -60), 1000));
  // Across the clock's wrap, an event just after the join still counts.
  EXPECT_EQ(15, wifiRefusalOf(wifiEventCapture(t, WifiEv::Disconnected, 5, 15, 0), 0xFFFFFFF0u));
}

TEST(WifiEventLog, ADropTakesTheStationDownUntilItIsBack) {
  // #1891: reason 2 is the one WiFi.status() goes on calling connected.
  WifiEventTrack t;
  bool down = wifiStationDownAfter(false, wifiEventCapture(t, WifiEv::Disconnected, 1500, 2, 0), 1000);
  EXPECT_TRUE(down);
  down = wifiStationDownAfter(down, wifiEventCapture(t, WifiEv::GotIp, 1510, 0, 0), 1000);
  EXPECT_TRUE(down) << "only joining again ends it";
  down = wifiStationDownAfter(down, wifiEventCapture(t, WifiEv::StaConnected, 1600, 0, -60), 1000);
  EXPECT_FALSE(down);
}

TEST(WifiEventLog, WhatDoesntTakeTheStationDown) {
  WifiEventTrack t;
  // Our own leave, a drop from before this join, and an address lost.
  EXPECT_FALSE(wifiStationDownAfter(false, wifiEventCapture(t, WifiEv::Disconnected, 1500, 8, 0), 1000));
  EXPECT_FALSE(wifiStationDownAfter(false, wifiEventCapture(t, WifiEv::Disconnected, 999, 2, 0), 1000));
  EXPECT_FALSE(wifiStationDownAfter(false, wifiEventCapture(t, WifiEv::LostIp, 1500, 0, 0), 1000));
  // Nor does a connection from before this join bring it back.
  EXPECT_TRUE(wifiStationDownAfter(true, wifiEventCapture(t, WifiEv::StaConnected, 999, 0, -60), 1000));
}

TEST(FixedEventQueue, SharedByTheBrokerLog) {
  // #2377: one queue implementation. The broker log's queue is this template.
  static_assert(std::is_same<BrokerEventQueue<4>, FixedEventQueue<BrokerEvent, 4>>::value,
                "BrokerEventQueue must be the shared FixedEventQueue");
  FixedEventQueue<int, 2> q;
  EXPECT_TRUE(q.push(1));
  EXPECT_TRUE(q.push(2));
  EXPECT_FALSE(q.push(3));
  int v = 0;
  EXPECT_TRUE(q.pop(v));
  EXPECT_EQ(1, v);
  EXPECT_EQ(1u, q.takeDropped());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

TEST(WifiEventLog, EveryEventHasAName) {
  for (WifiEv e : {WifiEv::StaStart, WifiEv::StaConnected, WifiEv::GotIp, WifiEv::LostIp,
                   WifiEv::Disconnected, WifiEv::StaStop}) {
    EXPECT_STRNE("?", wifiEvName(e));
  }
}
