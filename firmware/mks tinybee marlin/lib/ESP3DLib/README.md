# ESP3DLib 1.0.12, patched for this printer

A copy of https://github.com/luc-github/ESP3DLib at commit `bfe08bf28d66d7564850e57ec337da6e73691e3c`
(version 1.0.12, the `master` branch that `ini/features.ini` used to download at every build).
PlatformIO finds it here in `lib/` through Marlin's `#include "esp3dlib.h"`; `features.ini` no longer
downloads it. GPL-3.0, see LICENSE.

Changes against upstream:

- `src/serial2socket.cpp`: the buffer that carries web commands to Marlin is filled by the web server
  task (core 0) while Marlin reads it (core 1), and it had no lock. When both touched it at the same
  moment, Marlin read stale bytes or lost part of a command (seen as `Unknown command: "2M220"` and
  `Unknown command: "27 M114"`). `push()`, `read()`, `peek()`, `available()`, `begin()` and `end()`
  now hold a spinlock.
- `src/serial2socket.h`: that buffer is 1024 bytes instead of 128, so a page can send a few lines at once.
- `src/web_server.cpp`, `src/web_server.h`: `/command` queues all lines of a request or none of them, and
  answers `503 Busy: command buffer full` when they do not fit. Upstream answered `200 Ok` and dropped the
  lines that did not fit, so a jog sent as `G91 / G1 X10 / G90` could stop after its `G91`.
- `src/web_server.cpp`: `/SD/<file>` downloads broke off after a few KB to a few hundred KB, always at a
  multiple of 1200 bytes (one read), with everything before the cut correct. The card shares its SPI bus
  with the display (MKS MINI12864 V3), which Marlin draws from its own task; a redraw during a card read
  made the read fail, and the loop took that for the end of the file. The card list and uploads already
  set `sd_busy_lock`, which makes the display driver leave the bus alone; downloads now set it too.
  `take_card_bus()` sets it and waits 10 ms so that a display transfer already under way can end; the
  card list and uploads use it as well. The display pauses while the card is in use. The display side
  is `Marlin/src/HAL/ESP32/u8g_esp32_spi.cpp`, which now also deselects the display while the lock is set.
- `src/web_server.cpp`, `src/web_server.h`: the download loop called `handle()`, which takes new HTTP
  requests, so after 5 s it ran them inside the download (a card list even remounts the card). It now
  calls `handle_websocket()`, the websocket half of `handle()`; other requests wait until the download
  ends. Each chunk goes to `WiFiClient::write()` until all of it is taken, and the download ends if the
  browser takes nothing for 5 s.
- `src/esp3dlibconfig.h`: `SRCHOME` points from this folder to `Marlin/src` (upstream assumes it sits
  in `.pio/libdeps/<env>/ESP3DLib`).
