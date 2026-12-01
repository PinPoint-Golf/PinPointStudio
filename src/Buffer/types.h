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

// The ids and index entries are the library's (libbuffer, docs/design/libbuffer_split_design.md §4.2); the device and
// pixel-format vocabulary is Studio's and stays here.
#include <libbuffer/types.h>

#include <cstdint>
#include <climits>

namespace pinpoint {

using libbuffer::SourceId;
using libbuffer::kInvalidSourceId;
using libbuffer::IndexEntry;
namespace IndexEntryFlags = libbuffer::IndexEntryFlags;

enum class DeviceKind {
    Camera_UVC,
    Camera_GenICam,
    Camera_AVFoundation,
    Camera_Camera2,
    IMU_WitMotion,
    IMU_Bosch,
    IMU_Custom,
    // ⚠ A separate KIND, not another vendor of the same thing: fusion happens on
    // the device, ONE peripheral presents TWO units (so one device registers two
    // sources), and its accel channel is gravity-removed LINEAR acceleration —
    // ≈0 at rest — rather than a raw accelerometer reading. A consumer that
    // compares this lane's accel against a WitMotion lane's is comparing two
    // different physical quantities.
    IMU_HackMotion,
    Marker_App,      // application-generated marker events (e.g. shot impact)
};

enum class PixelFormat {
    Unknown,
    Mono8, Mono12, Mono12Packed, Mono16,
    BayerRG8, BayerRG12, BayerRG16,
    BayerBG8, BayerGR8, BayerGB8, BayerGB16,
    YUV422, YUYV, UYVY,
    NV12, YUV420P,
    BGR24, RGB24, BGRA32, RGBA32,
    MJPEG, H264_NAL,
};

} // namespace pinpoint
