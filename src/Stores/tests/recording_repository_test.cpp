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

// THE ONE DOOR TO A SWING FILE (refactor step 1.4; src/DomainModel/recording_repository.h,
// src/Stores/swing_store_repository.h): every RecordingRepository method on a temporary folder.
//
//   Test 1  create: the header, the analysis and the seeded review club; no club → no review
//   Test 2  the pose tracks always written (the setting is removed: #379 step 15); was: savePose honoured: create and writeAnalysis drop the pose
//           tracks and their stamps when it is off, and keep them when it is on
//   Test 3  writeAnalysis: the analysis replaced, capture / streams / review / the launch monitor
//           rows carried, both verdicts set from this pass (nullptr withdraws one)
//   Test 4  the empty-document guard: nothing to read → NoDocument, and nothing is created
//   Test 5  editReview merges: a rating never un-excludes; an annotation-only edit that changes
//           nothing writes nothing; cleared annotations remove their keys (and an empty block)
//   Test 6  completeCapture: a reading (rows written; follow-club stores the device club beside the captured club, never
//           over a hand-set one) and a stream arrival (pending element, then the landed file)
//   Test 7  a launch-monitor-only shot: create, isDeviceOnly, writeAnalysis with no analysis
//           (rows current → Unchanged; stale → Written, a dry run writes nothing)
//   Test 8  convert and the JSON-era sidecar: the read writes none and hands it back; writeShotCaches writes it, and
//           refuses a document rewritten since the read
//   Test 9  EVERY WRITE REFUSES A READ-ONLY DOCUMENT (HANDOFF from 1.2's review): a newer document
//           schema, or a newer analysisContext block, is never rewritten — the bytes are unchanged
//   Test 10 reanalyseAndPersist / persistReanalysis: the one write-back (the analyzer stubbed below)
//   Test 11 a reused pose (face-on or DTL) is written back byte-equal; a re-inferred one is written (the
//           "Save pose keypoints" setting is removed: #379 step 15)
//   Test 12 the launch monitor's low point (lowPointFromAttack) takes the EFFECTIVE club and the
//           RECORDED club set (step 1.6): a board correction moves it; a recorded women's set uses the
//           women's length; with neither, the declared club, as before.
//   Test 13 backfillAnalysisContext (the step-1 backfill, D4/DEC-34): a document with no block gets
//           its legacy context with the record's height and club set on the swing's date; a dry run
//           writes nothing; a recorded block, or facts that add nothing, are never written; a height
//           the document recorded wins; a junior is decided on the swing's date
//
//   Test 14 the shot kind (step 1.8, round 2): an analysis-only shot (no media; no kind written) that
//           later gets a launch-monitor reading re-analyses exactly as today — classified device-only
//           by the content rule, not analysed, its launch monitor rows kept. And the RESCUE path
//           (round 3): a device-only document written into a failed camera shot's folder records no
//           kind; a phone clip's stream then joins it, and it reads captured and re-analyses as a
//           capture, as today; a standalone one records deviceOnly
//
//   cmake --build build/tests --target recording_repository_test -j 6
//   ctest --test-dir build/tests -R '^recording_repository_test$' --output-on-failure

#include "../swing_store_repository.h"
#include "../library_conversion_store.h"   // the library's conversion door (phase 5, Q1)
#include "../session_store.h"                    // a legacy ShotRef resolves (Test 15)
#include "../session_files.h"
#include "../../DomainModel/recording_reader.h"   // ShotCaches (Test 8)
#include "../athlete_files.h"                   // the owner of a legacy session (Test 20)
#include "swing_doc_test_writes.h"               // testdoc::ref — the test's folder → ShotRef
#include "../../DomainModel/session_identity.h"
#include "../recording_header.h"                  // analysisContextJson (Test 12), the header (Test 14)
#include "../swing_video_writer.h"                    // SwingExportJob (Test 14)
#include "../../Vocabulary/Club/club_standards.h"            // standardClub (Test 12)
#include "../../Vocabulary/Club/club_vocabulary.h"           // the one club rule (Test 6, refactor 6.2)
#include "../../LaunchMonitor/inferred/lm_inferred_reads.h" // lmLowPointFromAttack (Test 12)
#include "../swing_doc.h"
#include "../swing_paths.h"
#include "../swing_store.h"
#include "../../Analysis/reanalyse_and_persist.h"
#include "../../Vocabulary/Analysis/swing_analysis.h"
#include "../../Analysis/capture_integrity_check.h"
#include "../../IMU/imu_refusion_check.h"
#include "../../Vocabulary/LaunchMonitor/launch_monitor_reading.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonArray>
#include <QTimeZone>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUuid>

#include <atomic>
#include <functional>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "../../Core/tests/isolated_stores.h"   // #187: the suite links pp_stores, whose stores read the settings
#include "../../DomainModel/tests/write_keys_for_tests.h"   // the tests' write keys (phase 3b)

// THE ANALYZER, STUBBED: reanalyseAndPersist's analysis half is reanalyzeShot, which needs the
// whole pipeline. This test is about the write half, so the analysis it gets is the one set here.
namespace {
pinpoint::analysis::ReanalyzeResult g_reanalysis;
int g_reanalysisCalls = 0;
}
namespace pinpoint::analysis {
ReanalyzeResult reanalyzeShot(const RecordingSource &, const ReanalyzeOptions &)
{
    ++g_reanalysisCalls;
    return g_reanalysis;
}
} // namespace pinpoint::analysis

// The reading door the write-back is handed; the stubbed analysis never reads through it.
namespace {
struct NullReader final : pinpoint::RecordingReader {
    // Never called (the analysis is the stub above), and never makes a LoadedRecording: that would pull
    // the window's code into a test of the write half.
    pinpoint::LoadedRecording load(const pinpoint::ShotRef &, const pinpoint::RecordingLoadOptions &) override
    {
        std::abort();
    }
} g_reader;

// The write-back as a tool makes it (refactor step 3.4b-ii: reanalyseAndPersist takes the shot's write, its
// RecordingSource and its kind): the repository's writeAnalysis by the ShotRef, the shot read through `g_reader`.
pinpoint::analysis::PersistedReanalysis reanalyseThrough(pinpoint::RecordingRepository &repo,
                                                         const pinpoint::ShotRef &ref,
                                                         const pinpoint::PersistOptions &options)
{
    const pinpoint::analysis::AnalysisWrite write = [&repo, ref](const pinpoint::AnalysisOutcome &o,
                                                                const pinpoint::PersistOptions &opt) {
        return repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), ref, o, opt);
    };
    const pinpoint::RecordingSource source(
        ref, std::shared_ptr<pinpoint::RecordingReader>(&g_reader, [](pinpoint::RecordingReader *) {}));
    return pinpoint::analysis::reanalyseAndPersist(write, source, repo.isDeviceOnly(ref), options);
}
pinpoint::analysis::AnalysisWrite writeTo(pinpoint::RecordingRepository &repo, const pinpoint::ShotRef &ref)
{
    return [&repo, ref](const pinpoint::AnalysisOutcome &o, const pinpoint::PersistOptions &opt) {
        return repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), ref, o, opt);
    };
}
}

using namespace pinpoint;

namespace {

int g_fail = 0;
void check(bool ok, const char *label)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++g_fail;
}

// A camera shot's header: schema, clock, capture (club + impact), one video stream.
QJsonObject cameraHeader(const QString &capturedClub = QStringLiteral("DRIVER"))
{
    return QJsonObject{
        { QStringLiteral("schema"), QStringLiteral("pinpoint.swing/2") },
        { QStringLiteral("clock"),  QJsonObject{ { QStringLiteral("t0_us"), 0 },
                                                 { QStringLiteral("unit"), QStringLiteral("us") } } },
        { QStringLiteral("capture"), QJsonObject{
              { QStringLiteral("impactUs"), 1000000 },
              { QStringLiteral("club"), QJsonObject{ { QStringLiteral("name"), capturedClub },
                                                     { QStringLiteral("lengthMm"), 1143 } } } } },
        { QStringLiteral("streams"), QJsonArray{ QJsonObject{
              { QStringLiteral("kind"), QStringLiteral("video") },
              { QStringLiteral("alias"), QStringLiteral("FaceOn") },
              { QStringLiteral("file"), QStringLiteral("FaceOn.mp4") } } } },
    };
}

// An analysis with a pose track (and its stamp) and a score.
analysis::SwingAnalysis poseAnalysis(int score)
{
    analysis::SwingAnalysis a;
    a.timeBase      = analysis::TimeBase::Window;
    a.score.overall = score;
    a.versions.pose = 1;
    analysis::PoseFrame2D pf;
    pf.t_us = 1000000;
    pf.kp[9] = QPointF(0.4, 0.5);
    pf.conf[9] = 0.9f;
    a.pose2d.camera = 0;
    a.pose2d.frames.push_back(pf);
    a.phases.push_back({ analysis::Phase::Impact, 1000000, 1.0f });
    return a;
}

lm::LaunchMonitorReading reading(double clubheadMph)
{
    lm::LaunchMonitorReading r;
    r.deviceShotId  = QStringLiteral("7");
    r.deviceKind    = QStringLiteral("fsx2020");
    r.clubheadSpeed = clubheadMph;
    r.ballSpeed     = 130.0;
    r.launchAngle   = 14.0;
    return r;
}

QJsonObject doc(const QString &dir) { return SwingStore::load(dir); }
QJsonObject review(const QString &dir) { return doc(dir).value(QStringLiteral("review")).toObject(); }

bool hasMetric(const QJsonObject &root, const QString &key)
{
    for (const QJsonValue &v : root.value(QStringLiteral("analysis")).toObject()
                                   .value(QStringLiteral("metrics")).toArray())
        if (v.toObject().value(QStringLiteral("key")).toString() == key)
            return true;
    return false;
}

