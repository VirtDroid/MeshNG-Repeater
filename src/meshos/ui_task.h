// MeshNG repeater — OLED screens (interface).
#pragma once

#include <helpers/ui/DisplayDriver.h>

class MeshOSMesh;

// Six full-screen pages, no shared header: status, radio & link, network,
// neighbours, regions & filter, system (identity, version, clock, memory, boot).
#define MESHOS_UI_PAGES 6

class MeshOSUITask {
public:
  explicit MeshOSUITask(DisplayDriver& display) : _display(&display) {}

  void begin(MeshOSMesh* mesh);
  void loop();

private:
  void pollButton();
  void renderPage();

  DisplayDriver* _display = nullptr;
  MeshOSMesh*   _mesh = nullptr;
  uint32_t  _next = 0;          // next auto-rotation
  uint32_t  _next_refresh = 0;  // next redraw
  uint32_t  _auto_off = 0;
  int       _page = 0;
  bool      _btn_ready = false;
  bool      _btn_was_pressed = false;
};

extern MeshOSUITask meshos_ui;
