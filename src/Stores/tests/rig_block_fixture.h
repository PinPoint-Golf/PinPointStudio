/*
 * Copyright (c) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#pragma once

// TEST FIXTURE: two hand-written `rig` blocks (recording_header.h, "The rig block: on disk"), for the reader's tests
// and for the pass-through tests that send a document carrying one through every writer (rig_reference_test,
// session_archiver_test).
//
//   knownRigBlock()  a `known` block, written by hand as the spelling says: two cameras (one with a hitting area and
//                    two records, one with a perspective code this build does not know and no records), a Witmotion
//                    with a trunk-solve alignment, a Witmotion with no record (#417: not calibrated), and a HackMotion
//                    as two entries with deviceHeld records. It also holds what a pass-through could lose quietly: a
//                    quaternion that mixes integers and reals (the binary format reads such an array back as all
//                    reals), a null, and members this build does not know, at the top, in an entry and in a record.
//                    Its stateId is NOT the digest of its entries: no reader may check one against the other.
//   newerRigBlock()  a block of a newer tag, with a shape this build does not know: it reads Unknown and is kept.

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace pinpoint::rigfixture {

inline QJsonObject fromText(const char *json)
{
    return QJsonDocument::fromJson(QByteArray(json)).object();
}

inline QJsonObject knownRigBlock()
{
    return fromText(R"({
  "schema": "pinpoint.rigState/1",
  "state": "known",
  "id": "7d5a3c1e-2b4f-4e6a-9c8d-0f1e2d3c4b5a",
  "stateId": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "sinceUtc": "2026-11-20T09:15:00.250Z",
  "aNewerTopLevelMember": { "kept": true },
  "cameras": [
    { "key": "Blackfly S BFS-U3-16S2C|24123456", "perspective": 2, "mirrored": false, "fixedInPlace": true,
      "hittingArea": [0.36, 0.72, 0.3, 0.24],
      "aNewerCameraMember": [1, 2.5, null],
      "calibrations": [
        { "kind": "extrinsics", "method": "assumed", "parameters": { "heightM": 1.2, "yawDeg": 0 },
          "uncertainty": null, "observedAtUtc": null },
        { "kind": "intrinsics", "method": "solved", "parameters": { "fx": 1612.5, "fy": 1611, "cx": 720, "cy": 540.25 },
          "uncertainty": { "fx": 2.5, "fy": 2.5 }, "observedAtUtc": "2026-11-19T18:00:00.000Z",
          "evidence": { "sessionId": "1b2c3d4e-5f60-4a7b-8c9d-0e1f2a3b4c5d", "fileName": "camera_ceremony.json" },
          "aNewerRecordMember": "kept" } ] },
    { "key": "FaceTime HD Camera|0x8020000005ac8514", "perspective": 7, "mirrored": true, "fixedInPlace": false }
  ],
  "sensors": [
    { "key": "C6:05:20:9D:04:76", "device": "WT901BLE67|C6:05:20:9D:04:76", "role": "pelvis",
      "calibration": { "kind": "sensorAlignment", "method": "solved",
                       "parameters": { "role": "pelvis", "alignA": [0.7071067690849304, 0, 0.7071067690849304, 0],
                                       "mountM": [1, 0, 0, 0], "mountDeviationDeg": 2.1, "mountGravityErrorDeg": 0.8,
                                       "calibrationSource": "trunkStandTall",
                                       "trunkSolve": { "deltaTier": "δ1", "sigmaDeltaDeg": 10, "sampleFraction": 0.98,
                                                       "maxAbsGyroDps": 0.6, "gravityErrPct": 1.5,
                                                       "longAxisFromUpDeg": 3.2, "faceFromHorizontalDeg": 4.5 } },
                       "uncertainty": null, "observedAtUtc": "2026-11-20T09:14:00.000Z" } },
    { "key": "D1:22:33:44:55:66", "device": "WT901BLE67|D1:22:33:44:55:66", "role": "thorax" },
    { "key": "HM0042#lowerArm", "device": "HackMotion wG3|HM0042", "role": "leadForearm",
      "calibration": { "kind": "sensorAlignment", "method": "deviceHeld",
                       "parameters": { "role": "leadForearm", "alignA": [1, 0, 0, 0], "mountM": [0.5, 0.5, -0.5, 0.5],
                                       "mountDeviationDeg": 0, "mountGravityErrorDeg": 0 },
                       "uncertainty": null, "observedAtUtc": "2026-11-20T09:10:00.000Z" } },
    { "key": "HM0042#palm", "device": "HackMotion wG3|HM0042", "role": "leadHand",
      "calibration": { "kind": "sensorAlignment", "method": "deviceHeld",
                       "parameters": { "role": "leadHand", "alignA": [1, 0, 0, 0], "mountM": [0.5, -0.5, 0.5, 0.5],
                                       "mountDeviationDeg": 0, "mountGravityErrorDeg": 0 },
                       "uncertainty": null, "observedAtUtc": "2026-11-20T09:10:00.000Z" } }
  ]
})");
}

inline QJsonObject newerRigBlock()
{
    return fromText(R"({
  "schema": "pinpoint.rigState/2",
  "state": "known",
  "id": "7d5a3c1e-2b4f-4e6a-9c8d-0f1e2d3c4b5a",
  "stateId": "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210",
  "devices": [ { "kind": "phone", "peer": "p-1", "pose": [0.5, 0, 1, 0.25] }, null ],
  "lensModel": { "k1": -0.12, "k2": 0 }
})");
}

} // namespace pinpoint::rigfixture
