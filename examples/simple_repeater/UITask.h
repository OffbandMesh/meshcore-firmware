#pragma once

#include <helpers/ui/DisplayDriver.h>
#include <helpers/CommonCLI.h>

class UITask {
  mesh::MainBoard* _board;
  DisplayDriver* _display;
  unsigned long _next_read, _next_refresh, _auto_off;
  int _prevBtnState;
  NodePrefs* _node_prefs;
  uint8_t _last_disp_mode = 0;   // #542 A2: detect live display-mode changes
  char _mc_version[16];     // #822: the component joins these itself
  const char* _build_date;
  unsigned long _powering_off_at = 0;
  unsigned long _started_at = 0;

  void renderCurrScreen();
public:
  UITask(mesh::MainBoard& board, DisplayDriver& display) : _board(&board), _display(&display) { _next_read = _next_refresh = 0; }
  // #2383: `meshcore_version`, not `firmware_version`. It is stored as
  // _mc_version and rendered as the splash's "on MeshCore <v>" attribution,
  // so it takes MESHCORE_VERSION -- the base alone, never the composed
  // Offband-first string. The old name is how the wrong macro got passed.
  void begin(NodePrefs* node_prefs, const char* build_date, const char* meshcore_version);

  void loop();
};