QByteArray bytesOf(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// ── Test 1 ────────────────────────────────────────────────────────────────────────────────────
void testCreate(RecordingRepository &repo)
{
    std::printf("[Test 1] create\n");
    QTemporaryDir t;
    const analysis::SwingAnalysis a = poseAnalysis(71);
    NewRecording rec;
    rec.header     = cameraHeader();
    rec.analysis   = &a;
    rec.reviewClub = QStringLiteral("7 IRON");
    const WriteResult w = repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec);
    check(w.status == WriteResult::Status::Written && w.ok() && w.changed(), "the first write is Written");
    const QJsonObject root = doc(t.path());
    check(root.value(QStringLiteral("schema")).toString() == QLatin1String("pinpoint.swing/2"), "the schema stamped");
    check(root.value(QStringLiteral("streams")).toArray().size() == 1, "the streams written");
    check(root.value(QStringLiteral("analysis")).toObject().contains(QStringLiteral("pose2d")), "the analysis written");
    check(review(t.path()).value(QStringLiteral("club")).toString() == QLatin1String("7 IRON")
              && review(t.path()).value(QStringLiteral("rating")).toInt() == 0,
          "review.club seeded with the session's club");
    check(root.contains(QStringLiteral("summary")), "the summary block rides inside");
    check(!SwingDocWriter::takeJustWritten(t.path()).isEmpty(), "the just-written cache holds it (one reader)");

    QTemporaryDir t2;
    NewRecording bare;
    bare.header = cameraHeader();
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t2.path()), bare).ok(), "a header-only create");
    check(!doc(t2.path()).contains(QStringLiteral("review")), "no club: no review block");
    check(!doc(t2.path()).contains(QStringLiteral("analysis")), "no analysis: no analysis block");
}

// ── Test 2 ────────────────────────────────────────────────────────────────────────────────────
void testSavePose(RecordingRepository &repo)
{
    std::printf("[Test 2] the pose tracks are always written (#379 step 15: no setting drops them)\n");
    const analysis::SwingAnalysis a = poseAnalysis(60);
    const auto hasPose = [](const QString &dir) {
        const QJsonObject an = doc(dir).value(QStringLiteral("analysis")).toObject();
        return an.contains(QStringLiteral("pose2d"));
    };
    const auto hasPoseStamp = [](const QString &dir) {
        return doc(dir).value(QStringLiteral("analysis")).toObject()
                   .value(QStringLiteral("versions")).toObject().contains(QStringLiteral("pose"));
    };

    QTemporaryDir t;
    NewRecording rec;
    rec.header   = cameraHeader();
    rec.analysis = &a;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "create");
    check(hasPose(t.path()) && hasPoseStamp(t.path()), "...the pose track and its stamp written");

    AnalysisOutcome outcome;
    outcome.analysis = &a;
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome, PersistOptions{}).ok(), "the write-back");
    check(hasPose(t.path()) && hasPoseStamp(t.path()), "...the pose track and its stamp written back");
}

// ── Test 3 ────────────────────────────────────────────────────────────────────────────────────
void testWriteAnalysis(RecordingRepository &repo)
{
    std::printf("[Test 3] writeAnalysis\n");
    QTemporaryDir t;
    const analysis::SwingAnalysis first = poseAnalysis(40);
    NewRecording rec;
    rec.header = cameraHeader();
    rec.header[QStringLiteral("captureIntegrity")] = QJsonObject{ { QStringLiteral("holes"), 3 } };
    rec.analysis   = &first;
    rec.reviewClub = QStringLiteral("DRIVER");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "a captured shot");
    ReviewEdit e;
    e.rating = 4;
    e.note   = QStringLiteral("good tempo");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), e).ok(), "rated and noted");
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(92.0)).ok(), "a launch monitor reading folded in");
    check(hasMetric(doc(t.path()), QStringLiteral("lm.clubheadSpeed")), "...its lm. row is in the analysis");

    const analysis::SwingAnalysis second = poseAnalysis(88);
    ImuRefusionVerdict imu;
    imu.ok             = false;
    imu.sourcesChecked = 1;
    imu.worstMaxDeg    = 2.5;
    AnalysisOutcome outcome;
    outcome.analysis     = &second;
    outcome.imuIntegrity = &imu;   // captureIntegrity nullptr: this pass reached no verdict
    const WriteResult w = repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome);
    check(w.status == WriteResult::Status::Written, "the write-back is Written");
    const QJsonObject root = doc(t.path());
    check(overallScoreFromAnalysis(root.value(QStringLiteral("analysis")).toObject()) == 88, "the analysis replaced");
    check(review(t.path()).value(QStringLiteral("rating")).toInt() == 4
              && review(t.path()).value(QStringLiteral("note")).toString() == QLatin1String("good tempo")
              && review(t.path()).value(QStringLiteral("club")).toString() == QLatin1String("DRIVER"),
          "the review rides through untouched");
    check(root.value(QStringLiteral("streams")).toArray().size() == 1
              && root.value(QStringLiteral("capture")).toObject().value(QStringLiteral("impactUs")).toInt() == 1000000,
          "capture and streams ride through");
    check(root.contains(QStringLiteral("launchMonitor")) && hasMetric(root, QStringLiteral("lm.clubheadSpeed")),
          "the launch monitor block and its rows are carried across");
    check(root.value(QStringLiteral("imuIntegrity")).toObject().value(QStringLiteral("sourcesChecked")).toInt() == 1,
          "this pass's IMU verdict written");
    check(!root.contains(QStringLiteral("captureIntegrity")),
          "the capture-time capture verdict withdrawn (this pass reached none)");
    // The whole-shot gate records are appended once, in the writer: written twice, still one set.
    const QJsonArray gates1 = root.value(QStringLiteral("analysis")).toObject().value(QStringLiteral("gates")).toArray();
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome).ok(), "the same write-back again");
    const QJsonArray gates2 = doc(t.path()).value(QStringLiteral("analysis")).toObject()
                                  .value(QStringLiteral("gates")).toArray();
    check(gates1 == gates2, "the gate records do not accumulate");
}

// ── Test 4 ────────────────────────────────────────────────────────────────────────────────────
void testEmptyDocumentGuard(RecordingRepository &repo)
{
    std::printf("[Test 4] the empty-document guard\n");
    QTemporaryDir t;
    const analysis::SwingAnalysis a = poseAnalysis(50);
    AnalysisOutcome outcome;
    outcome.analysis = &a;
    const WriteResult w = repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome);
    check(w.status == WriteResult::Status::NoDocument && !w.ok() && !w.error.isEmpty(),
          "no document to read: NoDocument, with the reason");
    check(!SwingStore::hasDocument(t.path()), "...and no partial document was written");
    ReviewEdit e;
    e.rating = 3;
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), e).status == WriteResult::Status::NoDocument
              && !SwingStore::hasDocument(t.path()),
          "a review edit on a folder with no document writes nothing");
}

// ── Test 5 ────────────────────────────────────────────────────────────────────────────────────
void testEditReview(RecordingRepository &repo)
{
    std::printf("[Test 5] editReview merges\n");
    QTemporaryDir t;
    NewRecording rec;
    rec.header = cameraHeader();
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "a shot nobody reviewed");

    ReviewEdit board;
    board.excluded     = true;
    board.clubOverride = QStringLiteral(" 7 IRON ");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), board).status == WriteResult::Status::Written, "the board's annotations");
    check(review(t.path()).value(QStringLiteral("excluded")).toBool()
              && review(t.path()).value(QStringLiteral("clubOverride")).toString() == QLatin1String("7 IRON")
              && !review(t.path()).contains(QStringLiteral("club")),
          "written (trimmed), and the club NOT touched (no stub acquired)");

    ReviewEdit stars;
    stars.rating = 9;
    stars.note   = QStringLiteral("n");
    stars.club   = QStringLiteral("DRIVER");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), stars).ok(), "a rating edit");
    check(review(t.path()).value(QStringLiteral("rating")).toInt() == 5, "the rating clamped to 5");
    check(review(t.path()).value(QStringLiteral("excluded")).toBool()
              && review(t.path()).value(QStringLiteral("clubOverride")).toString() == QLatin1String("7 IRON"),
          "a star rating never un-excludes the shot (merged, not replaced)");

    const QByteArray before = bytesOf(SwingStore::ppswPath(t.path()));
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), board).status == WriteResult::Status::Unchanged,
          "the same annotations again: Unchanged");
    check(bytesOf(SwingStore::ppswPath(t.path())) == before, "...and the file was not rewritten");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), stars).status == WriteResult::Status::Written,
          "the same rating again still rewrites (it always has: it re-indexes)");

    ReviewEdit clear;
    clear.excluded     = false;
    clear.clubOverride = QString();
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), clear).ok(), "the annotations cleared");
    check(!review(t.path()).contains(QStringLiteral("excluded"))
              && !review(t.path()).contains(QStringLiteral("clubOverride"))
              && review(t.path()).value(QStringLiteral("club")).toString() == QLatin1String("DRIVER"),
          "their keys removed, the popover's fields kept");

    QTemporaryDir t2;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t2.path()), rec).ok(), "another shot nobody reviewed");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t2.path()), board).ok() && repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t2.path()), clear).ok(),
          "annotated, then cleared");
    check(!doc(t2.path()).contains(QStringLiteral("review")),
          "a block that held only annotations goes away when they are cleared");
}

