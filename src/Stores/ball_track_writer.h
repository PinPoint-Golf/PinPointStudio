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

// BallTrackWriter (#379 step 15; information_model.md FILE-SHOT-01): the writer of a shot's ball tracks — each camera's
// ball detector, as frozen at the window freeze (SwingExportJob::ballStreams) — and of its pose streams (poseStreams:
// none today, no producer; always written). `streams[]` entries, inline; no file. The Shot's
// first-document command calls it, through the recording repository, never capture. Pure.

#include "../Vocabulary/Recording/swing_export_job.h"   // SwingExportJob

#include <QJsonArray>

namespace pinpoint {

struct BallTrackWriter {
    static QJsonArray streams(const SwingExportJob &job);
};

} // namespace pinpoint
