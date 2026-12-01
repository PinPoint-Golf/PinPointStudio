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

// event_buffer_format_test — the behaviour Studio's EventBuffer keeps when the buffer itself is libbuffer's
// (docs/design/libbuffer_split_design.md §4.2, §4.4, §6 traps 1 and 2, §7): the format table by SourceId, the serial
// default and its preservation, out_of_range for an unknown id, the invalid-id path, id reuse, and a window's own
// copy of the formats it was built with.

#include "event_buffer.h"
#include "format_descriptor.h"
#include "source_descriptor.h"
#include "swing_window.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <variant>

using namespace pinpoint;
using namespace std::chrono_literals;

namespace {

SourceDescriptor makeImu(const std::string& identifier, uint32_t hz, const std::string& serial = {}) {
    SourceDescriptor d;
    d.name            = "imu-" + identifier;
    d.identifier      = identifier;
    d.window_duration = 1000ms;
    d.expected_interarrival_us = std::chrono::microseconds(1'000'000 / hz);
    ImuFormat f;
    f.device         = DeviceKind::IMU_WitMotion;
    f.sample_rate_hz = hz;
    f.packet_bytes   = 32;
    d.format.device        = DeviceKind::IMU_WitMotion;
    d.format.device_serial = serial;
    d.format.format        = f;
    return d;
}

uint32_t rateOf(const FormatDescriptor& fd) {
    const auto* imf = std::get_if<ImuFormat>(&fd.format);
    return imf ? imf->sample_rate_hz : 0u;
}

EventBufferConfig zeroReorder() {
    EventBufferConfig cfg;
    cfg.reorder_window_us = 0;
    return cfg;
}

void writeTen(EventBuffer& buf, SourceId id, int64_t base, uint8_t mark) {
    for (int i = 0; i < 10; ++i) {
        auto slot = buf.acquireWriteSlot(id);
        ASSERT_TRUE(slot.valid);
        std::memset(slot.data, mark + i, 32);
        *slot.bytes_written = 32;
        *slot.timestamp_us  = base + i * 1'000;
        buf.publish(id, slot.sequence);
    }
}

} // namespace

TEST(EventBufferFormat, SerialDefaultsFromIdentifier) {
    EventBuffer buf;
    const SourceId a = buf.registerSource(makeImu("dev-a", 200));
    const SourceId b = buf.registerSource(makeImu("dev-b", 200, "SERIAL-B"));
    EXPECT_EQ(buf.formatOf(a).device_serial, "dev-a") << "an empty serial takes the identifier";
    EXPECT_EQ(buf.formatOf(b).device_serial, "SERIAL-B") << "a given serial is kept";
    EXPECT_EQ(rateOf(buf.formatOf(a)), 200u);
}

TEST(EventBufferFormat, RingIsSizedFromTheDescriptor) {
    EventBuffer buf;
    const SourceDescriptor d = makeImu("dev-a", 591);
    const SourceId a = buf.registerSource(d);
    EXPECT_EQ(buf.getSlotCount(a),    d.computeSlotCount());
    EXPECT_EQ(buf.getSlotCapacity(a), d.computeSlotBytes());
}

TEST(EventBufferFormat, UpdateKeepsTheRegisteredSerial) {
    EventBuffer buf;
    const SourceId a = buf.registerSource(makeImu("dev-a", 200));

    FormatDescriptor restamp = buf.formatOf(a);
    restamp.device_serial.clear();
    std::get<ImuFormat>(restamp.format).sample_rate_hz = 100;
    buf.updateSourceFormat(a, restamp);
    EXPECT_EQ(buf.formatOf(a).device_serial, "dev-a") << "a re-stamp with no serial keeps the registered one";
    EXPECT_EQ(rateOf(buf.formatOf(a)), 100u);

    restamp.device_serial = "NEW";
    buf.updateSourceFormat(a, restamp);
    EXPECT_EQ(buf.formatOf(a).device_serial, "NEW");
}

TEST(EventBufferFormat, UnknownIdThrowsAndUpdateIsANoOp) {
    EventBuffer buf;
    buf.registerSource(makeImu("dev-a", 200));
    EXPECT_THROW(buf.formatOf(SourceId(5)), std::out_of_range);
    EXPECT_THROW(buf.formatOf(kInvalidSourceId), std::out_of_range);
    EXPECT_THROW(buf.formatOf(SourceId(EventBuffer::MAX_SOURCES)), std::out_of_range);
    EXPECT_NO_THROW(buf.updateSourceFormat(SourceId(5), FormatDescriptor{}));
    EXPECT_NO_THROW(buf.updateSourceFormat(kInvalidSourceId, FormatDescriptor{}));
    EXPECT_THROW(buf.formatOf(SourceId(5)), std::out_of_range) << "an update must not register a format";
}

// Trap 2: ids are reused, so the format goes with the source.
TEST(EventBufferFormat, DeregisterClearsTheFormatAndAReusedIdGetsItsOwn) {
    EventBuffer buf;
    buf.start();   // no sources: Paused
    const SourceId a = buf.registerSource(makeImu("dev-a", 200));
    buf.deregisterSource(a);
    EXPECT_THROW(buf.formatOf(a), std::out_of_range);
    const SourceId c = buf.registerSource(makeImu("dev-c", 50));
    EXPECT_EQ(c, a);
    EXPECT_EQ(rateOf(buf.formatOf(c)), 50u);
    EXPECT_EQ(buf.formatOf(c).device_serial, "dev-c");
    buf.deregisterSource(SourceId(9));          // never registered: a no-op
    buf.deregisterSource(kInvalidSourceId);     // out of range: a no-op
    EXPECT_EQ(rateOf(buf.formatOf(c)), 50u);
    buf.stop();
}

