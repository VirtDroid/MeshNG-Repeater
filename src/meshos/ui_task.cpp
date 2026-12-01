// MeshNG repeater — OLED screens.
//
// Behaviour mirrors upstream's simple_repeater UITask: a once-per-second refresh,
// an auto-off timer that a click wakes, and a click that advances the screen
// instead of waiting for the 4 s rotation.  Screen strings are the ones recovered
// from the shipped image.
//
// On this board the user button is PIN_USER_BTN, active-low (MomentaryButton with
// reverse=true), and a click moves to the next screen.

#include "ui_task.h"
#include "../MyMesh.h"
#include "packetlog.h"
#include "filter/filter.h"

#include <helpers/ui/MomentaryButton.h>
#include "target.h"
#include <esp_system.h>

#define MESHOS_UI_ROTATE_MS   4000
#define MESHOS_UI_REFRESH_MS  1000
#define MESHOS_UI_AUTO_OFF_MS 30000

// Why the device last restarted, in one short word for the System screen.
// Without it a spontaneous reboot is indistinguishable from a flasher reset.
static const char* bootReasonName() {
#if defined(ESP_PLATFORM)
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "poweron";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "PANIC";
    case ESP_RST_INT_WDT:  return "int wdt";
    case ESP_RST_TASK_WDT: return "task wdt";
    case ESP_RST_WDT:      return "wdt";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP:return "deepsleep";
    case ESP_RST_EXT:      return "external";
    default:               return "unknown";
  }
#else
  return "n/a";
#endif
}

MeshOSUITask meshos_ui(display);

void MeshOSUITask::begin(MeshOSMesh* mesh) {
  _mesh = mesh;
  _display->turnOn();
  _next = 0;
  _next_refresh = 0;
  _page = 0;
  _auto_off = millis() + MESHOS_UI_AUTO_OFF_MS;

#if defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  user_btn.begin();
  _btn_ready = true;
#endif
}

// The button is the only way to drive the screens by hand, so it is polled on
// every loop() call — polling on the 1 s refresh would drop short clicks.
void MeshOSUITask::pollButton() {
#if defined(PIN_USER_BTN) && defined(DISPLAY_CLASS)
  if (!_btn_ready) return;

  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    Serial.printf("UI: click, page %d\n", (_page + 1) % MESHOS_UI_PAGES);
    if (!_display->isOn()) {
      _display->turnOn();
    } else {
      _page = (_page + 1) % MESHOS_UI_PAGES;
    }
    _auto_off = millis() + MESHOS_UI_AUTO_OFF_MS;   // a click also keeps it awake
    _next = millis() + MESHOS_UI_ROTATE_MS;         // and holds the chosen page
    _next_refresh = 0;                              // redraw immediately
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    if (!_display->isOn()) _display->turnOn();
    _auto_off = millis() + MESHOS_UI_AUTO_OFF_MS;
    _next = millis() + MESHOS_UI_ROTATE_MS;
    _next_refresh = 0;
  }
#endif
}

void MeshOSUITask::loop() {
  if (!_mesh) return;

  pollButton();

  uint32_t now = millis();

  if (!_display->isOn()) return;
  if (now > _auto_off) {
    _display->turnOff();
    return;
  }

  if (now < _next_refresh) return;
  _next_refresh = now + MESHOS_UI_REFRESH_MS;

  renderPage();
}

