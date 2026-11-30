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

// THE RIG BLOCK, READ SIDE (#379 step 14, C-8a; docs/design/rig_design.md §4.5; recording_header.h, "The rig block"):
// the Recording's rig reference as each swing file records it, and every writer keeping a block it did not write.
//
//   Test 1  no block reads Unknown: a document without one, and an old swing frozen as a fixture (July 2026).
//   Test 2  `none` reads None; the hand-written `known` block reads Known, field by field: two cameras (a hitting
//           area, two records with σ and evidence; a perspective code this build does not know, kept as its
//           number), a trunk-solved Witmotion, a Witmotion with no record (#417), and a HackMotion as two entries
//           (the three placement spellings) with deviceHeld records. Members this build does not know are ignored.
//           The stateId is read as recorded, never checked against the entries.
//   Test 3  Unknown, as a whole, for every block this build cannot read: a newer tag, an unknown state, a bad id, and
//           any entry or record it cannot read (never Known with an entry left out). None makes the document
//           read-only.
//   Test 4  the codec's write half (no production caller until step 15): the agreed spelling exactly, and
//           value → JSON → value with the same canonical bytes, ids, time and evidence.
//   Test 5  PASS-THROUGH: a document carrying the `known` block, and one carrying a newer-tag block, through every
//           writer that rewrites a swing file (the 10 of step 14's plan; the archive stub and its restore are
//           session_archiver_test's): the block comes out byte-identical (as compact JSON text, and equal to the
//           block as first stored), and a dry run writes nothing.
//   Test 7  the first document of every kind of shot carries the block (#379 step 15): exactly the rig devices whose
//           data went into the shot, the whole state's ids; Known with no entries for a device-only or phone-only shot.
//   Test 6  the block is not an analysis input: the same job and input stamp with and without it, for a synthetic
//           swing loaded by the Recording loader (which carries the block as Recording::rig) and for the frozen
//           old swing.
//
//   cmake --build build/tests --target rig_reference_test -j 6
//   ctest --test-dir build/tests -R '^rig_reference_test$' --output-on-failure

#include "../recording_header.h"
#include "../recording_loader.h"
#include "../swing_doc.h"
#include "../swing_store.h"
#include "../swing_video_writer.h"   // SwingExportJob: the job the first document's header is written from
#include "swing_doc_test_writes.h"   // the writes, through RecordingRepository
#include "rig_block_fixture.h"
#include "../../Analysis/analysis_job_builder.h"
#include "../../Analysis/effective_context.h"
#include "../../Analysis/tests/recording_fixture.h"
#include "../../Buffer/swing_window.h"
#include "../../Vocabulary/LaunchMonitor/launch_monitor_reading.h"
#include "../../LaunchMonitor/gcquad_csv_parser.h"
#include "../../Core/tests/isolated_stores.h"
#include "../../DomainModel/tests/write_keys_for_tests.h"   // the tests' write keys (phase 3b)

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimeZone>

#include <algorithm>

#include <cstdio>
#include <functional>
#include <optional>

using namespace pinpoint;
using namespace pinpoint::analysis;
using namespace recording_fixture;
namespace rg = pinpoint::rig;

static int g_fail = 0;
static void check(bool c, const char *label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", label);
    if (!c) ++g_fail;
}

namespace {

QByteArray text(const QJsonValue &v)
{
    if (v.isObject()) return QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact);
    if (v.isArray()) return QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact);
    return QByteArrayLiteral("<not an object>");
}

QJsonObject withRig(QJsonObject root, const QJsonObject &block)
{
    root.insert(QStringLiteral("rig"), block);
    return root;
}

rg::RigReference read(const QJsonObject &block, QString *why = nullptr)
{
    const RigReferenceRead r = readRigReference(QJsonObject{ { QStringLiteral("rig"), block } });
    if (why) *why = r.whyUnknown;
    return r.reference;
}

// An edit inside the known block: entry `i` of `list`, then (optionally) a record inside it.
QJsonObject editEntry(const char *list, int i, const std::function<void(QJsonObject &)> &f)
{
    QJsonObject b = rigfixture::knownRigBlock();
    QJsonArray a = b.value(QLatin1String(list)).toArray();
    QJsonObject e = a.at(i).toObject();
    f(e);
    a[i] = e;
    b.insert(QLatin1String(list), a);
    return b;
}
QJsonObject editCameraRecord(int cam, int rec, const std::function<void(QJsonObject &)> &f)
{
    return editEntry("cameras", cam, [&](QJsonObject &c) {
        QJsonArray rs = c.value(QStringLiteral("calibrations")).toArray();
        QJsonObject r = rs.at(rec).toObject();
        f(r);
        rs[rec] = r;
        c.insert(QStringLiteral("calibrations"), rs);
    });
}
QJsonObject editSensorParams(int sensor, const std::function<void(QJsonObject &)> &f)
{
    return editEntry("sensors", sensor, [&](QJsonObject &s) {
        QJsonObject cal = s.value(QStringLiteral("calibration")).toObject();
        QJsonObject p = cal.value(QStringLiteral("parameters")).toObject();
        f(p);
        cal.insert(QStringLiteral("parameters"), p);
        s.insert(QStringLiteral("calibration"), cal);
    });
}

// The oldest swing frozen in the tree (8 Jul 2026: no rig block, no analysis context), read from a temporary copy so
// nothing can ever be written beside the fixture.
QString frozenOldSwingDir()
{
    static QTemporaryDir copy;
    static const bool copied = QFile::copy(QStringLiteral(PP_LIVE_SWINGS_DIR "/sparse_noclub/swing.json"),
                                           copy.path() + QStringLiteral("/swing.json"));
    return copied ? copy.path() : QString();
}

