// Native tests for the runtime telemetry-credential assignment rule (#20).
//
// The rule being protected: a value that does not fit is REFUSED and the field
// is left untouched. The failure this prevents is specific and nasty -- a
// truncated SSID or passphrase is still a well-formed string, so the node
// accepts it, replies OK, and then silently never associates. The operator ends
// up debugging antennas and brokers while the real fault is four characters
// that were quietly dropped.
//
// So the important cases here are not the happy ones. They are:
//   * RefusesOneOverAndLeavesTheOldValue -- the boundary, plus the guarantee
//     that a refused set does not half-apply.
//   * ClearingIsNotAnError -- "" must stay a legal value, because clearing the
//     SSID is how telemetry publishing is turned back off without a reflash.
// A test file that only proved "a short string copies fine" would pass equally
// happily against a plain strncpy, which is the implementation this replaced.

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <string>

#include <helpers/TelemetryCredential.h>

using namespace offband;

namespace {

// The real buffer sizes from NodePrefs, so the boundaries under test are the
// ones the firmware actually has rather than numbers invented for the test.
constexpr size_t kSsidSize = 33;   // 32 + NUL
// 65, matching NodePrefs::tel_wifi_pass after the owner's 2026-12-27 ruling:
// WPA2 takes a 63-char passphrase OR a 64-hex-digit raw PSK, so the field has
// to hold 64 characters plus the NUL. This constant was 64 and the boundary
// tests below were therefore asserting the wrong limit.
constexpr size_t kPassSize = 65;   // 64-hex PSK (or 63-char passphrase) + NUL
constexpr size_t kHostSize = 64;

}  // namespace

// ---------------------------------------------------------------- positive

TEST(TelemetryCreds, AssignsAValueThatFits) {
  char ssid[kSsidSize] = "old-network";
  EXPECT_EQ(assignCredential(ssid, sizeof(ssid), "mesh-ap"), CredResult::Ok);
  EXPECT_STREQ(ssid, "mesh-ap");
}

TEST(TelemetryCreds, AssignsExactlyTheMaximumLength) {
  char ssid[kSsidSize] = "";
  const std::string exact(kSsidSize - 1, 'a');   // 32 chars: the largest legal
  EXPECT_EQ(assignCredential(ssid, sizeof(ssid), exact.c_str()), CredResult::Ok);
  EXPECT_STREQ(ssid, exact.c_str());
  EXPECT_EQ(strlen(ssid), kSsidSize - 1);
  EXPECT_EQ(ssid[kSsidSize - 1], '\0');   // the NUL still fits
}

TEST(TelemetryCreds, ClearingIsNotAnError) {
  // Clearing the SSID is the documented way to turn publishing off, so an
  // empty value is a legitimate assignment and must not be refused.
  char ssid[kSsidSize] = "mesh-ap";
  EXPECT_EQ(assignCredential(ssid, sizeof(ssid), ""), CredResult::Ok);
  EXPECT_STREQ(ssid, "");
}

TEST(TelemetryCreds, A63CharPassphraseFits) {
  char pass[kPassSize] = "";
  const std::string wpa2_max(63, 'x');   // the WPA2 passphrase maximum
  EXPECT_EQ(assignCredential(pass, sizeof(pass), wpa2_max.c_str()), CredResult::Ok);
  EXPECT_STREQ(pass, wpa2_max.c_str());
}

// ---------------------------------------------------------------- negative

TEST(TelemetryCreds, RefusesOneOverAndLeavesTheOldValue) {
  // THE test. One character past the limit must be refused, and the previous
  // value must survive intact -- a rejected command that still changed the
  // field would be worse than either outcome on its own.
  char ssid[kSsidSize] = "known-good";
  const std::string one_over(kSsidSize, 'b');   // 33 chars into a 32-char field
  EXPECT_EQ(assignCredential(ssid, sizeof(ssid), one_over.c_str()),
            CredResult::TooLong);
  EXPECT_STREQ(ssid, "known-good");
}

TEST(TelemetryCreds, RefusesAndDoesNotTruncate) {
  // Guards against a regression to strncpy: that would leave the first 32
  // characters of the oversized value in place and report success.
  char ssid[kSsidSize] = "";
  const std::string too_long(100, 'c');
  EXPECT_EQ(assignCredential(ssid, sizeof(ssid), too_long.c_str()),
            CredResult::TooLong);
  EXPECT_STREQ(ssid, "");
  EXPECT_NE(std::string(ssid), too_long.substr(0, kSsidSize - 1));
}