void MeshOSUITask::renderPage() {
  _display->startFrame();
  _display->setTextSize(1);
  _display->setColor(UIColor::primary_txt);

  NodePrefs* p = _mesh->getNodePrefs();
  char line[48];
  // Six lines of ten pixels fill the 64 px panel: there is no header on any
  // screen, every pixel belongs to data.  line(y) puts the cursor on row y.
  auto row = [this](int i) { _display->setCursor(0, i * 10); };

  switch (_page) {
    // ---- 1. status: what we heard, what we relayed, what we dropped --------
    case 0: {
      uint32_t rx = _mesh->rxFlood() + _mesh->rxDirect();
      uint32_t tx = _mesh->txFlood() + _mesh->txDirect();
      row(0); snprintf(line, sizeof(line), "RX %lu   TX %lu",
                       (unsigned long)rx, (unsigned long)tx); _display->print(line);
      row(1); snprintf(line, sizeof(line), "flood %lu  direct %lu",
                       (unsigned long)_mesh->rxFlood(), (unsigned long)_mesh->rxDirect());
      _display->print(line);
      row(2); snprintf(line, sizeof(line), "drop %lu  err %lu",
                       (unsigned long)packet_filter.drops(), (unsigned long)_mesh->rxErrors());
      _display->print(line);
      uint32_t up = _mesh->uptimeSecs();
      row(3); snprintf(line, sizeof(line), "up %lud %luh %lum",
                       (unsigned long)(up / 86400), (unsigned long)((up % 86400) / 3600),
                       (unsigned long)((up % 3600) / 60)); _display->print(line);
      row(4); snprintf(line, sizeof(line), "radio %.3f SF%u", p->freq, (unsigned)p->sf);
      _display->print(line);
      row(5); snprintf(line, sizeof(line), "tx %ddBm duty %.0f%%",
                       (int)p->tx_power_dbm, 100.0f / (1.0f + (float)p->airtime_factor));
      _display->print(line);
      break;
    }
    // ---- 2. radio & link: the last packet and the noise around it ---------
    case 1: {
      row(0); snprintf(line, sizeof(line), "SIGNAL"); _display->print(line);
      if (last_signal.valid) {
        uint32_t now_s = millis() / 1000;
        uint32_t age = (last_signal.ts && now_s > last_signal.ts) ? now_s - last_signal.ts : 0;
        row(1); snprintf(line, sizeof(line), "SNR %.1f RSSI %d", last_signal.snr, last_signal.rssi);
        _display->print(line);
        row(2); snprintf(line, sizeof(line), "%u hop%s  %lus ago", last_signal.hops,
                         last_signal.hops == 1 ? "" : "s", (unsigned long)age);
        _display->print(line);
        row(3); snprintf(line, sizeof(line), "%s", last_signal.route); _display->print(line);
      } else {
        row(1); _display->print("--"); row(3); _display->print("listening");
      }
      row(4); snprintf(line, sizeof(line), "noise %d dBm", (int)noise_hist.now); _display->print(line);
      row(5); snprintf(line, sizeof(line), "heap %uK", (unsigned)(ESP.getFreeHeap() / 1024));
      _display->print(line);
      break;
    }
    // ---- 3. network: whether the box is reachable, and where it uploads ---
    case 2: {
      MeshOSNet& n = _mesh->net();
      const char* ssid = _mesh->netPrefs().wifi_ssid;
      row(0); snprintf(line, sizeof(line), "NETWORK"); _display->print(line);
      if (!ssid || !ssid[0]) {
        row(1); _display->print("wifi off");
        row(2); _display->print("radio + USB only");
      } else if (n.wifiUp()) {
        row(1); snprintf(line, sizeof(line), "%s", n.ip().c_str()); _display->print(line);
        row(2); snprintf(line, sizeof(line), "%d dBm  %s", n.rssi(), ssid); _display->print(line);
      } else {
        row(1); snprintf(line, sizeof(line), "%s", ssid); _display->print(line);
        row(2); snprintf(line, sizeof(line), "%s", n.lastReason()); _display->print(line);
      }
      const MeshOSObserverStats& os = _mesh->observer().stats();
      row(3); snprintf(line, sizeof(line), "mqtt %s",
                       !_mesh->netPrefs().observer ? "off" :
                       (_mesh->observer().connected() ? "up" : "down")); _display->print(line);
      row(4); snprintf(line, sizeof(line), "pub %lu drop %lu",
                       (unsigned long)os.published, (unsigned long)os.dropped); _display->print(line);
      row(5); snprintf(line, sizeof(line), "conn %lu stat %lu",
                       (unsigned long)os.connects, (unsigned long)os.status_sent); _display->print(line);
      break;
    }
    // ---- 4. neighbours: is the air alive, and who is closest --------------
    case 3: {
      Finder& f = _mesh->finderSvc();
      row(0); snprintf(line, sizeof(line), "heard directly %d", f.knownCount());
      _display->print(line);
      // three strongest, as the page sorts them
      MeshOSNeighbour* best[3] = {nullptr, nullptr, nullptr};
      f.topBySnr(best, 3);
      for (int i = 0; i < 3; i++) {
        row(2 + i);
        if (best[i]) {
          char hx[8] = {0};
          for (int b = 0; b < best[i]->hash_len && b < 3; b++) {
            snprintf(hx + b * 2, sizeof(hx) - b * 2, "%02X", best[i]->hash[b]);
          }
          snprintf(line, sizeof(line), "%-6s %5.1f dB", hx,
                   best[i]->have_snr ? best[i]->snr : 0.0f);
        } else {
          snprintf(line, sizeof(line), "--");
        }
        _display->print(line);
      }
      row(5); snprintf(line, sizeof(line), "scan %lus ago",
                       (unsigned long)(f.lastScanAgeSecs())); _display->print(line);
      break;
    }
    // ---- 5. regions & filter: what we forward and what we cut -------------
    case 4: {
      char home[24]; _mesh->homeRegionName(home, sizeof(home));
      row(0); snprintf(line, sizeof(line), "regions %d  home %s",
                       _mesh->regionCount(), home); _display->print(line);
      row(1); snprintf(line, sizeof(line), "filter %s%s",
                       packet_filter.enabled() ? "ON" : "off",
                       packet_filter.dryrun() ? " dry-run" : ""); _display->print(line);
      row(2); snprintf(line, sizeof(line), "drops %lu",
                       (unsigned long)packet_filter.drops()); _display->print(line);
      row(3); snprintf(line, sizeof(line), "air saved %lus",
                       (unsigned long)packet_filter.savedAirtimeSecs()); _display->print(line);
      row(4); snprintf(line, sizeof(line), "unscoped flood %s",
                       _mesh->unscopedFloodAllowed() ? "ON" : "off"); _display->print(line);
      row(5); snprintf(line, sizeof(line), "advert cache %d",
                       packet_filter.advertCacheCount()); _display->print(line);
      break;
    }
    // ---- 6. system: identity, version, clock, memory, last boot -----------
    case 5: {
      row(0); snprintf(line, sizeof(line), "%.20s", p->node_name); _display->print(line);
      // Full version, split over two rows: the panel fits 21 characters and
      // "v1.18.0-meshng-1.1.0-81dbae5" is 29.  Row 0 carries the name and the
      // id lives on the Status screen, so both rows go to the version, the
      // second one sharing space with the build date.
      const char* ver = MESHNG_VERSION_FULL;
      const size_t vlen = strlen(ver);
      row(1); snprintf(line, sizeof(line), "%.20s", ver); _display->print(line);
      row(2);
      if (vlen > 20) snprintf(line, sizeof(line), "%.9s %s", ver + 20, MESHNG_BUILD_SHORT);
      else           snprintf(line, sizeof(line), "%s", MESHNG_BUILD_SHORT);
      _display->print(line);
      uint32_t now = (uint32_t)time(nullptr);
      if (now > 1700000000u) {
        time_t t = (time_t)now; struct tm tmv;
        gmtime_r(&t, &tmv);
        static const char* MON[] = {"Jan","Feb","Mar","Apr","May","Jun",
                                    "Jul","Aug","Sep","Oct","Nov","Dec"};
        row(3); snprintf(line, sizeof(line), "%2d %s %02d:%02d UTC", tmv.tm_mday,
                         MON[tmv.tm_mon % 12], tmv.tm_hour, tmv.tm_min); _display->print(line);
      } else {
        row(3); _display->print("clock not set");
      }
      row(4); snprintf(line, sizeof(line), "heap %uK min %uK",
                       (unsigned)(ESP.getFreeHeap() / 1024),
                       (unsigned)(ESP.getMinFreeHeap() / 1024)); _display->print(line);
      row(5); snprintf(line, sizeof(line), "boot %.12s", bootReasonName()); _display->print(line);
      break;
    }
  }

  _display->endFrame();

  // auto-rotation, skipped for one cycle after a manual click so the screen the
  // user just chose stays put long enough to read
  if (millis() >= _next) {
    _next = millis() + MESHOS_UI_ROTATE_MS;
    _page = (_page + 1) % MESHOS_UI_PAGES;
  }
}
