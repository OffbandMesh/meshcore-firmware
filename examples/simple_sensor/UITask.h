#pragma once

#include <helpers/ui/DisplayDriver.h>
#include <helpers/CommonCLI.h>

class UITask {
  DisplayDriver* _display;
  unsigned long _next_read, _next_refresh, _auto_off;
  int _prevBtnState;
  NodePrefs* _node_prefs;
  uint8_t _last_disp_mode = 0;   // #542 A2: detect live display-mode changes
  char _mc_version[16];     // #822: the component joins these itself
  const char* _build_date;

  void renderCurrScreen();
public:
  UITask(DisplayDriver& display) : _display(&display) { _next_read = _next_refresh = 0; }
  // #2383: see the note in examples/simple_repeater/UITask.h -- this is the
  // splash's "on MeshCore <v>" attribution, so it takes MESHCORE_VERSION.
  void begin(NodePrefs* node_prefs, const char* build_date, const char* meshcore_version);

  void loop();
};