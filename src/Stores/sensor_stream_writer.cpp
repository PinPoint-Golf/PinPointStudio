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

// SensorStreamWriter (#379 step 15): the shot's sensor streams — every Witmotion and HackMotion lane in the frozen window
// with samples — as `streams[]` entries, their samples inline and their device block (role, A/M, calibration
// provenance, HackMotion's history and clock fit). Moved out of the video writer word for word (it was its IMU half): a
// sensor's data is written by the sensor writer alone, so a camera that fails, or no camera at all, never loses it.
// Nothing turns it off (the owner, 29 Nov 2026: "there is no reason to ever discard data or ignore it").

#include "sensor_stream_writer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <variant>

#include <QJsonArray>
#include <QJsonObject>

#include "capture_stream_json.h"   // streamTimestampsJson
#include "format_descriptor.h"
#include "imu_sample.h"
#include "swing_window.h"
#include "../Core/pp_debug.h"

namespace pinpoint {

QJsonArray SensorStreamWriter::streams(const SwingWindow &window, const SwingExportJob &job, QStringList *serialsWritten)
{
    const int64_t t0 = window.startTimestampUs();
    QJsonArray streams;
    // Discover IMU sources from the window itself (distinct source ids with
    // an ImuFormat descriptor) — the job only carries alias lookups.
    std::vector<SourceId> imuIds;
    for (const IndexEntry& e : window.entries()) {
        if (std::find(imuIds.begin(), imuIds.end(), e.source_id) != imuIds.end())
            continue;
        if (std::holds_alternative<ImuFormat>(window.formatOf(e.source_id).format))
            imuIds.push_back(e.source_id);
    }

    for (SourceId sid : imuIds) {
        const FormatDescriptor& fd = window.formatOf(sid);
        const QString serial = QString::fromStdString(fd.device_serial);
        const QString alias  = job.imuAliasBySerial.value(serial, serial);
        // HackMotion lanes need honest units/instrument tagging below — the
        // accel channel is a different physical quantity from a Witmotion
        // lane's and nothing downstream may compare or pool the two. Every
        // use of this pointer is inside a branch that runs ONLY for this
        // device kind, so a Witmotion export is byte-identical to before.
        const ImuFormat* imf = std::get_if<ImuFormat>(&fd.format);
        const bool isHackMotion = imf && imf->device == DeviceKind::IMU_HackMotion;

        std::vector<int64_t> tUs;
        std::vector<std::array<float, 10>> rows;   // accel3, gyro3, quat4(wxyz)
        for (const IndexEntry& e : window.entriesFor(sid)) {
            const SourceRing::ReadHandle handle = window.payloadOf(e);
            if (!handle.data || handle.bytes < sizeof(ImuSample))
                continue;
            ImuSample sample;                                    // alignment-safe
            std::memcpy(&sample, handle.data, sizeof(ImuSample));
            rows.push_back({sample.accel_x, sample.accel_y, sample.accel_z,
                            sample.gyro_x,  sample.gyro_y,  sample.gyro_z,
                            sample.quat_w,  sample.quat_x,
                            sample.quat_y,  sample.quat_z});
            tUs.push_back(e.timestamp_us - t0);
        }
        if (tUs.empty())
            continue;

        QJsonObject s;
        s[QStringLiteral("kind")]   = QStringLiteral("imu");
        s[QStringLiteral("alias")]  = alias;
        // "imu_sample_v2" names the 40-byte record LAYOUT (imu_sample.h),
        // which a HackMotion lane shares byte-for-byte with a Witmotion
        // one — do not invent a second schema string for it. The semantic
        // difference (units, world->body quat) travels in "instrument"
        // and "units" below instead.
        s[QStringLiteral("schema")] = QStringLiteral("imu_sample_v2");
        s[QStringLiteral("source")] = QJsonObject{{QStringLiteral("serial"), serial}};
        // Device configuration at capture time (additive) — outputRateHz
        // replaces SwingLab's hardcoded 200 Hz assumption.
        // WHAT IS NOT KNOWN IS SAID (#379 step 15; the owner, 29 Nov 2026): a lane its samples are kept for, whose device
        // was not listed at the freeze, says so instead of losing its device block silently; a lane recorded but bound
        // to no segment says why. Keys on this entry only: never analysis.bindings, an analysis input.
        if (!job.imuDeviceBySerial.contains(serial))
            s[QStringLiteral("deviceUnknown")] =
                QStringLiteral("no device facts at the freeze: no listed device registered serial %1").arg(serial);
        if (const auto u = job.imuUnboundBySerial.constFind(serial); u != job.imuUnboundBySerial.constEnd())
            s[QStringLiteral("unbound")] = u.value();
        if (job.imuDeviceBySerial.contains(serial)) {
            const SwingImuDeviceInfo& dev = job.imuDeviceBySerial[serial];
            QJsonObject deviceObj{
                {QStringLiteral("outputRateHz"),      dev.outputRateHz},
                {QStringLiteral("fusionMode"),        dev.fusionMode},
                {QStringLiteral("orientationFilter"), dev.orientationFilter},
                {QStringLiteral("role"),              dev.role},
                {QStringLiteral("roleName"),          dev.roleName},
            };
            // ⚠ Legacy: placement is role-keyed now and the capture path no longer
            // fills placementSlot, so new swings omit the key rather than carry "".
            // Readers (swing_data_source's Slot row) already treat it as optional.
            if (!dev.placementSlot.isEmpty())
                deviceObj[QStringLiteral("placementSlot")] = dev.placementSlot;
            // A/M calibration snapshot — present for every capture so an
            // analysis-skipped corpus swing remains re-analysable. Same
            // [scalar,x,y,z] quaternion order as analysis.bindings.
            if (dev.hasCalibration) {
                auto quatJson = [](const QQuaternion& q) {
                    return QJsonArray{ q.scalar(), q.x(), q.y(), q.z() };
                };
                deviceObj[QStringLiteral("alignA")]               = quatJson(dev.alignA);
                deviceObj[QStringLiteral("mountM")]               = quatJson(dev.mountM);
                deviceObj[QStringLiteral("calibrated")]           = dev.calibrated;
                deviceObj[QStringLiteral("anatCalibrated")]       = dev.anatCalibrated;
                deviceObj[QStringLiteral("mountDeviationDeg")]    = dev.mountDeviationDeg;
                deviceObj[QStringLiteral("mountGravityErrorDeg")] = dev.mountGravityErrorDeg;
                deviceObj[QStringLiteral("calibAgeSec")]          = dev.calibAgeSec;
                if (!dev.calibratedAtUtc.isEmpty())
                    deviceObj[QStringLiteral("calibratedAt")]     = dev.calibratedAtUtc;
                // The trunk stand-tall solve, when it set A/M (trunk design §6.8) — the
                // same two keys as analysis.bindings[], absent otherwise.
                writeTrunkCalibProvenance(deviceObj, dev.trunkCalib);
            }
            // HackMotion only: the two units' blocks are NOT paired as
            // simultaneous (see SwingImuDeviceInfo::skewUs) — recorded
            // rather than silently applied because whether it is real
            // sampling skew or arbitrary counter phase is unresolved.
            // isHackMotion gates this so a Witmotion export — whose
            // skewUs is always the untouched 0.0 default — cannot gain
            // this key by a future accident elsewhere.
            if (isHackMotion && dev.skewUs != 0.0 && std::isfinite(dev.skewUs))
                deviceObj[QStringLiteral("skewUs")] = dev.skewUs;

            // ── Capture provenance (Phase B′) ────────────────────────────
            // ⚠ EVERY KEY HERE IS OMITTED WHEN NOT MEASURED rather than written
            // as a zero or a -1. "calibrationState": 0 would be read as a value
            // by anything scanning the corpus, and a missing key is the only
            // form that cannot be mistaken for a measurement. That matters most
            // for the counts: an absent "pinnedSamples" means nobody looked,
            // while 0 is a positive claim that nothing clipped.
            if (isHackMotion) {
                if (dev.hmCalibrationStateAtStart >= 0) {
                    deviceObj[QStringLiteral("calibrationStateAtStart")] =
                        dev.hmCalibrationStateAtStart;
                    deviceObj[QStringLiteral("calibrationStateAtEnd")] =
                        dev.hmCalibrationStateAtEnd;
                    // Only written when true: a false here would be one more
                    // key on every export saying nothing happened.
                    if (dev.hmCalibrationSpansTransition)
                        deviceObj[QStringLiteral("calibrationSpansTransition")] = true;
                }
                if (dev.hmConfigBits >= 0)
                    deviceObj[QStringLiteral("configBits")] = dev.hmConfigBits;
                // ⚠ Gated on the calibration state having been measured, because
                // that is the flag that says a sample was seen at all. Writing
                // "pinnedSamples": 0 for a device that never streamed would be a
                // clean bill of health issued over no evidence.
                if (dev.hmCalibrationStateAtStart >= 0 || dev.hmConfigBits >= 0) {
                    deviceObj[QStringLiteral("pinnedSamples")]   = dev.hmPinnedSamples;
                    deviceObj[QStringLiteral("quatNormSuspect")] = dev.hmQuatNormSuspect;
                }
                // Both are faults rather than measurements, so they appear only
                // when non-zero — and when they do, they change what the counts
                // above mean.
                if (dev.hmProvenanceDropped > 0)
                    deviceObj[QStringLiteral("provenanceDropped")] = dev.hmProvenanceDropped;
                if (dev.hmNoFitSkippedSession > 0)
                    deviceObj[QStringLiteral("noFitSkippedSession")] = dev.hmNoFitSkippedSession;

                // ── Deferred history (Phase E) ───────────────────────────
                // ⚠ WRITTEN ONLY WHEN A PULL WAS ATTEMPTED. A swing whose
                // wrist lane is purely live must carry NO history object at
                // all — an empty one with zeroed coverage would read as a
                // pull that returned nothing, which is a different and much
                // worse claim than "we never asked".
                if (dev.hmHistoryStatus >= 0) {
                    QJsonObject hist;
                    hist[QStringLiteral("status")]   = dev.hmHistoryStatus;
                    hist[QStringLiteral("attempts")] = dev.hmHistoryAttempts;
                    // ⚠ Only when true, and when true it downgrades the two
                    // figures below from measurements to optimistic bounds.
                    if (dev.hmCoverageOverflowed)
                        hist[QStringLiteral("coverageOverflowed")] = true;
                    if (dev.hmCoverageFraction >= 0.0)
                        hist[QStringLiteral("coverageFraction")] = dev.hmCoverageFraction;
                    if (dev.hmDensity >= 0.0)
                        hist[QStringLiteral("density")] = dev.hmDensity;
                    if (dev.hmAchievedHz >= 0.0)
                        hist[QStringLiteral("achievedHz")] = dev.hmAchievedHz;
                    if (dev.hmLargestGapUs >= 0)
                        hist[QStringLiteral("largestGapUs")] = dev.hmLargestGapUs;

                    // ⚠ BOTH OR NEITHER. Writing the mismatch count without
                    // the sample count beside it is precisely how a zero gets
                    // read as agreement when it means no evidence.
                    if (dev.hmLiveOverlapSamples >= 0) {
                        hist[QStringLiteral("liveOverlapSamples")]    = dev.hmLiveOverlapSamples;
                        hist[QStringLiteral("liveOverlapMismatches")] = dev.hmLiveOverlapMismatches;
                    }

                    // Half-open, and outside `requested` by construction.
                    if (dev.hmSelfRecordingGapEndUs > dev.hmSelfRecordingGapStartUs) {
                        QJsonObject g;
                        g[QStringLiteral("startUs")] = dev.hmSelfRecordingGapStartUs;
                        g[QStringLiteral("endUs")]   = dev.hmSelfRecordingGapEndUs;
                        hist[QStringLiteral("selfRecordingGap")] = g;
                    }

                    if (dev.hmStitchedFromLive >= 0) {
                        hist[QStringLiteral("stitchedFromLive")]     = dev.hmStitchedFromLive;
                        hist[QStringLiteral("stitchedFromDeferred")] = dev.hmStitchedFromDeferred;
                    }

                    if (!dev.hmDelivered.empty()) {
                        QJsonArray iv;
                        for (const auto &r : dev.hmDelivered) {
                            QJsonObject o;
                            o[QStringLiteral("startUs")] = r.first;
                            o[QStringLiteral("endUs")]   = r.second;
                            iv.append(o);
                        }
                        hist[QStringLiteral("delivered")] = iv;
                    }
                    if (!dev.hmGaps.empty()) {
                        QJsonArray ga;
                        for (const auto &g : dev.hmGaps) {
                            QJsonObject o;
                            o[QStringLiteral("startUs")] = std::get<0>(g);
                            o[QStringLiteral("endUs")]   = std::get<1>(g);
                            o[QStringLiteral("kind")]    = std::get<2>(g);
                            ga.append(o);
                        }
                        hist[QStringLiteral("gaps")] = ga;
                    }

                    // ⚠ THE FIT THESE SAMPLES WERE DATED BY, not the session's
                    // current one — it re-anchors at every bracket close.
                    // Persisted WITH the block so a re-analysis reproduces the
                    // day's alignment rather than deriving a different one.
                    if (dev.hmFitValid) {
                        QJsonObject fit;
                        fit[QStringLiteral("flags")]           = double(dev.hmFitFlags);
                        fit[QStringLiteral("observations")]    = dev.hmFitObservations;
                        fit[QStringLiteral("fittedRateHz")]    = dev.hmFitRateHz;
                        fit[QStringLiteral("anchorHostUs")]    = dev.hmFitAnchorHostUs;
                        fit[QStringLiteral("anchorIndex")]     = double(dev.hmFitAnchorIndex);
                        fit[QStringLiteral("slopeUsPerIndex")] = dev.hmFitSlopeUsPerIndex;
                        fit[QStringLiteral("offsetUs")]        = dev.hmFitOffsetUs;
                        fit[QStringLiteral("spanUs")]          = dev.hmFitSpanUs;
                        fit[QStringLiteral("residualMedianUs")] = double(dev.hmFitResidualMedianUs);
                        fit[QStringLiteral("residualP90Us")]    = double(dev.hmFitResidualP90Us);
                        fit[QStringLiteral("residualMaxUs")]    = double(dev.hmFitResidualMaxUs);
                        fit[QStringLiteral("driftUsPerS")]      = dev.hmFitDriftUsPerS;
                        hist[QStringLiteral("clockFit")] = fit;
                    }

                    deviceObj[QStringLiteral("history")] = hist;
                }
            }
            s[QStringLiteral("device")] = deviceObj;
        }
        if (isHackMotion) {
            // Honest units for a HackMotion lane, plus a machine-checkable
            // discriminator (Phase F is the consumer) instead of making a
            // reader parse prose out of the unit strings:
            //  - accel is gravity-removed LINEAR acceleration in g (reads
            //    ~0 at rest) — a different physical quantity from a
            //    Witmotion lane's accel channel; nothing downstream may
            //    compare or pool the two ("g (linear, gravity-removed —
            //    NOT comparable to a Witmotion accel channel)").
            //  - quat maps world->body (§6.7), the CONJUGATE of what the
            //    rest of the pipeline assumes; unreconciled until Phase D.
            s[QStringLiteral("instrument")] = QStringLiteral("hackmotion");
            s[QStringLiteral("units")] = QJsonObject{
                {QStringLiteral("accel"),
                 QStringLiteral("g (linear, gravity-removed — NOT comparable to a Witmotion accel channel)")},
                {QStringLiteral("gyro"), QStringLiteral("deg/s")},
                {QStringLiteral("quat"),
                 QStringLiteral("wxyz, world->body (conjugate of the pipeline's convention — unreconciled, Phase D)")},
            };
        } else {
            s[QStringLiteral("units")]  = QJsonObject{
                {QStringLiteral("accel"), QStringLiteral("g")},
                {QStringLiteral("gyro"),  QStringLiteral("deg/s")},
                {QStringLiteral("quat"),  QStringLiteral("wxyz")},
            };
        }

        // Samples are always inline. The csv/binary sidecar options were retired 23 Sept
        // 2026: replay and re-analysis read only inline samples, so a sidecar swing's IMU
        // data was saved but invisible. SwingZipExporter still carries old sidecars.
        {
            QJsonArray data;
            for (const auto& r : rows)
                data.append(QJsonArray{r[0], r[1], r[2], r[3], r[4],
                                       r[5], r[6], r[7], r[8], r[9]});
            s[QStringLiteral("samples")] = QJsonObject{
                {QStringLiteral("count"), static_cast<qint64>(tUs.size())},
                {QStringLiteral("t_us"),  streamTimestampsJson(tUs)},
                {QStringLiteral("data"),  data},
            };
        }
        if (serialsWritten) serialsWritten->append(serial);   // its rig placement is listed beside it
        streams.append(s);
    }
    return streams;
}

} // namespace pinpoint
