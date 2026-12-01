// MeshNG repeater — CLI: diagnostics.
//
// Verbatim replies / JSON from the shipped image:
//   stats-core     {"battery_mv":%u,"uptime_secs":%u,"errors":%u,"queue_len":%u}
//   stats-radio    {"noise_floor":%d,"last_rssi":%d,"last_snr":%.2f,"tx_air_secs":%u,"rx_air_secs":%u}
//   stats-packets  {"recv":%u,"sent":%u,"flood_tx":%u,"direct_tx":%u,"flood_rx":%u,
//                   "direct_rx":%u,"recv_errors":%u}
//   neighbours     upstream table, or "-none-"
//   heap.lows / wifi.log / wifi.drop   per-run reports
//   wifi.drop      "OK - dropping WiFi in 0.5 s (this reply first), the loop reconnects"

#include "../MyMesh.h"
#include "net.h"
#include "guards.h"
#include "packetlog.h"

static void replyf(char* reply, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(reply, 511, fmt, ap);
  va_end(ap);
}

bool MeshOSMesh::cmdDiagnostics(uint32_t ts, const char* command, char* reply) {
  if (!strcmp(command, "stats-core")) {
    // "errors" is the Dispatcher's ERR_EVENT_* bit mask (upstream StatsFormatHelper
    // passes _err_flags), not the count of failed reads.  Using rxErrors() here made
    // the field climb with every bad CRC while the shipped firmware showed 0.
    replyf(reply, "{\"battery_mv\":%u,\"uptime_secs\":%u,\"errors\":%u,\"queue_len\":%u}",
           (unsigned)board.getBattMilliVolts(), (unsigned)uptimeSecs(),
           (unsigned)errFlagsNow(), (unsigned)_mgr->getOutboundTotal());
    return true;
  }
  if (!strcmp(command, "stats-radio")) {
    replyf(reply, "{\"noise_floor\":%d,\"last_rssi\":%d,\"last_snr\":%.2f,"
                  "\"tx_air_secs\":%u,\"rx_air_secs\":%u}",
           (int)radio_driver.getNoiseFloor(), (int)radio_driver.getLastRSSI(),
           radio_driver.getLastSNR(), (unsigned)(airtime.tx_ms() / 1000),
           (unsigned)(airtime.rx_ms() / 1000));
    return true;
  }
  if (!strcmp(command, "stats-packets")) {
    replyf(reply, "{\"recv\":%u,\"sent\":%u,\"flood_tx\":%u,\"direct_tx\":%u,\"flood_rx\":%u,"
                  "\"direct_rx\":%u,\"recv_errors\":%u}",
           (unsigned)radio_driver.getPacketsRecv(), (unsigned)radio_driver.getPacketsSent(),
           (unsigned)txFlood(), (unsigned)txDirect(),
           (unsigned)rxFlood(), (unsigned)rxDirect(), (unsigned)rxErrors());
    return true;
  }
  if (!strcmp(command, "neighbours") || !strcmp(command, "neighbors")) {
    formatNeighborsReply(reply);
    return true;
  }
  if (!strcmp(command, "heap.lows")) {
    replyf(reply,
           "> internal RAM lows, this run (started by %s):\n"
           "%s: min %lu, free %lu, block %lu, queue %u\n",
           "power on", "now", (unsigned long)ESP.getMinFreeHeap(),
           (unsigned long)ESP.getFreeHeap(),
           (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
           (unsigned)_mgr->getOutboundTotal());
    return true;
  }
  if (!strcmp(command, "wifi.log") || !strcmp(command, "wifi.drop")) {
    const MeshOSWifiStats& st = net().stats();
    if (!strcmp(command, "wifi.drop")) {
      if (!net().wifiUp()) { replyf(reply, "Err - WiFi is not up"); return true; }
      net().dropForTest();
      replyf(reply, "OK - dropping WiFi in 0.5 s (this reply first), the loop reconnects");
      return true;
    }
    replyf(reply,
           "> WiFi, this run:\n%s up %lu, drops %lu, failed attempts while down %lu, "
           "longest down %lus, last %s\n",
           net().wifiUp() ? "up," : "DOWN NOW,", (unsigned long)st.ups,
           (unsigned long)st.drops, (unsigned long)st.fails,
           (unsigned long)st.longest_down_s, st.last_reason);
    return true;
  }
  if (!strcmp(command, "clear stats")) {
    clearStats();
    replyf(reply, "(OK - stats reset)");
    return true;
  }
  return false;
}