// The passphrase field's real ceiling is 64 characters (a raw hex PSK), so 65
// is the first refusal. This test previously asserted that 64 was refused,
// which was correct only while the buffer was one byte too small to hold a PSK
// at all -- it would now be asserting the bug rather than the rule. Whether a
// 64-character value is ACCEPTABLE is a separate question answered by
// assignWifiPass; see AcceptsA64HexPskAndRefusesA64CharNonHexValue.
TEST(TelemetryCreds, RefusesA65CharPassphrase) {
  char pass[kPassSize] = "prior";
  const std::string over(65, 'y');   // one past the 64-char hex-PSK ceiling
  EXPECT_EQ(assignCredential(pass, sizeof(pass), over.c_str()),
            CredResult::TooLong);
  EXPECT_STREQ(pass, "prior");
}

TEST(TelemetryCreds, RefusesNullAndZeroSizedTargetsRatherThanFaulting) {
  // The CLI should never reach these, which is exactly why they are checked:
  // a future caller that gets it wrong should get a refusal, not a crash on a
  // device in the field.
  char host[kHostSize] = "broker.local";
  EXPECT_EQ(assignCredential(nullptr, kHostSize, "x"), CredResult::TooLong);
  EXPECT_EQ(assignCredential(host, 0, "x"), CredResult::TooLong);
  EXPECT_EQ(assignCredential(host, sizeof(host), nullptr), CredResult::TooLong);
  EXPECT_STREQ(host, "broker.local");   // untouched by every refusal above
}

// ---------------------------------------------------------------- message

TEST(TelemetryCreds, RefusalMessageNamesTheFieldAndItsLimit) {
  // The operator sets several of these in sequence, so the reply has to say
  // which one was rejected and what would have fit.
  char reply[160] = "";
  credTooLongMessage(reply, sizeof(reply), "SSID", kSsidSize);
  EXPECT_STREQ(reply, "Error, SSID max 32 chars");

  // 64, not 63: the field holds a 64-hex-digit raw PSK. A 64-character value
  // that is not hex is refused by assignWifiPass with its own message, which
  // names both limits -- see NotHexPskMessageExplainsBothLimits.
  credTooLongMessage(reply, sizeof(reply), "passphrase", kPassSize);
  EXPECT_STREQ(reply, "Error, passphrase max 64 chars");
}

TEST(TelemetryCreds, RefusalMessageToleratesNoBuffer) {
  // Must not write through a null reply; the CLI contract always supplies one,
  // but a silent fault here would be a reboot on a live repeater.
  credTooLongMessage(nullptr, 160, "SSID", kSsidSize);
  char reply[160] = "untouched";
  credTooLongMessage(reply, 0, "SSID", kSsidSize);
  EXPECT_STREQ(reply, "untouched");
}

// --- Gemini review findings, #20 -------------------------------------------
// Each of these pins a defect the adversarial gate found in the first cut. They
// are regression tests, not coverage padding: every one of them FAILS against
// that version.

// Finding #11: WPA2 accepts either an 8..63-char passphrase OR a 64-hex-digit
// raw PSK, and ESP32's WiFi.begin() takes both. The buffer was 64 bytes, so
// every raw PSK was one character too long and refused. Owner ruled the buffer
// goes to 65 (2026-12-27).
TEST(TelemetryCredential, AcceptsA64HexCharRawPsk) {
  char pass[65] = {0};   // the NodePrefs size after the ruling
  const std::string psk(64, 'a');
  EXPECT_EQ(offband::assignCredential(pass, sizeof(pass), psk.c_str()),
            offband::CredResult::Ok);
  EXPECT_EQ(std::string(pass), psk);
  EXPECT_EQ(strlen(pass), 64u);
}

// Finding #4: `set <key> ""` is the obvious way to try to clear a field, and
// nothing in this CLI strips quotes. Storing it would give a two-character
// value that reads as set in every reply but is not what the operator meant.
TEST(TelemetryCredential, RefusesALiteralPairOfQuotesInsteadOfStoringThem) {
  char ssid[33] = "homenet";
  EXPECT_EQ(offband::assignCredential(ssid, sizeof(ssid), "\"\""),
            offband::CredResult::QuotedEmpty);
  EXPECT_STREQ(ssid, "homenet");   // refusal must not half-apply
}

