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

// BallTrackWriter (#379 step 15): the shot's ball tracks (each camera's ball detector, frozen at the window freeze) and
// its pose streams (none today: no producer) as `streams[]` entries. Moved out of the video writer word for word: the
// detector's track is kept whatever the video encode did.

#include "ball_track_writer.h"

#include <QJsonArray>
#include <QJsonObject>

#include "capture_stream_json.h"   // streamTimestampsJson

namespace pinpoint {

QJsonArray BallTrackWriter::streams(const SwingExportJob &job)
{
    QJsonArray streams;
    // ── Pose streams ────────────────────────────────────────────────────────
    // Serialise pre-computed 2D pose IF the job carries any. The exporter never
    // runs pose estimation itself — `poseStreams` is populated upstream (by a
    // future pose producer) and is empty today, so this normally writes nothing.
    {   // always (#379 step 15: the "Save pose keypoints" setting is removed; nothing turns a kind of data off)
        constexpr int kKpStride = 51;   // 17 COCO keypoints × (y, x, score)
        for (const SwingPoseStream& p : job.poseStreams) {
            if (p.tUs.empty())
                continue;
            QJsonArray data;
            for (size_t f = 0; f < p.tUs.size(); ++f) {
                QJsonArray frame;
                const size_t base = f * static_cast<size_t>(kKpStride);
                for (int k = 0; k < kKpStride && base + k < p.keypoints.size(); ++k)
                    frame.append(p.keypoints[base + k]);
                data.append(frame);
            }
            QJsonObject s;
            s[QStringLiteral("kind")]   = QStringLiteral("pose");
            s[QStringLiteral("alias")]  = p.alias;
            s[QStringLiteral("schema")] = QStringLiteral("pose_movenet_v1");
            s[QStringLiteral("source")] = QJsonObject{{QStringLiteral("serial"), p.serial}};
            s[QStringLiteral("layout")] = QStringLiteral("coco17:y,x,score");
            s[QStringLiteral("frames")] = QJsonObject{
                {QStringLiteral("count"), static_cast<qint64>(p.tUs.size())},
                {QStringLiteral("t_us"),  streamTimestampsJson(p.tUs)},
                {QStringLiteral("data"),  data},
            };
            streams.append(s);
        }
    }

    // ── Ball stream(s) (v3.4 design §9.7) ──────────────────────────────────
    // Additive — readers ignore unknown "kind" values by contract, same as
    // the pose stream above. Empty when ball detection was off/unenabled for
    // every exported camera.
    {
        constexpr int kBallStride = 5;   // found, x, y, r, conf
        for (const SwingBallStream& b : job.ballStreams) {
            if (b.tUs.empty())
                continue;
            QJsonArray data;
            for (size_t f = 0; f < b.tUs.size(); ++f) {
                QJsonArray frame;
                const size_t base = f * static_cast<size_t>(kBallStride);
                for (int k = 0; k < kBallStride && base + k < b.data.size(); ++k)
                    frame.append(b.data[base + k]);
                data.append(frame);
            }
            QJsonObject s;
            s[QStringLiteral("kind")]   = QStringLiteral("ball");
            s[QStringLiteral("alias")]  = b.alias;
            s[QStringLiteral("schema")] = QStringLiteral("ball_v2");
            s[QStringLiteral("source")] = QJsonObject{{QStringLiteral("serial"), b.serial}};
            s[QStringLiteral("layout")] = QStringLiteral("found,x,y,r,conf");
            s[QStringLiteral("frames")] = QJsonObject{
                {QStringLiteral("count"), static_cast<qint64>(b.tUs.size())},
                {QStringLiteral("t_us"),  streamTimestampsJson(b.tUs)},
                {QStringLiteral("data"),  data},
            };
            if (b.launchTUs >= 0) {
                s[QStringLiteral("launch")] = QJsonObject{
                    {QStringLiteral("t_us"), static_cast<qint64>(b.launchTUs)},
                    {QStringLiteral("x"),    b.launchX},
                    {QStringLiteral("y"),    b.launchY},
                };
            }
            streams.append(s);
        }
    }
    return streams;
}

} // namespace pinpoint