// ── Test 1 ────────────────────────────────────────────────────────────────────────────────────
void testNoBlock()
{
    std::printf("[Test 1] no block reads Unknown\n");
    const RigReferenceRead none = readRigReference(QJsonObject{ { QStringLiteral("schema"), QString::fromLatin1(kSwingDocSchema) } });
    check(none.reference.state() == rg::RigReference::State::Unknown && none.whyUnknown.isEmpty(),
          "a document with no rig block: Unknown, with nothing to report");
    const QJsonObject old = SwingStore::load(frozenOldSwingDir());
    check(!old.isEmpty() && !old.contains(QStringLiteral("rig")) && !old.contains(QStringLiteral("analysisContext")),
          "the frozen old swing (8 Jul 2026) loads, with no rig block and no analysis context");
    const RigReferenceRead r = readRigReference(old);
    check(r.reference.state() == rg::RigReference::State::Unknown && r.whyUnknown.isEmpty()
              && r.reference.ref().isNull() && r.reference.rigState().cameras.isEmpty(),
          "the old swing reads Unknown");
    check(!SwingDocWriter::refusesWrite(old, nullptr), "…and is writable, as before");
}

// ── Test 2 ────────────────────────────────────────────────────────────────────────────────────
void testNoneAndKnown()
{
    std::printf("[Test 2] none and known read back\n");
    check(read(rigfixture::fromText(R"({"schema":"pinpoint.rigState/1","state":"none"})")).state()
              == rg::RigReference::State::None,
          "\"state\": \"none\" reads None");

    QString why;
    const rg::RigReference k = read(rigfixture::knownRigBlock(), &why);
    check(k.state() == rg::RigReference::State::Known && why.isEmpty(), "the known block reads Known");
    if (why.size()) std::printf("    why: %s\n", why.toUtf8().constData());
    check(k.ref().rig().toString() == QStringLiteral("7d5a3c1e-2b4f-4e6a-9c8d-0f1e2d3c4b5a")
              && k.ref().state().toString() == QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"),
          "its id and stateId as recorded (a RigId that is not this machine's is normal)");
    const rg::RigState &s = k.rigState();
    check(rg::rigStateIdOf(s) != k.ref().state(), "the stateId is not the entries' digest, and is not checked against it");
    check(s.sinceUtc == QDateTime(QDate(2026, 11, 20), QTime(9, 15, 0, 250), QTimeZone::UTC), "sinceUtc");

    check(s.cameras.size() == 2, "two cameras");
    if (s.cameras.size() == 2) {
        const rg::CameraSetup &c0 = s.cameras[0], &c1 = s.cameras[1];
        check(c0.key().persistedCameraKey() == QStringLiteral("Blackfly S BFS-U3-16S2C|24123456") && c0.key().isCamera()
                  && c0.perspective() == recording::Perspective::FaceOn && c0.perspectiveCode() == 2
                  && !c0.mirrored && c0.fixedInPlace && c0.hittingArea && *c0.hittingArea == QRectF(0.36, 0.72, 0.3, 0.24),
              "camera 1: key, perspective, flags and hitting area [x, y, w, h]");
        check(c0.calibrations.size() == 2, "camera 1: two records");
        if (c0.calibrations.size() == 2) {
            const rg::CalibrationRecord &r0 = c0.calibrations[0], &r1 = c0.calibrations[1];
            const auto *p0 = std::get_if<rg::NamedValues>(&r0.parameters);
            check(std::get<rg::DeviceKey>(r0.subject) == c0.key() && r0.kind == rg::CalibrationKind::Extrinsics
                      && r0.method == rg::CalibrationMethod::Assumed && p0 && p0->values().size() == 2
                      && p0->values()[0] == qMakePair(QStringLiteral("heightM"), 1.2)
                      && p0->values()[1] == qMakePair(QStringLiteral("yawDeg"), 0.0)
                      && !r0.uncertainty.isKnown() && !r0.observedAtUtc.isValid() && !r0.evidence,
                  "record 1: extrinsics, assumed, its parameters, σ not known (null), no time, no evidence");
            check(r1.kind == rg::CalibrationKind::Intrinsics && r1.method == rg::CalibrationMethod::Solved
                      && r1.uncertainty.isKnown() && r1.uncertainty.values().values().size() == 2
                      && r1.observedAtUtc == QDateTime(QDate(2026, 11, 19), QTime(18, 0), QTimeZone::UTC)
                      && r1.evidence && r1.evidence->sessionId.toString() == QStringLiteral("1b2c3d4e-5f60-4a7b-8c9d-0e1f2a3b4c5d")
                      && r1.evidence->fileName == QStringLiteral("camera_ceremony.json"),
                  "record 2: intrinsics, solved, σ by name, its time and its evidence");
        }
        check(c1.perspectiveCode() == 7 && c1.perspective() == recording::Perspective::None && c1.mirrored
                  && !c1.fixedInPlace && !c1.hittingArea && c1.calibrations.isEmpty(),
              "camera 2: a perspective code this build does not know is kept as its number; no area, no records");
    }

    check(s.sensors.size() == 4, "four sensor entries");
    if (s.sensors.size() == 4) {
        const rg::SensorSetup &w0 = s.sensors[0], &w1 = s.sensors[1], &hl = s.sensors[2], &hp = s.sensors[3];
        check(w0.key.persisted() == QStringLiteral("C6:05:20:9D:04:76") && !w0.key.hasLane()
                  && w0.key.device().description() == QStringLiteral("WT901BLE67") && w0.role == SegmentRole::Pelvis,
              "a Witmotion by its bare device id, its device with its description, its role");
        const auto *pa = w0.calibration ? std::get_if<rg::SensorAlignmentParameters>(&w0.calibration->parameters) : nullptr;
        check(w0.calibration && std::get<rg::PlacementKey>(w0.calibration->subject) == w0.key
                  && w0.calibration->kind == rg::CalibrationKind::SensorAlignment
                  && w0.calibration->method == rg::CalibrationMethod::Solved && pa && pa->role == SegmentRole::Pelvis
                  && pa->alignment && pa->alignment->alignA == QQuaternion(0.70710677f, 0.f, 0.70710677f, 0.f)
                  && pa->alignment->mountM == QQuaternion() && pa->alignment->mountDeviationDeg == 2.1
                  && pa->alignment->mountGravityErrorDeg == 0.8 && pa->trunkSolve.present
                  && pa->trunkSolve.deltaTier == QStringLiteral("δ1") && pa->trunkSolve.sigmaDeltaDeg == 10.0
                  && pa->trunkSolve.faceFromHorizontalDeg == 4.5,
              "its alignment: A and M (a mixed int/real quaternion), the mount checks, the trunk solve");
        check(w1.role == SegmentRole::Thorax && !w1.calibration,
              "a sensor holding no record (#417: not calibrated) is an entry with no calibration");
        check(hl.key.persisted() == QStringLiteral("HM0042#lowerArm") && hl.key.lane() == rg::PlacementKey::Lane::LowerArm
                  && hp.key.persisted() == QStringLiteral("HM0042#palm") && hp.key.lane() == rg::PlacementKey::Lane::Palm
                  && hl.key.device() == hp.key.device() && hl.key.device().description() == QStringLiteral("HackMotion wG3")
                  && hl.role == SegmentRole::LeadForearm && hp.role == SegmentRole::LeadHand,
              "a HackMotion is two entries, #lowerArm and #palm, of one device");
        const auto *ph = hl.calibration ? std::get_if<rg::SensorAlignmentParameters>(&hl.calibration->parameters) : nullptr;
        check(hl.calibration && hl.calibration->method == rg::CalibrationMethod::DeviceHeld && ph && ph->alignment
                  && ph->alignment->alignA == QQuaternion() && !ph->trunkSolve.present
                  && hp.calibration && hp.calibration->method == rg::CalibrationMethod::DeviceHeld,
              "each lane holds its deviceHeld record (A identity, the unit's M)");
    }
}