// A quote is only special as the whole value: a passphrase may legitimately
// contain or even consist of quote characters beyond that exact pair.
TEST(TelemetryCredential, QuotesAreOnlySpecialAsTheEntireValue) {
  char pass[65] = {0};
  EXPECT_EQ(offband::assignCredential(pass, sizeof(pass), "\"\"\""),
            offband::CredResult::Ok);
  EXPECT_STREQ(pass, "\"\"\"");
  EXPECT_EQ(offband::assignCredential(pass, sizeof(pass), "a\"\"b"),
            offband::CredResult::Ok);
  EXPECT_STREQ(pass, "a\"\"b");
}

TEST(TelemetryCredential, QuotedEmptyMessageNamesTheFormThatWorks) {
  char reply[160] = {0};
  offband::credQuotedEmptyMessage(reply, sizeof(reply), "telemetry.wifi.ssid");
  EXPECT_STREQ(reply, "Error, to clear use: set telemetry.wifi.ssid");
}

// Finding #10: credTooLongMessage computed dest_size - 1 unguarded, so a
// zero-sized target printed "max 4294967295 chars" at the operator.
TEST(TelemetryCredential, ZeroSizedTargetDoesNotPrintAWrappedLimit) {
  char reply[160] = {0};
  offband::credTooLongMessage(reply, sizeof(reply), "SSID", 0);
  EXPECT_STREQ(reply, "Error, SSID cannot be set");
  EXPECT_EQ(std::string(reply).find("4294967295"), std::string::npos);
}

// --- Round-2 review findings ------------------------------------------------

// Finding #4: a 64-character value is valid ONLY as a raw hex PSK. Accepting a
// 64-character typo means ESP32 takes it and the node never associates -- the
// silent failure this module exists to prevent.
TEST(TelemetryCredential, AcceptsA64HexPskAndRefusesA64CharNonHexValue) {
  char pass[65] = {0};
  const std::string psk(64, 'A');            // valid hex
  EXPECT_EQ(offband::assignWifiPass(pass, sizeof(pass), psk.c_str()),
            offband::CredResult::Ok);
  EXPECT_EQ(std::string(pass), psk);

  const std::string typo(64, 'z');           // 64 chars, not hex
  EXPECT_EQ(offband::assignWifiPass(pass, sizeof(pass), typo.c_str()),
            offband::CredResult::NotHexPsk);
  EXPECT_EQ(std::string(pass), psk);         // refusal must not half-apply
}

// A 63-character passphrase is the ordinary case and must not be hex-checked.
TEST(TelemetryCredential, A63CharNonHexPassphraseIsStillFine) {
  char pass[65] = {0};
  const std::string phrase(63, 'z');
  EXPECT_EQ(offband::assignWifiPass(pass, sizeof(pass), phrase.c_str()),
            offband::CredResult::Ok);
  EXPECT_EQ(std::string(pass), phrase);
}

TEST(TelemetryCredential, HexPskRecognizesMixedCaseAndRejectsWrongLengths) {
  EXPECT_TRUE(offband::isHexPsk(std::string(32, 'a').append(32, 'F').c_str()));
  EXPECT_FALSE(offband::isHexPsk(std::string(63, 'a').c_str()));  // too short
  EXPECT_FALSE(offband::isHexPsk(std::string(65, 'a').c_str()));  // too long
  EXPECT_FALSE(offband::isHexPsk(""));
  EXPECT_FALSE(offband::isHexPsk(nullptr));
  // 64 chars with one non-hex character anywhere.
  std::string almost(64, 'a');
  almost[63] = 'g';
  EXPECT_FALSE(offband::isHexPsk(almost.c_str()));
}

TEST(TelemetryCredential, NotHexPskMessageExplainsBothLimits) {
  char reply[160] = {0};
  offband::credNotHexPskMessage(reply, sizeof(reply));
  EXPECT_STREQ(reply, "Error, 64 chars must be a hex PSK (else max 63)");
}

// --- the remote-command secret: #20, second half --------------------------
//
// These guard the OTA_TRIGGER_SECRET / CMDRELAY_URL conversion. The secret
// authenticates wifi-on, OTA start, reboot and arbitrary CLI arriving over a
// broker, so the only failure mode that matters is matching when it should not.

