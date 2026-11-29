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

#include "capture_writers.h"

#include "ball_track_writer.h"
#include "recording_header.h"
#include "sensor_stream_writer.h"
#include "swing_window.h"

namespace pinpoint {

CaptureWriters liveCaptureWriters()
{
    CaptureWriters w;
    w.video   = [](const SwingWindow &window, const SwingExportJob &job) { return SwingVideoWriter::run(window, job); };
    w.sensors = [](const SwingWindow &window, const SwingExportJob &job, QStringList *serials) {
        return SensorStreamWriter::streams(window, job, serials);
    };
    return w;
}

QJsonObject captureManifest(const SwingWindow &window, const SwingExportJob &job, const SwingExportResult &video)
{
    CaptureStreams in;
    in.video          = video.videoStreams;
    in.camerasWritten = video.camerasWritten;
    if (!video.thumbnailPath.isEmpty()) {
        in.thumbnailFile = QStringLiteral("thumb.jpg");
        in.thumbnailTUs  = video.thumbnailTUs;
    }
    in.sensors    = SensorStreamWriter::streams(window, job, &in.sensorSerials);
    in.ballTracks = BallTrackWriter::streams(job);
    const int64_t t0 = window.startTimestampUs();
    return captureHeaderJson(job, t0, window.endTimestampUs() - t0, in);
}

} // namespace pinpoint