// ── Test 3 ────────────────────────────────────────────────────────────────────────────────────
void testUnreadable()
{
    std::printf("[Test 3] a block this build cannot read reads Unknown, as a whole\n");
    struct Case { const char *label; QJsonObject block; };
    auto top = [](const char *key, const QJsonValue &v) {
        QJsonObject b = rigfixture::knownRigBlock();
        if (v.isUndefined()) b.remove(QLatin1String(key));
        else b.insert(QLatin1String(key), v);
        return b;
    };
    const QList<Case> cases{
        { "a newer tag (pinpoint.rigState/2)", rigfixture::newerRigBlock() },
        { "no tag", top("schema", QJsonValue::Undefined) },
        { "another file's tag", top("schema", QStringLiteral("pinpoint.rig/1")) },
        { "a state this build does not know", top("state", QStringLiteral("partial")) },
        { "no state", top("state", QJsonValue::Undefined) },
        { "an id that is not a uuid", top("id", QStringLiteral("rig-1")) },
        { "a stateId in capitals", top("stateId", QStringLiteral("0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF")) },
        { "cameras that are not a list", top("cameras", QJsonObject{}) },
        { "a sinceUtc that is not a time", top("sinceUtc", QStringLiteral("yesterday")) },
        { "a camera key with no description|id", editEntry("cameras", 0, [](QJsonObject &c) { c.insert("key", "24123456"); }) },
        { "a perspective that is text", editEntry("cameras", 0, [](QJsonObject &c) { c.insert("perspective", "2"); }) },
        { "a perspective that is not a whole code", editEntry("cameras", 0, [](QJsonObject &c) { c.insert("perspective", 2.5); }) },
        { "a flag that is text", editEntry("cameras", 1, [](QJsonObject &c) { c.insert("mirrored", "yes"); }) },
        { "a hitting area of three numbers", editEntry("cameras", 0, [](QJsonObject &c) { c.insert("hittingArea", QJsonArray{ 0.1, 0.2, 0.3 }); }) },
        { "a hitting area as rig.json's object", editEntry("cameras", 0, [](QJsonObject &c) {
              c.insert("hittingArea", QJsonObject{ { "x", 0.1 }, { "y", 0.2 }, { "w", 0.3 }, { "h", 0.4 } }); }) },
        { "a record kind this build does not know", editCameraRecord(0, 0, [](QJsonObject &r) { r.insert("kind", "lensModel"); }) },
        { "a method this build does not know", editCameraRecord(0, 0, [](QJsonObject &r) { r.insert("method", "magic"); }) },
        { "a sensor alignment on a camera", editCameraRecord(0, 0, [](QJsonObject &r) { r.insert("kind", "sensorAlignment"); }) },
        { "a parameter that is not a number", editCameraRecord(0, 1, [](QJsonObject &r) {
              r.insert("parameters", QJsonObject{ { "fx", "1612" } }); }) },
        { "an uncertainty that is text", editCameraRecord(0, 1, [](QJsonObject &r) { r.insert("uncertainty", "small"); }) },
        { "an observation time that is not one", editCameraRecord(0, 1, [](QJsonObject &r) { r.insert("observedAtUtc", "noon"); }) },
        { "a role this build does not know", editEntry("sensors", 1, [](QJsonObject &s) { s.insert("role", "leadThigh"); }) },
        { "a sensor whose device is another id", editEntry("sensors", 1, [](QJsonObject &s) {
              s.insert("device", "WT901BLE67|AA:BB:CC:DD:EE:FF"); }) },
        { "a sensor with no device", editEntry("sensors", 1, [](QJsonObject &s) { s.remove("device"); }) },
        { "an extrinsics record on a sensor", editEntry("sensors", 0, [](QJsonObject &s) {
              QJsonObject cal = s.value("calibration").toObject(); cal.insert("kind", "extrinsics");
              s.insert("calibration", cal); }) },
        { "an A with no M", editSensorParams(0, [](QJsonObject &p) { p.remove("mountM"); }) },
        { "A and M without the mount checks", editSensorParams(2, [](QJsonObject &p) { p.remove("mountDeviationDeg"); }) },
        { "a quaternion of three numbers", editSensorParams(0, [](QJsonObject &p) { p.insert("alignA", QJsonArray{ 1, 0, 0 }); }) },
        { "a record role this build does not know", editSensorParams(0, [](QJsonObject &p) { p.insert("role", "pelvic"); }) },
        { "a calibration source this build does not know", editSensorParams(0, [](QJsonObject &p) { p.insert("calibrationSource", "armRoutine2"); }) },
        { "a trunk solve that is not one", editSensorParams(0, [](QJsonObject &p) { p.insert("trunkSolve", 3); }) },
        { "a rig block that is not an object", QJsonObject{} },
    };
    for (const Case &c : cases) {
        QString why;
        const QJsonObject root = c.block.isEmpty() ? QJsonObject{ { QStringLiteral("rig"), QStringLiteral("known") } }
                                                   : withRig(QJsonObject{}, c.block);
        const RigReferenceRead r = readRigReference(root);
        why = r.whyUnknown;
        check(r.reference.state() == rg::RigReference::State::Unknown && !why.isEmpty() && r.reference.ref().isNull()
                  && r.reference.rigState().cameras.isEmpty() && r.reference.rigState().sensors.isEmpty(),
              c.label);
        QJsonObject doc{ { QStringLiteral("schema"), QString::fromLatin1(kSwingDocSchema) } };
        doc.insert(QStringLiteral("rig"), root.value(QStringLiteral("rig")));
        if (SwingDocWriter::refusesWrite(doc, nullptr)) check(false, "  …and the document is not made read-only");
    }
    check(true, "none of them makes the document read-only (refusesWrite does not read the block)");
}

