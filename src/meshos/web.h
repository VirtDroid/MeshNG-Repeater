// MeshNG repeater — HTTP interface.
//
// Serves the embedded single-page UI and the JSON API the page polls.  Every
// endpoint here was recovered from the shipped image; the response shapes are
// the firmware's own format strings (see REPORT.md §4.2).
//
//   GET  /                 page (window.PAGE_BUILD stamped in)
//   GET  /logo.png         PNG logo referenced by the page
//   GET  /update           legacy OTA upload page (Arduino Update library)
//   POST /update           firmware upload
//   GET  /api/hello        {"proto":"meshos-rpt/1",...}
//   GET  /api/status       big status object (heap, wifi, mqtt, air, pkts, sig…)
//   GET  /api/graph        learned path tree
//   GET  /api/finder       neighbours with names/types/SNR
//   GET  /api/trace        last trace result
//   GET  /api/regions      region tree
//   GET  /api/prefs        settings (mirrors /prefs.json + /meshos_net.json)
//   GET  /api/channels     channel histogram, entry histogram, block lists
//   GET  /api/log?since=N  live packet log, monotonically increasing seq
//   POST /api/cmd          run a CLI command, returns the plain-text reply
//
// Auth: HTTP Basic, user "admin", password = dedicated web password if set,
// else the repeater admin password.  The /update page keeps the password from
// the last boot even after the web password is changed (as the firmware's own
// Admin tab text says).

#pragma once

#include <Arduino.h>
#include <ESPAsyncWebServer.h>

class MeshOSMesh;

class MeshOSWeb {
public:
  bool begin(MeshOSMesh* mesh);
  void stop();
  // Rebind port 80 after stop(); the server object is never freed (see stop()).
  void start();
  bool running() const { return _server != NULL; }
  // True while port 80 is bound.  running() stays true after stop(), because
  // the server object is kept alive to make restart safe.
  bool bound() const { return _bound; }

  // password checks
  bool checkLogin(const String& user, const String& pass) const;
  bool checkOtaLogin(const String& user, const String& pass) const;

  // set once at boot: the OTA page keeps using the password from this moment
  void snapshotOtaPassword(const char* p);
  bool hasDedicatedPassword() const;

private:
  MeshOSMesh* _mesh = nullptr;
  AsyncWebServer* _server = nullptr;
  bool _bound = false;
  char _ota_pass[16] = {0};
};