// ── Test 6 ────────────────────────────────────────────────────────────────────────────────────
void testCompleteCapture(RecordingRepository &repo)
{
    std::printf("[Test 6] completeCapture\n");
    QTemporaryDir t;
    const analysis::SwingAnalysis a = poseAnalysis(55);
    NewRecording rec;
    rec.header     = cameraHeader(QStringLiteral("DRIVER"));
    rec.analysis   = &a;                         // capture seeds no review.club (refactor 6.2)
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "a captured shot, under the session's club");
    check(!doc(t.path()).value(QStringLiteral("review")).toObject().contains(QStringLiteral("club")),
          "...with no seeded review.club");

    // FOLLOW-CLUB ON (R-CLUB-1, DEC-133): the device's club is stored BESIDE the captured club, which survives.
    const QJsonObject premierClub{ { QStringLiteral("name"), QStringLiteral("7 IRON") },
                                   { QStringLiteral("lengthMm"), 940 } };
    const QJsonObject before = doc(t.path());
    bool replaced = false;
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(85.0), premierClub, &replaced).ok() && replaced,
          "a reading naming another club: follow-club changes the shot's one club");
    const QJsonObject root = doc(t.path());
    const QJsonObject cap  = root.value(QStringLiteral("capture")).toObject();
    check(cap.value(QStringLiteral("club")).toObject() == before.value(QStringLiteral("capture")).toObject().value(QStringLiteral("club")).toObject()
              && cap.value(QStringLiteral("club")).toObject().value(QStringLiteral("name")).toString() == QLatin1String("DRIVER")
              && root.value(QStringLiteral("analysisContext")) == before.value(QStringLiteral("analysisContext")),
          "...the captured club survives: capture.club and the analysis context untouched");
    check(cap.value(QStringLiteral("deviceClub")).toObject() == premierClub,
          "...the device club stored beside it, geometry and all (capture.deviceClub)");
    check(!review(t.path()).contains(QStringLiteral("club")) && swingDocEffectiveClub(root) == QLatin1String("7 IRON")
              && swingDocDeclaredClub(root) == QLatin1String("7 IRON"),
          "...the review untouched, and the one club is the device's");
    check(hasMetric(root, QStringLiteral("lm.clubheadSpeed")) && root.contains(QStringLiteral("launchMonitor")),
          "...and the reading's rows and raw block are written");
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(85.0), premierClub, &replaced).ok() && !replaced,
          "the same device club again changes nothing");

    ReviewEdit hand;
    hand.rating = 0;
    hand.note   = QString();
    hand.club   = QStringLiteral("PW");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), hand).ok(), "the golfer sets the club by hand");
    const QJsonObject hybridClub{ { QStringLiteral("name"), QStringLiteral("4 HYBRID") } };
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(85.0), hybridClub, &replaced).ok() && !replaced,
          "follow-club never stands above a hand-set club");
    const QJsonObject after = doc(t.path());
    check(after.value(QStringLiteral("capture")).toObject().value(QStringLiteral("deviceClub")).toObject() == hybridClub
              && review(t.path()).value(QStringLiteral("club")).toString() == QLatin1String("PW")
              && swingDocEffectiveClub(after) == QLatin1String("PW")
              && after.value(QStringLiteral("capture")).toObject().value(QStringLiteral("club")).toObject().value(QStringLiteral("name")).toString() == QLatin1String("DRIVER"),
          "...its device club is still recorded beside the captured one; the hand-set club is the one club");

    // FOLLOW-CLUB OFF: no club handed in, nothing stored.
    QTemporaryDir off;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(off.path()), rec).ok()
              && repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(off.path()), reading(85.0), QJsonObject(), &replaced).ok() && !replaced,
          "follow-club off: a reading with no club to follow");
    check(!doc(off.path()).value(QStringLiteral("capture")).toObject().contains(QStringLiteral("deviceClub"))
              && swingDocEffectiveClub(doc(off.path())) == QLatin1String("DRIVER"),
          "...no device club, the captured club is the one club");

    // A stream arrival: pending (no file), then landed.
    StreamArrival pending;
    pending.alias            = QStringLiteral("phoneWide");
    pending.origin.transport = QStringLiteral("ppcp");
    pending.origin.transfer  = QStringLiteral("requested");
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), pending).ok(), "a clip asked for");
    const auto phone = [&t] {
        for (const QJsonValue &v : doc(t.path()).value(QStringLiteral("streams")).toArray())
            if (v.toObject().value(QStringLiteral("alias")).toString() == QLatin1String("phoneWide"))
                return v.toObject();
        return QJsonObject();
    };
    check(!phone().isEmpty() && !phone().contains(QStringLiteral("file")),
          "...its element recorded with no file (inert to every reader)");
    StreamArrival landed = pending;
    landed.origin.transfer = QStringLiteral("complete");
    landed.fileName        = QStringLiteral("phoneWide.mov");
    landed.frameTUs        = { 0, 4166, 8333 };
    landed.playbackFps     = 240.0;
    landed.framesClock     = QString::fromLatin1(SwingStore::kFramesClockClip);
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), landed).ok(), "the clip lands");
    check(phone().value(QStringLiteral("file")).toString() == QLatin1String("phoneWide.mov")
              && phone().value(QStringLiteral("frames")).toObject().value(QStringLiteral("t_us")).toArray().size() == 3
              && !SwingStore::streamOnWindowClock(phone()),
          "...the same element names the file, its frames and their clock");
    check(doc(t.path()).value(QStringLiteral("streams")).toArray().size() == 2, "...one element, not two");
    StreamArrival noAlias;
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), noAlias).status == WriteResult::Status::Failed,
          "an arrival with no alias is refused");
}

// ── Test 7 ────────────────────────────────────────────────────────────────────────────────────
void testDeviceOnly(RecordingRepository &repo)
{
    std::printf("[Test 7] a launch-monitor-only shot\n");
    QTemporaryDir t;
    DeviceOnlyMeta meta;
    meta.swingId     = QStringLiteral("swing_0003");
    meta.swingIndex  = 3;
    meta.sessionId   = QStringLiteral("2026-11-14_session_01");
    meta.athleteName = QStringLiteral("Test Golfer");
    meta.club        = QStringLiteral("7 IRON");
    meta.wallclockMs = 1794000000000;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(80.0), meta).ok(), "created from the reading alone");
    check(repo.isDeviceOnly(testdoc::ref(t.path())), "isDeviceOnly");
    check(hasMetric(doc(t.path()), QStringLiteral("lm.clubheadSpeed")), "its lm. rows written");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(QTemporaryDir().path() + QStringLiteral("/x")), lm::LaunchMonitorReading{}, meta).status
              == WriteResult::Status::Failed,
          "a reading with no values is refused");

    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), AnalysisOutcome{}).status == WriteResult::Status::Unchanged,
          "re-analysed: its rows are current, nothing written");
    // Make them stale: a document whose rows were written before a derivation existed.
    QJsonObject root = doc(t.path());
    QJsonObject an = root.value(QStringLiteral("analysis")).toObject();
    an[QStringLiteral("metrics")] = QJsonArray{};
    root[QStringLiteral("analysis")] = an;
    check(SwingStore::save(t.path(), root), "its rows emptied (an older document)");
    const QByteArray before = bytesOf(SwingStore::ppswPath(t.path()));
    PersistOptions dry;
    dry.dryRun = true;
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), AnalysisOutcome{}, dry).status == WriteResult::Status::Written,
          "a dry run says it WOULD write");
    check(bytesOf(SwingStore::ppswPath(t.path())) == before, "...and writes nothing");
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), AnalysisOutcome{}).status == WriteResult::Status::Written
              && hasMetric(doc(t.path()), QStringLiteral("lm.clubheadSpeed")),
          "re-analysed: the rows derived again from the recorded reading");

    QTemporaryDir camera;
    NewRecording rec;
    rec.header = cameraHeader();
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(camera.path()), rec).ok() && !repo.isDeviceOnly(testdoc::ref(camera.path())),
          "a camera shot is not device-only");
    check(!repo.isDeviceOnly(testdoc::ref(QTemporaryDir().path())), "nor is a folder with no document");
}

// ── Test 8 ────────────────────────────────────────────────────────────────────────────────────
void writeJsonDoc(const QString &dir, const QJsonObject &root)
{
    QDir().mkpath(dir);
    QFile f(SwingStore::jsonPath(dir));
    if (f.open(QIODevice::WriteOnly))
        f.write(QJsonDocument(root).toJson());
}

// THE LIBRARY'S CONVERSION DOOR (the Storage panel's "Convert library"; the shot-ownership plan's phase 5, Q1): it counts a
// library's JSON-era swings and converts them all, as the panel's own worker did — each one proven, its JSON gone — and
// counts none after.
void testLibraryConversion()
{
    std::printf("[Test 8b] the library's conversion door\n");
    QTemporaryDir t;
    const QString lib = t.path() + QStringLiteral("/library");
    const QString session = lib + QStringLiteral("/Test-Golfer/2026-01-02_Test-Golfer_Swing_01");
    QDir().mkpath(session);
    QFile f(session + QStringLiteral("/session.json"));
    if (f.open(QIODevice::WriteOnly))
        f.write(QJsonDocument(QJsonObject{
            { QStringLiteral("schema"), QStringLiteral("pinpoint.session/1") },
            { QStringLiteral("sessionId"), QUuid::createUuid().toString(QUuid::WithoutBraces) },
            { QStringLiteral("athleteId"), QUuid::createUuid().toString(QUuid::WithoutBraces) },
            { QStringLiteral("type"), QStringLiteral("swing") }, { QStringLiteral("status"), QStringLiteral("ended") },
            { QStringLiteral("startedAt"), QStringLiteral("2026-01-02T10:00:00.000Z") },
            { QStringLiteral("endedAt"), QStringLiteral("2026-01-02T11:00:00.000Z") } }).toJson());
    f.close();
    QJsonObject legacy = cameraHeader();
    legacy[QStringLiteral("schema")] = QStringLiteral("pinpoint.swing/1");
    writeJsonDoc(session + QStringLiteral("/swing_0001"), legacy);
    writeJsonDoc(session + QStringLiteral("/swing_0002"), legacy);

    const LibraryConversionStore conversion;
    check(conversion.pendingSwings(lib) == 2, "the library's two JSON-era swings are counted");
    std::atomic_bool abort{ false };
    int total = -1, steps = 0;
    LibraryConversion::Progress progress;
    progress.started = [&total](int n) { total = n; };
    progress.step    = [&steps](int, int, const QString &) { ++steps; };
    const LibraryConversion::Outcome out = conversion.convertAll(lib, abort, progress);
    check(out.converted == 2 && out.failed == 0 && total == 2 && steps == 2, "both converted, the progress told each step");
    check(SwingStore::info(session + QStringLiteral("/swing_0001")).format == SwingStore::Format::Ppsw
              && !QFile::exists(SwingStore::jsonPath(session + QStringLiteral("/swing_0002"))),
          "...each one's swing.ppsw in place, its JSON gone");
    check(conversion.pendingSwings(lib) == 0, "...and none counted after");
}

