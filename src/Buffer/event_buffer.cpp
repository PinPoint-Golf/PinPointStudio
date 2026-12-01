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

#include "event_buffer.h"

#include <cassert>
#include <stdexcept>
#include <utility>

namespace pinpoint {

namespace {

// The ring backing of a SwingWindow: the library's ring source (which pins every ring registered at the pause and
// owns the resume guard) plus a copy of every registered source's format, taken when this is built.
// ⚠ IT NEVER READS THE BUFFER'S FORMAT TABLE AGAIN (8cd040b5, design note §4.4): a device deselected, reconnected or
// re-registered while the shot is analysed and saved may reuse an id, and the window must still answer the format
// of the source it pinned, not the newcomer's.
class RingSwingSource final : public SwingPayloadSource {
public:
    using Formats = std::array<std::optional<FormatDescriptor>, EventBuffer::MAX_SOURCES>;

    RingSwingSource(std::unique_ptr<const libbuffer::PayloadSource> ring, const Formats& formats)
        : ring_(std::move(ring)), formats_(formats) {}

    SourceRing::ReadHandle payloadOf(SourceId id, uint64_t sequence) const noexcept override {
        return ring_->payloadOf(id, sequence);
    }
    bool validate(SourceId id, const SourceRing::ReadHandle& h) const noexcept override {
        return ring_->validate(id, h);
    }
    const FormatDescriptor& formatOf(SourceId id) const noexcept override {
        static const FormatDescriptor kUnknown{};
        if (id >= formats_.size() || !formats_[id]) return kUnknown;
        return *formats_[id];
    }

private:
    std::unique_ptr<const libbuffer::PayloadSource> ring_;   // pins the rings, owns the resume guard
    Formats                                         formats_; // copied at construction; read-only after
};

} // namespace

SourceId EventBuffer::registerSource(SourceDescriptor desc) {
    // Normalise: expose the registrar's device identifier (serial or opaque id)
    // through FormatDescriptor so window readers (formatOf) can attribute data
    // to a physical device without access to the SourceDescriptor.
    if (desc.format.device_serial.empty())
        desc.format.device_serial = desc.identifier;

    libbuffer::SourceConfig cfg;
    cfg.name                     = desc.name;
    cfg.identifier               = desc.identifier;
    cfg.slot_count               = desc.computeSlotCount();
    cfg.slot_bytes               = desc.computeSlotBytes();
    cfg.expected_interarrival_us = desc.expected_interarrival_us;
    const SourceId id = libbuffer::EventBuffer::registerSource(std::move(cfg));

    // Trap 1: the library returns kInvalidSourceId in the wrong state (asserts off); never index with it.
    if (id == kInvalidSourceId || id >= MAX_SOURCES) return id;
    formats_[id] = std::move(desc.format);
    return id;
}

void EventBuffer::deregisterSource(SourceId id) {
    libbuffer::EventBuffer::deregisterSource(id);
    // Trap 2: ids are reused, so the format goes with the source. An id that was never registered has no entry, so
    // this is the library's no-op for it too. A live window keeps its own copy (RingSwingSource).
    if (id < MAX_SOURCES)
        formats_[id].reset();
}

const FormatDescriptor& EventBuffer::formatOf(SourceId id) const {
    if (id >= MAX_SOURCES || !formats_[id]) throw std::out_of_range("EventBuffer: unknown SourceId");
    return *formats_[id];
}

void EventBuffer::updateSourceFormat(SourceId id, const FormatDescriptor &fmt) {
    if (id >= MAX_SOURCES || !formats_[id]) return;
    FormatDescriptor updated = fmt;
    // registerSource() normalised device_serial (identifier fallback) so
    // window readers can attribute payloads to a physical device. Re-stamps
    // built from frame data carry no serial — preserve the registered one.
    if (updated.device_serial.empty())
        updated.device_serial = formats_[id]->device_serial;
    formats_[id] = std::move(updated);
}

SwingWindow EventBuffer::captureSwingWindow(int64_t t_start_us, int64_t t_end_us) {
    assert(state() == BufferState::Paused && "captureSwingWindow requires Paused state");
    auto entries = snapshot(t_start_us, t_end_us);
    return SwingWindow(makeRingPayloadSource(),   // raises the resume guard
                       std::move(entries), t_start_us, t_end_us);
}

SwingWindow EventBuffer::captureSwingWindow(std::chrono::milliseconds trailing_duration) {
    int64_t end_us   = nowMicros();
    int64_t start_us = end_us - trailing_duration.count() * 1000LL;
    return captureSwingWindow(start_us, end_us);
}

std::unique_ptr<const SwingPayloadSource> EventBuffer::makeRingPayloadSource() {
    // Called immediately after the pause that froze the rings, so the interval
    // in which they are frozen but unguarded is the width of these two calls
    // rather than the width of a deferred gather. makeRingSource() asserts Paused.
    return std::make_unique<RingSwingSource>(makeRingSource(), formats_);
}

} // namespace pinpoint
