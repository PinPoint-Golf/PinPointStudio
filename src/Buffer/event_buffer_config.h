/*
 * Copyright (C) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#pragma once
#include <cstddef>
#include <cstdint>

namespace pinpoint {

struct EventBufferConfig {
    uint32_t reorder_window_us        = 5000;   // 5ms reorder window
    uint32_t watchdog_interval_ms     = 10;
    uint32_t stall_threshold_mult     = 5;
    // Floor on the stall threshold: a source is only flagged stalled after at
    // least this long with no events, regardless of its expected rate. Brief
    // BLE/USB delivery hiccups well under a second are normal and self-heal.
    uint32_t stall_threshold_min_us   = 1000000; // 1 s
    // Must be a power of 2. ⚠ NEVER LESS THAN THE DEVICES' OWN BUFFERS (#396 step 91): every source's ring holds its
    // 5 s window, and a window reads its entries through this index, so an index that laps first loses the start of
    // every lane at once. 65,536 entries (4 MB) hold 5 s of 13,000 events a second: the full rig (1,671 a second, a
    // 591 fps camera, two at 240 fps, three 200 Hz sensors) with two wrist sensors at their 800 Hz ceiling on top
    // (about 3,300) is under a quarter of it. registerSource() warns if the registered rings ever outgrow it.
    uint32_t timeline_index_capacity  = 65536;
    uint32_t merger_spin_iterations   = 64;
    // On macOS/iOS, this is the yield budget per merger iteration rather than
    // a blocking sleep duration. Lower values reduce idle CPU at the cost of
    // slightly higher minimum latency during truly idle periods.
    uint32_t merger_cold_timeout_us   = 500;
    uint32_t pause_drain_timeout_ms   = 20;
    bool     resume_clear_rings       = true;
    bool     cpu_affinity_enabled     = false;
};

} // namespace pinpoint