void testConvertAndSidecar(RecordingRepository &repo)
{
    std::printf("[Test 8] convert and the JSON-era sidecar\n");
    QTemporaryDir t;
    QJsonObject legacy = cameraHeader();
    legacy[QStringLiteral("schema")] = QStringLiteral("pinpoint.swing/1");
    writeJsonDoc(t.path(), legacy);

    const PersistedShot ps = SwingDocReader::readSwingJson(t.path());
    check(ps.ok, "a JSON-era swing reads");
    // THE READ WRITES NOTHING; the summary it parsed comes back for the Shot to keep (the shot-ownership plan's phase 5).
    ShotCaches rebuilt;
    const ShotSummary sum = repo.readSummary(testdoc::ref(t.path()), /*parseIfUnindexed=*/true, &rebuilt);
    check(sum.ok && rebuilt.any() && !rebuilt.summary.isEmpty() && !rebuilt.grid
              && !QFile::exists(SwingStore::legacySummaryPath(t.path())),
          "readSummary parses it, writes no sidecar, and hands the summary back stamped");
    ShotCaches stale = rebuilt;
    stale.stamp.size += 1;   // a document rewritten since the read
    check(repo.writeShotCaches(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), stale, RecordingRepository::CacheLockWait::None).status == WriteResult::Status::Unchanged
              && !QFile::exists(SwingStore::legacySummaryPath(t.path())),
          "writeShotCaches refuses caches of a document rewritten since (Unchanged, nothing written)");
    check(repo.writeShotCaches(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rebuilt, RecordingRepository::CacheLockWait::None).status == WriteResult::Status::Written
              && QFile::exists(SwingStore::legacySummaryPath(t.path())),
          "its summary sidecar is written by writeShotCaches");
    ShotCaches again;
    check(repo.readSummary(testdoc::ref(t.path()), true, &again).ok && !again.any(),
          "...and the next read is served by it (nothing to keep)");

    const ConversionResult c = repo.convert(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), /*deleteJson=*/true);
    check(c.outcome == ConversionResult::Outcome::Converted && c.jsonBytes > 0 && c.ppswBytes > 0,
          "converted, proven");
    check(SwingStore::info(t.path()).format == SwingStore::Format::Ppsw
              && !QFile::exists(SwingStore::jsonPath(t.path()))
              && !QFile::exists(SwingStore::legacySummaryPath(t.path())),
          "...swing.ppsw in place, the JSON and its sidecar gone");
    check(repo.convert(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), true).outcome == ConversionResult::Outcome::AlreadyConverted, "again: already");
    check(repo.convert(pinpoint::WriteKeysForTests::shot(), testdoc::ref(QTemporaryDir().path()), true).outcome == ConversionResult::Outcome::NoDocument,
          "no document: NoDocument");
    check(repo.writeShotCaches(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rebuilt, RecordingRepository::CacheLockWait::None).status == WriteResult::Status::Unchanged
              && !QFile::exists(SwingStore::legacySummaryPath(t.path())),
          "a swing.ppsw has no sidecar: the old caches are Unchanged, nothing written");
    ShotCaches none;
    check(repo.readSummary(testdoc::ref(t.path()), true, &none).ok && !none.any(), "...and a .ppsw read hands none back");
}

// ── Test 9b (#379 step 15; R-REC-1) ─────────────────────────────────────────────────────────────
// A FIRST WRITE NEVER REPLACES A DOCUMENT: every create overload refuses a shot that already has one, whoever wrote it
// and whatever this build makes of it, and leaves its bytes as they were. A later part is a late part (completeCapture),
// never a second first document.
void testCreateRefusesAnExistingDocument(RecordingRepository &repo)
{
    std::printf("[Test 9b] create never replaces an existing document\n");
    const analysis::SwingAnalysis a = poseAnalysis(78);
    const auto refusesOver = [&](const QString &label, const std::function<WriteResult(const ShotRef &)> &first) {
        QTemporaryDir t;
        check(first(testdoc::ref(t.path())).ok(), qPrintable(label + QStringLiteral(": the first document written")));
        const QByteArray before = bytesOf(SwingStore::ppswPath(t.path()));
        const auto refused = [&](const WriteResult &w, const char *what) {
            check(!w.ok() && !w.error.isEmpty() && bytesOf(SwingStore::ppswPath(t.path())) == before,
                  qPrintable(label + QStringLiteral(": ") + QLatin1String(what) + QStringLiteral(" refused, bytes unchanged")));
        };
        NewRecording rec;
        rec.header   = cameraHeader();
        rec.analysis = &a;
        refused(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec), "a camera create over it");
        DeviceOnlyMeta meta;
        meta.swingId = QStringLiteral("swing_0001");
        refused(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(80.0), meta), "a device-only create over it");
        refused(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), meta), "a phone-only (header-only) create over it");
    };
    refusesOver(QStringLiteral("over a camera document"), [&](const ShotRef &ref) {
        NewRecording rec;
        rec.header   = cameraHeader();
        rec.analysis = &a;
        return repo.create(pinpoint::WriteKeysForTests::shot(), ref, rec);
    });
    refusesOver(QStringLiteral("over a device-only document"), [&](const ShotRef &ref) {
        DeviceOnlyMeta meta;
        meta.swingId = QStringLiteral("swing_0001");
        return repo.create(pinpoint::WriteKeysForTests::shot(), ref, reading(70.0), meta);
    });
    refusesOver(QStringLiteral("over a phone-only document"), [&](const ShotRef &ref) {
        DeviceOnlyMeta facts;
        facts.club = QStringLiteral("7 IRON");
        return repo.create(pinpoint::WriteKeysForTests::shot(), ref, facts);
    });
}


// ── Test 9c (#379 step 15): a phone clip's bytes, written once, and a re-sent clip after a crash ───────────────────
// writeClipFile never writes over a file. A clip re-sent after a crash between its write and the ledger's save is the
// SAME bytes: it is already stored, so the write is Unchanged (ok) and the filer goes on to record it and commit it — a
// clip left on disk that nothing references would be lost. Different bytes under the same name are refused.
void testClipFileWrittenOnce(RecordingRepository &repo)
{
    std::printf("[Test 9c] a phone clip's bytes: written once; the same clip again is already stored\n");
    QTemporaryDir t;
    const ShotRef ref = testdoc::ref(t.path());
    const QByteArray clip(4096, 'C');
    const WriteResult first = repo.writeClipFile(pinpoint::WriteKeysForTests::shot(), ref, QStringLiteral("phone.mov"), clip);
    check(first.changed(), "the clip written");
    const WriteResult again = repo.writeClipFile(pinpoint::WriteKeysForTests::shot(), ref, QStringLiteral("phone.mov"), clip);
    check(again.ok() && !again.changed(), "the same bytes again (a re-sent clip after a crash): already stored, Unchanged");
    const WriteResult other = repo.writeClipFile(pinpoint::WriteKeysForTests::shot(), ref, QStringLiteral("phone.mov"), QByteArray(4096, 'D'));
    check(!other.ok() && bytesOf(t.path() + QStringLiteral("/phone.mov")) == clip,
          "different bytes under the same name: refused, the stored clip untouched");
}

// ── Test 9 ────────────────────────────────────────────────────────────────────────────────────
void testReadOnlyRefused(RecordingRepository &repo)
{
    std::printf("[Test 9] every write refuses a read-only (newer) document\n");
    const analysis::SwingAnalysis a = poseAnalysis(77);

    const auto refusesAll = [&](const QString &label, const QJsonObject &newer) {
        QTemporaryDir t;
        check(SwingStore::save(t.path(), newer), qPrintable(label + QStringLiteral(": saved by a newer build")));
        const QByteArray before = bytesOf(SwingStore::ppswPath(t.path()));
        const auto refused = [&](const WriteResult &w, const char *what) {
            check(w.status == WriteResult::Status::ReadOnly && !w.error.isEmpty()
                      && bytesOf(SwingStore::ppswPath(t.path())) == before,
                  qPrintable(label + QStringLiteral(": ") + QLatin1String(what) + QStringLiteral(" refused, bytes unchanged")));
        };
        NewRecording rec;
        rec.header   = cameraHeader();
        rec.analysis = &a;
        refused(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec), "create over it");
        DeviceOnlyMeta meta;
        meta.swingId = QStringLiteral("swing_0001");
        refused(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(80.0), meta), "a device-only create over it");
        AnalysisOutcome outcome;
        outcome.analysis = &a;
        refused(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome), "writeAnalysis");
        PersistOptions dry;
        dry.dryRun = true;
        refused(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome, dry), "a dry-run writeAnalysis");
        refused(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), AnalysisOutcome{}), "writeAnalysis with no analysis (the rows)");
        ReviewEdit stars;
        stars.rating = 5;
        refused(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), stars), "editReview (a rating)");
        ReviewEdit board;
        board.excluded = true;
        refused(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), board), "editReview (an annotation)");
        bool replaced = true;
        refused(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(90.0), QJsonObject{ { QStringLiteral("name"), QStringLiteral("PW") } },
                                     &replaced),
                "completeCapture (a reading)");
        check(!replaced, qPrintable(label + QStringLiteral(": ...and no club was replaced")));
        StreamArrival arrival;
        arrival.alias = QStringLiteral("phoneWide");
        refused(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), arrival), "completeCapture (a stream arrival)");
        AthleteRecordFacts facts;
        facts.heightM = 1.80;
        refused(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), facts), "backfillAnalysisContext");
        refused(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), facts, dry), "a dry-run backfillAnalysisContext");
    };

    QJsonObject newerSchema = cameraHeader();
    newerSchema[QStringLiteral("schema")] = QStringLiteral("pinpoint.swing/9");
    refusesAll(QStringLiteral("a newer document schema"), newerSchema);

    QJsonObject newerBlock = cameraHeader();
    newerBlock[QStringLiteral("analysisContext")] =
        QJsonObject{ { QStringLiteral("schema"), QStringLiteral("pinpoint.analysisContext/7") } };
    refusesAll(QStringLiteral("a newer analysisContext block"), newerBlock);

    // The same rule for the conversion of a JSON-era document: the JSON is left exactly as it was.
    QTemporaryDir j;
    writeJsonDoc(j.path(), newerSchema);
    const QByteArray json = bytesOf(SwingStore::jsonPath(j.path()));
    const ConversionResult c = repo.convert(pinpoint::WriteKeysForTests::shot(), testdoc::ref(j.path()), true);
    check(c.outcome == ConversionResult::Outcome::Failed && !c.error.isEmpty(), "convert of a newer JSON document: Failed");
    check(bytesOf(SwingStore::jsonPath(j.path())) == json && !QFile::exists(SwingStore::ppswPath(j.path())),
          "...the JSON untouched, no swing.ppsw written");

    // And this build's own documents stay writable.
    QTemporaryDir ok;
    check(SwingStore::save(ok.path(), cameraHeader()), "a document of this build's schema");
    ReviewEdit stars;
    stars.rating = 2;
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(ok.path()), stars).status == WriteResult::Status::Written, "...is written");
}

