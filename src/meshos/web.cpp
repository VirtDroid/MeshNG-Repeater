#include "web.h"
#include "web_page.h"
#include "../MyMesh.h"
#include "netgraph.h"
#include "finder.h"
#include "trace.h"
#include <Update.h>
#include <SPIFFS.h>
#include <mbedtls/base64.h>

#include "logo_png.h"

// ------------------------------------------------------------------ auth ----

bool MeshOSWeb::checkLogin(const String& user, const String& pass) const {
  if (user != "admin") return false;
  if (hasDedicatedPassword()) return pass == _mesh->netPrefs().web_pwd;
  return pass == _mesh->adminPassword();
}

bool MeshOSWeb::checkOtaLogin(const String& user, const String& pass) const {
  if (user != "admin") return false;
  return pass == _ota_pass;
}

bool MeshOSWeb::hasDedicatedPassword() const {
  return _mesh->netPrefs().web_pwd[0] != 0;
}

// window.PAGE_BUILD is stamped at serve time so the page always reports the
// firmware that is actually running.
static const char MESHOS_BANNER[] = "<script>window.PAGE_BUILD='" MESHOS_BUILD_DATE "'</script>";

static size_t pageFiller(uint8_t* buffer, size_t maxLen, size_t index) {
  const size_t banner_len = sizeof(MESHOS_BANNER) - 1;
  const size_t page_len = sizeof(MESHOS_PAGE) - 1;
  size_t n = 0;

  if (index < banner_len) {
    size_t take = maxLen < banner_len - index ? maxLen : banner_len - index;
    memcpy(buffer, MESHOS_BANNER + index, take);
    buffer += take; maxLen -= take; index += take; n += take;
  }
  if (maxLen && index >= banner_len) {
    size_t off = index - banner_len;
    if (off < page_len) {
      size_t take = maxLen < page_len - off ? maxLen : page_len - off;
      memcpy_P(buffer, MESHOS_PAGE + off, take);
      n += take;
    }
  }
  return n;
}

void MeshOSWeb::snapshotOtaPassword(const char* p) {
  strncpy(_ota_pass, p, sizeof(_ota_pass) - 1);
}

static bool basicAuth(AsyncWebServerRequest* req, const MeshOSWeb* w, bool ota) {
  if (!req->hasHeader("Authorization")) {
    // The page itself is public (it prompts for credentials via the browser);
    // the API rejects anonymous callers.
    return false;
  }
  String h = req->header("Authorization");
  if (!h.startsWith("Basic ")) return false;
  // decode
  size_t olen = 0;
  size_t cap = 128;
  uint8_t buf[128];
  if (mbedtls_base64_decode(buf, cap, &olen, (const unsigned char*)h.c_str() + 6, h.length() - 6) != 0) {
    return false;
  }
  String cred((const char*)buf, olen);
  int c = cred.indexOf(':');
  if (c < 0) return false;
  String u = cred.substring(0, c), p = cred.substring(c + 1);
  return ota ? w->checkOtaLogin(u, p) : w->checkLogin(u, p);
}

// ------------------------------------------------------------- helpers -----

// Minimal JSON string escaper, used for every user-controlled field.
static void escJson(String& o, const char* s) {
  for (; s && *s; s++) {
    char c = *s;
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n";  break;
      case '\r': o += "\\r";  break;
      case '\t': o += "\\t";  break;
      default:
        if ((uint8_t)c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += c;
    }
  }
}

static void sendJson(AsyncWebServerRequest* req, const String& body) {
  auto* r = req->beginResponse(200, "application/json", body);
  r->addHeader("Cache-Control", "no-store");
  req->send(r);
}

static String urlDecode(const String& s) {
  String o;
  o.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    if (s[i] == '+') o += ' ';
    else if (s[i] == '%' && i + 2 < s.length()) {
      char b[3] = {s[i + 1], s[i + 2], 0};
      o += (char)strtol(b, nullptr, 16);
      i += 2;
    } else o += s[i];
  }
  return o;
}

static const char* resetReasonName(int r) {
  switch (r) {
    case 1:  return "power on";
    case 3:  return "software";
    case 4:  return "CRASH";
    case 5:
    case 6:
    case 7:  return "WATCHDOG";
    case 8:  return "deep sleep";
    case 9:  return "brownout";
    case 12: return "reset pin";
    default: return "other reset";
  }
}

// --------------------------------------------------------------- begin -----

