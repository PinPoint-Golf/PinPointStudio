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

// THE CAPTURE WRITERS (#379 step 15; information_model.md R-REC-1, FILE-SHOT-01, 03 to 05): the writers that read the
// frozen window, handed to the recording repository by the composition root. The repository (pp_stores) links no
// Buffer and no encoder, so it calls them through these hooks:
//   video    SwingVideoWriter::run: the cameras' video, sidecars and thumbnail, into the job's folder
//   sensors  SensorStreamWriter::streams: every sensor lane with samples, as `streams[]` entries
// liveCaptureWriters() is the app's pair (capture_writers.cpp, built where the video writer is). captureManifest() is the
// captured shot's first document header from a window, as the repository writes it (for the tools and the tests).

#include "swing_video_writer.h"   // SwingExportJob, SwingExportResult

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <functional>

namespace pinpoint {

class SwingWindow;

struct CaptureWriters {
    std::function<SwingExportResult(const SwingWindow &, const SwingExportJob &)>          video;
    std::function<QJsonArray(const SwingWindow &, const SwingExportJob &, QStringList *)> sensors;
};

CaptureWriters liveCaptureWriters();

// The first document's header (no analysis) of a captured shot, from the window, the job and what the video writer
// wrote: the sensor streams and the ball tracks are written here, each by its own writer (captureHeaderJson).
QJsonObject captureManifest(const SwingWindow &window, const SwingExportJob &job, const SwingExportResult &video);

} // namespace pinpoint
