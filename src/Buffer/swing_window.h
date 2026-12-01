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

#include "types.h"
#include "source_ring.h"
#include "format_descriptor.h"
#include "swing_payload_source.h"

#include <libbuffer/capture_window.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace pinpoint {

// Frozen, bounded view of a time range, served by a pluggable SwingPayloadSource. Backed either by a paused
// EventBuffer's ring (live capture/export — the ring backing pins the rings and holds off resume() until the window
// goes) or by a disk streamer (offline re-analysis). The window owns its source for its whole lifetime.
//
// The window itself is the library's CaptureWindow (libbuffer/capture_window.h: entries(), entriesFor(),
// entryCount(), payloadOf() with its per-source fetch lock, validate(), bracket()). This layer adds what needs the
// formats and the IMU sample layout (docs/design/libbuffer_split_design.md §4.2).
class SwingWindow : public libbuffer::CaptureWindow {
public:
    // Construct from a payload source + the frozen index slice. Public so both the
    // live factory (EventBuffer::captureSwingWindow) and the offline loader
    // (SwingDiskLoader) can build one; each supplies the matching backing.
    SwingWindow(std::unique_ptr<const SwingPayloadSource> source,
                std::vector<IndexEntry> entries,
                int64_t start_us,
                int64_t end_us);

    SwingWindow(const SwingWindow&)            = delete;
    SwingWindow& operator=(const SwingWindow&) = delete;

    // ⚠ formats_ points at the source the base owns, which lives on the heap, so it survives a move; the move
    // operations carry it (trap 4 of the design note).
    SwingWindow(SwingWindow&&) noexcept;
    SwingWindow& operator=(SwingWindow&&) noexcept;

    ~SwingWindow() override;

    // Both count a source's entries in this window (CaptureWindow::entryCount).
    size_t frameCount(SourceId camera_id) const noexcept;
    size_t imuSampleCount(SourceId imu_id) const noexcept;

    const FormatDescriptor& formatOf(SourceId id) const noexcept;

    // Interpolate between the two nearest ImuSample records for imu_id at target_us
    // (the pair CaptureWindow::bracket() finds: the FIRST of any entries sharing a timestamp).
    // Lerps accel/gyro linearly; slerps the quaternion along the shortest arc.
    // out_bytes must equal sizeof(ImuSample). Returns false if data is insufficient.
    bool interpolateImu(SourceId imu_id, int64_t target_us,
                        std::byte* out, size_t out_bytes) const noexcept;

private:
    SwingWindow(const SwingPayloadSource* formats,
                std::unique_ptr<const SwingPayloadSource>&& source,
                std::vector<IndexEntry> entries,
                int64_t start_us,
                int64_t end_us);

    const SwingPayloadSource* formats_ = nullptr;   // the object the base owns
};

} // namespace pinpoint