// ── Test 10 ───────────────────────────────────────────────────────────────────────────────────
void testReanalyseAndPersist(RecordingRepository &repo)
{
    std::printf("[Test 10] reanalyseAndPersist / persistReanalysis\n");
    using namespace pinpoint::analysis;
    QTemporaryDir t;
    const SwingAnalysis captured = poseAnalysis(30);
    NewRecording rec;
    rec.header     = cameraHeader();
    rec.header[QStringLiteral("imuIntegrity")] = QJsonObject{ { QStringLiteral("sourcesChecked"), 2 } };
    rec.analysis   = &captured;
    rec.reviewClub = QStringLiteral("DRIVER");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "a captured shot");

    g_reanalysis = ReanalyzeResult{};
    g_reanalysis.ok = true;
    g_reanalysis.analysis.score  = 91;
    g_reanalysis.analysis.detail = std::make_shared<SwingAnalysis>(poseAnalysis(91));
    CaptureIntegrityVerdict cv;
    cv.camerasChecked = 1;
    g_reanalysis.captureIntegrity = cv;   // imuIntegrity nullopt: this pass could not check one
    g_reanalysisCalls = 0;
    const PersistedReanalysis p = reanalyseThrough(repo, testdoc::ref(t.path()), PersistOptions{});
    check(g_reanalysisCalls == 1 && p.ok() && p.analysed && !p.deviceOnly && p.score == 91, "re-analysed and persisted");
    const QJsonObject root = doc(t.path());
    check(overallScoreFromAnalysis(root.value(QStringLiteral("analysis")).toObject()) == 91, "the new analysis on disk");
    check(root.value(QStringLiteral("analysis")).toObject().contains(QStringLiteral("pose2d")),
          "the pose newly inferred: written back (always, #379 step 15)");
    check(root.contains(QStringLiteral("captureIntegrity")) && !root.contains(QStringLiteral("imuIntegrity")),
          "this pass's verdicts: the capture one set, the unreachable IMU one withdrawn");
    check(review(t.path()).value(QStringLiteral("club")).toString() == QLatin1String("DRIVER"), "the review kept");

    g_reanalysis = ReanalyzeResult{};
    g_reanalysis.error = QStringLiteral("no frames");
    const QByteArray before = bytesOf(SwingStore::ppswPath(t.path()));
    const PersistedReanalysis failed = reanalyseThrough(repo, testdoc::ref(t.path()), PersistOptions{});
    check(!failed.ok() && !failed.analysed && failed.analysisError == QLatin1String("no frames")
              && bytesOf(SwingStore::ppswPath(t.path())) == before,
          "an analysis that fails writes nothing");

    QTemporaryDir lmOnly;
    DeviceOnlyMeta meta;
    meta.swingId = QStringLiteral("swing_0002");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(lmOnly.path()), reading(70.0), meta).ok(), "a launch-monitor-only shot");
    g_reanalysisCalls = 0;
    const PersistedReanalysis d = reanalyseThrough(repo, testdoc::ref(lmOnly.path()), PersistOptions{});
    check(d.ok() && d.deviceOnly && g_reanalysisCalls == 0 && d.write.status == WriteResult::Status::Unchanged,
          "...is not analysed: its rows are checked (current, Unchanged)");

    QTemporaryDir gone;
    ReanalyzeResult r;
    r.ok = true;
    r.analysis.detail = std::make_shared<SwingAnalysis>(poseAnalysis(10));
    const PersistedReanalysis g = persistReanalysis(writeTo(repo, testdoc::ref(gone.path())), &r, PersistOptions{});
    check(!g.ok() && g.analysed && g.write.status == WriteResult::Status::NoDocument
              && !SwingStore::hasDocument(gone.path()),
          "the document went missing mid-batch: NoDocument, nothing written");
}

// ── Test 11 ───────────────────────────────────────────────────────────────────────────────────
// A pose this pass reused from the document is written back unchanged; a re-inferred one is written (#379 step 15:
// the "Save pose keypoints" setting is removed, so every pose track is kept).
analysis::SwingAnalysis withDtl(int score, double x)
{
    analysis::SwingAnalysis a = poseAnalysis(score);
    a.pose2d.frames.front().kp[9] = QPointF(x, 0.5);
    a.versions.poseDtl = 1;
    analysis::PoseFrame2D pf;
    pf.t_us = 1000000;
    pf.kp[10] = QPointF(x, 0.6);
    pf.conf[10] = 0.8f;
    a.poseDtl.camera = 1;
    a.poseDtl.frames.push_back(pf);
    return a;
}

void testPoseReuseKeepsKeypoints(RecordingRepository &repo)
{
    std::printf("[Test 11] a reused pose is written back byte-equal; a newly inferred one is written\n");
    using namespace pinpoint::analysis;
    const auto block = [](const QString &dir, const char *k) {
        return doc(dir).value(QStringLiteral("analysis")).toObject().value(QLatin1String(k)).toObject();
    };
    const auto stamp = [](const QString &dir, const char *k) {
        return doc(dir).value(QStringLiteral("analysis")).toObject().value(QStringLiteral("versions")).toObject()
                   .value(QLatin1String(k)).toObject();
    };
    QTemporaryDir t;
    const SwingAnalysis captured = withDtl(30, 0.40);
    NewRecording rec;
    rec.header   = cameraHeader();
    rec.analysis = &captured;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "a captured shot with a face-on and a DTL pose");
    const QJsonObject pose0 = block(t.path(), "pose2d"), dtl0 = block(t.path(), "poseDtl");
    const QJsonObject poseStamp0 = stamp(t.path(), "pose"), dtlStamp0 = stamp(t.path(), "poseDtl");
    check(!pose0.isEmpty() && !dtl0.isEmpty() && !poseStamp0.isEmpty() && !dtlStamp0.isEmpty(),
          "...both tracks and their stamps on disk");

    const PersistOptions off;   // (the "Save pose keypoints" setting is removed: #379 step 15)
    AnalysisOutcome outcome;

    // Both reused (inference not re-run): kept byte-equal with the setting off.
    SwingAnalysis reused = withDtl(91, 0.40);   // the reloaded tracks, as the reuse gate hands them on
    reused.path.reuse.insert(QStringLiteral("pose"), QStringLiteral("reused"));
    reused.path.reuse.insert(QStringLiteral("poseDtl"), QStringLiteral("reused"));
    outcome.analysis = &reused;
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome, off).ok(), "a re-analysis that reused both poses");
    check(block(t.path(), "pose2d") == pose0 && block(t.path(), "poseDtl") == dtl0,
          "...both tracks written back byte-equal: never deleted");
    check(stamp(t.path(), "pose") == poseStamp0 && stamp(t.path(), "poseDtl") == dtlStamp0,
          "...and their stamps kept, so the next re-analysis reuses them again");
    check(overallScoreFromAnalysis(doc(t.path()).value(QStringLiteral("analysis")).toObject()) == 91,
          "...while the analysis itself is the new one");

    // The face-on pose reused, the DTL pose re-inferred (its stage version moved).
    SwingAnalysis mixed = withDtl(92, 0.40);
    mixed.poseDtl.frames.front().kp[10] = QPointF(0.77, 0.6);
    mixed.path.reuse.insert(QStringLiteral("pose"), QStringLiteral("reused"));
    mixed.path.reuse.insert(QStringLiteral("poseDtl"), QStringLiteral("version 1, want 2"));
    outcome.analysis = &mixed;
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome, off).ok(), "a re-analysis that re-inferred the DTL pose");
    check(block(t.path(), "pose2d") == pose0, "...the reused face-on track kept byte-equal");
    check(!block(t.path(), "poseDtl").isEmpty() && block(t.path(), "poseDtl") != dtl0 && !stamp(t.path(), "poseDtl").isEmpty(),
          "...the newly inferred DTL track written, with its stamp");

    // Re-inferred (the pose stage version moved): the new pose is written.
    SwingAnalysis fresh = withDtl(93, 0.55);
    fresh.path.reuse.insert(QStringLiteral("pose"), QStringLiteral("version 1, want 2"));
    fresh.path.reuse.insert(QStringLiteral("poseDtl"), QStringLiteral("no record"));
    outcome.analysis = &fresh;
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), outcome, PersistOptions{}).ok(), "a re-analysis that re-inferred both");
    const QJsonObject pose1 = block(t.path(), "pose2d");
    check(!pose1.isEmpty() && pose1 != pose0 && !block(t.path(), "poseDtl").isEmpty(),
          "...the newly inferred tracks written");

}

// ── Test 12 ───────────────────────────────────────────────────────────────────────────────────
double lowPointOf(const QString &dir)
{
    for (const QJsonValue &v : doc(dir).value(QStringLiteral("analysis")).toObject()
                                   .value(QStringLiteral("metrics")).toArray()) {
        const QJsonObject m = v.toObject();
        if (m.value(QStringLiteral("key")).toString() == QLatin1String("lowPointFromAttack"))
            return m.value(QStringLiteral("phaseSamples")).toArray().first().toObject()
                       .value(QStringLiteral("value")).toDouble();
    }
    return std::nan("");
}

double expectedLowPoint(double attackDeg, const QString &club, ClubSet set)
{
    const ClubStandard st = standardClub(club, set);
    return analysis::lmLowPointFromAttack(attackDeg, st.lengthMm / 1000.0 + analysis::kArcArmM).value;
}

