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

// SensorStreamWriter (#379 step 15; information_model.md FILE-SHOT-01, R-REC-1): the writer of a shot's sensor streams.
// Each Witmotion and HackMotion lane with samples in the frozen window becomes one `streams[]` entry of kind "imu", its
// samples inline (`samples.t_us`, `samples.data`, window-relative) and its device block from the job's facts, frozen at
// the window freeze (SwingExportJob::imuDeviceBySerial, imuAliasBySerial). Every lane with samples is written: nothing
// turns it off, and no other writer's failure can stop it. The Shot's first-document command calls it, through the
// recording repository (RecordingRepository::createFromCapture), never capture. It writes no file: the samples are in
// the document. Pure apart from the window it reads.

#include "../Vocabulary/Recording/swing_export_job.h"   // SwingExportJob

#include <QJsonArray>
#include <QStringList>

namespace pinpoint {

class SwingWindow;

struct SensorStreamWriter {
    // The entries, in the window's source order. `serialsWritten`, when given, gets each entry's source serial.
    static QJsonArray streams(const SwingWindow &window, const SwingExportJob &job, QStringList *serialsWritten = nullptr);
};

} // namespace pinpoint
