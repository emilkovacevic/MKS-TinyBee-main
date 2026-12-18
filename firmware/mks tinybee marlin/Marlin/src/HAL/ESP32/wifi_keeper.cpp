/**
 * Marlin 3D Printer Firmware
 * Copyright (c) 2020 MarlinFirmware [https://github.com/MarlinFirmware/Marlin]
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 */

/**
 * Keep the printer on the house WiFi when ESP3DLib runs in station mode.
 *
 * ESP3DLib joins the configured network once, at boot, and falls back to its own access point when that
 * fails within about 20 s. It never tries again, so:
 *  - after the router's WiFi restarts, the printer stays off the network;
 *  - after a power cut the router usually boots slower than the printer, which then stays on its fallback
 *    access point;
 *  - once the link stayed associated but passed no traffic at all (not even ping) until a power cycle.
 *
 * A low-priority task on the WiFi core handles those cases without touching the printing loop:
 *  - station mode, link down: ask the WiFi driver to reconnect, every minute;
 *  - station mode, link up but the router not answering 3 checks in a row: drop the link and reconnect;
 *  - station mode, still off the network after 10 minutes: restart the board, only while the printer is idle;
 *  - fallback access point while station mode is configured: every 4 minutes, if nobody is connected to the
 *    access point and the printer is idle, scan for the house network and restart the board once it is in range.
 *
 * "Idle" = no print running or paused, no SD file open, no moves queued, all heaters off.
 */
#ifdef ARDUINO_ARCH_ESP32

#include "../../inc/MarlinConfig.h"

#if ENABLED(ESP3D_WIFISUPPORT)

#include "../../MarlinCore.h"
#include "../../module/planner.h"
#include "../../module/temperature.h"
#if ENABLED(SDSUPPORT)
  #include "../../sd/cardreader.h"
#endif

#include <WiFi.h>
#include <Preferences.h>
#include <errno.h>
// Last: lwIP's socket header defines macros such as close() and connect() that would clash with Marlin headers
#include <lwip/sockets.h>

// ESP3DLib's stored settings (esp3dlibconfig.h: NAMESPACE, ESP_RADIO_MODE, STA_SSID_ENTRY, ESP_WIFI_STA)
#define WK_NAMESPACE     "MARLIN"
#define WK_RADIO_MODE    "WIFI_MODE"
#define WK_STA_SSID      "STA_SSID"
#define WK_MODE_STATION  1

#define WK_CHECK_MS        60000UL          // one check per minute
#define WK_GATEWAY_FAILS   3                // router silent this many checks in a row: reconnect
#define WK_RESTART_AFTER   (10UL * 60000UL) // off the network this long (and idle): restart the board
#define WK_AP_SCAN_EVERY   4                // checks between scans for the house network while on the fallback AP

static bool printer_idle() {
  if (printingIsActive() || printingIsPaused()) return false;
  #if ENABLED(SDSUPPORT)
    if (card.isFileOpen()) return false;
  #endif
  if (planner.has_blocks_queued()) return false;
  for (uint8_t e = 0; e < HOTENDS; e++) if (thermalManager.degTargetHotend(e) > 0) return false;
  #if HAS_HEATED_BED
    if (thermalManager.degTargetBed() > 0) return false;
  #endif
  return true;
}

static String stored_ssid(bool &station_mode) {
  Preferences prefs;
  prefs.begin(WK_NAMESPACE, true);
  station_mode = prefs.getChar(WK_RADIO_MODE, 0) == WK_MODE_STATION;
  String ssid = prefs.getString(WK_STA_SSID, "");
  prefs.end();
  return ssid;
}

// TCP connect to the router's port 80; an answer of any kind (accepted or refused) proves the link works.
static bool gateway_answers() {
  const IPAddress gw = WiFi.gatewayIP();
  if (uint32_t(gw) == 0) return false;
  const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s < 0) return true;  // no socket to test with: don't act on it
  fcntl(s, F_SETFL, O_NONBLOCK);
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(80);
  a.sin_addr.s_addr = uint32_t(gw);
  bool ok = connect(s, (sockaddr *)&a, sizeof(a)) == 0;
  if (!ok && errno == ECONNREFUSED) ok = true;
  else if (!ok && errno == EINPROGRESS) {
    fd_set w; FD_ZERO(&w); FD_SET(s, &w);
    timeval tv = { 3, 0 };
    if (select(s + 1, nullptr, &w, nullptr, &tv) > 0) {
      int err = 0; socklen_t len = sizeof(err);
      getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len);
      ok = (err == 0 || err == ECONNREFUSED);
    }
  }
  close(s);
  return ok;
}

static bool house_network_in_range(const String &ssid) {
  const int16_t n = WiFi.scanNetworks();  // switches the STA side on for the scan
  bool found = false;
  for (int16_t i = 0; i < n && !found; i++) found = (WiFi.SSID(i) == ssid);
  WiFi.scanDelete();
  WiFi.enableSTA(false);                  // back to access point only
  return found;
}

static void wifi_keeper_task(void *) {
  uint8_t gateway_fails = 0, ap_checks = 0;
  uint32_t down_since = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(WK_CHECK_MS));
    bool station_mode;
    const String ssid = stored_ssid(station_mode);
    if (!station_mode || ssid.length() == 0) continue;  // the printer is meant to run its own access point

    const wifi_mode_t mode = WiFi.getMode();
    if (mode == WIFI_MODE_STA) {
      ap_checks = 0;
      if (WiFi.status() != WL_CONNECTED) {
        if (!down_since) down_since = millis();
        WiFi.reconnect();
      }
      else if (gateway_answers()) {
        gateway_fails = 0;
        down_since = 0;
      }
      else if (++gateway_fails >= WK_GATEWAY_FAILS) {
        gateway_fails = 0;
        if (!down_since) down_since = millis();
        WiFi.disconnect();
        vTaskDelay(pdMS_TO_TICKS(1000));
        WiFi.reconnect();
      }
      if (down_since && millis() - down_since > WK_RESTART_AFTER && printer_idle()) ESP.restart();
    }
    else if (mode == WIFI_MODE_AP) {
      // On ESP3DLib's fallback access point although station mode is configured
      if (++ap_checks >= WK_AP_SCAN_EVERY) {
        ap_checks = 0;
        if (WiFi.softAPgetStationNum() == 0 && printer_idle() && house_network_in_range(ssid)) ESP.restart();
      }
    }
  }
}

void wifi_keeper_start() {
  xTaskCreatePinnedToCore(wifi_keeper_task, "wifi_keeper", 6144, nullptr, 1, nullptr, 0);
}

#endif // ESP3D_WIFISUPPORT
#endif // ARDUINO_ARCH_ESP32
