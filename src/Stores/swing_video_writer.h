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

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The job every writer reads (SwingExportJob, SwingExportCamera and the stream structs): a pure value header of its own,
// so capture builds it without naming this writer.
#include "../Vocabulary/Recording/swing_export_job.h"

namespace pinpoint {

class SwingWindow;

// What the video writer wrote. Each camera with frames is written on its own: one that fails is named in `error`, and
// the others are still written.
struct SwingExportResult {
    bool                  ok = false;        // every camera with frames was written
    QString               swingDir;
    QString               error;             // the cameras that were not, and why
    QString               thumbnailPath;     // absolute path to thumb.jpg; empty if none written
    int64_t               thumbnailTUs = -1; // its instant, window-relative; -1: none
    QJsonArray            videoStreams;      // each written camera's `streams[]` entry
    QList<rig::DeviceKey> camerasWritten;    // …and its rig key, in the same order
};

// Stateless worker entry point.  Runs on a worker thread; the window must stay
// alive (buffer Paused) until this returns — enforced by CameraManager's
// resume gating.  Peak extra memory is one BGR scratch frame plus the
// encoder's single YUV frame; payloads are read zero-copy from the window.
// SwingVideoWriter (#379 step 15: the video half of what was SwingExporter): the cameras' video (FILE-SHOT-03), their
// raw-frame and ball-baseline sidecars (FILE-SHOT-04) and the thumbnail (FILE-SHOT-05), into the shot's folder, and
// each written camera's `streams[]` entry. VIDEO ONLY: the sensor streams are SensorStreamWriter's and the ball tracks
// BallTrackWriter's, and the document (its header and `rig` block from every entry written) is the Shot's first-document
// command's, through the recording repository. The Shot's media command calls it through the repository
// (RecordingRepository::writeMedia), never capture.
class IVideoEncoder;

class SwingVideoWriter {
public:
    static SwingExportResult run(const SwingWindow& window, const SwingExportJob& job);
    // The same, with test hooks: the encoders made by `makeEncoder` (run() above: makeVideoEncoder, video_encoder.h),
    // for an encoder that fails or throws as a real one can; and `afterCamera`, told each camera's alias once that camera
    // is done, outside its own catch, for a throw between cameras.
    using EncoderFactory = std::function<std::unique_ptr<IVideoEncoder>(const std::string& codec)>;
    struct Hooks {
        EncoderFactory                              makeEncoder;
        std::function<void(const QString& alias)>  afterCamera;
    };
    static SwingExportResult run(const SwingWindow& window, const SwingExportJob& job, const Hooks& hooks);

    // A camera whose video failed, kept: its `videoFailed` entry (swing_json_schema.md), with its frames as a raw sidecar
    // in the job's folder. `rawFile` and `rawTUs` are what this run already kept of it, both or neither: a raw sidecar
    // it committed, and that sidecar's frame times. run() makes every failed camera's entry through it; the tests call it.
    static QJsonObject keptFailedCamera(const SwingWindow& window, const SwingExportJob& job, const SwingExportCamera& cam,
                                        const QString& reason, const QString& rawFile = {},
                                        const std::vector<int64_t>& rawTUs = {});
};

} // namespace pinpoint
