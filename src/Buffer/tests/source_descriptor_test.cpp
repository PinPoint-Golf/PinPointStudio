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

// The slot-size cases that stayed in Studio when the ring went to libbuffer (docs/design/libbuffer_split_design.md
// §7): the ring needs only a count and a size, and SourceDescriptor works them out from the format.

#include "source_descriptor.h"
#include "format_descriptor.h"
#include <gtest/gtest.h>

using namespace pinpoint;

// ============================================================================
// SourceDescriptor sizing helpers
// ============================================================================

TEST(SourceDescriptor, ComputeSlotCountCamera) {
    SourceDescriptor desc;
    CameraFormat cf;
    cf.fps_numerator   = 60;
    cf.fps_denominator = 1;
    cf.max_payload_bytes = 1024;
    FormatDescriptor fd;
    fd.device = DeviceKind::Camera_UVC;
    fd.format = cf;
    desc.format          = fd;
    desc.window_duration = std::chrono::milliseconds(5000);
    // 60fps * 5s = 300 → next pow2 = 512
    EXPECT_EQ(desc.computeSlotCount(), 512u);
}

TEST(SourceDescriptor, ComputeSlotCountIMU) {
    SourceDescriptor desc;
    ImuFormat imu;
    imu.sample_rate_hz = 200;
    imu.packet_bytes   = 20;
    FormatDescriptor fd;
    fd.device = DeviceKind::IMU_WitMotion;
    fd.format = imu;
    desc.format          = fd;
    desc.window_duration = std::chrono::milliseconds(5000);
    // 200 * 5 = 1000 → next pow2 = 1024
    EXPECT_EQ(desc.computeSlotCount(), 1024u);
}

TEST(SourceDescriptor, ComputeSlotBytesIMUAligned) {
    SourceDescriptor desc;
    ImuFormat imu;
    imu.packet_bytes = 13; // not multiple of 8
    FormatDescriptor fd;
    fd.device = DeviceKind::IMU_WitMotion;
    fd.format = imu;
    desc.format = fd;
    // 13 rounded up to 16
    EXPECT_EQ(desc.computeSlotBytes(), 16u);
}

TEST(SourceDescriptor, ComputeSlotBytesCamera) {
    SourceDescriptor desc;
    CameraFormat cf;
    cf.max_payload_bytes = 2073600;
    FormatDescriptor fd;
    fd.device = DeviceKind::Camera_UVC;
    fd.format = cf;
    desc.format = fd;
    EXPECT_EQ(desc.computeSlotBytes(), 2073600u);
}
