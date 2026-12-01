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

#include "source_descriptor.h"

#include <cmath>
#include <cstddef>
#include <type_traits>
#include <variant>

namespace pinpoint {

// The ring needs only a slot count and a slot size; these work them out from the format, which is Studio's
// (moved from source_ring.cpp when the ring went to libbuffer: docs/design/libbuffer_split_design.md §3, §4.1).

size_t SourceDescriptor::computeSlotBytes() const {
    return std::visit([](const auto& f) -> size_t {
        using T = std::decay_t<decltype(f)>;
        if constexpr (std::is_same_v<T, CameraFormat>) {
            return f.max_payload_bytes;
        } else {
            // Align up to next multiple of 8.
            size_t b = f.packet_bytes;
            return (b + 7u) & ~7u;
        }
    }, format.format);
}

size_t SourceDescriptor::computeSlotCount() const {
    double rate = std::visit([](const auto& f) -> double {
        using T = std::decay_t<decltype(f)>;
        if constexpr (std::is_same_v<T, CameraFormat>) {
            if (f.fps_denominator == 0) return 0.0;
            return static_cast<double>(f.fps_numerator) / f.fps_denominator;
        } else {
            return static_cast<double>(f.sample_rate_hz);
        }
    }, format.format);

    double window_s = window_duration.count() / 1000.0;
    size_t n = static_cast<size_t>(std::ceil(rate * window_s));
    if (n == 0) n = 1;

    // Round up to next power of 2.
    --n;
    n |= n >> 1;
    n |= n >> 2;
    n |= n >> 4;
    n |= n >> 8;
    n |= n >> 16;
    n |= n >> 32;
    return n + 1;
}

} // namespace pinpoint