// THE test of this pair. A plain length-then-compare returns TRUE for an empty
// candidate against an empty expected: lengths are equal, the loop runs zero
// times, no difference is found. That is a remote-code-execution channel open
// on every unprovisioned node, and it is what the old macro-based code would
// have done the moment the macro became an empty default.
TEST(TelemetrySecret, NeverMatchesWhenNoSecretIsConfigured) {
  EXPECT_FALSE(offband::secretMatches("", 0, ""));
  EXPECT_FALSE(offband::secretMatches("anything", 8, ""));
  EXPECT_FALSE(offband::secretMatches("", 0, nullptr));
  EXPECT_FALSE(offband::authSecretUsable(""));
  EXPECT_FALSE(offband::authSecretUsable(nullptr));
}

TEST(TelemetrySecret, MatchesTheConfiguredSecretAndNothingElse) {
  const char* secret = "0123456789abcdef0123";
  EXPECT_TRUE(offband::secretMatches(secret, strlen(secret), secret));
  EXPECT_TRUE(offband::authSecretUsable(secret));

  EXPECT_FALSE(offband::secretMatches("0123456789abcdef012", 19, secret));  // short
  EXPECT_FALSE(offband::secretMatches("0123456789abcdef0123x", 21, secret)); // long
  EXPECT_FALSE(offband::secretMatches("0123456789abcdef012X", 20, secret));  // last char
  EXPECT_FALSE(offband::secretMatches("X123456789abcdef0123", 20, secret));  // first char
  EXPECT_FALSE(offband::secretMatches(nullptr, 0, secret));
}

// A candidate is compared on its GIVEN length over its real bytes, so an
// embedded NUL neither truncates the comparison nor lets a short prefix pass.
//
// The first version of this test passed a length of 4 against a 20-character
// secret, which only exercised the length check and would have passed against a
// plain strncmp. These use a candidate that genuinely contains a NUL.
TEST(TelemetrySecret, AnEmbeddedNulNeitherTruncatesNorMatches) {
  const char* secret = "0123456789abcdef0123";

  // Right length, NUL in the middle, wrong bytes after it: must NOT match.
  char nulled[21] = {0};
  memcpy(nulled, "0123456789abcdef0123", 20);
  nulled[8] = '\0';
  EXPECT_FALSE(offband::secretMatches(nulled, 20, secret));

  // A prefix that happens to be NUL-terminated at the right place must not
  // pass as the whole secret just because strlen() would stop there.
  char prefix[21] = {0};
  memcpy(prefix, "0123456789abcdef0123", 20);
  prefix[4] = '\0';
  EXPECT_FALSE(offband::secretMatches(prefix, 20, secret));
  EXPECT_FALSE(offband::secretMatches(prefix, 4, secret));

  // And the exact bytes still match when nothing was altered.
  EXPECT_TRUE(offband::secretMatches(secret, 20, secret));
}

// Finding: a secret can also arrive by ConfigSerializer loading /prefs.json
// straight into the buffer, which never passes through assignSecret. The
// minimum is therefore enforced at the point of USE as well, or a hand-edited
// file could guard OTA and CLI behind four characters.
TEST(TelemetrySecret, AShortSecretFromPrefsAuthenticatesNothing) {
  const std::string short_secret(offband::kTelCmdSecretMin - 1, 'a');
  EXPECT_FALSE(offband::authSecretUsable(short_secret.c_str()));
  EXPECT_FALSE(offband::secretMatches(short_secret.c_str(),
                                      short_secret.size(),
                                      short_secret.c_str()));

  const std::string ok_secret(offband::kTelCmdSecretMin, 'a');
  EXPECT_TRUE(offband::authSecretUsable(ok_secret.c_str()));
  EXPECT_TRUE(offband::secretMatches(ok_secret.c_str(), ok_secret.size(),
                                     ok_secret.c_str()));
}

// --- the relay URL --------------------------------------------------------
//
// The node sends its bearer token to whatever this names, and the value is
// concatenated with "/devices/<node>/cmds" before reaching HTTPClient.

TEST(TelemetryRelayUrl, AcceptsAPlainHttpAndHttpsBase) {
  char url[128] = {0};
  EXPECT_EQ(offband::assignRelayUrl(url, sizeof(url), "http://10.99.99.1:8080"),
            offband::CredResult::Ok);
  EXPECT_STREQ(url, "http://10.99.99.1:8080");
  EXPECT_EQ(offband::assignRelayUrl(url, sizeof(url), "https://relay.example.com"),
            offband::CredResult::Ok);
  EXPECT_STREQ(url, "https://relay.example.com");
}

