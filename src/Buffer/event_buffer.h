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

// Studio's EventBuffer: libbuffer's, plus the format table the library does not hold
// (docs/design/libbuffer_split_design.md §4.2, §4.3, §4.4). Everything about the rings, the merger, the lifecycle,
// subscriptions, the watchdog and diagnostics is the library's (libbuffer/event_buffer.h), inherited unchanged.

#include "types.h"
#include "format_descriptor.h"
#include "source_descriptor.h"
#include "source_ring.h"
#include "swing_payload_source.h"
#include "swing_window.h"

#include <libbuffer/event_buffer.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

namespace pinpoint {

using libbuffer::BufferState;
using libbuffer::LogSeverity;
using libbuffer::LogCallback;
using libbuffer::EventBufferConfig;

class EventBuffer : public libbuffer::EventBuffer {
public:
    using libbuffer::EventBuffer::EventBuffer;

    // --- Registration (hides the library's SourceConfig overloads) ---
    // Callable while Idle or Paused. Defaults the format's device_serial from the
    // descriptor's identifier, sizes the ring from the format, registers it, and
    // keeps the format by id. Returns kInvalidSourceId in the wrong state (asserts
    // off); throws std::runtime_error past MAX_SOURCES.
    SourceId registerSource(SourceDescriptor desc);

    // Deregister a source and release the buffer's hold on its ring. ONLY callable
    // while Paused. Clears the source's format, so a source that later reuses the
    // id never inherits it.
    // ⚠ A LIVE SWING WINDOW KEEPS ITS DATA: the window's ring backing pinned every ring
    // registered at the pause, with a copy of its format, so the ring's memory is
    // freed only when the last window holding it is destroyed. A source registered
    // afterwards may reuse the id: the window still reads its own pinned ring and
    // answers its own copy of the format under it, never the new one's.
    void deregisterSource(SourceId id);

    // The registered format. Throws std::out_of_range for an unknown id.
    const FormatDescriptor& formatOf(SourceId id) const;

    // Update the format metadata for an already-registered source. A no-op for an
    // unknown id; keeps the registered device_serial when the new one is empty.
    // Safe to call in any state — touches only the descriptor, not ring memory.
    void updateSourceFormat(SourceId id, const FormatDescriptor &fmt);

    // True while a SwingWindow captured from this buffer (or a ring backing from
    // makeRingPayloadSource()) is live anywhere in the app. Resume/deregister gating
    // in the GUI layer keys off this — window ownership lives in ShotProcessor, not
    // CameraManager.
    bool swingWindowLive() const noexcept { return windowLive(); }

    // SwingWindow — only callable in Paused state (asserts otherwise). Snapshots the
    // index, then builds the ring backing (which raises the resume guard).
    SwingWindow captureSwingWindow(int64_t t_start_us, int64_t t_end_us);
    SwingWindow captureSwingWindow(std::chrono::milliseconds trailing_duration);

    // Build the ring backing on its own, WITHOUT constructing a window —
    // deferred_sources_design.md §3.2/§3.5. For a capture that must wait for a
    // deferred source to report before the window can be built.
    //
    // ⚠ THE RESUME GUARD GOES UP THE MOMENT THIS RETURNS, and that is the whole
    // reason it exists (libbuffer's makeRingSource() raises it). Splitting the freeze
    // from the construction otherwise opens a gap where the rings are frozen but the
    // guard is not set — and `resume_clear_rings` is true, so a resume landing in
    // that gap CLEARS THE RINGS WE ARE ABOUT TO SNAPSHOT: silent, total data loss.
    //
    // So: call this at PAUSE, hold the returned source across the gather, and move
    // it into the composite when the window is finally constructed. The guard is
    // released when the window (and hence the source) is destroyed.
    //
    // The formats are copied here, by id, straight after the library's backing has
    // pinned the rings, and the backing never reads this buffer's table again (§4.4).
    std::unique_ptr<const SwingPayloadSource> makeRingPayloadSource();

private:
    // By SourceId (the slot index). Engaged exactly for the registered sources.
    std::array<std::optional<FormatDescriptor>, MAX_SOURCES> formats_;
};

} // namespace pinpoint