// ── Test 4 ────────────────────────────────────────────────────────────────────────────────────
bool sameEvidence(const rg::RigState &a, const rg::RigState &b)
{
    auto ev = [](const rg::RigState &s) {
        QStringList out;
        for (const rg::CameraSetup &c : s.cameras)
            for (const rg::CalibrationRecord &r : c.calibrations)
                out << (r.evidence ? r.evidence->sessionId.toString() + r.evidence->fileName : QStringLiteral("-"));
        for (const rg::SensorSetup &x : s.sensors)
            out << (x.calibration && x.calibration->evidence ? x.calibration->evidence->fileName : QStringLiteral("-"));
        return out;
    };
    return ev(a) == ev(b);
}

void testWriteHalf()
{
    std::printf("[Test 4] the codec's write half\n");
    check(rigReferenceJson(rg::RigReference::unknown()).isEmpty(), "Unknown writes no block");
    check(text(rigReferenceJson(rg::RigReference::none())) == QByteArrayLiteral(R"({"schema":"pinpoint.rigState/1","state":"none"})"),
          "None writes the tag and the state only");

    // The hand-written block, read and written again, is exactly the agreed spelling: the block itself without the
    // members this build does not know, and with the empty `calibrations` the writer always states.
    const rg::RigReference k = read(rigfixture::knownRigBlock());
    QJsonObject expected = rigfixture::knownRigBlock();
    expected.remove(QStringLiteral("aNewerTopLevelMember"));
    QJsonArray cams = expected.value(QStringLiteral("cameras")).toArray();
    QJsonObject c0 = cams[0].toObject();
    c0.remove(QStringLiteral("aNewerCameraMember"));
    QJsonArray rs = c0.value(QStringLiteral("calibrations")).toArray();
    QJsonObject r1 = rs[1].toObject();
    r1.remove(QStringLiteral("aNewerRecordMember"));
    rs[1] = r1;
    c0.insert(QStringLiteral("calibrations"), rs);
    cams[0] = c0;
    QJsonObject c1 = cams[1].toObject();
    c1.insert(QStringLiteral("calibrations"), QJsonArray{});
    cams[1] = c1;
    expected.insert(QStringLiteral("cameras"), cams);
    const QJsonObject written = rigReferenceJson(k);
    check(text(written) == text(expected), "the known block, read and written, is the agreed spelling exactly");
    if (text(written) != text(expected))
        std::printf("    wrote:    %s\n    expected: %s\n", text(written).constData(), text(expected).constData());

    // A value built in code: value → JSON → value.
    rg::RigState s;
    s.sinceUtc = QDateTime(QDate(2026, 11, 28), QTime(8, 0, 0, 5), QTimeZone::UTC);
    rg::CameraSetup cam(rg::DeviceKey::camera(QStringLiteral("Cam|With|Bars"), QStringLiteral("SN1"), QStringLiteral("dev")));
    cam.setPerspective(recording::Perspective::DownTheLine);
    cam.fixedInPlace = true;
    cam.hittingArea  = QRectF(0.125, 0.5, 0.25, 0.0625);
    cam.calibrations << rg::CalibrationRecord::forCamera(cam.key(), rg::CalibrationKind::Extrinsics, rg::CalibrationMethod::Assumed,
                                                         rg::NamedValues{ { QStringLiteral("tiltDeg"), -0.0 } },
                                                         rg::Uncertainty::notKnown(), QDateTime());
    s.cameras << cam;
    rg::SensorSetup wit;
    wit.key  = rg::PlacementKey(rg::DeviceKey::sensor(QStringLiteral("WT901"), QStringLiteral("AA:01")));
    wit.role = SegmentRole::LeadUpperArm;
    rg::SensorAlignmentParameters p;
    p.role      = SegmentRole::LeadUpperArm;
    p.alignment = rg::SensorAlignment{ QQuaternion(0.9f, 0.1f, -0.3f, 0.2f), QQuaternion(1, 0, 0, 0), 4.25, 1.5 };
    wit.calibration = rg::CalibrationRecord::forSensor(wit.key, rg::CalibrationMethod::Solved, p,
                                                       rg::Uncertainty::sigmas(rg::NamedValues{ { QStringLiteral("yawDeg"), 3.0 } }),
                                                       QDateTime(QDate(2026, 11, 28), QTime(7, 59), QTimeZone::UTC));
    wit.calibration->evidence = rg::CalibrationEvidence{ SessionId::create(), QStringLiteral("arm.json") };
    s.sensors << wit;
    rg::SensorSetup bare;   // a placement with no role and no record
    bare.key = rg::PlacementKey(rg::DeviceKey::sensor(QString(), QStringLiteral("AA:02")), rg::PlacementKey::Lane::Palm);
    s.sensors << bare;
    const RigRef ref(RigId::create(), rg::rigStateIdOf(s));
    const rg::RigReference value = rg::RigReference::known(ref, s);
    const QJsonObject j = rigReferenceJson(value);
    QString why;
    const rg::RigReference back = read(j, &why);
    check(back.state() == rg::RigReference::State::Known && why.isEmpty() && back.ref() == ref
              && rg::canonicalBytes(back.rigState()) == rg::canonicalBytes(s) && back.rigState().sinceUtc == s.sinceUtc
              && sameEvidence(back.rigState(), s) && text(rigReferenceJson(back)) == text(j),
          "value → JSON → value: the same ids, canonical bytes, time and evidence; and JSON again the same");
    if (!why.isEmpty()) std::printf("    why: %s\n", why.toUtf8().constData());
    check(back.rigState().sensors.size() == 2 && back.rigState().sensors[1].key.device().description().isEmpty(),
          "a sensor with no description and no role round-trips");
    rg::RigReference empty = rg::RigReference::known(RigRef(RigId::create(), rg::rigStateIdOf(rg::RigState{})), rg::RigState{});
    check(read(rigReferenceJson(empty)).state() == rg::RigReference::State::Known
              && read(rigReferenceJson(empty)).rigState().cameras.isEmpty(),
          "Known with no entries (a device-only shot, from step 15) round-trips");
}