TEST(TelemetryRelayUrl, RefusesAnythingThatIsNotAnHttpBaseUrl) {
  char url[128] = "https://relay.example.com";
  const char* bad[] = {
      "relay.example.com",             // no scheme
      "ftp://relay.example.com",       // wrong scheme
      "file:///etc/passwd",            // wrong scheme
      "http://",                       // scheme and nothing else
      "https://",                      // same
      "http://relay.example.com/",     // trailing slash: the device appends one
      "http://relay.example.com/x?a=1",// query ahead of the appended path
      "http://relay.example.com#frag", // fragment, same problem
      "http://relay.example.com /x",   // embedded space
      "http://relay.example.com\"",    // quote
  };
  for (const char* b : bad) {
    EXPECT_EQ(offband::assignRelayUrl(url, sizeof(url), b),
              offband::CredResult::BadUrl) << "should have been refused: " << b;
    EXPECT_STREQ(url, "https://relay.example.com");   // never half-applied
  }
}

TEST(TelemetryRelayUrl, RefusesAnEmbeddedControlCharacter) {
  char url[128] = "https://relay.example.com";
  char sneaky[] = "http://relay.example.com/x";
  sneaky[24] = '\n';   // CRLF-style injection attempt inside the stored value
  EXPECT_EQ(offband::assignRelayUrl(url, sizeof(url), sneaky),
            offband::CredResult::BadUrl);
  EXPECT_STREQ(url, "https://relay.example.com");
}

TEST(TelemetryRelayUrl, ClearingIsAllowedAndTurnsTheRelayOff) {
  char url[128] = "https://relay.example.com";
  EXPECT_EQ(offband::assignRelayUrl(url, sizeof(url), ""), offband::CredResult::Ok);
  EXPECT_STREQ(url, "");
}

TEST(TelemetryRelayUrl, LiteralQuotesStillReportTheClearingForm) {
  char url[128] = "https://relay.example.com";
  EXPECT_EQ(offband::assignRelayUrl(url, sizeof(url), "\"\""),
            offband::CredResult::QuotedEmpty);
  EXPECT_STREQ(url, "https://relay.example.com");
}

TEST(TelemetryRelayUrl, BadUrlMessageSaysWhatIsExpected) {
  char reply[160] = {0};
  offband::credBadUrlMessage(reply, sizeof(reply));
  EXPECT_STREQ(reply,
      "Error, expected http://host:port or https://host:port, no trailing /");
}

TEST(TelemetrySecret, RefusesAValueBelowTheMinimumAndKeepsTheOldOne) {
  char s[65] = "0123456789abcdef0123";
  const std::string too_short(offband::kTelCmdSecretMin - 1, 'a');
  EXPECT_EQ(offband::assignSecret(s, sizeof(s), too_short.c_str()),
            offband::CredResult::TooShort);
  EXPECT_STREQ(s, "0123456789abcdef0123");

  const std::string at_min(offband::kTelCmdSecretMin, 'a');
  EXPECT_EQ(offband::assignSecret(s, sizeof(s), at_min.c_str()),
            offband::CredResult::Ok);
  EXPECT_EQ(std::string(s), at_min);
}

// Clearing must stay possible: it is how the command channel is turned off.
TEST(TelemetrySecret, ClearingIsAllowedAndTurnsTheChannelOff) {
  char s[65] = "0123456789abcdef0123";
  EXPECT_EQ(offband::assignSecret(s, sizeof(s), ""), offband::CredResult::Ok);
  EXPECT_STREQ(s, "");
  EXPECT_FALSE(offband::authSecretUsable(s));   // and now nothing authenticates
}

// A literal `""` is two characters, which is below the minimum -- it must still
// get the clearer "to clear use" message rather than a length complaint.
TEST(TelemetrySecret, LiteralQuotesStillReportTheClearingForm) {
  char s[65] = "0123456789abcdef0123";
  EXPECT_EQ(offband::assignSecret(s, sizeof(s), "\"\""),
            offband::CredResult::QuotedEmpty);
  EXPECT_STREQ(s, "0123456789abcdef0123");
}

TEST(TelemetrySecret, TooShortMessageNamesTheMinimum) {
  char reply[160] = {0};
  offband::credTooShortMessage(reply, sizeof(reply), "secret");
  EXPECT_STREQ(reply, "Error, secret min 16 chars");
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
