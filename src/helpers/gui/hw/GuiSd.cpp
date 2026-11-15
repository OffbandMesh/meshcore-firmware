#include "GuiSd.h"

#if defined(PIN_SD_CS)

#include <stdio.h>
#include <sys/stat.h>

#include <Arduino.h>
#include <MeshLog.h>
#ifdef OFFBAND_BENCH_SOAK
  #include <esp_heap_caps.h>
  #include <helpers/diagnostics/BenchSoak.h>   // #2674 E1: bench only, set by no build config
#endif
#include <helpers/diagnostics/ResetTrace.h>   // #2263

using namespace offband::gui;

namespace {

constexpr const char* kDir = "/sd/offband";
constexpr const char* kRecPath = "/sd/offband/msgarc.bin";
constexpr const char* kThrPath = "/sd/offband/msgthr.bin";
#ifdef OFFBAND_BENCH_SOAK
constexpr const char* kSoakPath = "/sd/offband/soak.tmp";
#endif
// Records copied per loop tick. Each is one 192-byte write plus a header
// flush per slice; small enough that a tick stays short.
constexpr size_t kSlice = 16;

// Moves a file that isn't this radio's archive out of the way. Kept, never
// deleted: it may be someone's history.
void keepAside(const char* path, const char* why) {
  char dst[64];
  for (int i = 0; i < 100; i++) {
    snprintf(dst, sizeof(dst), "%s.%s%d", path, why, i);
    struct stat st;
    if (stat(dst, &st) != 0) {
      // A failed rename leaves the file in place: the archive won't open,
      // the card shows red, and Settings offers Format card.
      if (rename(path, dst) != 0) mesh_log_line(MLOG_BOOT, "[sd] couldn't set %s aside\n", path);
      return;
    }
  }
}

}  // namespace

bool GuiSd::openArchive(MsgStore& live) {
  mkdir(kDir, 0775);
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!_rec.open(kRecPath) || !_thr.open(kThrPath)) return false;
    const ArchiveOpen r = _arch.open(_rec, _thr, _owner);
    mesh_log_line(MLOG_BOOT, "[sd] archive open %d through=%u\n", int(r),
                  unsigned(_arch.archivedThrough()));
    if (r == ArchiveOpen::Ok || r == ArchiveOpen::Fresh) {
      const size_t n = _arch.pending(live);
      _copy_total = n > 0xFFFF ? 0xFFFF : uint16_t(n);
      _copy_done = 0;
      return true;
    }
    _rec.close();
    _thr.close();
    if (r == ArchiveOpen::IoError) return false;
    const char* why = r == ArchiveOpen::Foreign ? "foreign" : "bad";
    keepAside(kRecPath, why);
    keepAside(kThrPath, why);
  }
  return false;
}

#ifdef OFFBAND_BENCH_SOAK
// #2674 E1: one block written, and one written half a file ago read back and checked,
// on every loop pass while the soak wants all three devices busy. The file is removed
// when that part ends.
bool GuiSd::soak(uint32_t now_ms) {
  using namespace offband::soak;
  static Every s_report(kReportMs);
  static uint32_t s_total = 0, s_slowest = 0;
  if (g_phase != Phase::AllThree) {
    if (_soak.isOpen()) {
      mesh_log_line(MLOG_BOOT, "[soak] card done: %lu blocks, %lu wrong\n", (unsigned long)s_total,
                    (unsigned long)_soak_bad);
      soakClose(true);
    }
    return true;
  }
  if (!_soak_buf) {
    _soak_buf = static_cast<uint32_t*>(heap_caps_malloc(kBlockBytes, MALLOC_CAP_DMA));
    if (!_soak_buf) {
      if (s_report.due(now_ms)) mesh_log_line(MLOG_BOOT, "[soak] no memory for the card's block\n");
      return true;
    }
  }
  const uint32_t t0 = millis();
  bool ok = _soak.isOpen() || _soak.open(kSoakPath);
  if (ok) {
    fillBlock(_soak_buf, kBlockBytes, _soak_n);
    ok = _soak.writeAt(blockOffset(_soak_n), _soak_buf, kBlockBytes);
  }
  if (ok && _soak_n % 16 == 15) ok = _soak.flush();
  if (ok && _soak_n >= kReadBack) {
    const uint32_t back = _soak_n - kReadBack;
    ok = _soak.readAt(blockOffset(back), _soak_buf, kBlockBytes);
    if (ok && !blockMatches(_soak_buf, kBlockBytes, back)) {
      _soak_bad++;
      mesh_log_line(MLOG_BOOT, "[soak] card block %lu read back wrong\n", (unsigned long)back);
    }
  }
  if (!ok) {
    mesh_log_line(MLOG_BOOT, "[soak] card error at block %lu\n", (unsigned long)_soak_n);
    return false;
  }
  _soak_n++;
  s_total++;
  const uint32_t took = millis() - t0;
  if (took > s_slowest) s_slowest = took;
  if (s_report.due(now_ms)) {
    mesh_log_line(MLOG_BOOT, "[soak] card: %lu blocks, %lu wrong, slowest %lu ms\n", (unsigned long)s_total,
                  (unsigned long)_soak_bad, (unsigned long)s_slowest);
    s_slowest = 0;
  }
  return true;
}

void GuiSd::soakClose(bool remove_file) {
  _soak.close();
  _soak_n = 0;   // a file opened again is written, and checked, from its start
  free(_soak_buf);
  _soak_buf = nullptr;
  if (remove_file) remove(kSoakPath);
}
#endif