void testLowPointTakesTheEffectiveClub(RecordingRepository &repo)
{
    std::printf("[Test 12] the LM low point takes the effective club and the recorded club set\n");
    lm::LaunchMonitorReading r = reading(80.0);
    r.attackAngle = -4.0;
    const auto near = [](double a, double b) { return std::abs(a - b) < 1e-9; };

    // A device-only shot declared as a 7 iron, then corrected on the board to a pitching wedge.
    QTemporaryDir t;
    DeviceOnlyMeta meta;
    meta.swingId = QStringLiteral("swing_0004");
    meta.swingIndex = 4;
    meta.sessionId = QStringLiteral("2026-11-14_session_01");
    meta.club = QStringLiteral("7 IRON");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), r, meta).ok(), "a device-only shot, declared 7 iron");
    const double lp7 = lowPointOf(t.path());
    check(near(lp7, expectedLowPoint(-4.0, QStringLiteral("7 IRON"), ClubSet::Men)),
          "...its low point from the declared 7 iron's standard length (as before)");
    ReviewEdit board;
    board.clubOverride = QStringLiteral("PITCHING WEDGE");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), board).ok(), "corrected on the board to a pitching wedge");
    // Make the rows stale so the re-analysis derives them again (an edit of the review rewrites none).
    QJsonObject root = doc(t.path());
    QJsonObject an = root.value(QStringLiteral("analysis")).toObject();
    an[QStringLiteral("metrics")] = QJsonArray{};
    root[QStringLiteral("analysis")] = an;
    check(SwingStore::save(t.path(), root), "its rows emptied");
    check(repo.writeAnalysis(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), AnalysisOutcome{}).status == WriteResult::Status::Written,
          "re-analysed: the rows derived again");
    const double lpPw = lowPointOf(t.path());
    check(near(lpPw, expectedLowPoint(-4.0, QStringLiteral("PITCHING WEDGE"), ClubSet::Men)) && !near(lpPw, lp7),
          "...the low point now from the CORRECTED club's standard length");

    // A camera shot whose recorded analysis context says the women's set.
    QTemporaryDir w;
    NewRecording rec;
    rec.header = cameraHeader(QStringLiteral("7 IRON"));
    recording::AnalysisContext ctx;
    ctx.handedness = recording::Handedness::Right;
    ctx.heightM    = 1.65;
    ctx.clubSet    = ClubSet::Women;
    ctx.club.name  = QStringLiteral("7 IRON");
    ctx.club.standardLengthMm = standardClub(ctx.club.name, ctx.clubSet).lengthMm;
    rec.header[QStringLiteral("analysisContext")] = analysisContextJson(ctx);
    const analysis::SwingAnalysis a = poseAnalysis(50);   // the rows go into an analysis block
    rec.analysis = &a;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(w.path()), rec).ok(), "a camera shot, women's set recorded");
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(w.path()), r).ok(), "a reading folded in");
    const double lpW = lowPointOf(w.path());
    check(near(lpW, expectedLowPoint(-4.0, QStringLiteral("7 IRON"), ClubSet::Women)) && !near(lpW, lp7),
          "...its low point from the women's 7 iron");
}


// ── Test 13 ───────────────────────────────────────────────────────────────────────────────────
// A pre-step-1 camera shot: no analysisContext block, captured on 20 Oct 2026 (its clock.wallclock: the swing's
// date since step 2.7a, which no longer reads session.dir's name).
QJsonObject legacyShot(const QString &club = QStringLiteral("7 IRON"))
{
    QJsonObject h = cameraHeader(club);
    h[QStringLiteral("athlete")] = QJsonObject{ { QStringLiteral("name"), QStringLiteral("Jess Ratcliffe") },
                                                { QStringLiteral("handedness"), QStringLiteral("Right") } };
    h[QStringLiteral("session")] = QJsonObject{ { QStringLiteral("dir"), QStringLiteral("2026-10-20_Jess-Ratcliffe_Wrist_01") } };
    QJsonObject clock = h.value(QStringLiteral("clock")).toObject();
    clock[QStringLiteral("wallclock")] = QStringLiteral("2026-10-20T10:00:00.000Z");
    h[QStringLiteral("clock")] = clock;
    return h;
}

void testBackfillAnalysisContext(RecordingRepository &repo)
{
    std::printf("[Test 13] the step-1 backfill: height and club set into a document with no block\n");
    const auto ctxBlock = [](const QString &dir) { return doc(dir).value(QStringLiteral("analysisContext")).toObject(); };
    PersistOptions dry;
    dry.dryRun = true;

    QTemporaryDir t;
    check(SwingStore::save(t.path(), legacyShot()), "a pre-step-1 shot (no analysisContext)");
    const QByteArray before = bytesOf(SwingStore::ppswPath(t.path()));
    AthleteRecordFacts jess;
    jess.heightM = 1.60;
    jess.sex     = QStringLiteral("female");
    const WriteResult d = repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), jess, dry);
    check(d.status == WriteResult::Status::Written && bytesOf(SwingStore::ppswPath(t.path())) == before,
          "a dry run says Written (would be) and leaves the bytes as they were");
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), jess).status == WriteResult::Status::Written, "the backfill is Written");
    const QJsonObject b = ctxBlock(t.path());
    const QJsonObject ba = b.value(QStringLiteral("athlete")).toObject();
    const QJsonObject bc = b.value(QStringLiteral("club")).toObject();
    check(b.value(QStringLiteral("schema")).toString() == QLatin1String("pinpoint.analysisContext/1"), "...the block schema-tagged");
    check(std::abs(ba.value(QStringLiteral("heightM")).toDouble() - 1.60) < 1e-12
              && ba.value(QStringLiteral("clubSet")).toString() == QLatin1String("women")
              && ba.value(QStringLiteral("handedness")).toString() == QLatin1String("Right"),
          "...the record's height and the women's set; handedness as the document said");
    check(bc.value(QStringLiteral("name")).toString() == QLatin1String("7 IRON")
              && bc.value(QStringLiteral("lengthMm")).toDouble() == 1143.0
              && bc.value(QStringLiteral("standardLengthMm")).toDouble()
                     == double(standardClub(QStringLiteral("7 IRON"), ClubSet::Women, 1.60).lengthMm),
          "...the captured club as recorded, its standard length for the women's set");
    check(b.value(QStringLiteral("bag")).toObject().isEmpty(), "...no bag (none was recorded)");
    const AnalysisContextRead read = readAnalysisContext(doc(t.path()));
    check(read.recorded && !read.readOnly && read.context.clubSet == ClubSet::Women, "...read back as the recorded context");
    const QByteArray after = bytesOf(SwingStore::ppswPath(t.path()));
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), jess).status == WriteResult::Status::Unchanged
              && bytesOf(SwingStore::ppswPath(t.path())) == after,
          "again: Unchanged, a recorded block is never rewritten");

    // A height the document recorded at capture wins over the record's.
    QTemporaryDir h;
    QJsonObject withHeight = legacyShot();
    QJsonObject ath = withHeight.value(QStringLiteral("athlete")).toObject();
    ath[QStringLiteral("heightM")] = 1.75;
    withHeight[QStringLiteral("athlete")] = ath;
    check(SwingStore::save(h.path(), withHeight), "a shot whose document recorded a height");
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(h.path()), jess).ok()
              && ctxBlock(h.path()).value(QStringLiteral("athlete")).toObject().value(QStringLiteral("heightM")).toDouble() == 1.75,
          "...keeps its own 1.75 m, not the record's");

    // Facts that add nothing (no height, a man's set as the legacy context already reads): no block.
    QTemporaryDir n;
    check(SwingStore::save(n.path(), legacyShot()), "another pre-step-1 shot");
    const QByteArray nb = bytesOf(SwingStore::ppswPath(n.path()));
    AthleteRecordFacts nothing;
    nothing.sex = QStringLiteral("male");
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(n.path()), nothing).status == WriteResult::Status::Unchanged
              && bytesOf(SwingStore::ppswPath(n.path())) == nb,
          "facts that add nothing: Unchanged, no block frozen at \"unknown\"");

    // A junior is decided on the SWING'S date: 17 on 20 Oct 2026.
    QTemporaryDir j;
    check(SwingStore::save(j.path(), legacyShot()), "a junior's pre-step-1 shot");
    AthleteRecordFacts junior;
    junior.heightM = 1.50;
    junior.sex     = QStringLiteral("male");
    junior.dobIso  = QStringLiteral("2009-06-01");
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(j.path()), junior).ok()
              && ctxBlock(j.path()).value(QStringLiteral("athlete")).toObject().value(QStringLiteral("clubSet")).toString()
                     == QLatin1String("junior")
              && ctxBlock(j.path()).value(QStringLiteral("club")).toObject().value(QStringLiteral("standardLengthMm")).toDouble()
                     == double(standardClub(QStringLiteral("7 IRON"), ClubSet::Junior, 1.50).lengthMm),
          "...the junior set, its standard length from the height");
    // No session folder (and the folder's name is never read anyway): the capture's wallclock date. 18 on 2 Jun
    // 2027 → the men's set.
    QTemporaryDir w;
    QJsonObject noSession = legacyShot();
    noSession.remove(QStringLiteral("session"));
    QJsonObject clock = noSession.value(QStringLiteral("clock")).toObject();
    clock[QStringLiteral("wallclock")] = QStringLiteral("2027-06-02T09:00:00.000Z");
    noSession[QStringLiteral("clock")] = clock;
    check(SwingStore::save(w.path(), noSession), "a shot with no session folder, captured 2 Jun 2027");
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(w.path()), junior).ok()
              && ctxBlock(w.path()).value(QStringLiteral("athlete")).toObject().value(QStringLiteral("clubSet")).toString()
                     == QLatin1String("men"),
          "...18 on its wallclock date: the men's set");

    // No document: NoDocument, nothing created.
    QTemporaryDir e;
    check(repo.backfillAnalysisContext(pinpoint::WriteKeysForTests::shot(), testdoc::ref(e.path()), jess).status == WriteResult::Status::NoDocument
              && !SwingStore::hasDocument(e.path()),
          "no document: NoDocument, nothing written");
}

} // namespace