// Trap 1: in the wrong state the library returns kInvalidSourceId (asserts off) or asserts (asserts on); the
// format table is never indexed with it.
TEST(EventBufferFormatDeathTest, RegisterWhileCapturingNeverStoresAFormat) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EventBuffer buf(zeroReorder());
    buf.registerSource(makeImu("dev-a", 200));
    buf.start();
    ASSERT_EQ(buf.state(), BufferState::Capturing);
#ifdef NDEBUG
    EXPECT_EQ(buf.registerSource(makeImu("dev-b", 200)), kInvalidSourceId);
    EXPECT_EQ(buf.activeSourceCount(), 1u);
    EXPECT_THROW(buf.formatOf(SourceId(1)), std::out_of_range);
#else
    EXPECT_DEATH(buf.registerSource(makeImu("dev-b", 200)), "registerSource requires Idle or Paused state");
#endif
    buf.stop();
}

// The format half of the library's DeregisterUnderLiveWindowKeepsItsData (§4.4, 8cd040b5): a device that goes
// mid-shot, its id taken by another, leaves the window answering the pinned source's format; the buffer answers the
// newcomer's.
TEST(EventBufferFormat, LiveWindowKeepsThePinnedFormatWhenTheIdIsReused) {
    EventBuffer buf(zeroReorder());
    buf.start();
    const SourceId a = buf.registerSource(makeImu("dev-a", 200, "SERIAL-A"));
    const SourceId b = buf.registerSource(makeImu("dev-b", 200));
    buf.resume();
    const int64_t base = EventBuffer::nowMicros() - 100'000;
    writeTen(buf, a, base, 0xA0);
    writeTen(buf, b, base + 500, 0xB0);
    std::this_thread::sleep_for(20ms);
    buf.pause();

    {
        auto window = buf.captureSwingWindow(std::chrono::milliseconds(1000));
        ASSERT_EQ(window.entriesFor(a).size(), 10u);

        buf.deregisterSource(a);                                    // the device goes, mid-shot
        const SourceId c = buf.registerSource(makeImu("dev-c", 50)); // another takes its id
        ASSERT_EQ(c, a);

        EXPECT_EQ(rateOf(window.formatOf(a)), 200u) << "the pinned source's, not the newcomer's 50";
        EXPECT_EQ(window.formatOf(a).device_serial, "SERIAL-A");
        EXPECT_EQ(rateOf(buf.formatOf(c)), 50u) << "the buffer answers the newcomer";
        EXPECT_EQ(rateOf(window.formatOf(b)), 200u);

        // An id the window never pinned answers an empty descriptor (it used to terminate the process).
        EXPECT_EQ(window.formatOf(SourceId(12)).device_serial, "");
        EXPECT_FALSE(std::holds_alternative<ImuFormat>(window.formatOf(SourceId(12)).format));

        // A format update after the freeze does not reach the window either.
        FormatDescriptor restamp = buf.formatOf(b);
        std::get<ImuFormat>(restamp.format).sample_rate_hz = 25;
        buf.updateSourceFormat(b, restamp);
        EXPECT_EQ(rateOf(window.formatOf(b)), 200u);
    }
    buf.resume();
    EXPECT_EQ(buf.state(), BufferState::Capturing);
    buf.stop();
}

// The guard goes up at makeRingPayloadSource(), is held through a gather and a moved window, and comes down with the
// last owner; the moved window still answers the formats copied at the pause.
TEST(EventBufferFormat, GuardHeldFromMakeRingPayloadSourceThroughAMovedWindow) {
    EventBuffer buf(zeroReorder());
    buf.start();
    const SourceId a = buf.registerSource(makeImu("dev-a", 200));
    buf.resume();
    const int64_t base = EventBuffer::nowMicros() - 100'000;
    writeTen(buf, a, base, 0x10);
    std::this_thread::sleep_for(20ms);
    buf.pause();

    EXPECT_FALSE(buf.swingWindowLive());
    auto ring = buf.makeRingPayloadSource();
    EXPECT_TRUE(buf.swingWindowLive()) << "the guard is up at the pause, before any window";
    {
        auto entries = buf.snapshot(base - 1, base + 20'000);
        SwingWindow w1(std::move(ring), std::move(entries), base - 1, base + 20'000);
        SwingWindow w2 = std::move(w1);
        EXPECT_TRUE(buf.swingWindowLive()) << "held by the moved window";
        EXPECT_EQ(w2.frameCount(a), 10u);
        EXPECT_EQ(w2.imuSampleCount(a), 10u);
        EXPECT_EQ(rateOf(w2.formatOf(a)), 200u) << "the moved window keeps its formats";
        buf.resume();
        EXPECT_EQ(buf.state(), BufferState::Paused) << "resume refused under the live window";
    }
    EXPECT_FALSE(buf.swingWindowLive());
    buf.resume();
    EXPECT_EQ(buf.state(), BufferState::Capturing);
    buf.stop();
}