// ── Test 5 ────────────────────────────────────────────────────────────────────────────────────
// A camera shot's document as the live join hands it to create(): header, a camera stream and an IMU stream, a
// capture block with an impact, no analysis context (so the backfill has something to record).
QJsonObject baseDocument()
{
    QJsonArray tUs;
    for (int i = 0; i < 20; ++i) tUs.append(qint64(i) * 10000);
    return QJsonObject{
        { "schema", QString::fromLatin1(kSwingDocSchema) },
        { "shotKind", "captured" },
        { "athlete", QJsonObject{ { "name", "Test Golfer" }, { "uuid", "3f2c8a4e-1b7d-4c9a-9e21-6a0d5c1b2a10" },
                                  { "handedness", "Right" } } },
        { "session", QJsonObject{ { "dir", "2026-11-28_Test-Golfer_Wrist_01" } } },
        { "clock", QJsonObject{ { "t0_us", 1000000 }, { "unit", "us" }, { "wallclock", "2026-11-28T10:00:00.000Z" } } },
        { "window", QJsonObject{ { "start_us", 0 }, { "end_us", 200000 } } },
        { "swing", QJsonObject{ { "index", 1 }, { "id", "swing_0001" } } },
        { "capture", QJsonObject{ { "sessionType", 1 }, { "shotSource", 4 }, { "impactUs", 150000 },
                                  { "club", QJsonObject{ { "name", "7 IRON" } } } } },
        { "streams", QJsonArray{
              QJsonObject{ { "kind", "video" }, { "alias", "Face-On" }, { "file", "Face-On.mp4" },
                           { "frames", QJsonObject{ { "t_us", tUs } } },
                           { "setup", QJsonObject{ { "perspective", 2 }, { "mirrored", false }, { "fixedInPlace", true } } } },
              QJsonObject{ { "kind", "imu" }, { "alias", "Green" }, { "source", QJsonObject{ { "serial", "C6:05:20:9D:04:76" } } },
                           { "samples", QJsonObject{ { "count", 0 }, { "t_us", QJsonArray{} }, { "data", QJsonArray{} } } } } } },
    };
}

SwingAnalysis anAnalysis()
{
    SwingAnalysis an;
    an.tier = int(ReconstructionTier::Angles2D);
    MetricSeries m;
    m.key = QStringLiteral("tempoRatio");
    m.label = QStringLiteral("Tempo");
    m.unit = QStringLiteral(":1");
    m.phaseSamples.push_back({ Phase::Impact, 150000, 3.0, QString() });
    an.series.push_back(m);
    return an;
}