// ── Test 14 ───────────────────────────────────────────────────────────────────────────────────
void testAnalysisOnlyShotGetsAReading(RecordingRepository &repo)
{
    std::printf("[Test 14] an analysis-only shot that later gets a reading re-analyses as today\n");
    // The live join's degraded persist: the one header writer's analysis-only header (no media), with
    // the analysis — what SwingExporter::analysisOnlyHeader hands RecordingRepository::create.
    SwingExportJob job;
    job.swingId = QStringLiteral("swing_0003"); job.swingIndex = 3;
    job.sessionId = QStringLiteral("2026-11-14_Test_Swing_01");
    job.clubName = QStringLiteral("7 IRON");
    job.wallclockAnchorUtc = QDateTime::fromMSecsSinceEpoch(1'763'100'000'000LL, QTimeZone::UTC);
    const analysis::SwingAnalysis captured = poseAnalysis(55);
    NewRecording rec;
    rec.header   = recordingHeaderJson(recordingHeaderFor(job, 5'000'000, 3'000'000), QJsonArray{});
    rec.analysis = &captured;
    QTemporaryDir t;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), rec).ok(), "an analysis-only shot");
    check(!doc(t.path()).contains(QStringLiteral("shotKind")) && !repo.isDeviceOnly(testdoc::ref(t.path())),
          "no kind written; not device-only (no reading yet), as today");

    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(t.path()), reading(80.0), QJsonObject{}, nullptr).ok(), "a late reading lands");
    const QJsonObject withLm = doc(t.path());
    const bool today = withLm.value(QStringLiteral("streams")).toArray().isEmpty()
                    && !withLm.value(QStringLiteral("launchMonitor")).toObject().isEmpty();
    check(today && repo.isDeviceOnly(testdoc::ref(t.path())) && hasMetric(withLm, QStringLiteral("lm.clubheadSpeed")),
          "now device-only by today's content rule, its lm. rows written");

    g_reanalysisCalls = 0;
    const analysis::PersistedReanalysis p = reanalyseThrough(repo, testdoc::ref(t.path()), PersistOptions{});
    check(p.ok() && p.deviceOnly && !p.analysed && g_reanalysisCalls == 0
              && p.write.status == WriteResult::Status::Unchanged,
          "re-analysis: not analysed, its launch monitor rows checked (current) — as today");
    check(hasMetric(doc(t.path()), QStringLiteral("lm.clubheadSpeed")) && !doc(t.path()).contains(QStringLiteral("shotKind")),
          "the rows kept; still no kind written");

    // The rescue path: the launch monitor fills a failed camera shot's folder, then the phone files
    // its clip into the same folder (main.cpp: both on ShotProcessor::shotFailed).
    QTemporaryDir rescue;
    DeviceOnlyMeta meta;
    meta.swingId = QStringLiteral("swing_0004");   // standalone false: the rescue
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(rescue.path()), reading(75.0), meta).ok(), "a rescued device-only document");
    check(!doc(rescue.path()).contains(QStringLiteral("shotKind")) && repo.isDeviceOnly(testdoc::ref(rescue.path())),
          "the rescue records no kind; device-only by the content rule, as today");
    StreamArrival clip;
    clip.alias            = QStringLiteral("phoneWide");
    clip.origin.transport = QStringLiteral("ppcp");
    clip.origin.transfer  = QStringLiteral("requested");
    check(repo.completeCapture(pinpoint::WriteKeysForTests::shot(), testdoc::ref(rescue.path()), clip).ok(), "the phone clip joins it");
    check(!repo.isDeviceOnly(testdoc::ref(rescue.path())) && !doc(rescue.path()).contains(QStringLiteral("shotKind")),
          "now it has a stream: captured, as today");
    g_reanalysis = analysis::ReanalyzeResult{};
    g_reanalysis.error = QStringLiteral("no video streams in swing.json");   // the clip has not landed
    g_reanalysisCalls = 0;
    const analysis::PersistedReanalysis r = reanalyseThrough(repo, testdoc::ref(rescue.path()), PersistOptions{});
    check(g_reanalysisCalls == 1 && !r.deviceOnly,
          "re-analysis takes the capture path (the analyzer is called), as today");

    // The standalone shot records its kind, and the content rule agrees for its whole life.
    QTemporaryDir standalone;
    DeviceOnlyMeta own;
    own.swingId    = QStringLiteral("swing_0005");
    own.standalone = true;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), testdoc::ref(standalone.path()), reading(75.0), own).ok()
              && doc(standalone.path()).value(QStringLiteral("shotKind")).toString() == QLatin1String("deviceOnly")
              && repo.isDeviceOnly(testdoc::ref(standalone.path())),
          "a standalone device-only shot records shotKind \"deviceOnly\"");
}

// ── Test 15 (step 2.4) ────────────────────────────────────────────────────────────────────────
// A ShotRef of a session older than step 2 (no session.json) resolves: D3's derived id (DEC-150),
// through the REAL session repository, from the athlete the caller names or, with none, the athlete the
// swing itself records. A fresh process (a tool) names the same shot the same way.
void testLegacyShotRefResolves()
{
    std::printf("[Test 15] a legacy session's ShotRef resolves (D3)\n");
    QTemporaryDir lib;
    const AthleteId athlete = AthleteId::fromString(u"3f2c8a4e-1b7d-4c9a-9e21-6a0d5c1b2a10");
    const QString   name    = QStringLiteral("2026-06-11_Mark-Liversedge_Wrist_01");
    const QString   session = lib.path() + QStringLiteral("/Mark-Liversedge/") + name;
    const QString   swing   = session + QStringLiteral("/swing_0003");
    check(QDir().mkpath(swing), "a legacy session folder, no session.json, one swing folder");

    SessionStore                  sessions;
    SwingStoreRecordingRepository repo(sessions);
    const ShotRef ref = repo.shotOfFolder(swing, athlete);
    check(!ref.isNull() && ref.session() == SessionIdentity::legacySessionId(athlete, name) && ref.swingNumber() == 3,
          "its ShotRef: D3's id from the athlete and the folder's name, swing 3");
    check(QDir::cleanPath(repo.swingFolder(ref)) == QDir::cleanPath(swing), "the ShotRef resolves to its folder");

    NewRecording rec;
    rec.header = cameraHeader();
    rec.header[QStringLiteral("athlete")] = QJsonObject{ { QStringLiteral("name"), QStringLiteral("Mark") },
                                                         { QStringLiteral("uuid"), athlete.toString() } };
    check(repo.create(pinpoint::WriteKeysForTests::shot(), ref, rec).ok() && SwingStore::hasDocument(swing), "create by the ShotRef writes its folder");
    check(!QFileInfo::exists(SessionFiles::sessionFile(session)), "and writes no session file (a read never does)");

    // Another process — a tool given the path — with no athlete of its own: the swing records it.
    SessionStore                  toolSessions;
    SwingStoreRecordingRepository tool(toolSessions);
    const ShotRef again = tool.shotOfFolder(swing);
    check(again == ref, "a fresh store with no athlete names the same ShotRef (the swing's own athlete.uuid)");
    ReviewEdit stars;
    stars.rating = 4;
    check(tool.editReview(pinpoint::WriteKeysForTests::shot(), again, stars).ok() && review(swing).value(QStringLiteral("rating")).toInt() == 4,
          "and writes the same shot through it");

    // A session WITH a session file: its file's id, whatever the athlete.
    const SessionStartResult s = sessions.start(pinpoint::WriteKeysForTests::athlete(), { athlete, QStringLiteral("Mark Liversedge"), lib.path() },
                                                QStringLiteral("swing"), QStringLiteral("date-name-type"));
    const SwingAllocation a = sessions.allocateSwing(pinpoint::WriteKeysForTests::session(), s.id);
    check(a.ok() && tool.shotOfFolder(a.swingFolder) == a.shot,
          "a session with a session.json: the allocation's ShotRef, read back from the folder by another store");
    check(repo.shotOfFolder(session).isNull() && repo.shotOfFolder(QString()).isNull(),
          "a folder that is not a swing folder has no ShotRef");
}

// ── Test 16 (step 2.4) ────────────────────────────────────────────────────────────────────────
// The markup truth (FILE-SHOT-12) through the door: both views round-trip, written atomically and
// indented, and a shot with none reads {}.
void testTruthRoundTrip(RecordingRepository &repo)
{
    std::printf("[Test 16] the markup truth round trip\n");
    QTemporaryDir t;
    const ShotRef ref = testdoc::ref(t.path());
    check(repo.truth(ref, TruthView::FaceOn).isEmpty(), "a shot with no truth reads {}");
    const QJsonObject face{
        { QStringLiteral("shaft"), QJsonArray{ QJsonObject{ { QStringLiteral("t_us"), 1000 },
                                                            { QStringLiteral("grip"), QJsonArray{ 10.5, 20.25 } },
                                                            { QStringLiteral("head"), QJsonArray{ 30.0, 40.0 } } } } },
        { QStringLiteral("events"), QJsonObject{ { QStringLiteral("t0_us"), 0 }, { QStringLiteral("p7_s"), 1.25 } } } };
    const QJsonObject dtl{ { QStringLiteral("view"), QStringLiteral("DownTheLine") },
                           { QStringLiteral("frame"), QJsonObject{ { QStringLiteral("w"), 512 }, { QStringLiteral("h"), 1024 } } },
                           { QStringLiteral("shaft"), QJsonArray{} } };
    check(repo.writeTruth(pinpoint::WriteKeysForTests::shot(), ref, TruthView::FaceOn, face).status == WriteResult::Status::Written, "face-on truth written");
    check(repo.writeTruth(pinpoint::WriteKeysForTests::shot(), ref, TruthView::DownTheLine, dtl).status == WriteResult::Status::Written, "DTL truth written");
    check(repo.truth(ref, TruthView::FaceOn) == face, "face-on reads back identical");
    check(repo.truth(ref, TruthView::DownTheLine) == dtl, "DTL reads back identical, from its own file");
    check(bytesOf(t.path() + QStringLiteral("/truth.json")) == QJsonDocument(face).toJson(QJsonDocument::Indented)
              && QFileInfo::exists(t.path() + QStringLiteral("/truth_dtl.json")),
          "truth.json is the indented JSON the markup tool always wrote; truth_dtl.json beside it");
    check(QDir(t.path()).entryList(QDir::Files).size() == 2, "no temporary file left behind (atomic write)");

    QTemporaryDir gone;
    const ShotRef g = testdoc::ref(gone.path() + QStringLiteral("/swing_0001"));   // never made
    check(repo.writeTruth(pinpoint::WriteKeysForTests::shot(), g, TruthView::FaceOn, face).status == WriteResult::Status::Failed
              && !QFileInfo::exists(gone.path() + QStringLiteral("/swing_0001")),
          "a folder that is not there is not made again around a lone truth file");
}

