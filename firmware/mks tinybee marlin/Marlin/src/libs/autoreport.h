/**
 * Marlin 3D Printer Firmware
 * Copyright (c) 2020 MarlinFirmware [https://github.com/MarlinFirmware/Marlin]
 *
 * Based on Sprinter and grbl.
 * Copyright (c) 2011 Camiel Gubbels / Erik van der Zalm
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
#pragma once

#include "../inc/MarlinConfig.h"

template <typename Helper>
struct AutoReporter {
  millis_t next_report_ms;
  uint8_t report_interval;
  uint16_t report_ms = 0;   // A8 TinyBee: an interval in milliseconds (set_interval_ms), used instead of the seconds when set
  #if HAS_MULTI_SERIAL
    SerialMask report_port_mask;
    AutoReporter() : report_port_mask(SerialMask::All) {}
  #endif

  inline void set_interval(uint8_t seconds, const uint8_t limit=60) {
    report_ms = 0;
    report_interval = _MIN(seconds, limit);
    next_report_ms = millis() + SEC_TO_MS(seconds);
  }

  inline void set_interval_ms(const uint16_t ms) {
    report_ms = ms;
    report_interval = ms ? 1 : 0;
    next_report_ms = millis() + ms;
  }

  inline void tick() {
    if (!report_interval) return;
    const millis_t ms = millis();
    if (ELAPSED(ms, next_report_ms)) {
      next_report_ms = ms + (report_ms ? millis_t(report_ms) : SEC_TO_MS(report_interval));
      PORT_REDIRECT(report_port_mask);
      Helper::report();
      //PORT_RESTORE();
    }
  }
};