QByteArray fileBytes(const QString &dir)
{
    QFile f(dir + QStringLiteral("/swing.ppsw"));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void passThrough(const char *name, const QJsonObject &block)
{
    std::printf("[Test 5] pass-through: a document carrying %s\n", name);
    const QByteArray want = text(block);
    std::optional<QJsonValue> firstStored;   // the block as the first write stored it
    auto keeps = [&](const QString &dir, const char *writer) {
        const QJsonObject doc = SwingStore::load(dir);
        const QJsonValue got = doc.value(QStringLiteral("rig"));
        const bool same = text(got) == want && (!firstStored || got == *firstStored);
        char label[200];
        std::snprintf(label, sizeof label, "%s keeps the block byte-identical", writer);
        check(same, label);
        if (!same) std::printf("    got:  %s\n    want: %s\n", text(got).constData(), want.constData());
    };
    auto ok = [](const WriteResult &w, const char *what) {
        if (!w.ok()) std::printf("    %s: %s\n", what, w.error.toUtf8().constData());
        return w.ok();
    };
    RecordingRepository &repo = testdoc::repo();
    const QByteArray csv = "Shot ID, Club, Club head Speed (m/s), Ball Speed (m/s)\r\n902, Irn, 38.9, 49.9\r\n";
    const auto reading = lm::parseLastShotCsv(csv);
    check(reading.has_value(), "a launch-monitor reading parses");
    if (!reading) return;
    const SwingAnalysis an = anAnalysis();

    QTemporaryDir tmp;
    const QString dir = tmp.path();
    const ShotRef shot = testdoc::ref(dir);

    // 1. The live create (writeDocument): the header carries the block, as step 15's header writer will hand it.
    NewRecording first;
    first.header   = withRig(baseDocument(), block);
    first.analysis = &an;
    check(ok(repo.create(pinpoint::WriteKeysForTests::shot(), shot, first), "create"), "create (the live writeDocument) writes the document");
    keeps(dir, "the live create");
    firstStored = SwingStore::load(dir).value(QStringLiteral("rig"));

    // 2. editReview: a rating, note and club; then an exclusion and a club override, set and cleared (the clear
    //    removes their keys: the branch that rewrites the review block).
    ReviewEdit e1;
    e1.rating = 4; e1.note = QStringLiteral("good"); e1.club = QStringLiteral("7 IRON");
    check(ok(repo.editReview(pinpoint::WriteKeysForTests::shot(), shot, e1), "editReview"), "editReview (rating, note, club)");
    keeps(dir, "editReview");
    ReviewEdit e2;
    e2.excluded = true; e2.clubOverride = QStringLiteral("PW");
    ReviewEdit e3;
    e3.excluded = false; e3.clubOverride = QString();
    check(ok(repo.editReview(pinpoint::WriteKeysForTests::shot(), shot, e2), "editReview") && ok(repo.editReview(pinpoint::WriteKeysForTests::shot(), shot, e3), "editReview")
              && !SwingStore::load(dir).value(QStringLiteral("review")).toObject().contains(QStringLiteral("excluded")),
          "editReview (an exclusion and override, set, then cleared: their keys removed)");
    keeps(dir, "editReview's key removal");

    // 3. updateStreamOrigin (completeCapture with a phone clip's arrival).
    StreamArrival arrival;
    arrival.alias = QStringLiteral("Phone");
    arrival.origin.transport = QStringLiteral("ppcp");
    arrival.origin.captureId = QStringLiteral("cap-1");
    arrival.origin.transfer  = QStringLiteral("complete");
    arrival.fileName = QStringLiteral("Phone.mp4");
    arrival.frameTUs = { 0, 33333, 66666 };
    arrival.playbackFps = 30.0;
    arrival.framesClock = QStringLiteral("clip");
    check(ok(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), shot, arrival), "completeCapture(arrival)"), "updateStreamOrigin (a phone clip lands)");
    keeps(dir, "updateStreamOrigin");

    // 4. updateLaunchMonitor (completeCapture with a reading), then again with follow-club.
    check(ok(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), shot, *reading), "completeCapture(reading)"), "updateLaunchMonitor (a reading)");
    keeps(dir, "updateLaunchMonitor");
    bool replaced = false;
    check(ok(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), shot, *reading, QJsonObject{ { QStringLiteral("name"), QStringLiteral("PW") } }, &replaced),
             "completeCapture(follow-club)"),
          "updateLaunchMonitor (follow-club: the device named another club)");
    keeps(dir, "updateLaunchMonitor with follow-club");

    // 5. refreshLaunchMonitorRows (writeAnalysis with no analysis): a dry run writes nothing, then the rewrite.
    PersistOptions dry;
    dry.dryRun = true;
    QByteArray before = fileBytes(dir);
    check(ok(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), shot, AnalysisOutcome{}, dry), "refresh dry run") && fileBytes(dir) == before,
          "refreshLaunchMonitorRows' dry run writes nothing");
    check(ok(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), shot, AnalysisOutcome{}), "refresh"), "refreshLaunchMonitorRows (lm_repair's rewrite)");
    keeps(dir, "refreshLaunchMonitorRows");

    // 6. The re-analysis write-back (writeDocument from the document on disk), and a dry run.
    AnalysisOutcome out;
    out.analysis = &an;
    check(ok(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), shot, out), "writeAnalysis"), "the write-back (writeAnalysis, pose kept)");
    keeps(dir, "the re-analysis write-back");
    before = fileBytes(dir);
    check(ok(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), shot, out, dry), "writeAnalysis dry") && fileBytes(dir) == before,
          "the write-back's dry run writes nothing");

    // 7. recordBackfilledContext (the step-1 backfill): a dry run, then the write.
    AthleteRecordFacts facts;
    facts.heightM = 1.8;
    before = fileBytes(dir);
    const WriteResult wouldBackfill = repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), shot, facts, dry);
    check(wouldBackfill.status == WriteResult::Status::Written && fileBytes(dir) == before,
          "the backfill's dry run would write, and writes nothing");
    const WriteResult backfilled = repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), shot, facts);
    check(backfilled.status == WriteResult::Status::Written
              && SwingStore::load(dir).contains(QStringLiteral("analysisContext")),
          "the backfill records the analysis context");
    keeps(dir, "recordBackfilledContext");

    // 8. writeOutsideLibrary (swinglab's scratch document: the source document handed in whole).
    QTemporaryDir outside;
    NewRecording scratch;
    scratch.header   = SwingStore::load(dir);
    scratch.analysis = &an;
    check(ok(SwingStoreRecordingRepository::writeOutsideLibrary(outside.path(), scratch), "writeOutsideLibrary"),
          "writeOutsideLibrary writes the tool's document");
    keeps(outside.path(), "writeOutsideLibrary");

    // 9. convertToPpsw (a JSON-era swing.json → swing.ppsw).
    QTemporaryDir jsonEra;
    {
        QFile f(jsonEra.path() + QStringLiteral("/swing.json"));
        check(f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(withRig(baseDocument(), block)).toJson()) > 0,
              "a JSON-era swing.json carrying the block");
    }
    const ConversionResult c = repo.convert(pinpoint::WriteKeysForTests::shot(), testdoc::ref(jsonEra.path()), /*deleteJson=*/true);
    check(c.outcome == ConversionResult::Outcome::Converted && QFile::exists(jsonEra.path() + QStringLiteral("/swing.ppsw"))
              && !QFile::exists(jsonEra.path() + QStringLiteral("/swing.json")),
          "convert: swing.json becomes swing.ppsw");
    if (c.outcome != ConversionResult::Outcome::Converted) std::printf("    %s\n", c.error.toUtf8().constData());
    keeps(jsonEra.path(), "convertToPpsw");

    // (10: the archive stub, through the archiver's own stubOf, and its restore: session_archiver_test.)
    check(!SwingDocWriter::refusesWrite(SwingStore::load(dir), nullptr), "the document stays writable throughout");
}

// ── Test 6 ────────────────────────────────────────────────────────────────────────────────────
QJsonObject inputsOf(const recording::Recording &r, const QJsonObject &root)
{
    const ShotAnalysisJob job = buildAnalysisJob(r, effectiveContext(r.context, clubReviewOf(root)), RunOptions{});
    QJsonObject o = analysisInputsToJson(job.inputs);
    o.insert(QStringLiteral("sessionType"), job.sessionType);
    o.insert(QStringLiteral("shotSource"), job.shotSource);
    o.insert(QStringLiteral("impactUs"), job.impactUs);
    o.insert(QStringLiteral("standardClubLengthM"), job.standardClubLengthM);
    return o;
}

