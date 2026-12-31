#pragma once
// Diag builds log where a finger lands and which key is pressed. While a password or a key
// is being typed, those positions spell it out, so nothing that gives one is logged (#2937).
//
// UITask sets this from GuiShell::typingSecret() before it reads any input. Every log line
// that carries a touch or key position checks it: scripts/test_input_log.py fails one that
// doesn't.

namespace offband {
namespace gui {

inline bool& inputLogQuiet() {
  static bool s_quiet = false;
  return s_quiet;
}

}  // namespace gui
}  // namespace offband