// ── Test 17 (step 2.4) ────────────────────────────────────────────────────────────────────────
// The archive's stub (FILE-SHOT-10) through the door: written as given, a read-only document refused.
void testArchiveStub(RecordingRepository &repo)
{
    std::printf("[Test 17] the archive stub through the door\n");
    QTemporaryDir t;
    const ShotRef ref = testdoc::ref(t.path());
    const analysis::SwingAnalysis a = poseAnalysis(66);
    NewRecording rec;
    rec.header   = cameraHeader();
    rec.analysis = &a;
    check(repo.create(pinpoint::WriteKeysForTests::shot(), ref, rec).ok(), "a captured shot");
    QJsonObject stub = doc(t.path());
    QJsonObject an   = stub.value(QStringLiteral("analysis")).toObject();
    an.remove(QStringLiteral("pose2d"));
    stub.insert(QStringLiteral("analysis"), an);
    stub.insert(QStringLiteral("archive"), QJsonObject{ { QStringLiteral("location"), QStringLiteral("/archive/x") } });
    check(repo.writeArchiveStub(pinpoint::WriteKeysForTests::shot(), ref, stub).status == WriteResult::Status::Written, "the stub is written");
    const QJsonObject back = doc(t.path());
    check(back == stub, "and the document IS the stub, as given (no summary rebuilt)");

    QTemporaryDir n;
    QJsonObject newer = cameraHeader();
    newer[QStringLiteral("schema")] = QStringLiteral("pinpoint.swing/99");
    check(SwingStore::save(n.path(), newer), "a document saved by a newer build");
    const QByteArray before = bytesOf(SwingStore::ppswPath(n.path()));
    QJsonObject newerStub = newer;
    newerStub.insert(QStringLiteral("archive"), QJsonObject{});
    const WriteResult w = repo.writeArchiveStub(pinpoint::WriteKeysForTests::shot(), testdoc::ref(n.path()), newerStub);
    check(w.status == WriteResult::Status::ReadOnly && bytesOf(SwingStore::ppswPath(n.path())) == before,
          "a newer build's document is never thinned (ReadOnly, bytes unchanged)");
    QTemporaryDir empty;
    check(repo.writeArchiveStub(pinpoint::WriteKeysForTests::shot(), testdoc::ref(empty.path()), stub).status == WriteResult::Status::NoDocument,
          "no document: nothing to stub (NoDocument)");
}

// ── Test 18 (step 2.4) ────────────────────────────────────────────────────────────────────────
// The two new review keys (IM-S2-3: shotIntent, labelCorrections): written, read back, removed when
// set back to none; a document older than them reads as none.
void testReviewGolferInput(RecordingRepository &repo)
{
    std::printf("[Test 18] the shot's golfer input on its review\n");
    QTemporaryDir t;
    const ShotRef ref = testdoc::ref(t.path());
    NewRecording rec;
    rec.header     = cameraHeader();
    rec.reviewClub = QStringLiteral("7 IRON");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), ref, rec).ok(), "a shot");
    const ShotReview none = repo.readReview(ref);
    check(none.ok && none.shotIntent.isEmpty() && none.labelCorrections.isEmpty(),
          "a document without the keys reads as no intent and no corrections");

    ReviewEdit e;
    e.shotIntent       = QStringLiteral("fade");
    e.labelCorrections = QVector<LabelCorrection>{ { QStringLiteral("direction"), QStringLiteral("pull"), QStringLiteral("") },
                                                   { QStringLiteral("strike"), QStringLiteral("fat"), QStringLiteral("thin") } };
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), ref, e).status == WriteResult::Status::Written, "intent and corrections written");
    const ShotReview r = repo.readReview(ref);
    check(r.ok && r.shotIntent == QLatin1String("fade") && r.labelCorrections == *e.labelCorrections,
          "and read back exactly");
    const QJsonObject rv = review(t.path());
    check(rv.value(QStringLiteral("club")).toString() == QLatin1String("7 IRON")
              && rv.value(QStringLiteral("labelCorrections")).toArray().size() == 2,
          "merged into the review block: the declared club kept beside them");
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), ref, e).status == WriteResult::Status::Unchanged, "the same edit again changes nothing");

    ReviewEdit clear;
    clear.shotIntent       = QString();
    clear.labelCorrections = QVector<LabelCorrection>{};
    check(repo.editReview(pinpoint::WriteKeysForTests::shot(), ref, clear).status == WriteResult::Status::Written
              && !review(t.path()).contains(QStringLiteral("shotIntent"))
              && !review(t.path()).contains(QStringLiteral("labelCorrections")),
          "set back to none, both keys are removed (absence means none)");
}

// ── Test 19 (step 2.4) ────────────────────────────────────────────────────────────────────────
// A shot the door cannot resolve is never guessed at.
void testUnresolvedShot()
{
    std::printf("[Test 19] an unresolved shot\n");
    SessionStore                  sessions;
    SwingStoreRecordingRepository repo(sessions);
    const ShotRef notOpen(SessionId::create(), 1);
    NewRecording rec;
    rec.header = cameraHeader();
    const WriteResult w = repo.create(pinpoint::WriteKeysForTests::shot(), notOpen, rec);
    check(w.status == WriteResult::Status::Failed && w.error.contains(QStringLiteral("not found")),
          "a shot whose session is not open: Failed, \"not found\"");
    check(repo.create(pinpoint::WriteKeysForTests::shot(), ShotRef(), rec).status == WriteResult::Status::Failed, "a null ShotRef: Failed");
    check(!repo.readReview(notOpen).ok && repo.truth(notOpen, TruthView::FaceOn).isEmpty()
              && !repo.isDeviceOnly(notOpen),
          "and every read answers empty");
}

// ── Test 20 (step 2.4 round 2; J-39; confirmed by Mark, 15 Nov 2026) ─────────────────────────────────────
// A legacy session's D3 id is derived from the athlete who OWNS its folder, not the uuid its swings
// recorded (they were minted on the capturing machine, H-09): the tool path reads the athlete folder's
// athlete.json; the app path asks its resolver (the current athlete); the header only when neither knows.
void testLegacyOwnerIsTheFoldersAthlete()
{
    std::printf("[Test 20] a legacy session's id comes from its owning athlete (J-39)\n");
    QTemporaryDir lib;
    const AthleteId owner    = AthleteId::fromString(u"80e213d8-0000-4000-8000-00000000a001");
    const AthleteId recorded = AthleteId::fromString(u"52ff45d8-0000-4000-8000-00000000b002");
    const QString   name     = QStringLiteral("2026-07-08_Mark-Liversedge_Wrist_01");
    const QString   athleteDir = lib.path() + QStringLiteral("/Mark-Liversedge");
    const QString   swing    = athleteDir + QLatin1Char('/') + name + QStringLiteral("/swing_0001");
    check(QDir().mkpath(swing), "a legacy session folder in the athlete's folder");
    {
        QFile f(AthleteFiles::athleteFile(athleteDir));
        f.open(QIODevice::WriteOnly);
        f.write(QJsonDocument(QJsonObject{ { QStringLiteral("schema"), QStringLiteral("pinpoint.athlete/1") },
                                           { QStringLiteral("athleteId"), owner.toString() } }).toJson());
    }
    {
        SessionStore                  s;
        SwingStoreRecordingRepository r(s);
        NewRecording rec;
        rec.header = cameraHeader();
        rec.header[QStringLiteral("athlete")] = QJsonObject{ { QStringLiteral("uuid"), recorded.toString() } };
        check(r.create(pinpoint::WriteKeysForTests::shot(), r.shotOfFolder(swing, recorded), rec).ok(),
              "its swing records ANOTHER uuid than the folder's athlete.json (as every Mac swing does)");
    }
    const SessionId ownersId = SessionIdentity::legacySessionId(owner, name);

    SessionStore                  toolSessions;   // the tool path: no resolver, athlete.json read
    SwingStoreRecordingRepository tool(toolSessions);
    check(tool.shotOfFolder(swing).session() == ownersId,
          "the tool path derives the OWNER's id (athlete.json), not the header's");

    SessionStore                  appSessions;    // the app path: the current athlete, by its folder
    SwingStoreRecordingRepository app(appSessions);
    app.setOwnerOf([&](const QString &folder) {
        return QDir::cleanPath(folder) == QDir::cleanPath(athleteDir) ? owner : AthleteId();
    });
    check(app.shotOfFolder(swing).session() == ownersId, "the app path derives the same owner's id");

    QFile::remove(AthleteFiles::athleteFile(athleteDir));
    SessionStore                  bare;           // no owner anywhere: the header, as the last fallback
    SwingStoreRecordingRepository last(bare);
    check(last.shotOfFolder(swing).session() == SessionIdentity::legacySessionId(recorded, name),
          "with no owner known, the swing's own athlete.uuid");
}

int main()
{
    pinpoint::test::IsolatedStores stores;   // #187: every per-user store points at a scratch folder, first
    std::printf("=== RecordingRepository (step 1.4; by ShotRef since 2.4) ===\n");
    SwingStoreRecordingRepository repo(testdoc::shots());   // a test folder is a shot (swing_doc_test_writes.h)
    testCreate(repo);
    testSavePose(repo);
    testWriteAnalysis(repo);
    testEmptyDocumentGuard(repo);
    testEditReview(repo);
    testCompleteCapture(repo);
    testDeviceOnly(repo);
    testAnalysisOnlyShotGetsAReading(repo);
    testConvertAndSidecar(repo);
    testLibraryConversion();
    testReadOnlyRefused(repo);
    testCreateRefusesAnExistingDocument(repo);
    testReanalyseAndPersist(repo);
    testPoseReuseKeepsKeypoints(repo);
    testLowPointTakesTheEffectiveClub(repo);
    testBackfillAnalysisContext(repo);
    testLegacyShotRefResolves();
    testTruthRoundTrip(repo);
    testClipFileWrittenOnce(repo);
    testArchiveStub(repo);
    testReviewGolferInput(repo);
    testUnresolvedShot();
    testLegacyOwnerIsTheFoldersAthlete();
    std::printf("\n%s (%d failure%s)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