void testNotAnInput()
{
    std::printf("[Test 6] the block is not an analysis input\n");
    QTemporaryDir plain, carrying, newer;
    const rec::Recording live = liveRecording(kDiskCam, kDiskImu);
    check(writeSyntheticSwing(plain.path(), live)
              && writeSyntheticSwing(carrying.path(), live, QJsonObject{ { "rig", rigfixture::knownRigBlock() } })
              && writeSyntheticSwing(newer.path(), live, QJsonObject{ { "rig", rigfixture::newerRigBlock() } }),
          "a synthetic swing, written without the block, with it, and with a newer one");
    const LoadedRecording a = loadRecording(plain.path());
    const LoadedRecording b = loadRecording(carrying.path());
    const LoadedRecording n = loadRecording(newer.path());
    check(a.ok && b.ok && n.ok, "all three load");
    check(a.recording.rig.state() == rg::RigReference::State::Unknown
              && b.recording.rig.state() == rg::RigReference::State::Known
              && b.recording.rig.rigState().sensors.size() == 4
              && n.recording.rig.state() == rg::RigReference::State::Unknown,
          "the loaded Recording carries the block: Unknown without it, Known with it, Unknown for a newer one");
    const QJsonObject ia = inputsOf(a.recording, SwingStore::load(plain.path()));
    const QJsonObject ib = inputsOf(b.recording, SwingStore::load(carrying.path()));
    const QJsonObject in = inputsOf(n.recording, SwingStore::load(newer.path()));
    check(!ia.isEmpty() && text(ia) == text(ib) && text(ia) == text(in),
          "the same job and input stamp with and without the block");
    // For the one observed check of libppswing's Python reader (#379 step 14's plan, item 7: ctest runs no Python):
    // PP_RIG_REFERENCE_KEEP=<folder> keeps a copy of the two documents, <folder>/without and <folder>/with.
    if (const QString keep = qEnvironmentVariable("PP_RIG_REFERENCE_KEEP"); !keep.isEmpty()) {
        for (const auto &[name, from] : { std::pair{ QStringLiteral("without"), plain.path() },
                                          std::pair{ QStringLiteral("with"), carrying.path() } }) {
            QDir().mkpath(keep + QLatin1Char('/') + name);
            QFile::remove(keep + QLatin1Char('/') + name + QStringLiteral("/swing.ppsw"));
            QFile::copy(from + QStringLiteral("/swing.ppsw"), keep + QLatin1Char('/') + name + QStringLiteral("/swing.ppsw"));
        }
    }
    check(a.recording.sources.cameras.size() == b.recording.sources.cameras.size()
              && a.recording.imuBindings.size() == b.recording.imuBindings.size()
              && a.recording.capture.impactUs == b.recording.capture.impactUs,
          "…and the same sources, bindings and impact");

    // The frozen old swing: no block, Unknown; its context and stamp the same if a block were there.
    const QJsonObject old = SwingStore::load(frozenOldSwingDir());
    const QJsonObject oldWith = withRig(old, rigfixture::knownRigBlock());
    const AnalysisContextRead ca = readAnalysisContext(old), cb = readAnalysisContext(oldWith);
    check(!ca.readOnly && !cb.readOnly && !ca.recorded
              && text(analysisContextJson(ca.context)) == text(analysisContextJson(cb.context)),
          "the old swing: the same legacy context with and without a block, and writable");
    rec::Recording ra, rb;
    ra.context = ca.context;
    rb.context = cb.context;
    ra.rig = readRigReference(old).reference;
    rb.rig = readRigReference(oldWith).reference;
    check(ra.rig.state() == rg::RigReference::State::Unknown && rb.rig.state() == rg::RigReference::State::Known
              && text(inputsOf(ra, old)) == text(inputsOf(rb, oldWith)),
          "the old swing reads Unknown, and its input stamp is the one it would have with a block");
}

} // namespace


// ── Test 7 (#379 step 15): the first document of every kind of shot carries the block ─────────────────────────────
// The rig as it was at the freeze (a captured shot) or the trigger (a device-only or phone-only shot), narrowed to exactly
// the rig cameras and sensors whose data went into the shot: a camera by its video or its ball track, a sensor by its
// stream; one with no data in the shot (switched off, or enabled but absent) has no entry. The id, the stateId (the
// whole state's digest) and sinceUtc are the whole state's. A device-only and a phone-only document are Known with no
// entries. Two shots either side of a calibration change hold two stateIds, and the earlier file is untouched.
QJsonObject videoEntry(const QString &alias)
{
    return QJsonObject{ { "kind", "video" }, { "alias", alias }, { "file", alias + QStringLiteral(".mp4") },
                        { "frames", QJsonObject{ { "t_us", QJsonArray{ 0, 10000 } } } },
                        { "setup", QJsonObject{ { "perspective", 2 }, { "mirrored", false }, { "fixedInPlace", true } } } };
}
QJsonObject imuEntry(const QString &serial)
{
    return QJsonObject{ { "kind", "imu" }, { "alias", serial }, { "source", QJsonObject{ { "serial", serial } } },
                        { "samples", QJsonObject{ { "count", 0 }, { "t_us", QJsonArray{} }, { "data", QJsonArray{} } } } };
}

rg::RigReference writtenRig(const QString &dir)
{
    return readRigReference(SwingStore::load(dir)).reference;
}