bool MeshOSWeb::begin(MeshOSMesh* mesh) {
  _mesh = mesh;
  if (_server) return true;

  // 8 KB of reply buffers' worth of headroom is what the firmware refuses to
  // start without: "WEB: no memory for the reply buffers - web interface off"
  if (ESP.getFreeHeap() < 40000) {
    Serial.println("WEB: no memory for the reply buffers - web interface off");
    return false;
  }

  _server = new AsyncWebServer(80);

  // ---- page ----
  _server->on("/", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }

    // The page is ~90 KB in PROGMEM.  FPSTR()/String round-trips do not survive
    // that size on this core, so it is streamed straight out of flash with a
    // filler callback.  Both buffers are file-scope statics: a lambda captures
    // nothing, and a function-local static is not reachable from inside it.
    size_t total = (sizeof(MESHOS_BANNER) - 1) + (sizeof(MESHOS_PAGE) - 1);

    auto* r = req->beginResponse("text/html", total, pageFiller);
    r->addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    req->send(r);
  });

  _server->on("/logo.png", HTTP_GET, [](AsyncWebServerRequest* req) {
    auto* r = req->beginResponse(200, "image/png", MESHOS_LOGO_PNG, MESHOS_LOGO_PNG_LEN);
    r->addHeader("Cache-Control", "max-age=86400");
    req->send(r);
  });

  // ---- legacy OTA page (Arduino Update library) ----
  _server->on("/update", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, true)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    String s = "<H2>Hi! I am a MeshCore Repeater. ID: ";
    s += _mesh->idHex();
    s += "</H2><form method='POST' action='/update' enctype='multipart/form-data'>";
    s += "<input type='file' name='firmware'><input type='submit' value='Update'></form>";
    req->send(200, "text/html", s);
  });

  _server->on("/update", HTTP_POST,
    [this](AsyncWebServerRequest* req) {
      bool ok = !Update.hasError() && !req->hasParam("abort", true);
      req->send(ok ? 200 : 500, "text/plain", ok ? "OK - rebooting" : "Err - update failed");
      if (ok) { delay(500); ESP.restart(); }
    },
    [this](AsyncWebServerRequest* req, const String& filename, size_t index,
           uint8_t* data, size_t len, bool final) {
      if (!index) Update.begin(UPDATE_SIZE_UNKNOWN);
      if (len) Update.write(data, len);
      if (final) Update.end(true);
    });

  // ---- API ----
  _server->on("/api/hello", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->apiHello());
  });

  _server->on("/api/status", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->apiStatus());
  });

  _server->on("/api/graph", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->graph().toJson(_mesh->idFirstByte()));
  });

  _server->on("/api/finder", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->finderSvc().toJson());
  });

  // ---- packet filter -------------------------------------------------------

  _server->on("/api/filter", HTTP_GET, [this](AsyncWebServerRequest* req) {

    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }

    sendJson(req, _mesh->apiFilter());

  });


  // One action per POST: action=<name>&a1=..&a2=..&a3=..&a4=..

  _server->on("/api/filter", HTTP_POST, [this](AsyncWebServerRequest* req) {

    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }

    auto arg = [req](const char* k) -> String {

      if (req->hasParam(k, true))  return req->getParam(k, true)->value();

      if (req->hasParam(k, false)) return req->getParam(k, false)->value();

      return String();

    };

    sendJson(req, _mesh->apiFilterAction(arg("action"), arg("a1"), arg("a2"), arg("a3"), arg("a4")));

  });


  _server->on("/api/trace", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->traceSvc().toJson());
  });

  _server->on("/api/regions", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->apiRegions());
  });

  _server->on("/api/prefs", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->apiPrefs());
  });

  _server->on("/api/channels", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    sendJson(req, _mesh->apiChannels());
  });

  _server->on("/api/log", HTTP_GET, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    uint32_t since = 0;
    if (req->hasParam("since")) since = (uint32_t)req->getParam("since")->value().toInt();
    sendJson(req, _mesh->packetLog().toJson(since));
  });

  _server->on("/api/cmd", HTTP_POST, [this](AsyncWebServerRequest* req) {
    if (!basicAuth(req, this, false)) { req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "Login Required"); return; }
    if (!req->hasParam("cmd", true) && !req->hasParam("cmd")) {
      req->send(400, "text/plain", "missing cmd");
      return;
    }
    String cmd = req->hasParam("cmd", true) ? req->getParam("cmd", true)->value()
                                            : req->getParam("cmd")->value();
    cmd = urlDecode(cmd);
    cmd.trim();
    String reply = _mesh->runCliCommand(cmd.c_str());
    auto* r = req->beginResponse(200, "text/plain", reply);
    r->addHeader("Cache-Control", "no-store");
    req->send(r);
  });

  _server->onNotFound([](AsyncWebServerRequest* req) { req->send(404, "text/plain", "Not found"); });

  _server->begin();
  _bound = true;
  Serial.printf("WEB: on :80 (%s)\n", hasDedicatedPassword() ? "dedicated web password" : "admin password");
  return true;
}

void MeshOSWeb::stop() {
  if (!_server) return;
  // Tear the listener down completely.  AsyncTCP::end() only closes the PCB;
  // the AsyncTCP task and the handler table stay, and calling begin() again on
  // the same object turned out to rebind only some of the time - the panel
  // reported "WEB: on :80" while nothing was listening.  Freeing the whole
  // server and rebuilding it on the next start is the predictable path.
  _server->end();
  delay(60);                 // let the async task observe the closed PCB
  delete _server;
  _server = nullptr;
  _bound = false;
  Serial.println("WEB: off :80");
}

void MeshOSWeb::start() {
  // begin() already rebuilds everything when _server is null, and it is the
  // only place that knows how to re-register the handlers.
  begin(_mesh);
}