void GuiSd::closeArchive() {
#ifdef OFFBAND_BENCH_SOAK
  soakClose(false);   // the card is going or gone
#endif
  if (_arch.ready()) {
    _last_through = _arch.archivedThrough();
    _had_card = true;
  }
  _arch.close();
  _rec.close();
  _thr.close();
  _copy_total = 0;
  _copy_done = 0;
}

void GuiSd::cardFailed(uint32_t now_ms) {
  mesh_log_line(MLOG_BOOT, "[sd] card error, treating as pulled\n");
  closeArchive();
  _mon.probeResult(false, now_ms);
}

void GuiSd::noteChanged(uint32_t seq) {
  if (!seq) return;
  for (uint8_t i = 0; i < _changed_n; i++) {
    if (_changed[i] == seq) return;
  }
  if (_changed_n == kChangedMax) {
    for (uint8_t i = 1; i < kChangedMax; i++) _changed[i - 1] = _changed[i];
    _changed_n--;
  }
  _changed[_changed_n++] = seq;
}

void GuiSd::loop(uint32_t now_ms, MsgStore& live) {
  if (!_begun) return;   // no owner tag yet: an archive opened now would be nobody's
  switch (_mon.poll(now_ms)) {
    case SdAction::Mount: {
      offband::ResetTraceScope rt(offband::Activity::SdMount);   // #2263: mount + archive open
      const uint32_t t0 = millis();
      const MountOutcome r = _card.mount();
      const uint32_t took = millis() - t0;
      // Bench (owner, 2026-10-21: the poll mustn't degrade performance): the
      // first ask and any slow one go to the log.
      if (!_logged_ask || took > kSlowMs) {
        mesh_log_line(MLOG_BOOT, "[sd] ask: %d in %u ms\n", int(r), unsigned(took));
        _logged_ask = true;
      }
      if (r == MountOutcome::Ok && !openArchive(live)) {
        _card.unmount();
        _mon.mountResult(MountOutcome::Unreadable, now_ms, took);
        return;
      }
      _mon.mountResult(r, now_ms, took);
      if (r == MountOutcome::Ok) _copy_started = now_ms;
      return;
    }
    case SdAction::Probe: {
      offband::ResetTraceScope rt(offband::Activity::SdMount);   // #2263
      const uint32_t t0 = millis();
      const bool ok = _card.probe();
      const uint32_t took = millis() - t0;
      if (took > kSlowMs) mesh_log_line(MLOG_BOOT, "[sd] slow probe: %u ms\n", unsigned(took));
      _mon.probeResult(ok, now_ms);
      return;
    }
    case SdAction::Unmount:
      closeArchive();
      _card.unmount();
      _mon.unmounted(now_ms);
      return;
    case SdAction::None:
      break;
  }
#ifdef OFFBAND_SD_DIAG_LOG
  if (_mon.working()) {
    offband::ResetTraceScope rt(offband::Activity::SdWrite);   // #2263
    _diag.tick(now_ms);   // diag builds: the log to the card
  }
#endif
#ifdef OFFBAND_SD_BOOT_RECORD
  if (_mon.working()) _boot_rec.tick(now_ms);   // #2165: each boot's crash record
#endif
  if (!_mon.working() || !_arch.ready()) return;
  offband::ResetTraceScope rt(offband::Activity::SdWrite);   // #2263: catch-up and rewrites below
#ifdef OFFBAND_BENCH_SOAK
  if (!soak(now_ms)) {
    cardFailed(now_ms);
    return;
  }
#endif

  bool ok = true;
  const uint32_t t0 = millis();
  const size_t left = _arch.catchUp(live, kSlice, &ok);
  const uint32_t took = millis() - t0;
  if (_copy_total && took > _slice_max) _slice_max = took;   // reported when the copy ends
  if (!ok) {
    cardFailed(now_ms);
    return;
  }
  if (_copy_total) {
    _copy_done = left >= _copy_total ? 0 : uint16_t(_copy_total - left);
    if (left == 0) {
      mesh_log_line(MLOG_BOOT, "[sd] caught up: %u in %u ms, slowest slice %u ms\n", unsigned(_copy_total),
                    unsigned(now_ms - _copy_started), unsigned(_slice_max));
      _slice_max = 0;
      _copy_total = 0;
      _copy_done = 0;
    }
    return;   // finish the catch-up before rewriting changes
  }
  if (_changed_n) {
    const uint32_t seq = _changed[0];
    for (uint8_t i = 1; i < _changed_n; i++) _changed[i - 1] = _changed[i];
    _changed_n--;
    if (!_arch.update(live, seq)) cardFailed(now_ms);
  }
}

uint32_t GuiSd::messagesOnCard() const { return _arch.ready() ? _arch.stored() : 0; }

uint16_t GuiSd::waiting(const MsgStore& live) const {
  if (_arch.ready() || !_had_card) return 0;
  return live.countAfter(_last_through);
}

bool GuiSd::format(uint32_t now_ms, MsgStore& live) {
  offband::ResetTraceScope rt(offband::Activity::SdWrite);   // #2263
  closeArchive();
  const bool ok = _card.format();
  if (ok) {
    _mon.mountResult(openArchive(live) ? MountOutcome::Ok : MountOutcome::Unreadable, now_ms);
    _copy_started = now_ms;
  }
  return ok;
}

#endif  // PIN_SD_CS