void testFirstDocumentsCarryTheBlock()
{
    std::printf("[Test 7] the first document of every kind of shot carries the rig it was made on\n");
    RecordingRepository &repo = testdoc::repo();
    const rg::RigReference whole = read(rigfixture::knownRigBlock());
    check(whole.state() == rg::RigReference::State::Known && whole.rigState().cameras.size() == 2
              && whole.rigState().sensors.size() == 4,
          "the fixture's rig: two cameras, four sensor placements");
    const rg::DeviceKey faceOn = whole.rigState().cameras.at(0).key();
    const rg::DeviceKey webcam = whole.rigState().cameras.at(1).key();

    // A camera shot: the face-on camera's video, the pelvis Witmotion's and the HackMotion forearm lane's streams. The
    // webcam is in the rig but recorded nothing (switched off, or absent); the thorax sensor and the palm lane neither.
    SwingExportJob job;
    job.swingId = QStringLiteral("swing_0001");
    job.swingIndex = 1;
    job.wallclockAnchorUtc = QDateTime(QDate(2026, 11, 29), QTime(10, 0), QTimeZone::UTC);
    SwingExportCamera cam;
    cam.alias  = QStringLiteral("Face-On");
    cam.rigKey = faceOn;
    SwingExportCamera off;
    off.alias  = QStringLiteral("Webcam");
    off.rigKey = webcam;
    job.cameras = { cam, off };
    job.imuPlacementBySerial = { { QStringLiteral("C6:05:20:9D:04:76"), QStringLiteral("C6:05:20:9D:04:76") },
                                 { QStringLiteral("HM0042#lowerArm"), QStringLiteral("HM0042#lowerArm") },
                                 { QStringLiteral("HM0042#palm"), QStringLiteral("HM0042#palm") } };
    job.rig = whole;
    CaptureStreams in;
    in.video          = QJsonArray{ videoEntry(QStringLiteral("Face-On")) };
    in.camerasWritten = { faceOn };
    in.sensors        = QJsonArray{ imuEntry(QStringLiteral("C6:05:20:9D:04:76")), imuEntry(QStringLiteral("HM0042#lowerArm")) };
    in.sensorSerials  = { QStringLiteral("C6:05:20:9D:04:76"), QStringLiteral("HM0042#lowerArm") };
    QTemporaryDir camDir;
    NewRecording rec;
    rec.header = captureHeaderJson(job, 1000000, 200000, in);
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(camDir.path()), rec).ok(), "a camera shot's first document written");
    const rg::RigReference c = writtenRig(camDir.path());
    QStringList sensorKeys;
    for (const rg::SensorSetup &sensor : c.rigState().sensors) sensorKeys << sensor.key.persisted();
    check(c.state() == rg::RigReference::State::Known, "…its block is Known");
    check(c.ref().state() == whole.ref().state() && c.ref().rig() == whole.ref().rig()
              && c.rigState().sinceUtc == whole.rigState().sinceUtc,
          "…with the whole state's id, stateId and sinceUtc");
    check(c.rigState().cameras.size() == 1 && c.rigState().cameras.at(0).key().persistedCameraKey() == faceOn.persistedCameraKey(),
          "…the camera with a video stream, and not the one that recorded nothing");
    check(sensorKeys == QStringList({ QStringLiteral("C6:05:20:9D:04:76"), QStringLiteral("HM0042#lowerArm") }),
          qPrintable(QStringLiteral("…exactly the sensors with a stream: %1").arg(sensorKeys.join(QStringLiteral(", ")))));
    const auto lowerArm = std::find_if(c.rigState().sensors.begin(), c.rigState().sensors.end(),
                                       [](const rg::SensorSetup &x) { return x.key.persisted() == QStringLiteral("HM0042#lowerArm"); });
    check(lowerArm != c.rigState().sensors.end() && lowerArm->calibration
              && lowerArm->calibration->method == rg::CalibrationMethod::DeviceHeld,
          "…the HackMotion lane with its deviceHeld record");

    // A camera whose encode failed but whose ball track was kept: its data went into the shot, so it is listed.
    CaptureStreams ballOnly;
    ballOnly.ballTracks = QJsonArray{ QJsonObject{ { "kind", "ball" }, { "alias", "Webcam" } } };
    QTemporaryDir ballDir;
    NewRecording ballRec;
    ballRec.header = captureHeaderJson(job, 1000000, 200000, ballOnly);
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(ballDir.path()), ballRec).ok(), "a shot with only a ball track written");
    const rg::RigReference b = writtenRig(ballDir.path());
    check(b.rigState().cameras.size() == 1 && b.rigState().cameras.at(0).key().persistedCameraKey() == webcam.persistedCameraKey()
              && b.rigState().sensors.isEmpty(),
          "…its block lists the camera whose ball track it holds, and no sensor");

    // A device-only shot and a phone-only shot: Known, no entries, the same state.
    const QByteArray csv = "Shot ID, Club, Club head Speed (m/s), Ball Speed (m/s)\r\n903, Irn, 38.9, 49.9\r\n";
    const auto reading = lm::parseLastShotCsv(csv);
    DeviceOnlyMeta meta;
    meta.swingId = QStringLiteral("swing_0002");
    meta.rig     = whole;
    QTemporaryDir lmDir, phoneDir;
    check(reading && repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(lmDir.path()), *reading, meta).ok(), "a device-only shot's document written");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(phoneDir.path()), meta).ok(), "a phone-only shot's document written");
    for (const QString &dir : { lmDir.path(), phoneDir.path() }) {
        const rg::RigReference r = writtenRig(dir);
        check(r.state() == rg::RigReference::State::Known && r.rigState().cameras.isEmpty() && r.rigState().sensors.isEmpty()
                  && r.ref().state() == whole.ref().state(),
              "…Known, with no rig camera or sensor, on the same state");
    }

    // No Rig at all (a tool): no block, as before.
    SwingExportJob noRig = job;
    noRig.rig = rg::RigReference();
    check(!captureHeaderJson(noRig, 1000000, 200000, in).contains(QStringLiteral("rig")), "no Rig: no block (Unknown)");

    // Two shots either side of a calibration change: two stateIds; the earlier file untouched.
    rg::RigState changed = whole.rigState();
    changed.sensors[0].calibration->observedAtUtc = changed.sensors[0].calibration->observedAtUtc.addSecs(60);
    const rg::RigReference after = rg::RigReference::known(RigRef(whole.ref().rig(), rg::rigStateIdOf(changed)), changed);
    const QByteArray earlier = fileBytes(camDir.path());
    SwingExportJob later = job;
    later.rig = after;
    QTemporaryDir laterDir;
    NewRecording laterRec;
    laterRec.header = captureHeaderJson(later, 1000000, 200000, in);
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(laterDir.path()), laterRec).ok(), "a shot after a calibration change written");
    check(writtenRig(laterDir.path()).ref().state() != writtenRig(camDir.path()).ref().state(),
          "…the two shots hold two stateIds");
    check(fileBytes(camDir.path()) == earlier, "…and the earlier file is byte-identical");
}

int main()
{
    pinpoint::test::IsolatedStores stores;   // the suite links pp_stores, whose stores read the settings
    testNoBlock();
    testNoneAndKnown();
    testUnreadable();
    testWriteHalf();
    passThrough("the known block", rigfixture::knownRigBlock());
    passThrough("a newer-tag block", rigfixture::newerRigBlock());
    testNotAnInput();
    testFirstDocumentsCarryTheBlock();
    std::printf("\n%s (%d failure%s)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
