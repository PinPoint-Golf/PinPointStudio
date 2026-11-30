// THE SESSION DIAGNOSTICS FAÇADE, RUN OVER REAL RECORDED SWINGS.
//
// diagnostic_ledger_test proves the arithmetic; live_measure_source_test proves the pack meets a
// real swing. Neither can fail if the ORCHESTRATION between them is wrong, and orchestration is
// where this panel's honesty actually lives: a cadence check in the ingest path, history
// leaking into a tier, an idempotence hole that counts one swing twice, a diagnostics.json that
// does not round-trip — every one of those produces a panel that looks entirely healthy and is
// lying about a golfer.
//
// So the assertions here are almost all CONTRACTS RATHER THAN VALUES:
//
//   · ingest is idempotent per shot id, whatever order the calls arrive in;
//   · the persisted rows re-reduce to a byte-identical surface (review mode is not a second
//     rendering path, it is the same one fed from disk);
//   · a cold activation over swing directories with no diagnostics.json back-fills the lot;
//   · cadence changes `quiet` and NOTHING that is stored — the two modes' ledgers are compared
//     byte for byte;
//   · the focus contract and the declared miss move no tier, no count and no corridor;
//   · no fault profile is read or written (retired in 3.8-ii), and an old file of its name moves no tier;
//   · (until refactor 5.4a a shot regraded in place after a re-analysis: since then the owner's EVT-02 re-fire,
//     outcome_summary_test RE and session_diagnostics_test T4.)
//
// The fixtures are live_measure_source_test's, staged into a temporary session so the model sees
// the swing-library shape it will see in the app (<athlete>/<session>/swing_NNNN/swing.json): a
// session's siblings in its ATHLETE folder are its golfer's history.
//
//   cmake --build build/analysis-tests --target session_diagnostics_model_test
//   ctest --test-dir build/analysis-tests -R session_diagnostics_model --output-on-failure

#include "../../Gui/typeset/box_stats.h"
#include "../../Stores/rule_data_install.h"
#include "../../DomainModel/rule_data.h"   // the packs and norms: RuleData's snapshot (refactor step 3.2)
#include "../../Gui/diagnostics/session_diagnostics_model.h"
#include "owner_rig.h"                        // the owners a view test drives (refactor 5.4a)
#include "../engine/session_reduction.h"   // the owner's reduction, pure (the flight check)
#include "../../Core/PpMessageLog.h"                // the unreadable-ledger warning (H-04)
#include "../../Stores/session_diagnostics_files.h"   // the golfer's input, out of the cache (step 2.5)
#include "../../Stores/session_files.h"
#include "../../Stores/session_store.h"
#include "../../Stores/swing_store.h"
#include "../../Stores/swing_store_repository.h"
#include "../../Gui/variability/variability_facade.h"   // the per-club badges' variabilityResult
#include "../derived/sequence_checks.h"
#include "../derived/condition_in_hand.h"   // the one function a condition is worded through (6.3b fix round, B-2)
#include "../engine/characteristic_engine.h"
#include "../content/pack_provider.h"                // makeCharacteristicPackProvider (#16 side checks)
#include "../content/norm_provider.h"                // a saved corridor edit (audit B-01, Stage 0.4b)

#include <QUuid>
#include <QCoreApplication>
#include <QSet>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include "../../Core/tests/isolated_stores.h"   // pinpoint::test::IsolatedStores (#187)
#include "../../DomainModel/tests/write_keys_for_tests.h"   // the tests' write keys (phase 3b)

using namespace pinpoint::analysis;

static int  g_fail = 0;
static void check(bool c, const char *label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", label);
    if (!c) ++g_fail;
}

#ifndef PP_LIVE_SWINGS_DIR
#  define PP_LIVE_SWINGS_DIR "."
#endif

// ── Fixture staging ─────────────────────────────────────────────────────────────────────

// <root>/<athlete>/<session>/swing_000N/swing.json, copied out of the corpus fixtures. The
// two-deep shape is the library's: a session's siblings are its athlete's history (historyOf).
static QString makeSession(const QTemporaryDir &tmp, const char *athlete, const char *session)
{
    const QString dir = QDir(tmp.path()).filePath(QLatin1String(athlete) + QLatin1Char('/')
                                                  + QLatin1String(session));
    QDir().mkpath(dir);
    return dir;
}

// ⚠ THE STAGED swing.json's MTIME IS INPUT DATA, NOT INCIDENTAL.
// SessionDiagnosticsModel::ingest() takes each shot's timestamp from the file's mtime
// (session_diagnostics_model.cpp:331) and toJson() writes it straight into the ledger as
// `shots[].timestampMs` (diagnostic_ledger.h:1405). QFile::copy does NOT preserve mtime — each
// copy is stamped "now" — so two sessions staged from the SAME fixture used to disagree whenever
// their two copies landed in different milliseconds. That is roughly a coin flip, and it made the
// byte-identical-ledger check below fail about 40% of the time while looking like a real defect
// in cadence handling.
//
// So the mtime is pinned, deterministically and per shot: same fixture staged anywhere yields the
// same ledger bytes, and later shot ids stay later in time so any ordering that reads the stamp
// still sees a sane sequence. Fix the staging rather than relax the assertion — "cadence changes
// no evidence" is worth checking to the byte, and a comparison that skips the fields that happen
// to be awkward stops being that check.
static constexpr qint64 kStageEpochMs = 1767225600000LL;  // 2026-01-01T00:00:00Z

static bool stageShot(const QString &sessionDir, int shotId, const char *fixture)
{
    const QString dst = QDir(sessionDir).filePath(
        QStringLiteral("swing_%1").arg(shotId, 4, 10, QLatin1Char('0')));
    if (!QDir().mkpath(dst)) return false;
    const QString src = QDir(QLatin1String(PP_LIVE_SWINGS_DIR))
                            .filePath(QLatin1String(fixture) + QLatin1String("/swing.json"));
    const QString dstFile = QDir(dst).filePath(QStringLiteral("swing.json"));
    if (!QFile::copy(src, dstFile)) return false;

    QFile f(dstFile);
    if (!f.open(QIODevice::ReadWrite)) return false;
    // One second per shot id, so shot 2 is a second after shot 1 rather than merely different.
    const bool stamped = f.setFileTime(
        QDateTime::fromMSecsSinceEpoch(kStageEpochMs + qint64(shotId) * 1000, QTimeZone::UTC),
        QFileDevice::FileModificationTime);
    f.close();
    // Deliberately fatal rather than a warning. If the mtime cannot be pinned the ledger
    // comparisons below become a coin flip again, and a suite that quietly degrades into an
    // intermittent one is worse than a suite that says it cannot run here.
    if (!stamped)
        std::printf("    setFileTime failed on %s — the filesystem will not take an mtime, so the\n"
                    "    byte-identical ledger checks cannot be trusted here.\n",
                    qPrintable(dstFile));
    return stamped;
}

// Mark a staged shot's recording as broken: a failing captureIntegrity block, as the live
// join or a re-analysis would persist after a frame-timestamp hole. Rewrites swing.json in
// place and re-pins the mtime to the staging rule, and removes any summary sidecar so the
// ledger's cheap read regenerates it from the document.
static bool injectCaptureHole(const QString &sessionDir, int shotId)
{
    const QString dst = QDir(sessionDir).filePath(
        QStringLiteral("swing_%1").arg(shotId, 4, 10, QLatin1Char('0')));
    const QString dstFile = QDir(dst).filePath(QStringLiteral("swing.json"));
    QFile f(dstFile);
    if (!f.open(QIODevice::ReadOnly)) return false;
    QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    root[QStringLiteral("captureIntegrity")] = QJsonObject{
        { QStringLiteral("ok"), false }, { QStringLiteral("camerasChecked"), 1 },
        { QStringLiteral("holes"), 3 },  { QStringLiteral("framesLost"), 117 },
        { QStringLiteral("worstHoleMs"), 594.4 }, { QStringLiteral("firstHoleUs"), 1623828.0 },
        { QStringLiteral("preImpact"), false }, { QStringLiteral("postImpact"), true },
        { QStringLiteral("holePeriods"), 3.0 } };
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    f.close();
    QFile::remove(QDir(dst).filePath(QStringLiteral("swing_summary.json")));
    if (!f.open(QIODevice::ReadWrite)) return false;
    const bool stamped = f.setFileTime(
        QDateTime::fromMSecsSinceEpoch(kStageEpochMs + qint64(shotId) * 1000, QTimeZone::UTC),
        QFileDevice::FileModificationTime);
    f.close();
    return stamped;
}

static QString swingDirFor(const QString &sessionDir, int shotId)
{
    return QDir(sessionDir).filePath(QStringLiteral("swing_%1").arg(shotId, 4, 10, QLatin1Char('0')));
}

// A re-analysis, as the ledger sees one: the shot's document is replaced by a different one.
// The fixtures differ in size, so the stamp moves even though stageShot() pins the mtime.
static bool swapShot(const QString &sessionDir, int shotId, const char *fixture)
{
    const QDir d(swingDirFor(sessionDir, shotId));
    for (const QString &name : d.entryList(QDir::Files)) QFile::remove(d.filePath(name));
    return stageShot(sessionDir, shotId, fixture);
}

static QJsonObject diagnosticsJsonOf(const QString &sessionDir)
{
    QFile f(QDir(sessionDir).filePath(QStringLiteral("diagnostics.json")));
    if (!f.open(QIODevice::ReadOnly)) return QJsonObject();
    return QJsonDocument::fromJson(f.readAll()).object();
}

// The golfer's input since step 2.5 (audit H-04): session_input.json, and each shot's review.
static QJsonObject sessionInputOf(const QString &sessionDir)
{
    QFile f(pinpoint::SessionFiles::sessionInputFile(sessionDir));
    if (!f.open(QIODevice::ReadOnly)) return QJsonObject();
    return QJsonDocument::fromJson(f.readAll()).object();
}

static pinpoint::ShotReview reviewOf(const QString &sessionDir, int shotId)
{
    pinpoint::SessionStore                  sessions;
    pinpoint::SwingStoreRecordingRepository recordings(sessions);
    return recordings.readReview(recordings.shotOfFolder(
        QDir(sessionDir).filePath(QStringLiteral("swing_%1").arg(shotId, 4, 10, QLatin1Char('0')))));
}

// ROWS WRITTEN BY THE TEST, KEPT BY THE OWNER AS WRITTEN (refactor 5.4a; owner_rig.h, "seeding rows"): the session
// released, each row's document staged where none is (lm_7iron) and stamped current for the owner, the derived data
// dropped so the owner derives again from these rows.
static bool writeDiagnosticsJson(const QString &sessionDir, const QJsonObject &root)
{
    const QString doc = QDir(QLatin1String(PP_LIVE_SWINGS_DIR)).filePath(QStringLiteral("lm_7iron/swing.json"));
    return owner_rig::rigOfSession(sessionDir).seed(sessionDir, root, doc);
}

// ── Snapshots, so "identical surface" is a comparison rather than a claim ────────────────

static QByteArray canon(const QVariant &v)
{
    return QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact);
}

// Sorted by `id`, because DISPLAY ORDER IS NOT PART OF THE CLAIM being checked. hystereticOrder()
// is deliberately path-dependent — a card sticks where it is unless its rank moves by more than
// the band — so a session built shot by shot and the same session rebuilt from disk in one pass
// can legitimately order two equally-ranked cards differently. Sorting compares what must not
// differ (every field of every card) without pinning what is allowed to.
static QVariantList byId(const QVariantList &in)
{
    QVariantList out = in;
    std::sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("id")).toString()
             < b.toMap().value(QStringLiteral("id")).toString();
    });
    return out;
}

// Everything the panel would draw, in one blob. Deliberately includes the prose: a round trip
// that reproduced the numbers and lost a sentence would still be a broken review mode.
static QByteArray surfaceOf(const SessionDiagnosticsModel &m)
{
    QVariantMap s;
    s[QStringLiteral("stage")]         = m.stage();
    s[QStringLiteral("shotCount")]     = m.shotCount();
    s[QStringLiteral("patternCount")]  = m.patternCount();
    s[QStringLiteral("headerInfo")]    = m.headerInfo();
    s[QStringLiteral("cards")]         = byId(m.cards());
    s[QStringLiteral("watching")]      = byId(m.watching());
    s[QStringLiteral("chains")]        = m.chains();
    s[QStringLiteral("unchained")]     = byId(m.unchained());
    s[QStringLiteral("unchainedLine")] = m.unchainedLine();
    s[QStringLiteral("driver")]        = m.driver();
    s[QStringLiteral("coverageLine")]  = m.coverageLine();
    s[QStringLiteral("bookends")]      = byId(m.bookends());
    return canon(s);
}

// The tier ledger, and ONLY the tier ledger. This is what "never alters detection or tiers" is
// asserted against — a snapshot that also carried ranking or link grades would pass when a focus
// contract legitimately changed a LINK (which it may) and fail for the wrong reason. Sorted for
// the same reason as above, and here the sort is itself load-bearing: a ranking bias would be
// ALLOWED to change the order and forbidden to change anything in the rows.
static QByteArray tiersOf(const SessionDiagnosticsModel &m)
{
    QVariantList out;
    // Read through the public surface, which is the only thing a panel can see.
    const QVariantMap readout = m.shotReadout(1);
    for (const QVariant &cv : readout.value(QStringLiteral("conditions")).toList()) {
        const QVariantMap c = cv.toMap();
        out.append(QVariantMap{
            { QStringLiteral("id"),         c.value(QStringLiteral("id")) },
            { QStringLiteral("tierTag"),    c.value(QStringLiteral("tierTag")) },
            { QStringLiteral("recurrence"), c.value(QStringLiteral("recurrence")) },
            { QStringLiteral("stateKind"),  c.value(QStringLiteral("stateKind")) },
            { QStringLiteral("valueText"),  c.value(QStringLiteral("valueText")) },
            { QStringLiteral("corridorText"), c.value(QStringLiteral("corridorText")) },
        });
    }
    return canon(byId(out));
}

static QByteArray ledgerBytesOf(const QString &sessionDir)
{
    QFile f(QDir(sessionDir).filePath(QStringLiteral("diagnostics.json")));
    if (!f.open(QIODevice::ReadOnly)) return QByteArray();
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    return QJsonDocument(root.value(QStringLiteral("ledger")).toObject())
        .toJson(QJsonDocument::Compact);
}

// The session every block below is built from: five copies of the corpus's richest capture, then
// one sparse one. Five of the same swing is a deliberate synthetic — it is the only way to get a
// condition past the pattern gate (3 assessable AND a Wilson lower bound over 0.30) out of four
// available fixtures, and the panel's whole subject is what RECURS. The sparse shot at the end is
// there so the review strip has genuinely not-assessable rows to print reasons into.
static const char *kLayout[] = { "rich_7iron", "rich_7iron", "rich_7iron",
                                 "rich_7iron", "rich_7iron", "sparse_noclub" };
static constexpr int kShots = 6;

static bool stageLayout(const QString &sessionDir)
{
    for (int i = 0; i < kShots; ++i)
        if (!stageShot(sessionDir, i + 1, kLayout[i])) return false;
    return true;
}

// Every path at which two surfaces differ, both values (refactor 5.4a: the round trip's evidence when it fails).
static void diffJson(const QString &path, const QJsonValue &a, const QJsonValue &b, int &left)
{
    if (left <= 0 || a == b) return;
    if (a.isObject() && b.isObject()) {
        const QJsonObject oa = a.toObject(), ob = b.toObject();
        QStringList keys = oa.keys();
        for (const QString &k : ob.keys()) if (!oa.contains(k)) keys << k;
        for (const QString &k : keys) diffJson(path + QLatin1Char('.') + k, oa.value(k), ob.value(k), left);
        return;
    }
    if (a.isArray() && b.isArray() && a.toArray().size() == b.toArray().size()) {
        const QJsonArray xa = a.toArray(), xb = b.toArray();
        for (int i = 0; i < xa.size(); ++i) diffJson(path + QStringLiteral("[%1]").arg(i), xa.at(i), xb.at(i), left);
        return;
    }
    const auto text = [](const QJsonValue &v) {
        const QByteArray t = v.isObject() ? QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact)
                           : v.isArray()  ? QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact)
                                          : QJsonDocument(QJsonArray{ v }).toJson(QJsonDocument::Compact);
        return t.left(400);
    };
    std::printf("      DIFF %s\n        live:   %s\n        reload: %s\n", qPrintable(path), text(a).constData(), text(b).constData());
    --left;
}
static void printSurfaceDiff(const QByteArray &live, const QByteArray &reload)
{
    int left = 60;
    diffJson(QStringLiteral("surface"), QJsonDocument::fromJson(live).object(), QJsonDocument::fromJson(reload).object(), left);
}

// THE SESSION'S ADAPTER, OPENED AFRESH (refactor 5.4a): until then a model of the test's own, activated on the folder
// (the old engine). Now the folder's Session is held by its Athlete (owner_rig.h), its SessionDiagnostics judges every
// swing there, and the panel's adapter shows it. A folder staged as a legacy session is an ended session: its adapter
// shows Closing. The model belongs to its Session: opening the same folder again releases it.
static SessionDiagnosticsModel *openView(const QString &dir, const QString &cadence = QStringLiteral("everyShot"))
{
    return owner_rig::rigOfSession(dir).open(dir, cadence);
}
// The document of a corpus fixture, for a live session's shot.
static QString fixtureDoc(const char *fixture)
{
    return QDir(QLatin1String(PP_LIVE_SWINGS_DIR)).filePath(QLatin1String(fixture) + QLatin1String("/swing.json"));
}

// THE SESSION'S END, AS ITS OWNER RECORDS IT (refactor 3.8-ii; 5.4a): the Session's End (EVT-09), whose diagnosis is
// closed; the adapter takes it in.
static void endTheSession(SessionDiagnosticsModel &m)
{
    owner_rig::ViewRig &rig = owner_rig::rigOfSession(m.sessionDir());
    pinpoint::Session *s = rig.loadedAt(m.sessionDir());
    if (!s) return;
    s->end();
    owner_rig::ViewRig::settle(s->diagnostics());
    if (s->diagnostics()) s->diagnostics()->flush(/*final=*/true);
    owner_rig::pump([] { return false; }, 20);
}

// A measure source holding exactly what a test puts in it — for evaluateSignal's refusals.
class SeqFakeSource final : public IMeasureSource {
public:
    void add(const QString &id, double v, double sigma, const QString &route = QString(), bool direct = false)
    {
        MeasureReading r;
        r.value     = v;
        r.measSigma = sigma;
        r.route     = route;
        r.direct    = direct;
        m_r[id]     = r;
    }
    std::optional<MeasureReading> read(const QString &id) const override
    {
        const auto it = m_r.find(id);
        return it == m_r.end() ? std::nullopt : std::optional<MeasureReading>(it->second);
    }
private:
    std::map<QString, MeasureReading> m_r;
};

static SignalRow seqRow(const char *sid, ShotState st, float p, bool q, const char *reason = "")
{
    SignalRow g;
    g.signalId   = QLatin1String(sid);
    g.state      = st;
    g.pFire      = p;
    g.quantified = q;
    g.reason     = QString::fromUtf8(reason);
    return g;
}

// ── K4: the kinematic sequence checks (trunk_imu_sequence_grf_design.md §10.6, E4) ─────────
static void sequenceChecksSuite(const QTemporaryDir &tmp)
{
    std::printf("\nsequence checks\n");

    // The state rule, at and either side of each edge.
    auto st = [](ShotState s, float p, bool q) { return sequenceCheckStateOf(seqRow("x", s, p, q)); };
    check(st(ShotState::NotAssessable, -1.f, false) == SequenceCheckState::NotAssessable, "unavailable: —");
    check(st(ShotState::Fired, 0.95f, true) == SequenceCheckState::Fail,   "pFire 0.95: ✗");
    check(st(ShotState::Fired, 0.80f, true) == SequenceCheckState::Fail,   "pFire 0.80 exactly: ✗");
    check(st(ShotState::Fired, 0.55f, true) == SequenceCheckState::Unsure, "pFire 0.55, fired: ?");
    check(st(ShotState::Clean, 0.45f, true) == SequenceCheckState::Unsure, "pFire 0.45, clean: ?");
    check(st(ShotState::Clean, 0.20f, true) == SequenceCheckState::Pass,   "pFire 0.20 exactly: ✓");
    check(st(ShotState::Fired, 1.f, false) == SequenceCheckState::Fail,    "unquantified fired: ✗");
    check(st(ShotState::Clean, 0.f, false) == SequenceCheckState::Pass,    "unquantified clean: ✓");

    // The reasons a "—" gives.
    check(sequenceGapReason(SequenceGap::NotPlaced, QStringLiteral("m_thoraxPeakTime"))
              == QLatin1String("chest peak not placed from these cameras"),
          "an unplaced chest node: \"chest peak not placed from these cameras\"");
    check(sequenceGapReason(SequenceGap::NotPlaced, QStringLiteral("m_pelvisSpeedImpact"))
              == QLatin1String("hip speed at impact not measured from these cameras"),
          "the hips' speed at impact is measured, not placed");
    check(sequenceGapReason(SequenceGap::MixedScale, QStringLiteral("m_thoraxPeakSpeed"))
              == QLatin1String("needs both peaks from one route"),
          "a same-scale refusal: \"needs both peaks from one route\"");
    check(sequenceGapReason(SequenceGap::Unknown, QString()) == QLatin1String("not measured on this swing")
              && sequenceGapReason(SequenceGap::NotPlaced, QStringLiteral("m_other")) == QLatin1String("not measured on this swing"),
          "anything else falls back to \"not measured on this swing\"");

    // A shot: four ✓, three ✗, one ?, four —.
    const QString unplaced = QStringLiteral("chest peak not placed from these cameras");
    const std::vector<SignalRow> rows{
        seqRow("sig_pelvisBeforeImpact", ShotState::Fired,      0.91f, true),
        seqRow("sig_thoraxBeforeImpact", ShotState::NotAssessable, -1.f, false, "chest peak not placed from these cameras"),
        seqRow("sig_leadArmBeforeImpact", ShotState::Clean,     0.05f, true),
        seqRow("sig_clubBeforeImpact",    ShotState::Clean,     0.f,   true),
        seqRow("sig_sequenceOrder",   ShotState::Clean,         0.10f, true),
        seqRow("sig_armBeforeThorax", ShotState::Fired,         0.95f, true),
        seqRow("sig_clubBeforeArm",   ShotState::Clean,         0.50f, true),
        seqRow("sig_thoraxGainLow",   ShotState::NotAssessable, -1.f, false, "chest peak not placed from these cameras"),
        seqRow("sig_armGainLow",      ShotState::NotAssessable, -1.f, false, "chest peak not placed from these cameras"),
        seqRow("sig_clubGainLow",     ShotState::Clean,         0.f,  false),
        seqRow("sig_noPelvisBraking", ShotState::Fired,         1.f,  false),
        seqRow("sig_transitionOrder", ShotState::NotAssessable, -1.f, false),   // no reason recorded
    };
    const SequenceChecks sc = sequenceChecksOf(rows);
    check(sc.recorded && sc.checks.size() == 13, "thirteen checks: the impact checks I1–I5, F1–F7 and F9");
    check(sc.checks[0].facet == QLatin1String("I1") && sc.checks[5].facet == QLatin1String("F1")
              && sc.checks[12].facet == QLatin1String("F9"),
          "…in facet order");
    check(sc.passed == 4 && sc.assessable == 8 && sc.notAssessable == 5, "n = 4 (✓), m = 8 (✓ + ✗ + ?), five —");
    check(std::fabs(sc.expectedPassed - 4.49) < 1e-5, "expected count Σ(1 − pFire) over the assessable = 4.49");
    check(std::fabs(sc.sumPFire - 3.51) < 1e-5 && sc.failedLikely == 3, "Σ pFire 3.51, three failed with pFire > 0.5");
    check(sc.checks[12].reason == QLatin1String("not measured on this swing"), "a — with no recorded reason still says why");
    check(sequenceChecksGapNote(sc) == unplaced, "the gap note is the most common reason");
    const QVariantMap v = sequenceChecksToVariant(sc);
    const QVariantList vl = v.value(QStringLiteral("checks")).toList();
    QString marks;
    for (const QVariant &c : vl) marks += c.toMap().value(QStringLiteral("mark")).toString();
    check(marks == QStringLiteral("✗—✓✓—✓✗?——✓✗—"), "the marks, in order: ✗—✓✓—✓✗?——✓✗—");
    // NO COUNT IS PUBLISHED (17 Oct 2026): no "n of m" line, no tag, no passed / assessable.
    check(!v.contains(QStringLiteral("line")) && !v.contains(QStringLiteral("whose"))
              && !v.contains(QStringLiteral("passed")) && !v.contains(QStringLiteral("assessable")),
          "no \"Sequence checks: n of m\" count is published, only the marks and their reasons");
    check(vl.value(8).toMap().value(QStringLiteral("detail")).toString() == unplaced
              && vl.value(7).toMap().value(QStringLiteral("detail")).toString() == QLatin1String("too close to call on this swing")
              && vl.value(5).toMap().value(QStringLiteral("detail")).toString() == QLatin1String("Do the hips peak before the chest?"),
          "the hover detail: the reason for —, the doubt for ?, the question otherwise");
    const SequenceChecks none = sequenceChecksOf(std::vector<SignalRow>{});
    check(!none.recorded && none.checks.empty() && sequenceChecksToVariant(none).isEmpty(),
          "a shot recorded before schema 5: nothing, not a row of —");

    // THE CHAIN FALLS BACK, AND SAYS SO. The 4 July shape: no chest peak placed, the hips peaking
    // after the lead arm. The check reads as the pair it actually compared.
    {
        std::vector<SignalRow> fb = rows;
        for (SignalRow &g : fb)
            if (g.signalId == QLatin1String("sig_sequenceOrder")) {
                g.state = ShotState::Fired; g.pFire = 1.f; g.comparedWith = QStringLiteral("m_leadArmPeakTime");
            }
        const SequenceChecks f = sequenceChecksOf(fb);
        check(f.checks[5].label == QLatin1String("Hips before lead arm") && f.checks[5].state == SequenceCheckState::Fail,
              "a fallen-back hips check is labelled with the link it compared: \"Hips before lead arm\" ✗");
        const std::vector<ShotRecord> back = fromJson(toJson(std::vector<ShotRecord>{ [&] { ShotRecord r; r.shotId = 1; r.signalRows = fb; return r; }() }));
        check(back.size() == 1 && back[0].signalRows[4].comparedWith == QLatin1String("m_leadArmPeakTime"),
              "comparedWith survives diagnostics.json (schema 7)");
    }
    check(sequenceGapReason(SequenceGap::PeakAfterImpact, QStringLiteral("m_pelvisPeakTime"))
              == QLatin1String("hip peak came after impact, so there was no slowing to read"),
          "hip braking with the peak after impact: says why, never a pass");
    std::vector<SignalRow> allNa;
    for (const QString &sid : sequenceCheckSignalIds())
        allNa.push_back(seqRow(qPrintable(sid), ShotState::NotAssessable, -1.f, false, "chest peak not placed from these cameras"));
    const SequenceChecks na = sequenceChecksOf(allNa);
    check(na.assessable == 0 && na.checks.size() == 13 && sequenceChecksGapNote(na) == unplaced,
          "a tile full of — still lists all thirteen, and says why");

    // The §10.6 ordering.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<SequenceRankEntry> ents{
        { 1, 5, 1, 1.2, 90.0 },   // one likely failure: last of the ranked
        { 2, 5, 0, 0.4, 80.0 },
        { 3, 5, 0, 0.4, 85.0 },   // same as 2, faster clubhead: ahead of it
        { 4, 5, 0, 0.3, nan },    // fewest expected failures: first, speed or not
        { 5, 0, 0, 0.0, 99.0 },   // nothing assessed: not ranked
        { 6, 5, 0, 0.4, nan },    // no speed: after the measured ties
    };
    const std::vector<int> order = rankBySequence(ents);
    check(order == std::vector<int>({ 4, 3, 2, 6, 1 }),
          "ranking: failed (pFire > 0.5) fewest first, then Σ pFire, then clubhead speed; unassessed left out");

    // The ledger round trip (schema 5).
    {
        ShotRecord r;
        r.shotId = 7;
        r.signalRows = rows;
        r.clubheadSpeed = 87.5;
        const std::vector<ShotRecord> one{ r };
        const std::vector<ShotRecord> back = fromJson(toJson(one));
        const bool same = back.size() == 1 && back[0].signalRows.size() == rows.size()
                          && back[0].clubheadSpeed == 87.5
                          && sequenceChecksToVariant(sequenceChecksOf(back[0])) == v;
        check(same, "signal rows and clubhead speed survive diagnostics.json");
    }

    // The engine's refusal causes, through evaluateSignal (the call the per-shot firing makes).
    {
        CharacteristicPack p;
        Signal r;
        r.id        = QStringLiteral("sig_thoraxGainLow");
        r.test      = SignalTest::Ratio;
        r.measures  = { QStringLiteral("m_thoraxPeakSpeed"), QStringLiteral("m_pelvisPeakSpeed") };
        r.direction = Direction::Low;
        r.threshold = 1.22;
        p.signalDefs.push_back(r);

        SeqFakeSource mixed;
        mixed.add(QStringLiteral("m_thoraxPeakSpeed"), 700, 30, QStringLiteral("faceOn+dtl"));
        mixed.add(QStringLiteral("m_pelvisPeakSpeed"), 500, 30, QStringLiteral("pelvisImu"), true);
        const SignalOutcome om = evaluateSignal(p, r.id, mixed);
        check(!om.available && om.refusal == SignalRefusal::MixedScale, "two routes: refused as MixedScale");

        SeqFakeSource missing;
        missing.add(QStringLiteral("m_pelvisPeakSpeed"), 500, 30);
        const SignalOutcome mm = evaluateSignal(p, r.id, missing);
        check(!mm.available && mm.refusal == SignalRefusal::MeasureMissing
                  && mm.missing.value(0) == QLatin1String("m_thoraxPeakSpeed"),
              "an absent chest peak: MeasureMissing, naming it");

        SeqFakeSource one;
        one.add(QStringLiteral("m_thoraxPeakSpeed"), 550, 30, QStringLiteral("pelvisImu"), true);
        one.add(QStringLiteral("m_pelvisPeakSpeed"), 500, 30, QStringLiteral("thoraxImu"), true);
        const SignalOutcome ok = evaluateSignal(p, r.id, one);
        check(ok.available && ok.fired && ok.quantified && ok.pFire > 0.8f && ok.refusal == SignalRefusal::None,
              "two Direct rungs, 1.10 < 1.22: fired, with a σ-based pFire");
        check(evaluateSignal(p, QStringLiteral("sig_nope"), one).refusal == SignalRefusal::UnknownSignal,
              "an id not in the pack: UnknownSignal");
    }

    // THE SEQUENCE IS ANCHORED TO IMPACT — the 4 July 2026 swing 8 numbers: hips +20 ms after impact
    // (σ 15), no chest peak placed, lead arm −107 ms (σ 12), club −49 ms (σ 9).
    {
        CharacteristicPack p;
        Signal o;
        o.id       = QStringLiteral("sig_sequenceOrder");
        o.test     = SignalTest::Order;
        o.measures = { QStringLiteral("m_pelvisPeakTime"), QStringLiteral("m_thoraxPeakTime") };
        o.fallback = { QStringLiteral("m_leadArmPeakTime"), QStringLiteral("m_clubPeakTime") };
        p.signalDefs.push_back(o);
        Signal t;
        t.id        = QStringLiteral("sig_pelvisBeforeImpact");
        t.test      = SignalTest::Threshold;
        t.measures  = { QStringLiteral("m_pelvisPeakTime") };
        t.direction = Direction::High;
        t.threshold = 0.0;
        p.signalDefs.push_back(t);
        Signal b;
        b.id        = QStringLiteral("sig_noPelvisBraking");
        b.test      = SignalTest::Ratio;
        b.measures  = { QStringLiteral("m_pelvisSpeedImpact"), QStringLiteral("m_pelvisPeakSpeed") };
        b.direction = Direction::High;
        b.threshold = 0.95;
        b.requiresBeforeImpact = QStringLiteral("m_pelvisPeakTime");
        p.signalDefs.push_back(b);

        SeqFakeSource s8;
        s8.add(QStringLiteral("m_pelvisPeakTime"), 20.051, 15.19);
        s8.add(QStringLiteral("m_leadArmPeakTime"), -107.224, 12.15);
        s8.add(QStringLiteral("m_clubPeakTime"), -48.898, 9.13);
        s8.add(QStringLiteral("m_pelvisSpeedImpact"), 503.0, 40.0, QStringLiteral("faceOn+dtl"));
        s8.add(QStringLiteral("m_pelvisPeakSpeed"), 863.3, 152.0, QStringLiteral("faceOn+dtl"));
        const SignalOutcome so = evaluateSignal(p, o.id, s8);
        check(so.available && so.fired && so.pFire > 0.99f && so.comparedWith == QLatin1String("m_leadArmPeakTime"),
              "no chest peak: the hips are compared with the lead arm, and peak 127 ms after it — fired");
        const SignalOutcome si = evaluateSignal(p, t.id, s8);
        check(si.available && si.fired && si.quantified && std::fabs(si.pFire - 0.907f) < 0.01f,
              "hips peaking 20 ± 15 ms after impact: the impact check fires, pFire Φ(20/15) = 0.91");
        const SignalOutcome sb = evaluateSignal(p, b.id, s8);
        check(!sb.available && sb.refusal == SignalRefusal::PeakAfterImpact
                  && sb.missing.value(0) == QLatin1String("m_pelvisPeakTime"),
              "hip braking with the hip peak after impact: not assessable, never \"they slowed\"");

        SeqFakeSource armOnly;   // no chest, no arm: the club is the next placed link
        armOnly.add(QStringLiteral("m_pelvisPeakTime"), -80.0, 15.0);
        armOnly.add(QStringLiteral("m_clubPeakTime"), -10.0, 9.0);
        const SignalOutcome sc2 = evaluateSignal(p, o.id, armOnly);
        check(sc2.available && !sc2.fired && sc2.comparedWith == QLatin1String("m_clubPeakTime"),
              "…and down to the club when the arm is not placed either; hips first is a pass");

        SeqFakeSource own;       // the chest placed: the check compares its own pair, no fallback
        own.add(QStringLiteral("m_pelvisPeakTime"), -80.0, 15.0);
        own.add(QStringLiteral("m_thoraxPeakTime"), -60.0, 15.0);
        own.add(QStringLiteral("m_leadArmPeakTime"), -100.0, 12.0);
        const SignalOutcome sown = evaluateSignal(p, o.id, own);
        check(sown.available && !sown.fired && sown.comparedWith.isEmpty(),
              "with the chest placed, the hips are judged against the chest alone");

        SeqFakeSource alone;     // nothing later placed: unavailable, naming the chest
        alone.add(QStringLiteral("m_pelvisPeakTime"), -80.0, 15.0);
        const SignalOutcome sa = evaluateSignal(p, o.id, alone);
        check(!sa.available && sa.refusal == SignalRefusal::MeasureMissing
                  && sa.missing.value(0) == QLatin1String("m_thoraxPeakTime"),
              "no later link placed: not assessable, naming the chest");

        // IMPACT ENDS THE CHAIN: with nothing later placed the hips are compared with impact itself,
        // so the check is always made where the hip peak is — a fault that could fire but never read
        // clean would count only its firings (10-05 swing 21: hips −80 ms, no other link placed).
        Signal oi = o;
        oi.id       = QStringLiteral("sig_sequenceOrderToImpact");
        oi.fallback = { QStringLiteral("m_leadArmPeakTime"), QStringLiteral("m_clubPeakTime"), QStringLiteral("impact") };
        p.signalDefs.push_back(oi);
        const SignalOutcome si1 = evaluateSignal(p, oi.id, alone);
        check(si1.available && !si1.fired && si1.quantified && si1.pFire < 0.001f && si1.comparedWith == QLatin1String("impact"),
              "nothing later placed: compared with impact; hips at −80 ± 15 ms are clean");
        SeqFakeSource late;
        late.add(QStringLiteral("m_pelvisPeakTime"), 20.0, 15.0);
        const SignalOutcome si2 = evaluateSignal(p, oi.id, late);
        check(si2.available && si2.fired && std::fabs(si2.pFire - 0.909f) < 0.01f,
              "…and +20 ± 15 ms fires, pFire Φ(20/15) on the hip peak's σ alone");
        {
            SignalRow g = seqRow("sig_sequenceOrder", ShotState::Clean, 0.f, true);
            g.comparedWith = QStringLiteral("impact");
            const SequenceChecks t = sequenceChecksOf(std::vector<SignalRow>{ g });
            check(t.checks[5].state == SequenceCheckState::NotAssessable
                      && t.checks[5].reason == QLatin1String("no later link placed; the impact check covers it"),
                  "the tile does not count the hips-against-impact comparison twice");
        }

        SeqFakeSource early;     // a hip peak before impact: braking is read as before
        early.add(QStringLiteral("m_pelvisPeakTime"), -60.0, 15.0);
        early.add(QStringLiteral("m_pelvisSpeedImpact"), 503.0, 40.0, QStringLiteral("faceOn+dtl"));
        early.add(QStringLiteral("m_pelvisPeakSpeed"), 863.3, 152.0, QStringLiteral("faceOn+dtl"));
        const SignalOutcome se = evaluateSignal(p, b.id, early);
        check(se.available && !se.fired, "hip peak before impact: braking is graded (0.58 of peak, they slowed)");
    }

    // End to end: the model records each check off the engine and serves it back.
    {
        const QString dir = makeSession(tmp, "athlete_k4", "session_k4");
        check(stageShot(dir, 1, "rich_7iron") && stageShot(dir, 2, "sparse_noclub"), "two swings staged");
        SessionDiagnosticsModel *m = openView(dir);
        const QVariantMap c1 = m->sequenceChecks(1);
        const QVariantList l1 = c1.value(QStringLiteral("checks")).toList();
        check(l1.size() == 13, "the model serves thirteen checks for a shot");
        bool reasons = true;
        for (const QVariant &c : l1) {
            const QVariantMap cm = c.toMap();
            std::printf("      %s %s  %s\n", qPrintable(cm.value(QStringLiteral("mark")).toString()),
                        qPrintable(cm.value(QStringLiteral("facet")).toString()),
                        qPrintable(cm.value(QStringLiteral("detail")).toString()));
            if (cm.value(QStringLiteral("state")).toString() == QLatin1String("na")
                && cm.value(QStringLiteral("reason")).toString().isEmpty())
                reasons = false;
        }
        check(reasons, "…every — carries its reason");
        std::printf("      gap: %s\n", qPrintable(c1.value(QStringLiteral("gapNote")).toString()));
        check(m->sequenceChecks(99).isEmpty(), "a shot not in the ledger: empty");
        const QJsonObject j = diagnosticsJsonOf(dir);
        const QJsonArray shots = j.value(QStringLiteral("ledger")).toObject().value(QStringLiteral("shots")).toArray();
        check(!shots.isEmpty() && shots.first().toObject().value(QStringLiteral("signals")).toArray().size() == 13,
              "diagnostics.json carries the thirteen signal rows");
        const QVariantList rank = m->sequenceRanking();
        bool subset = true;
        for (const QVariant &id : rank) subset = subset && (id.toInt() == 1 || id.toInt() == 2);
        check(subset, "the ranking names only the session's shots");

        SessionDiagnosticsModel *again = openView(dir);
        check(again->sequenceChecks(1) == c1, "a re-activation reads the same checks back from disk");
    }
}

// ── K5: the session's sequence consistency (§10.6 F10, §10.8 E2, §10.9 P7/P8) ─────────────────

// A shot whose three order checks read `order`: 'i' in order, 'o' out of order (one fired), 'n' not
// resolved (a chest peak unplaced: F1 and F2 not assessable).
static ShotRecord consistencyShot(int id, char order, const QString &club = QStringLiteral("7 iron"))
{
    ShotRecord r;
    r.shotId = id;
    r.club   = club;
    const bool na = order == 'n', out = order == 'o';
    r.signalRows.push_back(seqRow("sig_sequenceOrder", na ? ShotState::NotAssessable : ShotState::Clean,
                                  na ? -1.f : 0.f, false));
    r.signalRows.push_back(seqRow("sig_armBeforeThorax", na ? ShotState::NotAssessable
                                                            : (out ? ShotState::Fired : ShotState::Clean),
                                  na ? -1.f : (out ? 1.f : 0.f), false));
    r.signalRows.push_back(seqRow("sig_clubBeforeArm", ShotState::Clean, 0.f, false));
    return r;
}

static std::vector<ShotRecord> consistencySession(int inOrder, int outOfOrder, int unresolved = 0)
{
    std::vector<ShotRecord> out;
    int id = 1;
    for (int i = 0; i < inOrder; ++i)    out.push_back(consistencyShot(id++, 'i'));
    for (int i = 0; i < outOfOrder; ++i) out.push_back(consistencyShot(id++, 'o'));
    for (int i = 0; i < unresolved; ++i) out.push_back(consistencyShot(id++, 'n'));
    return out;
}

static void addPeak(ShotRecord &r, const char *mid, double v, double sigma)
{
    r.peakTimes.push_back({ QLatin1String(mid), v, sigma });
}

static void sequenceConsistencySuite(const QTemporaryDir &tmp)
{
    std::printf("\nsequence consistency (session)\n");
    LedgerOptions hard;           // the published arithmetic: hard counts
    hard.softTier     = false;
    const auto near = [](double a, double b, double tol) { return std::fabs(a - b) <= tol; };

    // consistency_share_resolved_only
    {
        const SessionSequenceConsistency c = sessionSequenceConsistency(consistencySession(4, 2, 3), hard);
        check(c.share.resolved == 6 && c.share.inOrder == 4,
              "consistency_share_resolved_only: a swing with an unplaced chest peak is not counted (6 resolved of 9)");
        check(sequenceConsistencyLine(c) == QLatin1String("In sequence on 4 of 6 swings"),
              "…and the line is the hard count: \"In sequence on 4 of 6 swings\"");
    }

    // consistency_upper_bound_cases (P7): 1 − wilsonLowerBound(out of order, resolved).
    {
        const auto share = [&](int in, int out, int minSwings) {
            return sessionSequenceConsistency(consistencySession(in, out), hard, minSwings).share;
        };
        const SessionOrderShare a = share(9, 5, 5), b = share(3, 11, 5), d = share(0, 3, 3),
                                e = share(0, 4, 4), f = share(1, 4, 5);
        check(a.available && near(a.value, 0.8366, 1e-3) && a.value >= 0.5,
              "consistency_upper_bound_cases: 9 of 14 in order reads 0.84 — it does not fire");
        check(b.available && near(b.value, 0.4759, 1e-3) && b.value < 0.5, "…3 of 14 reads 0.48 — it fires");
        check(d.available && near(d.value, 0.5615, 1e-3) && d.value >= 0.5,
              "…3 of 3 out of order reads 0.56 — at n = 3 it cannot fire");
        check(e.available && near(e.value, 0.4899, 1e-3) && e.value < 0.5, "…4 of 4 out of order reads 0.49 — it fires");
        check(f.available && near(f.value, 0.6245, 1e-3) && f.value >= 0.5,
              "…1 of 5 in order reads 0.62 — one swing in order holds it");
        check(near(a.lowerOut, wilsonLowerBound(5.0, 14.0), 1e-12),
              "…read through the ledger's own wilsonLowerBound on the out-of-order count");
    }

    // consistency_min_swings
    {
        const SessionSequenceConsistency four = sessionSequenceConsistency(consistencySession(0, 4), hard);
        check(!four.share.available && !std::isfinite(four.share.value),
              "consistency_min_swings: four resolved swings are not read (the floor is 5)");
        check(sequenceConsistencyGapNote(four) == QLatin1String("needs 5 swings with all four peaks placed (4 so far)"),
              "…and say why: \"needs 5 swings with all four peaks placed (4 so far)\"");
        check(sessionSequenceConsistency(consistencySession(0, 5), hard).share.available, "…five are");
        check(sequenceConsistencyGapNote(sessionSequenceConsistency(consistencySession(0, 0, 3), hard))
                  == QLatin1String("needs 5 swings with all four peaks placed (none so far)"),
              "…none resolved: \"(none so far)\"");
    }

    // spread_denoised (P8)
    {
        std::vector<ShotRecord> shots = consistencySession(5, 0);
        for (int i = 0; i < 5; ++i) addPeak(shots[size_t(i)], "m_leadArmPeakTime", -10.0 * i, 10.0);
        const SessionSequenceConsistency c = sessionSequenceConsistency(shots, hard);
        const SessionSpreadSegment &arm = c.spread.segments[2];
        check(arm.dof == 4 && near(arm.sdObsMs, std::sqrt(250.0), 1e-9) && near(arm.meanVarMs2, 100.0, 1e-9),
              "spread_denoised: SD 15.8 ms over 4 degrees of freedom, mean σ_t² 100 ms²");
        check(near(arm.sdTrueMs, std::sqrt(150.0), 1e-9) && near(arm.ratio, std::sqrt(150.0) / 8.0, 1e-9),
              "…de-noised to √(250 − 100) = 12.2 ms, 1.53× the professional 8 ms");
        check(near(arm.ratioSigma, 250.0 * std::sqrt(0.5) / (2.0 * 8.0 * std::sqrt(150.0)), 1e-9),
              "…with σ = s²·√(2/dof) / (2·proSD·s_true)");
        check(c.spread.available && c.spread.best == 2 && near(c.spread.value, arm.ratio, 1e-12),
              "…and the session value is the arm's, the only segment read");

        std::vector<ShotRecord> noisy = shots;
        for (ShotRecord &r : noisy) r.peakTimes[0].sigmaMs = 30.0;
        check(near(sessionSequenceConsistency(noisy, hard).spread.value, 0.0, 1e-12),
              "…a spread smaller than the measurement noise de-noises to zero, not to a fault");

        // The largest ratio over the segments wins.
        std::vector<ShotRecord> two = shots;
        for (int i = 0; i < 5; ++i) addPeak(two[size_t(i)], "m_pelvisPeakTime", -100.0 - 30.0 * i,
                                            std::numeric_limits<double>::quiet_NaN());
        const SessionSequenceConsistency t = sessionSequenceConsistency(two, hard);
        check(t.spread.best == 0 && t.spread.value > arm.ratio, "…the largest ratio over the segments is the value");
        check(sequenceSpreadLine(t).contains(QStringLiteral("19 ms SD"))
                  && sequenceSpreadLine(t).contains(QStringLiteral("19 PGA tour professionals, Cheetham 2008")),
              "…and the line names the segment's professional SD and the cohort");
    }

    // spread_pooled_within_club
    {
        std::vector<ShotRecord> shots;
        for (int i = 0; i < 5; ++i) {
            ShotRecord a = consistencyShot(i + 1, 'i', QStringLiteral("7 iron"));
            addPeak(a, "m_leadArmPeakTime", -20.0 - i, std::numeric_limits<double>::quiet_NaN());
            ShotRecord d = consistencyShot(i + 11, 'i', QStringLiteral("driver"));
            addPeak(d, "m_leadArmPeakTime", -120.0 - i, std::numeric_limits<double>::quiet_NaN());
            shots.push_back(a);
            shots.push_back(d);
        }
        const SessionSequenceConsistency c = sessionSequenceConsistency(shots, hard);
        const SessionSpreadSegment &arm = c.spread.segments[2];
        check(arm.dof == 8 && near(arm.sdObsMs, std::sqrt(2.5), 1e-9) && arm.ratio < 0.25,
              "spread_pooled_within_club: two clubs 100 ms apart pool to a 1.6 ms SD, not a 50 ms one");

        std::vector<ShotRecord> four;
        for (int i = 0; i < 4; ++i) four.push_back(shots[size_t(2 * i)]);
        check(!sessionSequenceConsistency(four, hard).spread.available,
              "…four swings of one club (3 degrees of freedom) are not read");
        check(sequenceSpreadLine(sessionSequenceConsistency(four, hard))
                  == QLatin1String("Peak-timing spread: needs 5 swings of one club with a placed peak"),
              "…and say what they need");
    }

    // spread_absent_time_skipped — a swing whose node was not placed (or whose time the per-shot firing
    // withheld as implausible) has no peakTimes row and is simply not in the spread.
    {
        std::vector<ShotRecord> shots = consistencySession(6, 0);
        for (int i = 0; i < 5; ++i) addPeak(shots[size_t(i)], "m_leadArmPeakTime", -10.0 * i, 10.0);
        const SessionSequenceConsistency c = sessionSequenceConsistency(shots, hard);   // named: `arm` points into it
        const SessionSpreadSegment &arm = c.spread.segments[2];
        check(arm.n == 5 && arm.dof == 4, "spread_absent_time_skipped: a swing with no placed arm peak is not counted");
    }

    // count_line_by_clause (#58): the session card's count names the clause that fired.
    {
        // Spread only: the order checks never resolved (no chest peak), the arm scattered.
        std::vector<ShotRecord> spreadOnly = consistencySession(0, 0, 6);
        for (int i = 0; i < 6; ++i) addPeak(spreadOnly[size_t(i)], "m_leadArmPeakTime", -40.0 * i, 5.0);
        const SessionSequenceConsistency so = sessionSequenceConsistency(spreadOnly, hard);
        check(!so.share.available && so.share.resolved == 0 && so.spread.available && so.spread.value > 2.0,
              "count_line_by_clause: spread only — the order share unread, the arm's spread past twice the pro's");
        const QString soCount = sequenceConsistencyCountLine(so, sequenceCountClauses(so, false, true));
        check(soCount == QStringLiteral("Peak-timing spread: lead arm %1× ± %2 the professional spread")
                             .arg(QString::number(so.spread.value, 'f', 1), QString::number(so.spread.sigma, 'f', 1)),
              "…the count is the spread, never \"not assessed\"");
        const QString soAfter = sequenceConsistencyAfterLine(so, sequenceCountClauses(so, false, true));
        check(soAfter == QStringLiteral("Professional spread: 8 ms SD, 19 PGA tour professionals, Cheetham 2008 · "
                                       "peak order not read: needs 5 swings with all four peaks placed (none so far)"),
              "…and the line under it names the reference and says the order was not read");
        check(sequenceConsistencyCountLine(so, sequenceCountClauses(so, false, false)) == soCount,
              "…clean or not, with the order unread the count is the spread that was read");

        // Order only: every swing out of order, the arm repeating.
        std::vector<ShotRecord> orderOnly = consistencySession(1, 5);
        for (int i = 0; i < 6; ++i) addPeak(orderOnly[size_t(i)], "m_leadArmPeakTime", -40.0 - 0.5 * i, 5.0);
        const SessionSequenceConsistency oo = sessionSequenceConsistency(orderOnly, hard);
        check(sequenceConsistencyCountLine(oo, sequenceCountClauses(oo, true, false)) == QLatin1String("In sequence on 1 of 6 swings")
                  && sequenceConsistencyAfterLine(oo, sequenceCountClauses(oo, true, false)) == sequenceSpreadLine(oo),
              "…order only: the order count, and the spread in full under it, as before");

        // Both: the count names both, and the line under it does not repeat the figure.
        std::vector<ShotRecord> both = consistencySession(1, 5);
        for (int i = 0; i < 6; ++i) addPeak(both[size_t(i)], "m_leadArmPeakTime", -40.0 * i, 5.0);
        const SessionSequenceConsistency bo = sessionSequenceConsistency(both, hard);
        const QString boCount = sequenceConsistencyCountLine(bo, sequenceCountClauses(bo, true, true));
        check(boCount == QStringLiteral("In sequence on 1 of 6 swings · peak-timing spread: lead arm %1× ± %2 the professional spread")
                             .arg(QString::number(bo.spread.value, 'f', 1), QString::number(bo.spread.sigma, 'f', 1)),
              "…both: the count names both clauses");
        check(sequenceConsistencyAfterLine(bo, sequenceCountClauses(bo, true, true))
                  == QLatin1String("Professional spread: 8 ms SD, 19 PGA tour professionals, Cheetham 2008"),
              "…and the line under it is the reference only");
        std::printf("      %s | %s | %s\n", qPrintable(soCount), qPrintable(soAfter), qPrintable(boCount));

        // Spread fired, order read and in sequence: the count is the spread, the order count follows it.
        std::vector<ShotRecord> inOrder = consistencySession(6, 0);
        for (int i = 0; i < 6; ++i) addPeak(inOrder[size_t(i)], "m_leadArmPeakTime", -40.0 * i, 5.0);
        const SessionSequenceConsistency io = sessionSequenceConsistency(inOrder, hard);
        check(sequenceConsistencyAfterLine(io, sequenceCountClauses(io, false, true))
                  == QStringLiteral("Professional spread: 8 ms SD, 19 PGA tour professionals, Cheetham 2008 · "
                                   "in sequence on 6 of 6 swings"),
              "…spread fired with the order read in sequence: the order count follows the reference");

        // Nothing read: as before.
        const SessionSequenceConsistency none = sessionSequenceConsistency(consistencySession(0, 0, 2), hard);
        check(sequenceConsistencyCountLine(none, sequenceCountClauses(none, false, false)) == QLatin1String("In sequence: not assessed over the session"),
              "…nothing read: \"not assessed\" is only ever said when nothing was");
    }

    // The soft counts carry each order check's pFire.
    {
        LedgerOptions soft = hard;
        soft.softTier = true;
        std::vector<ShotRecord> shots = consistencySession(5, 0);
        shots[0].signalRows[1].pFire = 0.5f;            // borderline, still Clean
        shots[0].signalRows[1].quantified = true;
        const SessionSequenceConsistency c = sessionSequenceConsistency(shots, soft);
        check(c.share.inOrder == 5 && near(c.share.effOut, 0.5, 1e-9),
              "soft counts: a borderline check adds its pFire to the expected out-of-order count");
    }

    // The session's diagnosis carries its reading (refactor 5.6d; the Solution Architect, 23 Nov 2026, J-80/J-82):
    // worked out once by the reduction over its own rows, the reading its session-scope ledger is read from, and what
    // the report's session-level sentences read. Six swings resolve all three order checks (two out of order), one does
    // not; five carry a placed lead-arm peak, so the spread is read too.
    {
        std::vector<ShotRecord> shots = consistencySession(4, 2, 1);
        for (int i = 0; i < 5; ++i) addPeak(shots[size_t(i)], "m_leadArmPeakTime", -10.0 * i, 10.0);
        SessionReductionInput in;
        in.pack    = std::shared_ptr<const ICharacteristicPackProvider>(makeCharacteristicPackProvider());
        in.options = hard;
        in.shots   = shots;
        const SessionDiagnosis d = reduceSession(in);
        const SessionSequenceConsistency rule = sessionSequenceConsistency(shots, hard);
        const SessionSequenceConsistency &q = d.sequence;
        check(q.share.resolved == 6 && q.share.inOrder == 4 && q.share.available,
              "diagnosis_carries_sequence: the reading resolves 6 of 7 swings' order checks, 4 in sequence");
        check(q.share.resolved == rule.share.resolved && q.share.inOrder == rule.share.inOrder
                  && q.share.value == rule.share.value && q.spread.available && q.spread.best == rule.spread.best
                  && q.spread.value == rule.spread.value && q.spread.sigma == rule.spread.sigma,
              "…and is the rule's over the same rows and options, the spread included");
        const ConditionLedger *scope = nullptr;
        for (const ConditionLedger &l : d.ledgers)
            if (l.sessionScope) { scope = &l; break; }
        check(scope && scope->assessable == q.share.resolved && scope->fired == q.share.resolved - q.share.inOrder,
              "…the session-scope ledger is read from it (6 assessed, 2 out of sequence)");
        SessionReductionInput bare = in;
        bare.pack.reset();
        check(reduceSession(bare).sequence.share.resolved == 6,
              "…and it is the rows' reading, carried without a pack too");
    }

    // ── End to end through the model ──
    const QString dir = makeSession(tmp, "athlete_k5", "session_k5");
    bool staged = true;
    for (int i = 1; i <= 6; ++i) staged = staged && stageShot(dir, i, "rich_7iron");
    check(staged, "six swings staged");
    {
        SessionDiagnosticsModel *m = openView(dir);

        // session_condition_no_shot_row
        const QJsonArray shots = diagnosticsJsonOf(dir).value(QStringLiteral("ledger")).toObject()
                                     .value(QStringLiteral("shots")).toArray();
        bool noRow = !shots.isEmpty();
        for (const QJsonValue &sv : shots)
            for (const QJsonValue &rv : sv.toObject().value(QStringLiteral("rows")).toArray())
                if (rv.toObject().value(QStringLiteral("conditionId")).toString() == QLatin1String("inconsistent_sequence"))
                    noRow = false;
        check(noRow, "session_condition_no_shot_row: no swing carries an inconsistent_sequence row");
        const ConditionLedger *sl = nullptr;
        for (const ConditionLedger &l : m->ledgerRows())
            if (l.id == QLatin1String("inconsistent_sequence")) sl = &l;
        check(sl && sl->sessionScope && sl->run.size() == 6
                  && std::all_of(sl->run.begin(), sl->run.end(),
                                 [](ShotState st) { return st == ShotState::NotAssessable; }),
              "…the session ledger is session-scope, with no verdict on any swing");
        bool inPips = false;
        for (const QVariant &p : m->pipsFor(1))
            if (p.toMap().value(QStringLiteral("id")).toString() == QLatin1String("inconsistent_sequence")) inPips = true;
        bool inReadout = false;
        for (const QVariant &c : m->shotReadout(1).value(QStringLiteral("conditions")).toList())
            if (c.toMap().value(QStringLiteral("id")).toString() == QLatin1String("inconsistent_sequence")) inReadout = true;
        check(!inPips && !inReadout, "…and it is in neither a swing's pips nor its readout");
        const QVariantMap sc = m->sequenceConsistency();
        std::printf("      %s · %s · %s\n", qPrintable(sc.value(QStringLiteral("line")).toString()),
                    qPrintable(sc.value(QStringLiteral("spreadLine")).toString()),
                    qPrintable(sc.value(QStringLiteral("gapNote")).toString()));
        check(sc.value(QStringLiteral("conditionId")).toString() == QLatin1String("inconsistent_sequence")
                  && sc.value(QStringLiteral("whose")).toString() == QLatin1String("read over the session, never one swing"),
              "sequenceConsistency_map: the model publishes the session's reading, labelled as the session's");
        // The per-swing peak times were recorded where the fixture placed them.
        bool timesOk = true;
        for (const QJsonValue &sv : shots)
            for (const QJsonValue &tv : sv.toObject().value(QStringLiteral("peakTimes")).toArray())
                if (!tv.toObject().value(QStringLiteral("valueMs")).isDouble()) timesOk = false;
        check(timesOk, "…every recorded peak time carries a number");
    }

    // Doctor the persisted rows into a session the sequence breaks on every swing, with a scattered
    // arm, and reload it from disk — the stamps still match, so the rows are reduced as written.
    {
        QJsonObject root = diagnosticsJsonOf(dir);
        QJsonObject ledger = root.value(QStringLiteral("ledger")).toObject();
        QJsonArray shots = ledger.value(QStringLiteral("shots")).toArray();
        for (int i = 0; i < shots.size(); ++i) {
            QJsonObject so = shots.at(i).toObject();
            QJsonArray sigs;
            for (const char *sid : { "sig_sequenceOrder", "sig_armBeforeThorax", "sig_clubBeforeArm" })
                sigs.append(QJsonObject{ { QStringLiteral("signalId"), QLatin1String(sid) },
                                         { QStringLiteral("state"), QStringLiteral("fired") },
                                         { QStringLiteral("pFire"), 1.0 },
                                         { QStringLiteral("quantified"), false } });
            so[QStringLiteral("signals")] = sigs;
            so[QStringLiteral("peakTimes")] = QJsonArray{ QJsonObject{
                { QStringLiteral("measureId"), QStringLiteral("m_leadArmPeakTime") },
                { QStringLiteral("valueMs"), -40.0 * i }, { QStringLiteral("sigmaMs"), 5.0 } } };
            shots[i] = so;
        }
        ledger[QStringLiteral("shots")] = shots;
        root[QStringLiteral("ledger")] = ledger;
        check(writeDiagnosticsJson(dir, root), "the rows are rewritten: every swing out of order");

        SessionDiagnosticsModel *m = openView(dir);
        const ConditionLedger *sl = nullptr;
        for (const ConditionLedger &l : m->ledgerRows())
            if (l.id == QLatin1String("inconsistent_sequence")) sl = &l;
        check(sl && sl->tier == Tier::Pattern && sl->assessable == 6 && sl->fired == 6 && sl->pPattern > 0.99,
              "0 of 6 in order: the session condition is a pattern");
        const QVariantMap sc = m->sequenceConsistency();
        check(sc.value(QStringLiteral("line")).toString() == QLatin1String("In sequence on 0 of 6 swings")
                  && sc.value(QStringLiteral("state")).toString() == QLatin1String("fired")
                  && sc.value(QStringLiteral("spreadAvailable")).toBool()
                  && sc.value(QStringLiteral("spreadSegment")).toString() == QLatin1String("lead arm"),
              "sequenceConsistency_map: \"In sequence on 0 of 6 swings\", fired, the arm's spread read");
        std::printf("      %s · %s\n", qPrintable(sc.value(QStringLiteral("line")).toString()),
                    qPrintable(sc.value(QStringLiteral("spreadLine")).toString()));

        // session_ledger_ranks_after_magnitude
        const QVariantList cards = m->cards();
        int at = -1;
        bool after = true, cardOk = false;
        for (int i = 0; i < cards.size(); ++i) {
            const QVariantMap c = cards[i].toMap();
            if (c.value(QStringLiteral("id")).toString() == QLatin1String("inconsistent_sequence")) {
                at = i;
                cardOk = c.value(QStringLiteral("sessionScope")).toBool()
                         && c.value(QStringLiteral("ticks")).toList().isEmpty()
                         && c.value(QStringLiteral("statePill")).toString() == QLatin1String("SESSION")
                         && c.value(QStringLiteral("valueText")).toString()
                                == sc.value(QStringLiteral("countLine")).toString()
                         && c.value(QStringLiteral("recurrence")).toString()
                                .startsWith(QStringLiteral("In sequence on 0 of 6 swings · peak-timing spread: lead arm "))
                         && c.value(QStringLiteral("recencyText")).toString()
                                == QLatin1String("Professional spread: 8 ms SD, 19 PGA tour professionals, Cheetham 2008");
            }
        }
        for (int i = 0; i < cards.size(); ++i)
            if (i > at && at >= 0 && cards[i].toMap().value(QStringLiteral("sessionExcess")).toDouble() > 0.0)
                after = false;
        check(at >= 0 && cardOk, "the session card: no ticks, a SESSION pill, the count as its value — both "
                                 "clauses fired (#58), so it names both, and the reference sits under it");
        check(at >= 0 && after,
              "session_ledger_ranks_after_magnitude: every pattern with a measured magnitude ranks ahead of it");
        {
            QStringList tabs;
            for (const QVariant &tv : m->conditionDetail(QStringLiteral("inconsistent_sequence"))
                                          .value(QStringLiteral("measures")).toList())
                tabs << tv.toMap().value(QStringLiteral("countText")).toString();
            check(tabs.contains(QStringLiteral("in sequence on 0 of 6 swings")) && tabs.contains(QStringLiteral("fired over the session")),
                  "…its detail's measure tabs read both clauses over the session (#58)");
        }

        // session_root_in_explanation — it enters explain() like any other ledger. With no authored
        // edge nothing can explain it and it explains nothing, so the engine's own rule lists it as
        // fired-and-unexplained, never as a root over other findings and never as their cause.
        const Explanation &ex = m->explanation();
        bool unexplained = ex.unexplained.contains(QStringLiteral("inconsistent_sequence")), asRoot = false, explains = false;
        for (const RankedCause &rc : ex.roots) {
            if (rc.conditionId == QLatin1String("inconsistent_sequence")) asRoot = true;
            if (rc.explains.contains(QStringLiteral("inconsistent_sequence"))) explains = true;
        }
        check(unexplained && !asRoot && !explains,
              "session_root_in_explanation: it reaches the explanation as fired and unexplained, and explains nothing");
    }

    // spread_only_card (#58) — the order checks never resolved (the chest peak was not placed on any
    // swing), the arm scattered: the condition fires on the spread alone, and its card says so instead
    // of "In sequence: not assessed over the session".
    {
        QJsonObject root = diagnosticsJsonOf(dir);
        QJsonObject ledger = root.value(QStringLiteral("ledger")).toObject();
        QJsonArray shots = ledger.value(QStringLiteral("shots")).toArray();
        for (int i = 0; i < shots.size(); ++i) {
            QJsonObject so = shots.at(i).toObject();
            QJsonArray sigs;
            for (const char *sid : { "sig_sequenceOrder", "sig_armBeforeThorax", "sig_clubBeforeArm" })
                sigs.append(QJsonObject{ { QStringLiteral("signalId"), QLatin1String(sid) },
                                         { QStringLiteral("state"), QStringLiteral("notAssessable") },
                                         { QStringLiteral("pFire"), -1.0 },
                                         { QStringLiteral("quantified"), false } });
            so[QStringLiteral("signals")] = sigs;
            shots[i] = so;
        }
        ledger[QStringLiteral("shots")] = shots;
        root[QStringLiteral("ledger")] = ledger;
        check(writeDiagnosticsJson(dir, root), "the rows are rewritten: no swing's order resolved, the arm scattered");

        SessionDiagnosticsModel *m = openView(dir);
        const QVariantMap sc = m->sequenceConsistency();
        check(sc.value(QStringLiteral("state")).toString() == QLatin1String("fired")
                  && !sc.value(QStringLiteral("shareAvailable")).toBool()
                  && sc.value(QStringLiteral("spreadAvailable")).toBool()
                  && sc.value(QStringLiteral("spreadSegment")).toString() == QLatin1String("lead arm"),
              "spread_only_card: fired, the order share unavailable, the arm's spread read");
        QVariantMap card;
        for (const QVariant &cv : m->cards())
            if (cv.toMap().value(QStringLiteral("id")).toString() == QLatin1String("inconsistent_sequence")) card = cv.toMap();
        const QString want = QStringLiteral("Peak-timing spread: lead arm %1× ± %2 the professional spread")
                                 .arg(QString::number(sc.value(QStringLiteral("spreadValue")).toDouble(), 'f', 1),
                                      QString::number(sc.value(QStringLiteral("spreadSigma")).toDouble(), 'f', 1));
        check(!card.isEmpty() && card.value(QStringLiteral("recurrence")).toString() == want
                  && card.value(QStringLiteral("valueText")).toString() == want,
              "…the card's count and value are the spread");
        check(card.value(QStringLiteral("recencyText")).toString().endsWith(
                  QLatin1String("peak order not read: needs 5 swings with all four peaks placed (none so far)"))
                  && !card.value(QStringLiteral("recurrence")).toString().contains(QLatin1String("not assessed"))
                  && !card.value(QStringLiteral("recencyText")).toString().contains(QLatin1String("not assessed")),
              "…and the line under it says the order was not read, never that the habit was not assessed");
        const ConditionLedger *sl = nullptr;
        for (const ConditionLedger &l : m->ledgerRows())
            if (l.id == QLatin1String("inconsistent_sequence")) sl = &l;
        check(sl && sl->tier == Tier::Pattern && sl->recurrence == want,
              "…the ledger's own recurrence carries the same count");
        // The pattern's detail page: its measure tabs say how each was read over the session (#58) — the
        // spread fired, the order share was not read — never "not read" for the reading it fired on.
        const QVariantMap det = m->conditionDetail(QStringLiteral("inconsistent_sequence"));
        QString orderTab, spreadTab;
        for (const QVariant &tv : det.value(QStringLiteral("measures")).toList()) {
            const QVariantMap t = tv.toMap();
            if (t.value(QStringLiteral("id")).toString() == QLatin1String("m_ksOrderShare"))
                orderTab = t.value(QStringLiteral("countText")).toString();
            if (t.value(QStringLiteral("id")).toString() == QLatin1String("m_ksTimingSpread"))
                spreadTab = t.value(QStringLiteral("countText")).toString();
        }
        check(spreadTab == QLatin1String("fired over the session") && orderTab == QLatin1String("not read")
                  && det.value(QStringLiteral("measureId")).toString() == QLatin1String("m_ksTimingSpread"),
              "…its detail's measure tabs: the spread fired over the session, the order not read; it opens on the spread");
        std::printf("      %s · %s\n", qPrintable(card.value(QStringLiteral("recurrence")).toString()),
                    qPrintable(card.value(QStringLiteral("recencyText")).toString()));
    }
}

// ── A composite's evidence on every surface (posture_metrics_design.md §8) ──────────────────────
//
// The composite's number is never shown. The rows a composite drives carry its parts (schema 9's
// `composite`); this suite writes them into a staged session's diagnostics.json — the shipped pack has
// no composite to grade yet, and the presentation reads the ROW, so a row carrying parts is the input —
// re-activates (same content stamp: no regrade) and reads what each surface publishes.
static QJsonObject compositeJson(bool distance)
{
    const auto part = [&](const char *name, const char *mid, double value, const char *unit, double z,
                          double w, double share, int sign, double a = qQNaN(), double b = qQNaN()) {
        QJsonObject o{ { "name", name }, { "measureId", mid }, { "value", value }, { "unit", unit },
                       { "z", z }, { "weight", w }, { "share", share } };
        if (!distance) o["sign"] = sign;
        if (std::isfinite(a)) o["atStart"] = a;
        if (std::isfinite(b)) o["atEnd"] = b;
        return o;
    };
    QJsonArray parts;
    if (!distance) {
        parts.append(part("trunk", "m_spineBendLossDown", -9.0, "°", -3.6, 0.9, 0.60, -1, 34.0, 25.0));
        parts.append(part("pelvisDepth", "m_pelvisThrustDown", 7.0, "cm", 2.8, 0.8, 0.30, 1));
        parts.append(part("knee", "m_trailKneeFlex", -2.0, "°", -0.6, 0.5, 0.15, -1, 17.0, 15.0));
        parts.append(part("pelvisHeight", "m_pelvisLiftTop", -2.0, "% stance width", -0.4, 0.4, -0.05, 1));
    } else {
        parts.append(part("trunkHinge", "m_spineBendAtAddress", 52.0, "°", 1.5, 0.9, 0.70, 0));
        parts.append(part("ballGap", "m_ballBodyGap", 60.0, "% shoulder width", 0.5, 0.6, 0.30, 0));
    }
    return QJsonObject{ { "weightRead", distance ? 1.5 : 2.6 }, { "weightTotal", distance ? 2.1 : 3.2 },
                        { "parts", parts },
                        { "unread", QJsonArray{ QJsonObject{ { "name", "head" }, { "measureId", "m_headLiftDown" },
                                                             { "reason", "notMeasured" } } } } };
}

// A figure as the app quotes it — at the decimals of the axis its measure is drawn on — read back as a number.
static double figOf(const QString &t, const QString &unit)
{
    QString n = t;
    if (!unit.isEmpty() && n.endsWith(unit)) n.chop(unit.size());
    n = n.trimmed().replace(QChar(0x2212), QLatin1Char('-'));
    bool ok = false;
    const double v = n.toDouble(&ok);
    return ok ? v : qQNaN();
}

static void compositePresentationSuite(const QTemporaryDir &tmp)
{
    std::printf("\ncomposite presentation (posture_metrics_design.md §8)\n");
    const QString dir = makeSession(tmp, "athlete_cp", "session_cp");
    bool staged = true;
    for (int i = 1; i <= 4; ++i) staged = staged && stageShot(dir, i, "rich_7iron");
    check(staged, "four swings staged");
    openView(dir);   // the owner judges the four swings and writes the file
    // Two conditions that fired on shot 1: the first becomes a coherent composite, the second a distance one.
    QJsonObject root = diagnosticsJsonOf(dir);
    QJsonObject ledgerJ = root.value(QStringLiteral("ledger")).toObject();
    QJsonArray shots = ledgerJ.value(QStringLiteral("shots")).toArray();
    QString coh, dist;
    for (const QJsonValue &rv : shots.at(0).toObject().value(QStringLiteral("rows")).toArray()) {
        const QJsonObject r = rv.toObject();
        if (r.value(QStringLiteral("state")).toString() != QLatin1String("fired")) continue;
        if (coh.isEmpty()) coh = r.value(QStringLiteral("conditionId")).toString();
        else if (dist.isEmpty()) { dist = r.value(QStringLiteral("conditionId")).toString(); break; }
    }
    check(!coh.isEmpty() && !dist.isEmpty(), "two conditions fired on shot 1 to carry the composites");
    for (int i = 0; i < shots.size(); ++i) {
        QJsonObject so = shots.at(i).toObject();
        QJsonArray rows = so.value(QStringLiteral("rows")).toArray();
        for (int k = 0; k < rows.size(); ++k) {
            QJsonObject r = rows.at(k).toObject();
            const QString id = r.value(QStringLiteral("conditionId")).toString();
            if ((id != coh && id != dist) || r.value(QStringLiteral("state")).toString() == QLatin1String("notAssessable")) continue;
            r[QStringLiteral("composite")] = compositeJson(id == dist);
            rows[k] = r;
        }
        so[QStringLiteral("rows")] = rows;
        shots[i] = so;
    }
    ledgerJ[QStringLiteral("shots")] = shots;
    root[QStringLiteral("ledger")] = ledgerJ;
    check(writeDiagnosticsJson(dir, root), "composite evidence written into diagnostics.json");

    SessionDiagnosticsModel *m = openView(dir);
    m->setReviewing(true);
    m->setSelectedShotId(1);
    check(m->shotCount() == 4, "the session re-activates with its four shots (no regrade)");

    // ── THIS SHOT: the value slot quotes the dominant part, never the composite ──
    QVariantMap cell, distCell;
    for (const QVariant &cv : m->shotReadout(1).value(QStringLiteral("conditions")).toList()) {
        const QVariantMap c = cv.toMap();
        if (c.value(QStringLiteral("id")).toString() == coh)  cell = c;
        if (c.value(QStringLiteral("id")).toString() == dist) distCell = c;
    }
    std::printf("      value slot \"%s\"; trunk %s → %s, change %s\n", qPrintable(cell.value(QStringLiteral("valueText")).toString()),
                qPrintable(cell.value(QStringLiteral("whatChanged")).toMap().value(QStringLiteral("rows")).toList().value(0).toMap().value(QStringLiteral("startText")).toString()),
                qPrintable(cell.value(QStringLiteral("whatChanged")).toMap().value(QStringLiteral("rows")).toList().value(0).toMap().value(QStringLiteral("endText")).toString()),
                qPrintable(cell.value(QStringLiteral("whatChanged")).toMap().value(QStringLiteral("rows")).toList().value(0).toMap().value(QStringLiteral("changeText")).toString()));
    const QString vt = cell.value(QStringLiteral("valueText")).toString();
    check(vt.endsWith(QString(QChar(0x00B0))) && figOf(vt, QString(QChar(0x00B0))) == 9.0
              && cell.value(QStringLiteral("whatChanged")).toMap().value(QStringLiteral("dominant")).toMap()
                     .value(QStringLiteral("name")).toString() == QStringLiteral("posture lost on the way to impact"),
          "the value slot: the dominant part's change in its own unit (9°), the part named by What changed");
    check(cell.value(QStringLiteral("corridorText")).toString().isEmpty(), "…and no corridor in the composite's units");
    check(cell.value(QStringLiteral("composite")).toBool()
              && !cell.value(QStringLiteral("strengthText")).toString().contains(QChar(0x00D7))
              && cell.value(QStringLiteral("strengthText")).toString().startsWith(
                     QStringLiteral("%1 of 5").arg(cell.value(QStringLiteral("strength")).toInt())),
          "the meter keeps its step and loses the multiple (the multiple IS the composite's number)");

    // ── WHAT CHANGED ──
    const QVariantMap wc = cell.value(QStringLiteral("whatChanged")).toMap();
    const QVariantList rows = wc.value(QStringLiteral("rows")).toList();
    check(wc.value(QStringLiteral("mode")).toString() == QLatin1String("coherent") && rows.size() == 5,
          "what changed: coherent, one line per part — four read, one not");
    QStringList words;
    for (const QVariant &r : rows) words << r.toMap().value(QStringLiteral("shareWord")).toString();
    check(words == QStringList({ "most of it", "some", "a little", "against it", "-" }),
          "the share ladder: ≥ 0.5 most of it · ≥ 0.2 some · > 0 a little · < 0 against it · not read \"-\"");
    const QVariantMap trunk = rows.value(0).toMap();
    const QString deg = QString(QChar(0x00B0));
    check(figOf(trunk.value(QStringLiteral("startText")).toString(), deg) == 34.0
              && figOf(trunk.value(QStringLiteral("endText")).toString(), deg) == 25.0
              && figOf(trunk.value(QStringLiteral("changeText")).toString(), deg) == 9.0
              && trunk.value(QStringLiteral("dominant")).toBool(),
          "the trunk: address 34°, impact 25°, the change 9° in its words' direction (raw × golferSign), dominant");
    const QVariantMap depth = rows.value(1).toMap();
    check(depth.value(QStringLiteral("startText")).toString().isEmpty() && figOf(depth.value(QStringLiteral("changeText")).toString(), QStringLiteral("\u00A0cm")) == 7.0,
          "a part read at one instant names no address value — it is never invented");
    const QVariantMap lift = rows.value(3).toMap();
    check(figOf(lift.value(QStringLiteral("changeText")).toString(), QStringLiteral("%")) == -2.0
              && lift.value(QStringLiteral("unitNote")).toString() == QStringLiteral("% stance width"),
          "a worded unit is said once (unitNote); the figure keeps its symbol");
    const QVariantMap head = rows.value(4).toMap();
    check(!head.value(QStringLiteral("read")).toBool() && head.value(QStringLiteral("changeText")).toString() == QStringLiteral("-")
              && head.value(QStringLiteral("startText")).toString() == QStringLiteral("-"),
          "a part not read: \"-\" in every figure, never 0");
    check(wc.value(QStringLiteral("coverageText")).toString().startsWith(QStringLiteral("Read from 4 of 5 parts: head rise coming down"))
              && wc.value(QStringLiteral("coverageText")).toString().endsWith(QStringLiteral("not measured on this swing."))
              && wc.value(QStringLiteral("trustLines")).toList().size() == 1,
          "coverage, with the reason, said once — the trust fold's line");

    // ── THE CARD AND THE DETAIL ──
    QVariantMap card;
    for (const QVariant &cv : m->cards()) if (cv.toMap().value(QStringLiteral("id")).toString() == coh) card = cv.toMap();
    if (!card.isEmpty()) {
        const QVariantMap sp = card.value(QStringLiteral("spread")).toMap();
        check(sp.value(QStringLiteral("composite")).toBool() && !sp.contains(QStringLiteral("run")) && !sp.contains(QStringLiteral("dots"))
                  && !sp.contains(QStringLiteral("yTicks")) && !sp.contains(QStringLiteral("box")),
              "the card's spread carries no run, dots, ticks or box — those would be the composite's number per shot");
        check(figOf(sp.value(QStringLiteral("currentNumber")).toString(), QString()) == 9.0
                  && figOf(sp.value(QStringLiteral("medianNumber")).toString(), QString()) == 9.0
                  && sp.value(QStringLiteral("unit")).toString() == deg,
              "…its figures are the dominant part's: this shot 9, median 9 (°)");
    }
    m->openDetail(coh);
    const QVariantMap d = m->detail();
    check(d.value(QStringLiteral("composite")).toBool()
              && d.value(QStringLiteral("whatChanged")).toMap().value(QStringLiteral("rows")).toList().size() == 5,
          "the detail opens on What changed, for the picked shot");
    check(d.value(QStringLiteral("history")).toMap().isEmpty(), "…and draws no across-sessions columns of the composite");
    check(d.value(QStringLiteral("header")).toMap().value(QStringLiteral("valueText")).toString() == cell.value(QStringLiteral("valueText")).toString(),
          "the header card quotes the same reading as the page (defect 1, by construction)");

    // ── POOR SETUP POSTURE: the distance table ──
    const QVariantMap dwc = distCell.value(QStringLiteral("whatChanged")).toMap();
    const QVariantList drows = dwc.value(QStringLiteral("rows")).toList();
    check(dwc.value(QStringLiteral("mode")).toString() == QLatin1String("distance") && drows.size() == 3,
          "distance mode: the setup table");
    const QVariantMap hinge = drows.value(0).toMap();
    check(hinge.value(QStringLiteral("changeText")).toString().isEmpty() && figOf(hinge.value(QStringLiteral("valueText")).toString(), deg) == 52.0
              && hinge.value(QStringLiteral("idealText")).toString().contains(QStringLiteral(" to "))
              && !hinge.value(QStringLiteral("grade")).toString().isEmpty() && hinge.value(QStringLiteral("shareWord")).toString() == QLatin1String("most of it"),
          "…the address reading against its ideal band, its band and its share, no change");
    check(figOf(distCell.value(QStringLiteral("valueText")).toString(), QString(QChar(0x00B0))) == 52.0,
          "…and the value slot quotes the setup's dominant part as it stands at address");
}

// ── The variability marks on the strip and the history (governance/artefacts/design_system/variability.md) ───────
//
// Technical layer, PAIRED: the box and the per-session boxes stay; beside them a consistency grade per
// club (R2b), graded by src/Vocabulary/Metrics/variability/ against the norm corridor of the club's context. What is
// asserted: one badge per club, in perClubInputs' order; none at all for a measure graded only against a
// threshold, or for an outcome; the funnel per club of THIS session with ≥ N_MIN swings, its sessions that
// club's only, oldest first and ending at this session, a break where the context changes; and the level
// trend's words, "no change" (R11). Written ledgers, so every number is known.
namespace {
struct MarkShot { const char *club; const char *context; double v; };

bool writeMarksLedger(const QString &dir, const std::vector<MarkShot> &shots, qint64 t0,
                      bool withOthers = false)
{
    std::vector<ShotRecord> out;
    for (size_t i = 0; i < shots.size(); ++i) {
        ShotRecord s;
        s.shotId      = int(i) + 1;
        s.timestampMs = t0 + qint64(i) * 60000;
        s.club        = QLatin1String(shots[i].club);
        s.contextId   = QLatin1String(shots[i].context);
        ConditionRow r;
        r.conditionId      = QStringLiteral("over_the_top");
        r.drivingMeasureId = QStringLiteral("m_handPathLoop");
        r.contextId        = s.contextId;
        r.value            = shots[i].v;
        r.corridorLo = 0.0; r.corridorHi = 13.0 / 3.0;
        r.corridorShape = CorridorShape::Ceiling;
        r.z     = shots[i].v / (13.0 / 3.0);
        r.state = shots[i].v > 26.0 / 3.0 ? ShotState::Fired : ShotState::Clean;
        r.direction = r.state == ShotState::Fired ? 1 : 0;
        s.rows.push_back(r);
        if (withOthers) {
            // a THRESHOLD test's measure: the hips peak before impact (sig_pelvisBeforeImpact, a line at 0)
            ConditionRow t;
            t.conditionId      = QStringLiteral("hips_peak_after_impact");
            t.drivingMeasureId = QStringLiteral("m_pelvisPeakTime");
            t.contextId        = s.contextId;
            t.value            = -60.0 - 3.0 * double(i % 4);
            t.faultAt          = 0.0;
            t.corridorShape    = CorridorShape::None;
            t.z                = 0.0;
            t.state            = ShotState::Clean;
            s.rows.push_back(t);
            // an OUTCOME on a corridor (launch_high, m_lmLaunchAngle): fired every shot, the miss level
            ConditionRow o;
            o.conditionId      = QStringLiteral("launch_high");
            o.drivingMeasureId = QStringLiteral("m_lmLaunchAngle");
            o.contextId        = s.contextId;
            o.value            = 28.0 + double(i % 3);
            o.corridorLo = 14.0; o.corridorHi = 20.0;
            o.corridorShape = CorridorShape::TwoSided;
            o.z         = 2.5;
            o.state     = ShotState::Fired;
            o.direction = 1;
            s.rows.push_back(o);
        }
        out.push_back(s);
    }
    QJsonObject root;
    root[QStringLiteral("schemaVersion")] = 1;
    root[QStringLiteral("ledger")] = toJson(out);
    return writeDiagnosticsJson(dir, root);
}

std::vector<MarkShot> sevenIron(const char *context, std::initializer_list<double> vs)
{
    std::vector<MarkShot> out;
    for (double v : vs) out.push_back({ "7 IRON", context, v });
    return out;
}
} // namespace

static void variabilityMarksSuite(const QTemporaryDir &tmp)
{
    using pinpoint::variability::VariabilityResultView;
    std::printf("\nthe variability marks: per-club badges on the strip, the funnel under the history\n");
    const qint64 day = 86400000LL;

    // THIS session: nine 7-iron swings (a tight 10–13 %) and three driver swings, interleaved.
    std::vector<MarkShot> cur = sevenIron("iron_7", { 10, 11, 12, 13, 12, 11, 10, 12, 11 });
    cur.insert(cur.begin() + 2, MarkShot{ "DRIVER", "driver", 5 });
    cur.insert(cur.begin() + 6, MarkShot{ "DRIVER", "driver", 15 });
    cur.push_back(MarkShot{ "DRIVER", "driver", 25 });
    const QString now  = makeSession(tmp, "athlete_marks", "2026-10-07_M_01");
    const QString s0   = makeSession(tmp, "athlete_marks", "2026-06-01_M_01");   // another context: a break after it
    const QString s1   = makeSession(tmp, "athlete_marks", "2026-07-04_M_01");   // wide
    const QString s2   = makeSession(tmp, "athlete_marks", "2026-09-09_M_01");   // narrower
    const QString drv  = makeSession(tmp, "athlete_marks", "2026-08-01_M_01");   // drivers only
    const QString late = makeSession(tmp, "athlete_marks", "2026-11-01_M_01");   // after this one
    std::vector<MarkShot> drivers;
    for (int i = 0; i < 9; ++i) drivers.push_back({ "DRIVER", "driver", 5.0 + 2.0 * i });
    check(writeMarksLedger(now, cur, kStageEpochMs + 279 * day, /*withOthers*/ true)
              && writeMarksLedger(s0, sevenIron("iron", { 2, 20, 4, 18, 6, 16, 8, 14, 10 }), kStageEpochMs + 151 * day)
              && writeMarksLedger(s1, sevenIron("iron_7", { 4, 18, 6, 16, 8, 14, 10, 12, 20 }), kStageEpochMs + 184 * day)
              && writeMarksLedger(s2, sevenIron("iron_7", { 8, 13, 9, 12, 10, 14, 11, 7, 15 }), kStageEpochMs + 250 * day)
              && writeMarksLedger(drv, drivers, kStageEpochMs + 212 * day)
              && writeMarksLedger(late, sevenIron("iron_7", { 11, 11, 11, 11, 11, 11, 11, 11, 12 }), kStageEpochMs + 305 * day),
          "marks: six written ledgers in one athlete folder");

    SessionDiagnosticsModel *m = openView(now);

    // ── the Spread strip: one badge per club ──
    const QVariantMap sp = m->spreadOf(QStringLiteral("over_the_top"));
    const QVariantList badges = sp.value(QStringLiteral("clubBadges")).toList();
    const auto resultOf = [](const QVariant &b) { return qvariant_cast<VariabilityResultView>(b.toMap().value(QStringLiteral("result"))); };
    check(badges.size() == 2, "spread: one badge per club (7 iron, driver), never one across them");
    if (badges.size() == 2) {
        const QVariantMap b0 = badges.at(0).toMap(), b1 = badges.at(1).toMap();
        const VariabilityResultView r0 = resultOf(badges.at(0)), r1 = resultOf(badges.at(1));
        std::printf("      7 iron: grade %d \"%s\" · driver: grade %d n %d\n", r0.grade(), qPrintable(r0.basisText()),
                    r1.grade(), r1.n());
        check(b0.value(QStringLiteral("club")).toString() == QLatin1String("7 IRON") && b0.value(QStringLiteral("n")).toInt() == 9
                  && b1.value(QStringLiteral("club")).toString() == QLatin1String("DRIVER") && b1.value(QStringLiteral("n")).toInt() == 3,
              "…ordered by readings: the 7 iron's nine, then the driver's three");
        check(r0.graded() && r0.grade() >= 1 && r0.basis() == QLatin1String("scalar") && r0.n() == 9
                  && r0.basisText().contains(QLatin1String("of corridor")) && r0.basisText().endsWith(QLatin1String("n 9")),
              "…the 7 iron graded against the norm corridor, its basis \"σ … · … of corridor · n 9\"");
        check(std::fabs(r0.rho() - 1.0 / (13.0 / 3.0)) < 1e-9 && r0.grade() == 5,
              "…ρ is the 7 iron's own SD (1.0) over the corridor half-width (σLo + σHi)/2 = 13/3, the driver's swings left out: Grooved");
        check(r1.graded() && r1.grade() == 0 && r1.ungradedReason() == QLatin1String("tooFewSwings") && r1.basisText().isEmpty(),
              "…the driver under N_MIN is graded 0, \"Not enough swings\", with no basis");
    }
    // the box is unchanged: still every shot, all clubs
    check(sp.value(QStringLiteral("box")).toMap().value(QStringLiteral("n")).toInt() == 12,
          "spread: the box still draws every shot of every club (12)");

    // ── ungraded: a threshold test's measure, an outcome ──
    check(m->spreadOf(QStringLiteral("hips_peak_after_impact")).value(QStringLiteral("clubBadges")).toList().isEmpty(),
          "spread: a measure graded only against a threshold has no badge at all");
    check(m->spreadOf(QStringLiteral("launch_high")).value(QStringLiteral("clubBadges")).toList().isEmpty(),
          "spread: an outcome (launch angle) has no badge: no intent to grade within (R4)");

    // ── the funnel under the history ──
    const QVariantMap h = m->historyOf(QStringLiteral("over_the_top"));
    const QVariantList funnels = h.value(QStringLiteral("funnels")).toList();
    check(funnels.size() == 1, "history: one funnel, for the one club of this session with ≥ N_MIN swings (the 7 iron)");
    if (funnels.size() == 1) {
        const QVariantMap f = funnels.first().toMap();
        const QVariantList ss = f.value(QStringLiteral("sessions")).toList();
        QStringList dirs, rhos, breaks;
        for (const QVariant &v : ss) {
            const QVariantMap x = v.toMap();
            dirs << QFileInfo(x.value(QStringLiteral("sessionDir")).toString()).fileName();
            rhos << QString::number(x.value(QStringLiteral("rho")).toDouble(), 'f', 2);
            breaks << (x.value(QStringLiteral("breakBefore")).toBool() ? QStringLiteral("|") : QStringLiteral("-"));
        }
        std::printf("      funnel: %s · ρ %s · breaks %s · trend %s · \"%s\"\n", qPrintable(dirs.join(QLatin1Char(','))),
                    qPrintable(rhos.join(QLatin1Char(','))), qPrintable(breaks.join(QString())),
                    qPrintable(f.value(QStringLiteral("trend")).toString()), qPrintable(f.value(QStringLiteral("basisText")).toString()));
        check(f.value(QStringLiteral("club")).toString() == QLatin1String("7 IRON")
                  && f.value(QStringLiteral("measureName")).toString() == h.value(QStringLiteral("measure")).toString(),
              "…named by its club, and by the condition's measure");
        check(dirs.join(QLatin1Char(',')) == QLatin1String("2026-06-01_M_01,2026-07-04_M_01,2026-09-09_M_01,2026-10-07_M_01"),
              "…its sessions are the 7 iron's only (the drivers-only session is not one), oldest first, ending at this session");
        check(breaks.join(QString()) == QLatin1String("-|--"),
              "…a break where the context changed (iron → iron_7), none within the run");
        bool sameNow = false;
        if (!ss.isEmpty() && badges.size() == 2)
            sameNow = std::fabs(ss.last().toMap().value(QStringLiteral("rho")).toDouble() - resultOf(badges.at(0)).rho()) < 1e-12
                   && ss.last().toMap().value(QStringLiteral("grade")).toInt() == resultOf(badges.at(0)).grade();
        check(sameNow, "…this session's point is the strip's 7-iron grade, to the digit");
        check(f.value(QStringLiteral("trend")).toString() == QLatin1String("tightening")
                  && f.value(QStringLiteral("basisText")).toString().endsWith(QLatin1String("over 3 sessions")),
              "…the trend reads the latest unbroken run (3 sessions): tightening, \"ρ … → … over 3 sessions\"");
    }
    check(m->historyOf(QStringLiteral("hips_peak_after_impact")).value(QStringLiteral("funnels")).toList().isEmpty(),
          "history: a threshold-only measure has no funnel");

    // ── R11: a level trend is "no change", never "steady" ──
    const QString levelClean = m->conditionDetail(QStringLiteral("hips_peak_after_impact"))
                                   .value(QStringLiteral("header")).toMap().value(QStringLiteral("trendText")).toString();
    const QString levelFired = m->conditionDetail(QStringLiteral("launch_high"))
                                   .value(QStringLiteral("header")).toMap().value(QStringLiteral("trendText")).toString();
    std::printf("      level trends: \"%s\" | \"%s\"\n", qPrintable(levelClean), qPrintable(levelFired));
    check(levelClean == QStringLiteral("no change — the miss isn't growing or shrinking"),
          "R11: a level trend reads \"no change — the miss isn't growing or shrinking\"");
    check(levelFired == QStringLiteral("every firing, no change"),
          "R11: …and on a condition that fired on every shot, \"every firing, no change\"");
}

// ── Shot outcomes (shot_outcomes_design.md §11, E3) ───────────────────────────────────────

namespace {

// The conditions every synthetic shot carries a row for, so the ball's shape is judged on each.
const char *const kOutcomeRowIds[] = { "chunk", "thin", "slice", "pull", "push", "carry_deficit",
                                       "early_extension", "over_the_top", "in_to_out_path" };

ShotRecord outcomeShot(int shotId, qint64 t, double carry, std::initializer_list<const char *> fired)
{
    ShotRecord s;
    s.shotId      = shotId;
    s.timestampMs = t;
    s.club        = QStringLiteral("7 IRON");
    s.contextId   = QStringLiteral("iron_7");
    s.carry       = carry;
    s.total       = carry + 8.0;
    s.offline     = 0.0;
    s.ballSpeed   = 118.0;
    s.lmClubSpeed = 84.0;
    s.smash       = 1.33;
    s.swingLength = QStringLiteral("full");
    // A fat comes off the face slow, as §11's shot 10 does (1.19): a measured fat counts only when the flight
    // agrees (measuredStrikeFlightAgrees, checked on the ledger rows by checkStrikesAgainstFlight), and the
    // carries alone don't fall far enough.
    if (std::any_of(fired.begin(), fired.end(), [](const char *f) { return qstrcmp(f, "chunk") == 0; }))
        s.smash = 1.19;
    for (const char *id : kOutcomeRowIds) {
        ConditionRow r;
        r.conditionId      = QLatin1String(id);
        r.drivingMeasureId = QStringLiteral("m_handPathLoop");
        r.contextId        = s.contextId;
        const bool hit = std::any_of(fired.begin(), fired.end(), [id](const char *f) { return qstrcmp(f, id) == 0; });
        r.state            = hit ? ShotState::Fired : ShotState::Clean;
        r.firedSignalCount = hit ? 1 : 0;
        r.value            = hit ? 3.0 : 0.5;
        r.corridorLo = -1.0; r.corridorHi = 1.0;
        r.corridorShape    = CorridorShape::TwoSided;
        r.z                = r.value;
        r.direction        = hit ? 1 : 0;
        s.rows.push_back(r);
    }
    return s;
}

// §11's session, shots 1..24. The pack's real edges: stood-up-through-it (`early_extension`) reaches
// the fat, the slice, the thin and the pull; over the top reaches the slice. The mock's "face open
// at the top" does not reach a push in the shipped pack, so shot 17 stands on `in_to_out_path` instead.
std::vector<ShotRecord> fixture24(qint64 t0)
{
    const auto at = [t0](int i) { return t0 + qint64(i) * 60000; };
    std::vector<ShotRecord> out;
    const auto clean = [&](int id) { out.push_back(outcomeShot(id, at(id), 160.0, {})); };
    clean(1);
    out.push_back(outcomeShot(2, at(2), 148.0, { "chunk", "early_extension" }));
    out.push_back(outcomeShot(3, at(3), 150.0, { "slice", "over_the_top" }));
    out.push_back(outcomeShot(4, at(4), 142.0, { "chunk", "slice", "early_extension" }));
    out.push_back(outcomeShot(5, at(5), 141.0, { "chunk", "slice", "early_extension" }));
    clean(6);
    out.push_back(outcomeShot(7, at(7), 158.0, { "slice" }));           // corrected to an intended fade
    out.push_back(outcomeShot(8, at(8), 146.0, { "chunk", "early_extension" }));
    out.push_back(outcomeShot(9, at(9), 152.0, { "slice", "over_the_top" }));
    out.push_back(outcomeShot(10, at(10), 138.0, { "chunk", "slice", "carry_deficit", "early_extension" }));
    clean(11);
    out.push_back(outcomeShot(12, at(12), 151.0, { "slice", "early_extension" }));
    clean(13);
    clean(14);
    out.push_back(outcomeShot(15, at(15), 153.0, { "slice", "over_the_top" }));
    clean(16);
    out.push_back(outcomeShot(17, at(17), 154.0, { "push", "in_to_out_path" }));
    clean(18);
    out.push_back(outcomeShot(19, at(19), 147.0, { "chunk", "pull", "early_extension" }));   // corrected to thin
    clean(20);
    out.push_back(outcomeShot(21, at(21), 151.0, { "slice", "over_the_top" }));
    clean(22);
    out.push_back(outcomeShot(23, at(23), 156.0, { "slice" }));
    clean(24);
    return out;
}

// The rows as a tool would write them, each with a SWING DOCUMENT beside it (a small corpus fixture), filed under
// its folder and stamped current, so the reconcile leaves the rows exactly as written. Since step 2.5 a shot's
// intent and corrections live on its review, which needs a document to live on (audit H-04).
// THE GOLFER'S WORD ON A SHOT, ON ITS REVIEW BEFORE THE SESSION IS OPENED (refactor 5.4a): a command re-fires its shot from
// its document (EVT-06/07, the owner's rule), and these rows are the test's, so the word is put where a command saves it
// and read with the kept rows. The commands themselves are C13's (an edit through the adapter reaches the Shot).
struct ShotWord { int shotId; const char *family; const char *from; const char *to; const char *intent; };
bool writeWords(const QString &dir, const std::vector<ShotWord> &words)
{
    pinpoint::SessionStore                  sessions;
    pinpoint::SwingStoreRecordingRepository recordings(sessions);
    for (const ShotWord &w : words) {
        const pinpoint::ShotRef ref = recordings.shotOfFolder(swingDirFor(dir, w.shotId));
        if (ref.isNull()) return false;
        pinpoint::ReviewEdit e;
        if (*w.family)
            e.labelCorrections = QVector<pinpoint::LabelCorrection>{
                pinpoint::LabelCorrection{ QLatin1String(w.family), QLatin1String(w.from), QLatin1String(w.to) } };
        if (*w.intent) e.shotIntent = QString::fromLatin1(w.intent);
        if (!recordings.editReview(pinpoint::WriteKeysForTests::shot(), ref, e).ok()) return false;
    }
    return true;
}

bool writeOutcomeSession(const QString &dir, const std::vector<ShotRecord> &shots, const QJsonObject &extra = QJsonObject(),
                         const std::vector<ShotWord> &words = {})
{
    const QString stamp = SessionDiagnosticsModel::currentContentStamp();   // replaced by the owner's (writeDiagnosticsJson)
    QJsonObject dirs, graded;
    for (const ShotRecord &s : shots) {
        if (!stageShot(dir, s.shotId, "lm_7iron")) return false;
        const QString swingDir = QDir(dir).filePath(QStringLiteral("swing_%1").arg(s.shotId, 4, 10, QLatin1Char('0')));
        const pinpoint::SwingStore::DocInfo doc = pinpoint::SwingStore::info(swingDir);
        dirs.insert(QString::number(s.shotId), swingDir);
        graded.insert(QString::number(s.shotId), QJsonObject{ { QStringLiteral("size"), double(doc.size) },
                                                              { QStringLiteral("mtimeMs"), double(doc.mtimeMs) },
                                                              { QStringLiteral("content"), stamp } });
    }
    if (!writeWords(dir, words)) return false;   // before the rows are stamped: a review edit rewrites the document
    QJsonObject root = extra;
    root[QStringLiteral("schemaVersion")] = 1;
    root[QStringLiteral("ledger")] = toJson(shots);
    root[QStringLiteral("session")] = QJsonObject{ { QStringLiteral("swingDirs"), dirs }, { QStringLiteral("gradedFrom"), graded } };
    return writeDiagnosticsJson(dir, root);
}

// A frozen sidecar: this 7 iron's usual, 162 ± 7 yd off 40 shots, in the sidecar's own shape.
bool writeUsual7Iron(const QString &dir)
{
    ClubBaselineEntry e;
    e.club          = QStringLiteral("7 IRON");
    e.carryMean     = 162.0;
    e.carrySd       = 7.0;
    e.speedMean     = 84.0;
    e.smashMean     = 1.33;
    e.ballSpeedMean = 118.0;
    e.ballSpeedSd   = 3.0;
    e.shaftAngleP4Mean = 90.0;
    e.n             = 40;
    ClubBaselineSnapshot snap;
    snap.frozenAt = QStringLiteral("2026-11-01T00:00:00Z");
    snap.clubs.insert(e.club, e);
    QFile f(QDir(dir).filePath(QStringLiteral("club_baseline.json")));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(QJsonDocument(clubBaselineToJson(snap)).toJson(QJsonDocument::Compact));
    return true;
}

QVariantMap reasonById(const QVariantList &reasons, const char *id)
{
    for (const QVariant &v : reasons)
        if (v.toMap().value(QStringLiteral("id")).toString() == QLatin1String(id)) return v.toMap();
    return QVariantMap();
}

QVariantMap producedPhrase(const QVariantList &produced, const char *phrase)
{
    for (const QVariant &v : produced)
        if (v.toMap().value(QStringLiteral("phrase")).toString() == QLatin1String(phrase)) return v.toMap();
    return QVariantMap();
}

} // namespace

static void shotOutcomesSuite(const QTemporaryDir &tmp)
{
    std::printf("\nshot outcomes: labels, the shot log, reasons, corrections\n");
    const qint64 t0 = kStageEpochMs + 86400000LL * 300;

    const QString dir = makeSession(tmp, "athlete_outcomes", "2026-10-30_M_01");
    // The frozen usual first: the owner's stamp of the rows reads it (writeDiagnosticsJson). The golfer's two corrections
    // and the intent on the reviews (writeWords): shot 19's strike detected fat, corrected to thin; shot 7's slice
    // corrected to an intended fade.
    check(QDir().mkpath(dir) && owner_rig::rigOfSession(dir).ensureSessionFile(dir) && writeUsual7Iron(dir)
              && writeOutcomeSession(dir, fixture24(t0), QJsonObject(),
                                     { { 19, "strike", "chunk", "thin", "" }, { 7, "direction", "slice", "fade", "fade" } }),
          "the §11 session on disk, frozen, the golfer's word on two shots");

    SessionDiagnosticsModel *m = openView(dir);
    check(m->baselineFrozen(), "the sidecar's existence is what freezes the session");
    check(m->shotCount() == 24, "twenty-four shots, as the fixture stages them");

    const QByteArray before = ledgerBytesOf(dir);

    // ── E3: the mix and the reasons ──
    // Ties in the mix keep first-seen order (composeSessionMix), so the two singles read push, thin pull.
    check(m->shotMix().value(QStringLiteral("line")).toString()
              == QStringLiteral("11 clean · 6 slice · 3 fat slice · 2 fat · 1 push · 1 thin pull"),
          "E3: the mix line");
    check(m->shotMix().value(QStringLiteral("corrections")).toInt() == 2
              && m->shotMix().value(QStringLiteral("correctionsLine")).toString() == QStringLiteral("2 labels corrected by you"),
          "E3: two labels corrected by you");

    // ── The club mix: three mixes per club, strike, direction and flight (shot_factors.h), no lead miss across them ──
    // The 7 iron's strikes: a fat on 2, 4, 5, 8 and 10, shot 19 corrected to thin, the other 18 solid. Its
    // directions: a slice on 9 shots (3, 4, 5, 9, 10, 12, 15, 21, 23), shot 7 corrected to an intended fade, a push
    // on 17, a pull on 19, the other 12 straight. A fat slice is under Fat in the strike and under Slice in the
    // direction, not filed under one of them. No shot has a landing angle or an apex: the flight isn't read.
    {
        const QVariantList mix = m->clubMix();
        const QVariantMap iron = mix.isEmpty() ? QVariantMap() : mix.first().toMap();
        const QVariantMap strike = iron.value(QStringLiteral("strike")).toMap();
        const QVariantMap direction = iron.value(QStringLiteral("direction")).toMap();
        const QVariantMap flight = iron.value(QStringLiteral("flight")).toMap();
        const auto partCount = [](const QVariantMap &bar, const char *key) {
            for (const QVariant &v : bar.value(QStringLiteral("parts")).toList())
                if (v.toMap().value(QStringLiteral("key")).toString() == QLatin1String(key)) return v.toMap().value(QStringLiteral("count")).toInt();
            return -1;
        };
        check(mix.size() == 1 && iron.value(QStringLiteral("clubId")).toString() == QStringLiteral("7 IRON")
                  && iron.value(QStringLiteral("judged")).toInt() == 24, "club mix: the one club, every shot judged");
        check(strike.value(QStringLiteral("judged")).toInt() == 24 && partCount(strike, "solid") == 18 && partCount(strike, "chunk") == 5
                  && partCount(strike, "thin") == 1
                  && strike.value(QStringLiteral("line")).toString() == QStringLiteral("Solid 75% · Fat 21% · Thin 4%"),
              "club mix: the strike, Solid 18 · Fat 5 · Thin 1 (the correction counts)");
        check(direction.value(QStringLiteral("judged")).toInt() == 24 && partCount(direction, "straight") == 12
                  && partCount(direction, "slice") == 9 && partCount(direction, "fade") == 1 && partCount(direction, "push") == 1
                  && partCount(direction, "pull") == 1
                  && direction.value(QStringLiteral("line")).toString() == QStringLiteral("Straight 50% · Fade 4% · Slice 38% · Pull 4% · Push 4%"),
              "club mix: the direction, the three fat slices among the slices too; the fade a value, not a fault");
        check(flight.value(QStringLiteral("judged")).toInt() == 0 && flight.value(QStringLiteral("parts")).toList().isEmpty()
                  && flight.value(QStringLiteral("line")).toString() == QStringLiteral("24 not read"),
              "club mix: no landing angle or apex, so the flight is not read, and says so");
    }

    const QVariantList reasons = m->reasons();
    const QVariantMap stood = reasonById(reasons, "early_extension");
    const QVariantMap over  = reasonById(reasons, "over_the_top");
    const QVariantMap inner = reasonById(reasons, "in_to_out_path");
    const QVariantMap none  = reasonById(reasons, "");
    check(reasons.size() == 4 && reasons.first().toMap().value(QStringLiteral("id")).toString() == QStringLiteral("early_extension")
              && reasons.last().toMap().value(QStringLiteral("id")).toString().isEmpty(),
          "E3: four reasons, most shots first, no-reason last");
    check(stood.value(QStringLiteral("shots")).toInt() == 7 && over.value(QStringLiteral("shots")).toInt() == 4
              && inner.value(QStringLiteral("shots")).toInt() == 1 && none.value(QStringLiteral("shots")).toInt() == 1,
          "E3: 7 stood up through it, 4 over the top, 1 for the push, 1 with no reason");
    {
        const QVariantList p = stood.value(QStringLiteral("produced")).toList();
        check(p.size() == 4 && producedPhrase(p, "Fat slice").value(QStringLiteral("count")).toInt() == 3
                  && producedPhrase(p, "Fat").value(QStringLiteral("count")).toInt() == 2
                  && producedPhrase(p, "Slice").value(QStringLiteral("count")).toInt() == 1
                  && producedPhrase(p, "Thin pull").value(QStringLiteral("count")).toInt() == 1,
              "E3: fat slice ×3, fat ×2, slice, thin pull");
        check(over.value(QStringLiteral("produced")).toList().size() == 1
                  && producedPhrase(over.value(QStringLiteral("produced")).toList(), "Slice").value(QStringLiteral("count")).toInt() == 4,
              "E3: over the top, slice ×4");
        check(producedPhrase(inner.value(QStringLiteral("produced")).toList(), "Push").value(QStringLiteral("count")).toInt() == 1,
              "E3: the push");
    }
    check(none.value(QStringLiteral("name")).toString() == QStringLiteral("No reason found")
              && none.value(QStringLiteral("tierText")).toString() == QStringLiteral("Gap in the model")
              && none.value(QStringLiteral("flaggable")).toBool(),
          "E3: the no-reason row says so, and offers a flag");
    {
        const QVariantList ticks = stood.value(QStringLiteral("ticks")).toList();
        check(ticks.size() == 24 && ticks.value(1).toMap().value(QStringLiteral("state")).toString() == QStringLiteral("fired")
                  && ticks.value(0).toMap().value(QStringLiteral("state")).toString() == QStringLiteral("clean")
                  && ticks.value(2).toMap().value(QStringLiteral("state")).toString() == QStringLiteral("clean"),
              "ticks: one per shot, fired for its shots, clean for the other judged shots");
        check(ticks.value(1).toMap().value(QStringLiteral("shotId")).toInt() == 2, "ticks carry the shot id");
    }
    check(stood.value(QStringLiteral("costText")).toString().endsWith(QStringLiteral(" yd"))
              && stood.value(QStringLiteral("cost")).toDouble() > 0.0,
          "the cost is in yards, against the usual");
    check(!stood.contains(QStringLiteral("costWords")), "costWords is dropped");

    // ── The log ──
    {
        const QVariantList log = m->shotLog();
        check(log.size() == 24, "the shot log has a cell per shot");
        const QVariantMap s10 = log.value(9).toMap();
        check(s10.value(QStringLiteral("cell")).toString() == QStringLiteral("FAT SL")
                  && s10.value(QStringLiteral("lines")).toList().size() == 2
                  && s10.value(QStringLiteral("reasonId")).toString() == QStringLiteral("early_extension"),
              "shot 10's cell: FAT SL, two lines, its reason");
        const QVariantMap s7 = log.value(6).toMap();
        check(s7.value(QStringLiteral("clean")).toBool() && s7.value(QStringLiteral("corrected")).toBool()
                  && s7.value(QStringLiteral("intended")).toBool(),
              "shot 7: corrected to an intended fade reads clean");
    }

    // ── The per-shot map (§4.1): shot 10 is the mock's "fat slice, short" ──
    {
        const QVariantMap o = m->shotOutcome(10);
        check(o.value(QStringLiteral("phrase")).toString() == QStringLiteral("Fat slice, 24 yd short"),
              "shot 10: fat slice, 24 yd short of the usual 162");
        check(o.value(QStringLiteral("driver")).toMap().value(QStringLiteral("id")).toString() == QStringLiteral("early_extension"),
              "…with the driver the fat and the slice share");
        const QVariantMap carry = o.value(QStringLiteral("carry")).toMap();
        check(carry.value(QStringLiteral("usual")).toDouble() == 162.0
                  && carry.value(QStringLiteral("provenance")).toString() == QStringLiteral("against your usual 162 ± 7 yd"),
              "…the carry is against the frozen usual, and says so");
        check(!o.contains(QStringLiteral("analysed")), "no `analysed` field: labels and story land together");
    }

    // ── Today's carry from the frozen sidecar ──
    {
        const QVariantList today = m->carryToday();
        check(today.size() == 1 && today.first().toMap().value(QStringLiteral("line")).toString().startsWith(QStringLiteral("7 iron carry today "))
                  && today.first().toMap().value(QStringLiteral("line")).toString().endsWith(QStringLiteral(" · your usual 162 ± 7 yd")),
              "carry today, beside the frozen usual");
    }

    // ── A shot's words are the session's, but a correction leaves the rows ──
    check(ledgerBytesOf(dir) == before, "A6: corrections and intent leave the rows byte-identical");
    check(!reviewOf(dir, 19).labelCorrections.isEmpty() && reviewOf(dir, 7).shotIntent == QStringLiteral("fade"),
          "corrections and intent are on the shots' reviews (step 2.5)");
    check(pinpoint::SessionDiagnosticsFiles::readDiagnostics(dir).envelope.legacyGolferInput.isEmpty(),
          "…and none of it is in diagnostics.json");
    // Withdrawing a correction (5.4a): the adapter forwards the detected label to the Shot (EVT-06), which saves the
    // withdrawal on its review; the owner fires that shot again from its document (its rows are then the document's,
    // not the test's), and the session counts one correction.
    m->correctOutcome(19, QStringLiteral("strike"), QStringLiteral("chunk"));
    owner_rig::ViewRig::settle(owner_rig::rigOfSession(dir).loadedAt(dir)->diagnostics());
    std::printf("      after the withdrawal: %d correction(s) on shot 19's review, %d in the mix\n",
                int(reviewOf(dir, 19).labelCorrections.size()), m->shotMix().value(QStringLiteral("corrections")).toInt());
    check(reviewOf(dir, 19).labelCorrections.isEmpty() && m->shotMix().value(QStringLiteral("corrections")).toInt() == 1,
          "passing the detected label back withdraws the correction");
    check(QFile::exists(QFileInfo(dir).dir().filePath(QStringLiteral("outcome_corrections.jsonl"))),
          "the tuning log got the withdrawal (the Athlete appends it)");

    // ── Reloaded from disk ──
    {
        SessionDiagnosticsModel *again = openView(dir);
        check(again->shotOutcome(7).value(QStringLiteral("clean")).toBool()
                  && again->shotMix().value(QStringLiteral("corrections")).toInt() == 1,
              "corrections and intent survive a reload");
    }

    // (5.4a: "the catch-up writing over a correction made while it ran" went with the old engine: the session has one
    // writer, its owner, and the golfer's word is saved by the Shot and the Session, never by a reduction.)

    // ── A low-speed shot still counts short: slower speed is a reason, never an excuse (D8) ──
    {
        const QString slowDir = makeSession(tmp, "athlete_outcomes", "2026-10-31_M_02");
        std::vector<ShotRecord> shots = fixture24(t0 + 86400000LL);
        ShotRecord &slow = shots[9];         // shot 10
        slow.lmClubSpeed = 74.0;
        slow.smash = 1.33;
        check(QDir().mkpath(slowDir) && writeUsual7Iron(slowDir) && writeOutcomeSession(slowDir, shots), "a session with a slow, short shot");
        SessionDiagnosticsModel *ms = openView(slowDir);
        const QVariantMap o = ms->shotOutcome(10);
        const QVariantList parts = o.value(QStringLiteral("carry")).toMap().value(QStringLiteral("parts")).toList();
        check(o.value(QStringLiteral("phrase")).toString().contains(QStringLiteral("short"))
                  && !parts.isEmpty() && parts.first().toMap().value(QStringLiteral("id")).toString() == QStringLiteral("speed"),
              "the slow shot is short, and the slower club speed is its first listed part");
    }

    // ── An old declared miss: read as ever, and the rows do not move (Contract F) ──
    {
        const QString oldDir = makeSession(tmp, "athlete_outcomes", "2026-10-20_M_01");
        std::vector<ShotRecord> shots = fixture24(t0 - 86400000LL);
        QJsonObject extra;
        extra[QStringLiteral("intent")] = QJsonObject{ { QStringLiteral("declaredMiss"), QStringLiteral("slice") } };
        check(QDir().mkpath(oldDir) && writeUsual7Iron(oldDir) && writeOutcomeSession(oldDir, shots, extra), "an old file with a declared miss");
        SessionDiagnosticsModel *mo = openView(oldDir);
        const QByteArray oldBytes = ledgerBytesOf(oldDir);   // as its owner wrote it (5.4a)
        check(mo->declaredMiss() == QStringLiteral("slice"), "the declared miss stays readable");
        mo->declareFocusFrom(QStringLiteral("over_the_top"), 0);        // forces a write of the same rows (EVT-10)
        if (pinpoint::Session *os = owner_rig::rigOfSession(oldDir).loadedAt(oldDir)) {
            owner_rig::ViewRig::settle(os->diagnostics());
            if (os->diagnostics()) os->diagnostics()->flush(/*final=*/true);
        }
        check(ledgerBytesOf(oldDir) == oldBytes, "…and it re-reduces with identical rows");
    }

    // ── A left-hander's labels read as a left-hander's (Contract D) ──
    {
        const QString leftDir = makeSession(tmp, "athlete_outcomes_left", "2026-10-30_M_01");
        std::vector<ShotRecord> shots = fixture24(t0);
        for (ShotRecord &s : shots) s.handedness = QStringLiteral("Left");
        check(QDir().mkpath(leftDir) && writeUsual7Iron(leftDir) && writeOutcomeSession(leftDir, shots), "a left-hander's session");
        SessionDiagnosticsModel *ml = openView(leftDir);
        const QVariantMap o = ml->shotOutcome(3);        // the row says slice, the golfer's ball hooked
        check(o.value(QStringLiteral("phrase")).toString() == QStringLiteral("Hook")
                  && o.value(QStringLiteral("labels")).toList().first().toMap().value(QStringLiteral("rowId")).toString() == QStringLiteral("slice")
                  && o.value(QStringLiteral("labels")).toList().first().toMap().value(QStringLiteral("id")).toString() == QStringLiteral("hook")
                  && o.value(QStringLiteral("golferMirrored")).toBool(),
              "a left-hander's slice row reads Hook, the row untouched");
        // The correction row's words come with the outcome (refactor 5.8b): the meant shapes off the golfer's ids
        // (a hook offers a draw), and the none word for every family the row can show.
        {
            const QVariantMap nw = o.value(QStringLiteral("noneWords")).toMap();
            check(o.value(QStringLiteral("meantShapes")).toStringList() == QStringList{ QStringLiteral("draw") }
                      && nw.value(QStringLiteral("strike")).toString() == QStringLiteral("Clean")
                      && nw.value(QStringLiteral("direction")).toString() == QStringLiteral("Straight")
                      && nw.value(QStringLiteral("flight")).toString() == QStringLiteral("None"),
                  "the outcome carries the correction row's words: a left-hander's Hook offers a draw; Clean, Straight, None");
        }
        // The golfer's picks are in their own words: "pull" on a left-hander is a push row.
        ml->correctOutcome(3, QStringLiteral("direction"), QStringLiteral("pull"));
        const QVector<pinpoint::LabelCorrection> corrections = reviewOf(leftDir, 3).labelCorrections;
        check(corrections.size() == 1 && corrections.first().to == QStringLiteral("push"),
              "a left-hander's correction is stored as the row's id");

        // G-02 (refactor 6.3b): THE PATTERN CARDS AND THE CHAINS name the golfer's side too, through the one gloss
        // (conditionName), once: every entry whose row id has a mirror reads as the mirrored condition, never the row.
        const std::unique_ptr<ICharacteristicPackProvider> packProv = makeCharacteristicPackProvider();
        const auto labelOf = [&packProv](const QString &id) {
            const Condition *c = packProv->pack().condition(id);
            return c ? c->label : id;
        };
        int sided = 0, wrong = 0;
        const auto look = [&](const QVariantMap &e) {
            const QString id = e.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || glossedConditionId(id, QStringLiteral("Left")) == id || !e.contains(QStringLiteral("name"))) return;
            ++sided;
            if (e.value(QStringLiteral("name")).toString() != labelOf(glossedConditionId(id, QStringLiteral("Left")))) {
                ++wrong;
                std::printf("      %s reads \"%s\"\n", qPrintable(id), qPrintable(e.value(QStringLiteral("name")).toString()));
            }
        };
        for (const QVariant &c : ml->cards()) look(c.toMap());
        for (const QVariant &c : ml->watching()) look(c.toMap());
        for (const QVariant &c : ml->unchained()) look(c.toMap());
        for (const QVariant &ch : ml->chains())
            for (const QVariant &nd : ch.toMap().value(QStringLiteral("nodes")).toList()) look(nd.toMap());
        check(sided > 0 && wrong == 0, "a left-hander's pattern cards and chain nodes name the mirrored side (the slice row reads Hook)");
        std::printf("      (%d side-naming entries)\n", sided);

        // B-1 (refactor 6.3b fix round): THE SENTENCES. A condition that names no side reads exactly as the pack authors
        // it, on the shipped pack: its "left" (remaining) and "right" (correct) are never mirrored.
        const CharacteristicPack &real = packProv->pack();
        const QStringList notSides{ QStringLiteral("hanging_back"), QStringLiteral("hip_spin_out"), QStringLiteral("bowed_at_top"),
                                    QStringLiteral("shallowing"), QStringLiteral("reverse_spine_p7"),
                                    QStringLiteral("hips_under_rotated_at_top"), QStringLiteral("hip_alignment_open"),
                                    QStringLiteral("face_held_shut_takeaway") };
        int asAuthored = 0;
        for (const QString &id : notSides) {
            const Condition *c = real.condition(id);
            const QString got = ml->conditionDetail(id).value(QStringLiteral("header")).toMap()
                                    .value(QStringLiteral("consequence")).toString();
            const bool hasWord = c && QRegularExpression(QStringLiteral("\\b(left|right)\\b")).match(c->consequence.text()).hasMatch();
            if (c && hasWord && got == c->consequence.text()) ++asAuthored;
            else std::printf("      %s reads \"%s\"\n", qPrintable(id), qPrintable(got.left(80)));
        }
        check(asAuthored == int(notSides.size()),
              "a left-hander's detail reads the 8 non-side sentences as authored (\"Weight left on the trail side\", \"left behind\")");
        // A side-naming one: the slice row reads Hook over the hook's own sentence, mirrored (the ball went right).
        const Condition *hook = real.condition(QStringLiteral("hook"));
        const QVariantMap sliceHead = ml->conditionDetail(QStringLiteral("slice")).value(QStringLiteral("header")).toMap();
        check(hook && sliceHead.value(QStringLiteral("name")).toString() == hook->label
                  && sliceHead.value(QStringLiteral("consequence")).toString() == mirrorLeftRightWords(hook->consequence.text()),
              "a left-hander's slice row: \"Hook\" over the hook's sentence, its sides mirrored");
        // B-2: the one function Home words a condition through says the same, name and sentence together.
        const ConditionInHand w = conditionInGolfersHand(real, QStringLiteral("slice"), QStringLiteral("Left"));
        check(hook && w.displayId == QStringLiteral("hook") && w.label == hook->label
                  && w.consequence == sliceHead.value(QStringLiteral("consequence")).toString()
                  && conditionInGolfersHand(real, QStringLiteral("hanging_back"), QStringLiteral("Left")).consequence
                         == real.condition(QStringLiteral("hanging_back"))->consequence.text(),
              "conditionInGolfersHand: the panel's name and sentence, and a non-side sentence as authored");
    }
}

// A swing trashed through its Session (EVT-03; refactor 5.4a: the old model's forgetShot), and what its owner kept
// written.
static void trashSwing(const QString &dir, int swing)
{
    owner_rig::ViewRig &rig = owner_rig::rigOfSession(dir);
    pinpoint::Session *s = rig.loadedAt(dir);
    if (!s) return;
    s->trashShot(pinpoint::ShotRef(s->id(), swing));
    owner_rig::ViewRig::settle(s->diagnostics());
    if (s->diagnostics()) s->diagnostics()->flush(/*final=*/true);
}

// A bad reading is not a bad shot (shot_outcomes_design.md §3.7, Mark, 10 Nov 2026): the rows are checked against
// the session's ball flight where the ledger is built (checkStrikesAgainstFlight), so every surface reads one
// verdict. 4 August 2026: every 7-iron strike read about −12 mm low on a normal flight, a sticker placed off.
static void flightCheckedStrikesSuite(const QTemporaryDir &tmp)
{
    std::printf("\nstrikes checked against the flight, where the ledger is built\n");
    const qint64 t0 = kStageEpochMs + 86400000LL * 301;
    const QString dir = makeSession(tmp, "athlete_sticker", "2026-08-04_M_01");

    const double launches[] = { 17.0, 18.5, 19.0, 20.0, 21.0, 22.0, 18.0, 19.5 };
    std::vector<ShotRecord> shots;
    const auto strikeLow = [](ShotRecord &s, double mm) {
        for (ConditionRow &r : s.rows)
            if (r.conditionId == QLatin1String("thin")) {
                r.drivingMeasureId = QStringLiteral("m_lmStrikeHeight");
                r.value = mm;
            }
    };
    for (int i = 0; i < 8; ++i) {
        ShotRecord s = outcomeShot(i + 1, t0 + qint64(i) * 60000, 150.0 + 2.0 * i, { "thin" });
        s.launchAngle = launches[i];
        strikeLow(s, -12.0 - 0.5 * i);
        shots.push_back(s);
    }
    // 2 November's shot 5: a real thin, 1.7° against a usual of about 19.
    ShotRecord real = outcomeShot(9, t0 + 9 * 60000, 120.0, { "thin" });
    real.launchAngle = 1.7;
    strikeLow(real, -14.0);
    shots.push_back(real);
    check(QDir().mkpath(dir) && writeUsual7Iron(dir) && writeOutcomeSession(dir, shots), "the sticker-offset session on disk, rows as detected");

    SessionDiagnosticsModel *m = openView(dir);
    check(m->shotCount() == 9, "every shot kept: nothing deleted or hidden");

    int thinLabels = 0, notes = 0;
    for (int id = 1; id <= 8; ++id) {
        const QVariantMap o = m->shotOutcome(id);
        for (const QVariant &l : o.value(QStringLiteral("labels")).toList())
            if (l.toMap().value(QStringLiteral("id")).toString() == QStringLiteral("thin")) ++thinLabels;
        if (o.value(QStringLiteral("strikeFlightNote")).toString().endsWith(QStringLiteral(" mm), flight normal"))) ++notes;
    }
    check(thinLabels == 0 && notes == 8, "no Thin on any sticker-offset shot, the note on every one");
    check(m->shotOutcome(1).value(QStringLiteral("strikeFlightNote")).toString() == QStringLiteral("Low on the face (−12 mm), flight normal"),
          "the note is the row's own reading");
    bool realThin = false;
    for (const QVariant &l : m->shotOutcome(9).value(QStringLiteral("labels")).toList())
        realThin = realThin || l.toMap().value(QStringLiteral("id")).toString() == QStringLiteral("thin");
    check(realThin && m->shotOutcome(9).value(QStringLiteral("strikeFlightNote")).toString().isEmpty(), "the real thin is a Thin");

    QString thinCell;
    for (const QVariant &c : m->shotReadout(1).value(QStringLiteral("conditions")).toList())
        if (c.toMap().value(QStringLiteral("id")).toString() == QStringLiteral("thin")) thinCell = c.toMap().value(QStringLiteral("state")).toString();
    check(thinCell == QStringLiteral("—") && m->firedCountFor(1) == 0, "This shot: the overruled thin is no OUT, and nothing fired on shot 1");
    check(m->firedCountFor(9) == 1, "…the real thin is");

    bool thinCard = false;
    for (const QVariant &c : m->cards()) thinCard = thinCard || c.toMap().value(QStringLiteral("id")).toString() == QStringLiteral("thin");
    check(!thinCard, "no Thin pattern card");
    // The work-on list is the owner's (refactor 5.6b: the adapter no longer re-reduces one).
    pinpoint::Session *ws = owner_rig::rigOfSession(dir).loadedAt(dir);
    const SessionPriorities rec = (ws && ws->diagnostics() && ws->diagnostics()->diagnosis())
                                   ? ws->diagnostics()->diagnosis()->results.workOns : SessionPriorities();
    const PriorityEvidence *thinEv = rec.evidenceFor(QStringLiteral("thin"));
    check(thinEv && thinEv->fired == 1 && thinEv->assessable == 1, "work_ons.json: thin fired 1 of 1 judged, the eight overruled not judged");
    check(m->shotMix().value(QStringLiteral("line")).toString().count(QStringLiteral("thin")) == 1, "the session mix holds one thin");

    const QVariantList today = m->carryToday();
    check(today.size() == 1 && today.first().toMap().value(QStringLiteral("n")).toInt() == 8,
          "carry today counts all eight sticker-offset shots, the real thin out");

    // The rows the model holds are what it writes: one shot leaving persists the checked ledger.
    trashSwing(dir, 8);
    const std::vector<ShotRecord> stored = fromJson(diagnosticsJsonOf(dir).value(QStringLiteral("ledger")).toObject());
    int overruled = 0, keptValue = 0;
    for (const ShotRecord &s : stored)
        if (const ConditionRow *r = rowFor(s, QStringLiteral("thin")); r && r->overruled && r->state == ShotState::NotAssessable) {
            ++overruled;
            if (r->value <= -12.0 && r->notAssessableReason == QStringLiteral("the strike height disagrees with the ball flight")) ++keptValue;
        }
    check(stored.size() == 8 && overruled == 7 && keptValue == 7, "diagnostics.json holds the checked rows, values kept");

    // Converges as the session changes: down to three 7 irons and the real thin, the club's usual launch is
    // the median of four again; down to three shots there's no usual and the thins stand as detected.
    for (int id : { 7, 6, 5, 4 }) trashSwing(dir, id);
    const std::vector<ShotRecord> four = fromJson(diagnosticsJsonOf(dir).value(QStringLiteral("ledger")).toObject());
    int firedNow = 0;
    for (const ShotRecord &s : four)
        if (const ConditionRow *r = rowFor(s, QStringLiteral("thin")); r && r->state == ShotState::Fired) ++firedNow;
    check(four.size() == 4 && firedNow == 1, "four shots left: the usual still overrules the three sticker thins");
    trashSwing(dir, 3);
    const std::vector<ShotRecord> three = fromJson(diagnosticsJsonOf(dir).value(QStringLiteral("ledger")).toObject());
    bool allStand = three.size() == 3;
    for (const ShotRecord &s : three)
        if (const ConditionRow *r = rowFor(s, QStringLiteral("thin")); !r || r->state != ShotState::Fired || r->overruled) allStand = false;
    check(allStand, "three shots: no usual, every thin back as detected");
}

// (Refactor 5.4a: the suites that checked the old engine's own duties went with it, each to its owner-side twin —
// DUTIES-5.4.md §D: "a diagnostics.json in trouble" → session_diagnostics_test UNR-a…d and LEGw; "the frozen baseline:
// authority and the provisional stamp" → athlete_diagnostics_test FRZ, diag_stage_panel_test FREEZE/LIVEBASE (the
// authorities are deleted); #176 and "club assumed" → fire_findings_test HLD and ASM ("another session's swing is
// refused" holds by construction: an owner fires only its own Shots); "a saved corridor edit regrades an open session"
// → diag_stage_panel_test EVT13n.)

// ── C13 (refactor 5.4a; until then shot_commands_test's, through the old model): a panel edit through the ADAPTER
// reaches the Shot's or the Session's own command through `app` (the door), which saves it and emits its event once; the
// tuning log's lines are the Athlete's. ─────────────────────────────────────────────────────────────────────────────
static QList<QJsonObject> tuningLinesIn(const QString &athleteDir)
{
    QList<QJsonObject> out;
    QFile f(QDir(athleteDir).filePath(QStringLiteral("outcome_corrections.jsonl")));
    if (!f.open(QIODevice::ReadOnly)) return out;
    for (const QByteArray &line : f.readAll().split('\n'))
        if (!line.trimmed().isEmpty()) out << QJsonDocument::fromJson(line).object();
    return out;
}

static void adapterCommandsSuite(const QTemporaryDir &tmp)
{
    std::printf("\nC13 — a panel edit through the adapter emits the Shot's and the Session's events\n");
    owner_rig::ViewRig &rig = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_commands")));
    pinpoint::Session *s = rig.startLive();
    check(s && rig.addLive(s, fixtureDoc("rich_7iron")) && rig.addLive(s, fixtureDoc("rich_7iron")),
          "C13a a live session with two shots");
    const QString dir = s && s->entry() ? s->entry()->folder : QString();
    SessionDiagnosticsModel *m = rig.viewOf(s);
    pinpoint::Shot *one = s ? s->shot(pinpoint::ShotRef(s->id(), 1)) : nullptr;
    pinpoint::Shot *two = s ? s->shot(pinpoint::ShotRef(s->id(), 2)) : nullptr;
    check(m && m->isAdapter() && m->shotCount() == 2 && one && two, "C13b the session's adapter shows both shots");
    if (!m || !s || !one || !two) return;
    QStringList events;
    const auto rec = [&events](const char *evt) {
        return [&events, evt](const pinpoint::ShotRef &r) { events << QString::fromLatin1(evt) + QLatin1Char(' ') + r.toString(); };
    };
    for (pinpoint::Shot *shot : { one, two }) {
        QObject::connect(shot, &pinpoint::Shot::labelCorrected,    shot, rec("EVT-06"), Qt::DirectConnection);
        QObject::connect(shot, &pinpoint::Shot::shotIntentChanged, shot, rec("EVT-07"), Qt::DirectConnection);
    }
    QObject::connect(s, &pinpoint::Session::sessionIntentChanged, s,
                     [&events](const pinpoint::SessionId &id) { events << QStringLiteral("EVT-10 ") + id.toString(); });
    QObject::connect(s, &pinpoint::Session::intentRunChanged, s,
                     [&events](const pinpoint::SessionId &id) { events << QStringLiteral("EVT-08 ") + id.toString(); });
    const auto ev = [](const char *evt, const QString &id) { return QString::fromLatin1(evt) + QLatin1Char(' ') + id; };
    const QString athleteDir = QFileInfo(dir).absolutePath();
    QFile::remove(QDir(athleteDir).filePath(QStringLiteral("outcome_corrections.jsonl")));

    m->setShotIntent(1, QStringLiteral("draw"));
    owner_rig::ViewRig::settle(s->diagnostics());
    if (events.size() != 1) std::printf("      events: %s\n", qPrintable(events.join(QStringLiteral(", "))));
    check(events == QStringList{ ev("EVT-07", one->ref().toString()) }, "C13c setShotIntent → the Shot's EVT-07, once");
    check(reviewOf(dir, 1).shotIntent == QStringLiteral("draw"), "C13d …saved on the shot's review");

    events.clear();
    m->correctOutcome(2, QStringLiteral("direction"), QStringLiteral("pull"));
    owner_rig::ViewRig::settle(s->diagnostics());
    check(events == QStringList{ ev("EVT-06", two->ref().toString()) }, "C13e correctOutcome → the Shot's EVT-06, once");
    const QVector<pinpoint::LabelCorrection> lc = reviewOf(dir, 2).labelCorrections;
    check(lc.size() == 1 && lc.first().family == QStringLiteral("direction"), "C13f …the correction on the shot's review");
    const QList<QJsonObject> lines = tuningLinesIn(athleteDir);
    check(lines.size() == 1 && lines.first().value(QStringLiteral("shotId")).toInt() == 2
              && lines.first().value(QStringLiteral("corrected")).toString() == QStringLiteral("pull")
              && lines.first().value(QStringLiteral("session")).toString() == QFileInfo(dir).fileName()
              && !lines.first().value(QStringLiteral("measures")).toObject().isEmpty(),
          "C13g …and ONE tuning line, appended by the Athlete, with the adapter's facts");

    events.clear();
    m->declareMiss(QStringLiteral("slice"));
    m->recordScreenResult(QStringLiteral("early_extension"), true);
    m->declareFocusFrom(QStringLiteral("over_the_top"), 1);
    m->setIntentFrom(2, QStringLiteral("fade"));
    owner_rig::ViewRig::settle(s->diagnostics());
    const QString sid = s->id().toString();
    check(events == QStringList{ ev("EVT-10", sid), ev("EVT-10", sid), ev("EVT-10", sid), ev("EVT-08", sid) },
          "C13h declareMiss, a screen answer, declareFocus → EVT-10 each; setIntentFrom → EVT-08");
    const QJsonObject in = sessionInputOf(dir);
    check(in.value(QStringLiteral("declaredMiss")).toString() == QStringLiteral("slice")
              && in.value(QStringLiteral("screenAnswers")).toObject().value(QStringLiteral("early_extension")).toBool()
              && in.value(QStringLiteral("declaredFocus")).toObject().value(QStringLiteral("conditionId")).toString() == QStringLiteral("over_the_top")
              && in.value(QStringLiteral("intentRuns")).toArray().size() == 1,
          "C13i …saved in session_input.json");
    const auto held = s->diagnostics() ? s->diagnostics()->diagnosisInput() : nullptr;
    check(held && held->declaredMiss == QStringLiteral("slice") && held->focusConditionId == QStringLiteral("over_the_top")
              && m->focusConditionId() == QStringLiteral("over_the_top"),
          "C13j the owner reduces with them, and the adapter shows them back");

    events.clear();
    m->flagForReview(1);
    const QList<QJsonObject> after = tuningLinesIn(athleteDir);
    check(after.size() == 2 && after.last().value(QStringLiteral("kind")).toString() == QStringLiteral("flag")
              && after.last().value(QStringLiteral("shotId")).toInt() == 1
              && after.last().value(QStringLiteral("session")).toString() == QFileInfo(dir).fileName()
              && after.last().contains(QStringLiteral("phrase")) && after.last().value(QStringLiteral("labels")).isArray()
              && !after.last().value(QStringLiteral("measures")).toObject().isEmpty(),
          "C13k flagForReview → through the door to the Athlete, one \"flag\" line, today's keys");
    check(events.isEmpty(), "C13l …and no event (the reference names none for a flag)");
}

// ── SAV (refactor 5.4b, review B1; DUTIES-5.4.md H16): AN EDIT THE ADAPTER COULD NOT SAVE IS SAID. Since 5.4b an adapter
// writes nothing itself: with no door (or none reached) the edit is refused, and `ledgerWritesBlocked` (the panel's
// "not being saved" notice) is the golfer's only sign. Said once while it keeps failing; `ledgerWritesResumed` when an
// edit lands again. ─────────────────────────────────────────────────────────────────────────────────────────────────
static void savSuite(const QTemporaryDir &tmp)
{
    std::printf("\nSAV — an edit the adapter could not save is said once; saving resumes when the door is back\n");
    owner_rig::ViewRig &rig = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_sav")));
    pinpoint::Session *s = rig.startLive();
    check(s && rig.addLive(s, fixtureDoc("rich_7iron")) && rig.addLive(s, fixtureDoc("rich_7iron")), "SAVa a live session with two shots");
    const QString dir = s && s->entry() ? s->entry()->folder : QString();
    SessionDiagnosticsModel *m = rig.viewOf(s);
    if (!m) return;
    int blocked = 0, resumed = 0;
    QString reason;
    QObject::connect(m, &SessionDiagnosticsModel::ledgerWritesBlocked, m,
                     [&blocked, &reason](const QString &, const QString &why) { ++blocked; reason = why; });
    QObject::connect(m, &SessionDiagnosticsModel::ledgerWritesResumed, m, [&resumed](const QString &) { ++resumed; });

    SessionDiagnosticsModel::setShotCommands(nullptr);   // no door: nothing reaches a Session
    m->setShotIntent(1, QStringLiteral("draw"));
    m->declareFocus(QStringLiteral("over_the_top"));
    owner_rig::pump([] { return false; }, 50);   // the notices are queued to the next turn
    std::printf("      blocked %d · resumed %d · \"%s\"\n", blocked, resumed, qPrintable(reason));
    check(blocked == 1 && resumed == 0 && !reason.isEmpty(), "SAVb with no door: the notice appears once, with its reason");
    check(!reviewOf(dir, 1).hasShotIntent && !sessionInputOf(dir).contains(QStringLiteral("declaredFocus")),
          "SAVc …and nothing is written: no intent on the shot's review, no focus in session_input.json");

    SessionDiagnosticsModel::setShotCommands(rig.app.get());   // the door is back
    m->setShotIntent(1, QStringLiteral("fade"));
    owner_rig::ViewRig::settle(s->diagnostics());
    owner_rig::pump([] { return false; }, 50);
    check(resumed == 1 && blocked == 1, "SAVd the door back: an edit lands and the notice is taken back, once");
    check(reviewOf(dir, 1).shotIntent == QStringLiteral("fade"), "SAVe …and that edit is saved on the shot's review");
}

// ── #176 ON THE ADAPTER (refactor 5.4a, review B1 and E2): a held measure's page says it is held, never that a producer is
// planned (ghostMark's held branch, the adapter's own view half); and a broken shot's row under a held pack names the lost
// frames, with no held status (the integrity gate wins: the owner's fireFindings). The row itself is fire_findings_test's
// HLD. The pack is reloaded with m_pelvisSwayBack held, through RuleData (one snapshot per change), for this suite only.
static void heldMeasureOnAdapterSuite(const QTemporaryDir &tmp)
{
    std::printf("\n#176 on the adapter: a held measure's page, and a broken shot under a held pack\n");
    const QByteArray shipped = qgetenv("PINPOINT_CORE_PACK");
    QFile in(QString::fromLocal8Bit(shipped));
    check(in.open(QIODevice::ReadOnly), "the shipped core pack is readable");
    QJsonObject pack = QJsonDocument::fromJson(in.readAll()).object();
    QJsonArray measures = pack.value(QStringLiteral("measures")).toArray();
    bool found = false;
    for (int i = 0; i < measures.size(); ++i) {
        QJsonObject m = measures.at(i).toObject();
        if (m.value(QStringLiteral("id")).toString() != QLatin1String("m_pelvisSwayBack")) continue;
        m.insert(QStringLiteral("status"), QStringLiteral("held"));
        m.insert(QStringLiteral("gapReason"), QStringLiteral("held for #176's test"));
        measures.replace(i, m);
        found = true;
    }
    pack.insert(QStringLiteral("measures"), measures);
    const QString heldPath = QDir(tmp.path()).filePath(QStringLiteral("core_held_sway.json"));
    {
        QFile out(heldPath);
        check(found && out.open(QIODevice::WriteOnly | QIODevice::Truncate)
                  && out.write(QJsonDocument(pack).toJson(QJsonDocument::Compact)) > 0,
              "a copy of the pack with m_pelvisSwayBack held is written");
    }
    const QString dir = makeSession(tmp, "athlete_held", "2026-11-14_H_01");
    check(stageShot(dir, 1, "rich_7iron") && stageShot(dir, 2, "rich_7iron") && injectCaptureHole(dir, 2),
          "a rich swing, and a second whose recording lost frames");
    qputenv("PINPOINT_CORE_PACK", heldPath.toLocal8Bit());
    pinpoint::installProcessRuleData().reload(pinpoint::RuleData::Packs);
    SessionDiagnosticsModel *m = openView(dir);
    if (m) {
        const QVariantMap header = m->conditionDetail(QStringLiteral("sway")).value(QStringLiteral("header")).toMap();
        std::printf("      mark: \"%s\"\n", qPrintable(header.value(QStringLiteral("mark")).toString()));
        check(header.value(QStringLiteral("mark")).toString()
                  == QStringLiteral("not graded · held back until it is trusted to grade"),   // UTF-8 "·": not Latin-1
              "ghost_mark_held: the condition's mark says it is held, not that a producer is planned");
        const ConditionRow *broken = nullptr;
        for (const ShotRecord &r : m->shotRecords())
            if (r.shotId == 2)
                for (const ConditionRow &row : r.rows)
                    if (row.conditionId == QLatin1String("sway")) broken = &row;
        check(broken && broken->state == ShotState::NotAssessable && broken->notJudgedGate != QLatin1String("rule.diag.notLive")
                  && broken->notLiveStatus.isEmpty()
                  && broken->notAssessableReason == QLatin1String("frames were lost during capture, so this shot is not assessed"),
              "capture_hole_clears_status: a broken shot's row names the lost frames, and carries no held status");
    } else {
        check(false, "the held session's adapter");
    }
    owner_rig::rigOfSession(dir).release(dir);   // before the pack goes back: nothing re-fires under it
    qputenv("PINPOINT_CORE_PACK", shipped);
    pinpoint::installProcessRuleData().reload(pinpoint::RuleData::Packs);
}

int main(int argc, char **argv)
{
    pinpoint::test::IsolatedStores stores;   // #187: every per-user store points at a scratch folder, first
    QCoreApplication app(argc, argv);
    pinpoint::installProcessRuleData();   // this process's packs and norms (refactor step 3.2)
    std::printf("session_diagnostics_model_test\n");

    // ⚠ Fail here, loudly, rather than 400 lines later with a SIGSEGV.
    // This suite reads the shipped content through PINPOINT_CORE_* — ctest supplies them via
    // set_tests_properties(... ENVIRONMENT ...), so running the binary DIRECTLY (the natural move
    // when debugging one case) leaves the pack empty. Detection then finds nothing, the assertions
    // below reach for `cards().first()` on an empty list, and the run dies in QVariant::toMap with
    // a null `this` — a crash that reads like a defect in the model and is nothing of the kind.
    if (qEnvironmentVariableIsEmpty("PINPOINT_CORE_PACK")) {
        std::printf("\nPINPOINT_CORE_PACK is unset — this suite needs the shipped content.\n"
                    "Run it through ctest, which sets the environment for you:\n"
                    "    ctest --test-dir build/tests -R session_diagnostics_model_test\n"
                    "or export PINPOINT_CORE_{PACK,NORMS,CONTEXTS,SCREENS,DRILLS,REFERENCES}\n"
                    "pointing at src/Resources/diagnostics/*.json.\n\nFAILURES\n");
        return 1;
    }

    QTemporaryDir tmp;
    check(tmp.isValid(), "a temporary swing library");
    if (!tmp.isValid()) { std::printf("\nFAILURES\n"); return 1; }

    // ── #16: the side each condition fires on (firing_side.h), off the SHIPPED pack ──────────
    std::printf("\nthe side a condition fires on\n");
    {
        const auto prov = makeCharacteristicPackProvider();
        const CharacteristicPack &pk = prov->pack();
        check(conditionFiringSide(pk, QStringLiteral("ball_forward"), QStringLiteral("m_ballPosition")) == FiringSide::Low,
              "#16: Ball too far forward fires on the LOW end of the ball position");
        check(conditionFiringSide(pk, QStringLiteral("ball_back"), QStringLiteral("m_ballPosition")) == FiringSide::High,
              "#16: …and Ball too far back on the HIGH end of the same band");
        check(conditionFiringSide(pk, QStringLiteral("shank"), QStringLiteral("m_strikeLocation")) == FiringSide::Low,
              "#16: a threshold test has a side (shank: below −30)");
        check(conditionFiringSide(pk, QStringLiteral("no_pelvis_braking"), QStringLiteral("m_pelvisSpeedImpact")) == FiringSide::Either
                  && conditionFiringSide(pk, QStringLiteral("no_pelvis_braking"), QStringLiteral("m_pelvisPeakSpeed")) == FiringSide::Either,
              "#16: a ratio gives neither of its measures a side — the quotient fires");
        check(conditionFiringSide(pk, QStringLiteral("ball_forward"), QStringLiteral("m_notOneOfItsMeasures")) == FiringSide::Either
                  && conditionFiringSide(pk, QStringLiteral("no_such_condition"), QStringLiteral("m_ballPosition")) == FiringSide::Either,
              "#16: a measure the condition does not read, or no such condition: Either");

        // Built: one condition on both ends of one measure, and a signal with no direction.
        CharacteristicPack b;
        auto sig = [](const char *id, std::optional<Direction> d) {
            Signal s;
            s.id = QString::fromLatin1(id);
            s.test = SignalTest::OutsideCorridor;
            s.measures = { QStringLiteral("m_x") };
            s.direction = d;
            return s;
        };
        b.signalDefs = { sig("s_hi", Direction::High), sig("s_lo", Direction::Low), sig("s_none", std::nullopt) };
        Condition both;
        both.id = QStringLiteral("both");
        both.detectedBy = { QStringLiteral("s_hi"), QStringLiteral("s_lo") };
        Condition none;
        none.id = QStringLiteral("none");
        none.detectedBy = { QStringLiteral("s_none") };
        b.conditions = { both, none };
        check(conditionFiringSide(b, QStringLiteral("both"), QStringLiteral("m_x")) == FiringSide::Either,
              "#16: a condition on both ends of one measure watches both (Either)");
        check(conditionFiringSide(b, QStringLiteral("none"), QStringLiteral("m_x")) == FiringSide::High,
              "#16: a signal with no direction is the HIGH tail, as the engine evaluates it");
    }

    // ── 1. Live ingest: stage progression and the ratchet ────────────────────────────
    std::printf("\nlive ingest\n");
    QByteArray liveSurface;
    QByteArray liveLedger;
    QString    stepDirLive;   // §1's live session's folder, opened again by §2
    int        patternsAtClose = 0;
    {
        // The LIVE case: an empty session directory, driven shot by shot, so the stage
        // machine is watched moving rather than arrived at.
        // (5.4a) A live session started through its Athlete, each shot added through the Session (EVT-01): its owner
        // judges it, the panel's adapter shows it.
        owner_rig::ViewRig &liveRig = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_a")));
        pinpoint::Session *liveSession = liveRig.startLive();
        stepDirLive = liveSession && liveSession->entry() ? liveSession->entry()->folder : QString();
        const QString stepDir = stepDirLive;
        SessionDiagnosticsModel *m = liveRig.viewOf(liveSession);
        check(m && m->stage() == QLatin1String("cold"), "an empty session is Cold");
        check(m && m->shotCount() == 0, "…with no shots");
        if (!m) return 1;

        for (int i = 0; i < kShots; ++i) {
            check(liveRig.addLive(liveSession, fixtureDoc(kLayout[i]), kStageEpochMs + qint64(i + 1) * 1000) != nullptr,
                  "a shot staged");
            if (i == 1)
                check(m->stage() == QLatin1String("cold"),
                      "two shots is still Cold — below the assessable floor");
        }
        check(m->shotCount() == kShots, "every shot reached the ledger");
        const QString stageAfter = m->stage();
        std::printf("      stage after %d shots: %s · %d patterns · %s\n",
                    kShots, qPrintable(stageAfter), m->patternCount(),
                    qPrintable(m->coverageLine()));
        check(stageAfter == QLatin1String("forming") || stageAfter == QLatin1String("established"),
              "six shots have left Cold");
        check(m->patternCount() >= 1, "at least one condition reached pattern tier");
        check(!m->cards().isEmpty(), "…and produced a pattern card");
        check(!m->coverageLine().isEmpty(), "the coverage line states how little is measurable");

        // The card's wording rules, checked on the surface rather than in the ledger — these
        // are the strings the panel paints and nothing else may compose them.
        const QVariantMap card = m->cards().first().toMap();
        const QString recurrence = card.value(QStringLiteral("recurrence")).toString();
        check(recurrence.endsWith(QLatin1String("measurable shots")),
              "recurrence is always \"<fired> of <assessable> measurable shots\"");
        check(!card.value(QStringLiteral("directionText")).toString().isEmpty()
                  || card.value(QStringLiteral("directionClaimed")).toBool(),
              "a card states a direction or says why it cannot");
        if (!card.value(QStringLiteral("directionClaimed")).toBool()) {
            check(card.value(QStringLiteral("directionText")).toString()
                      .contains(QLatin1String("dispersion, not a direction")),
                  "below the agreement gate the card says dispersion, not a direction");
        }
        check(card.value(QStringLiteral("ticks")).toList().size() == kShots,
              "the tick run carries one tick per shot, never a gap");

        // ── The strength meter's block (how far out, beside whether it was out) ──────
        //
        // PRESENT ON EVERY CARD, reading or no reading. The panel binds three properties, and
        // a card that published none would leave the meter at step 0 — the middle of the
        // corridor, which is the best news on the ladder. Absent evidence must never be able
        // to reach it, which is rule 1 one layer up from the ledger.
        check(card.contains(QStringLiteral("strengthKnown"))
                  && card.contains(QStringLiteral("strength"))
                  && card.contains(QStringLiteral("strengthText")),
              "every card carries the strength block");
        const bool cardStrengthKnown = card.value(QStringLiteral("strengthKnown")).toBool();
        const int  cardStrength      = card.value(QStringLiteral("strength")).toInt();
        check(cardStrength >= 0 && cardStrength <= 5, "…on the drawn 0..5 ladder");
        check(cardStrengthKnown != card.value(QStringLiteral("strengthText")).toString().isEmpty(),
              "…and its one sentence is there exactly when a reading is");
        check(cardStrengthKnown || cardStrength == 0,
              "no reading publishes no step, and the panel draws nothing for it");

        // ── The order the cards come back in (the gate is evidence, the order is magnitude) ──
        //
        // Every card here has already passed the recurrence gate, so ranking them on the bound
        // again asks a question that has been answered — and on a real capture it produces a
        // tie: the 9 Sep session had EIGHT of twelve patterns on an identical 0.589, which left
        // the row sorted by nothing at all. The order is magnitude now, and this is the
        // assertion that says so on a session built by the real pipeline rather than a fixture.
        const QVariantList ordered = m->cards();
        bool orderOk = true;
        double prev = std::numeric_limits<double>::infinity();
        QStringList orderTrace;
        for (const QVariant &cv : ordered) {
            const QVariantMap c = cv.toMap();
            // The published step is the per-shot one; the RANK reads the session-level median
            // behind it, so this asserts the direction of travel rather than the exact number:
            // a card cannot sit above one that goes further out when it goes.
            const double e = c.value(QStringLiteral("sessionExcess")).toDouble();
            orderTrace << QStringLiteral("%1:%2").arg(c.value(QStringLiteral("id")).toString())
                                                  .arg(e, 0, 'f', 2);
            if (e > prev + 1e-9) orderOk = false;
            prev = e;
        }
        std::printf("      card order: %s\n", qPrintable(orderTrace.join(QStringLiteral(" "))));
        check(orderOk, "the cards come back worst-first, by how far out each goes when it goes");

        // ── The rank badge, and what it does about a tie ─────────────────────────────
        //
        // COMPETITION RANKING: #1 #2 #3= #3= #5. What is asserted is the contract rather than
        // this session's particular numbers — the badge ascends with the row, a shared rank is
        // marked on BOTH of its holders, and the rank after a tie skips by the size of it.
        bool rankOk = !ordered.isEmpty(), sawTie = false;
        int lastRank = 0, seen = 0;
        for (const QVariant &cv : ordered) {
            const QString t = cv.toMap().value(QStringLiteral("rankText")).toString();
            ++seen;
            if (!t.startsWith(QLatin1Char('#'))) { rankOk = false; break; }
            const bool tied = t.endsWith(QLatin1Char('='));
            const int r = QStringView{t}.mid(1, t.size() - (tied ? 2 : 1)).toInt();
            if (r < 1 || r > ordered.size()) rankOk = false;
            if (r < lastRank) rankOk = false;                 // never goes backwards
            if (!tied && r != seen) rankOk = false;           // an untied rank IS its position
            if (tied) sawTie = true;
            lastRank = r;
        }
        check(rankOk, "every card is badged, the badge never goes backwards, and an untied rank "
                      "is its own position in the row");

        // ── The two filter facts, on a session built by the real pipeline ────────────
        //
        // IMPACT IS TWO QUESTIONS, NOT A SCORE — see buildCards() for why a ranked one would be
        // a number nobody could defend. What is asserted is that both are published on every
        // card, that they are STRUCTURAL claims off the pack rather than restatements of the
        // session (a fault that reaches the ball does so whether or not it fired today), and
        // that at least one card answers each — a filter that can only ever return everything
        // or nothing is not a filter.
        int reaches = 0, roots = 0;
        bool factsOk = !ordered.isEmpty();
        for (const QVariant &cv : ordered) {
            const QVariantMap c = cv.toMap();
            if (!c.contains(QStringLiteral("reachesBall")) || !c.contains(QStringLiteral("rootHere")))
                factsOk = false;
            if (c.value(QStringLiteral("reachesBall")).toBool()) ++reaches;
            if (c.value(QStringLiteral("rootHere")).toBool())    ++roots;
        }
        check(factsOk, "every card says whether it reaches the ball and whether it is a root here");
        std::printf("      %d of %lld patterns reach a ball-flight outcome; %d are roots\n",
                    reaches, static_cast<long long>(ordered.size()), roots);
        check(reaches > 0 && reaches < int(ordered.size()),
              "the ball filter splits this session rather than returning all or nothing");
        check(roots > 0, "…and at least one pattern is a root of the set");
        std::printf("      ranks: %s%s\n",
                    qPrintable(ordered.isEmpty() ? QString()
                                                 : ordered.first().toMap()
                                                       .value(QStringLiteral("rankText")).toString()),
                    sawTie ? " (with at least one tie)" : " (no ties this session)");


        // ── The chain rail, and the honesty devices on it ────────────────────────────
        if (stageAfter == QLatin1String("established")) {
            check(!m->chains().isEmpty(), "Established draws at least one chain rail");
            bool railOk = !m->chains().isEmpty(), sawLink = false;
            int liveNodes = 0, ghostNodes = 0;
            for (const QVariant &cv : m->chains()) {
                const QVariantMap chain = cv.toMap();
                const QVariantList nodes = chain.value(QStringLiteral("nodes")).toList();
                if (nodes.size() < 2) railOk = false;
                if (!chain.value(QStringLiteral("anyLive")).toBool()) railOk = false;
                for (const QVariant &nv : nodes) {
                    const QVariantMap n = nv.toMap();
                    const QString kind = n.value(QStringLiteral("kind")).toString();
                    if (kind == QLatin1String("live")) ++liveNodes;
                    else if (kind == QLatin1String("ghost")) ++ghostNodes;
                    else if (kind != QLatin1String("screenedRoot") && kind != QLatin1String("outcome"))
                        railOk = false;
                    // A node the capture never measured must SAY SO — a ghost drawn without
                    // its mark is a chain claiming continuity it does not have.
                    if (kind != QLatin1String("live")
                        && n.value(QStringLiteral("mark")).toString().isEmpty()) railOk = false;
                    if (n.value(QStringLiteral("statePill")).toString().isEmpty()) railOk = false;
                }
                for (const QVariant &lv : chain.value(QStringLiteral("links")).toList()) {
                    const QVariantMap l = lv.toMap();
                    sawLink = true;
                    // The word, the stroke and the note under it are all decided in C++ —
                    // brief §4.1. A link with no note is a claim with no evidence beside it.
                    if (l.value(QStringLiteral("word")).toString().isEmpty()
                        || l.value(QStringLiteral("stroke")).toString().isEmpty()
                        || l.value(QStringLiteral("note")).toString().isEmpty()) railOk = false;
                    // Only the two tested grades carry an arrowhead.
                    const QString g = l.value(QStringLiteral("grade")).toString();
                    const bool arrow = l.value(QStringLiteral("arrow")).toBool();
                    if (arrow != (g == QLatin1String("movedTogether")
                                  || g == QLatin1String("conditionallyDependent"))) railOk = false;
                }
            }
            check(railOk, "every rail node carries its kind, mark and pill; every link its word, "
                          "stroke and note");
            check(sawLink, "…and the rail actually joins its nodes");
            std::printf("      rail: %d live nodes, %d ghosts across %lld chains\n",
                        liveNodes, ghostNodes, static_cast<long long>(m->chains().size()));
        }

        // ── The driver footer, debounced by pattern-set stability ────────────────────
        const QVariantMap drv = m->driver();
        if (drv.value(QStringLiteral("eligible")).toBool()) {
            check(!drv.value(QStringLiteral("rootName")).toString().isEmpty(),
                  "an eligible driver footer names its root");
            check(drv.value(QStringLiteral("whyText")).toString()
                      .contains(QLatin1String("would explain")),
                  "…and says why, as a count of what it accounts for");
            // §A8.6: the inferred marker is exactly "never assessed this session and not screened" —
            // an assessed root never carries it, an unassessed one always does.
            {
                const QString rootId = drv.value(QStringLiteral("rootId")).toString();
                const auto *own = pinpoint::analysis::ledgerFor(m->ledgerRows(), rootId);
                const bool measured = own && own->assessable >= 1;
                check(drv.value(QStringLiteral("inferred")).toBool() == !measured,
                      "the driver is marked inferred exactly when this session never measured it");
                check(!drv.value(QStringLiteral("inferred")).toBool()
                          || drv.value(QStringLiteral("inferredText")).toString() == QLatin1String("inferred, not measured"),
                      "…and an inferred driver says so in words");
            }
            std::printf("      driver: %s\n",
                        qPrintable(drv.value(QStringLiteral("whyText")).toString()));
        } else if (drv.value(QStringLiteral("final")).toBool()) {
            // CHANGED: a finished session's footer is DEFINITIVE (§B7). The debounce is a
            // live-only device — its argument is that the pattern set may still move, and on a
            // closed session it cannot. "The driver appears once the pattern set has held
            // still for 3 shots" under a finished session is a promise about a shot that will
            // never be taken.
            check(drv.value(QStringLiteral("waitingText")).toString().isEmpty(),
                  "a finished session's footer is never waiting for a shot that will not come");
            check(drv.value(QStringLiteral("finalText")).toString()
                      .startsWith(QLatin1String("No driver")),
                  "…it says there is no driver, in as many words");
        } else {
            check(!drv.value(QStringLiteral("waitingText")).toString().isEmpty(),
                  "an ineligible driver footer says it is waiting, rather than showing nothing");
        }

        // A pattern with no authored edge is reported on its own line, never dropped.
        if (!m->unchained().isEmpty())
            check(!m->unchainedLine().isEmpty(),
                  "an unchained pattern gets its own line rather than being dropped");

        // (5.4a: "re-ingesting a shot id is a no-op" held of the old engine's ingest; the owner keeps one result per
        // swing number by construction — session_diagnostics_test T2, SUP.)

        // The session's end freezes and produces the bookends strip.
        endTheSession(*m);
        check(m->stage() == QLatin1String("closing"), "an ended session reads frozen at Closing");
        check(!m->bookends().isEmpty(), "the closing panel offers session bookends");
        // #17: the closing line, from the model itself — what the counts cover, which shot is this one in
        // words that do not depend on how it is drawn, and why a count is not a percentage, in plain words
        const QVariantMap hi = m->headerInfo();
        const QString closing = hi.value(QStringLiteral("closingLine")).toString();
        const QString noShot  = hi.value(QStringLiteral("closingLineNoShot")).toString();
        check(closing == QLatin1String("Every count covers all 6 shots, and this shot is highlighted wherever it "
                                       "appears. At this number of shots a percentage would look more exact than "
                                       "it is, so each pattern says how many shots it came back on."),
              "the closing line says what the counts cover and which shot is this one");
        const auto plainWords = [](const QString &t) {
            return t.contains(QLatin1String("number of shots")) && !t.contains(QLatin1String("wide tick"))
                   && !t.contains(QLatin1String(" n.")) && !t.contains(QLatin1String(" n "))
                   && t.count(QLatin1String("count")) == 1;
        };
        check(plainWords(closing) && plainWords(noShot),
              "…both forms in plain words: \"number of shots\", no drawing, no \"n\", \"count\" once");
        check(noShot == QLatin1String("Every count covers all 6 shots. At this number of shots a percentage would "
                                      "look more exact than it is, so each pattern says how many shots it came back on.")
                  && !noShot.contains(QLatin1String("this shot")),
              "…and the form for a surface that names no shot (the report appendix with no reference swing) "
              "does not claim one is highlighted");
        const QVariantMap bk = m->bookends().first().toMap();
        check(bk.contains(QStringLiteral("representativeShotId")),
              "…including the most representative shot, not just best and worst");
        check(m->stage() == QLatin1String("closing") && m->shotCount() == kShots,
              "a closed session is frozen: no re-open, and no further shots");

        patternsAtClose = m->patternCount();
        liveSurface = surfaceOf(*m);
        liveLedger  = ledgerBytesOf(stepDir);
        check(!liveLedger.isEmpty(), "diagnostics.json was written into the session folder");
    }

    // ── 2. Persistence round trip ────────────────────────────────────────────────────
    std::printf("\npersistence round trip\n");
    {
        const QString stepDir = stepDirLive;
        SessionDiagnosticsModel *m = openView(stepDir);
        check(m->shotCount() == kShots, "a re-activated session re-reads its rows");
        check(m->stage() == QLatin1String("closing"), "…and remembers that it was closed");
        if (surfaceOf(*m) != liveSurface) printSurfaceDiff(liveSurface, surfaceOf(*m));
        check(surfaceOf(*m) == liveSurface,
              "the surface rebuilt from disk is byte-identical to the live one");
        check(ledgerBytesOf(stepDir) == liveLedger,
              "…and activation left the evidence on disk untouched");
    }

    // (5.4a: §3 "cold back-fill" went with the old engine; its owner-side twin is session_diagnostics_test T4 — a load
    // asks exactly the shots with no result or a stale stamp.)

    // ── 4. Cadence gates surfacing, never ingest ─────────────────────────────────────
    std::printf("\ncadence\n");
    {
        // ONE shot, and a sparse one: no pattern exists yet and there is no previous shot for a
        // clean streak to break, so bandwidth has nothing to surface and every-shot still does.
        // (5.4a) Two live sessions, each its own athlete's (an athlete has one session in progress at a time).
        owner_rig::ViewRig &ra = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_c")));
        owner_rig::ViewRig &rb = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_c_every")));
        pinpoint::Session *sa = ra.startLive();
        pinpoint::Session *sb = rb.startLive();
        check(ra.addLive(sa, fixtureDoc("sparse_noclub"), kStageEpochMs + 1000)
                  && rb.addLive(sb, fixtureDoc("sparse_noclub"), kStageEpochMs + 1000),
              "one sparse swing in each of two sessions");
        const QString aDir = sa && sa->entry() ? sa->entry()->folder : QString();
        const QString bDir = sb && sb->entry() ? sb->entry()->folder : QString();
        SessionDiagnosticsModel *a = ra.viewOf(sa, QStringLiteral("bandwidth"));
        SessionDiagnosticsModel *b = rb.viewOf(sb, QStringLiteral("everyShot"));
        if (!a || !b) return 1;

        check(a->shotCount() == 1 && b->shotCount() == 1, "both modes ingested the shot");
        check(a->quiet(), "bandwidth is quiet when nothing pattern-tier fired");
        check(!b->quiet(), "every-shot always surfaces");
        check(ledgerBytesOf(aDir) == ledgerBytesOf(bDir),
              "the two modes persist byte-identical evidence — cadence gates surfacing only");
        check(a->afterShotDelta().value(QStringLiteral("surfaced")).toBool() == false
                  && b->afterShotDelta().value(QStringLiteral("surfaced")).toBool() == true,
              "the after-shot delta reports which mode surfaced it");
        check(!a->afterShotDelta().value(QStringLiteral("headline")).toString().isEmpty(),
              "…and the delta itself is computed either way, quiet or not");

        // Flipping the mode changes the surface and not a row.
        const QByteArray before = ledgerBytesOf(aDir);
        a->setCadence(QStringLiteral("everyShot"));
        check(!a->quiet(), "switching to every-shot surfaces the same shot");
        check(ledgerBytesOf(aDir) == before, "…and rewrites no evidence");
    }

    // (5.4a: §4b "capture instant, not file mtime" → session_diagnostics_test COH3, the owner's kept row.)

    // ── 4b'. The selection is by ShotRef, else by this session's own folder ──────────
    //
    // The carousel numbers its shots with its own counter; this model numbers them by swing
    // number. A selection passed by id missed and THIS SHOT read nothing, so the panel passes the
    // ShotRef (and the folder it was picked with) and the model resolves it — never by a folder's
    // name alone (E-05).
    std::printf("\nselection by ShotRef and swing folder\n");
    {
        const QString dir = makeSession(tmp, "athlete_sel", "session_sel");
        check(stageShot(dir, 1, "rich_7iron") && stageShot(dir, 2, "sparse_noclub"),
              "a two-swing session on disk");
        SessionDiagnosticsModel *m = openView(dir);
        check(m->shotCount() == 2, "both back-filled");

        m->setSelectedSwingDir(swingDirFor(dir, 2));
        check(m->selectedShotId() == 2, "the folder resolves to the ledger's own id");
        check(!m->shotReadout(m->selectedShotId()).isEmpty(), "…and the shot can be read");

        // A swing folder of the same name elsewhere is NOT this session's (E-05; the basename fallback is gone,
        // refactor step 4-a): another session's swing_0001 must never be presented as this one's shot 1.
        m->setSelectedSwingDir(QStringLiteral("/elsewhere/athlete_sel/session_sel/")
                               + QFileInfo(swingDirFor(dir, 1)).fileName());
        check(m->selectedShotId() == -1, "a folder of the same name in another place selects nothing");
        m->setSelectedSwingDir(QString());

        // The selection by ShotRef (R-APP-4): this session's shot 2 resolves; another session's shot 2 never does.
        const pinpoint::SessionId mine = m->sessionIdentity().id();
        m->setSelectedShot(pinpoint::ShotRef(pinpoint::SessionId(QUuid::createUuid()), 2).toString());
        check(m->selectedShotId() == -1, "another session's shot 2 selects nothing");
        if (!mine.isNull()) {
            m->setSelectedShot(pinpoint::ShotRef(mine, 2).toString());
            check(m->selectedShotId() == 2, "this session's ShotRef resolves to its swing number");
        } else {
            m->setSelectedShot(QString());
            m->setSelectedSwingDir(swingDirFor(dir, 2));
            check(m->selectedShotId() == 2, "with no session id, the exact folder still resolves (J-a4)");
        }
        m->setSelectedShot(QString());

        m->setSelectedSwingDir(QStringLiteral("/nowhere/swing_999"));
        check(m->selectedShotId() == -1, "a swing this ledger does not hold selects nothing");
        m->setSelectedSwingDir(QString());
        check(m->selectedShotId() == -1, "and empty clears the selection");

        // Live (5.4a): the pick can come first — the model holds the live session before its first swing exists, as a live
        // panel does, and the pick resolves when the swing arrives, to its swing number. (The old engine's own cases here —
        // the processor's id against the folder's, and a row filed under the processor's id — went with it: the owner keys
        // every shot by its ShotRef's swing number, ID-SWING-NUMBER, by construction.)
        owner_rig::ViewRig &lr = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_sel_live")));
        pinpoint::Session *ls = lr.startLive();
        SessionDiagnosticsModel *l = lr.viewOf(ls);
        const QString live = ls && ls->entry() ? ls->entry()->folder : QString();
        if (!l || live.isEmpty()) return 1;
        l->setSelectedSwingDir(swingDirFor(live, 1));
        check(l->selectedShotId() == -1, "picked before it is in the ledger: nothing yet");
        check(lr.addLive(ls, fixtureDoc("rich_7iron")) != nullptr, "a live session's first swing on disk");
        check(l->selectedShotId() == 1,
              "the pick resolves when the swing arrives, to the swing folder's number");
    }

    // (5.4a: §4c "regrade after re-analysis", §4c′ "forget a trashed swing" and §4d "batch coalescing" checked the old
    // engine's own ingest. Their owner-side twins: EVT-02's re-fire (outcome_summary_test RE, shot_commands_test C16) and a
    // stale stamp at load (session_diagnostics_test T4); EVT-03 (TRA, diag_stage_panel_test CATCHUP-TRASH); one settle
    // per batch (SUP, T2).)

    // ── 5. Focus contract and declared miss: persisted, and inert on the evidence ────
    std::printf("\nfocus contract and declared miss\n");
    {
        const QString dir = makeSession(tmp, "athlete_d", "session_intent");
        check(stageLayout(dir), "six swings staged");

        SessionDiagnosticsModel *m = openView(dir);
        const QByteArray tiersBefore = tiersOf(*m);
        check(!tiersBefore.isEmpty(), "there are tiers to compare");

        const QString focusId = m->cards().isEmpty()
                                    ? QString()
                                    : m->cards().first().toMap().value(QStringLiteral("id")).toString();
        m->declareFocus(focusId);
        check(m->focusConditionId() == focusId, "the focus contract is recorded");
        check(m->focusFromShot() == kShots,
              "…splitting the session after the shots already struck");
        m->declareMiss(QStringLiteral("slice"));
        check(m->declaredMiss() == QLatin1String("slice"), "the declared miss is recorded");

        check(tiersOf(*m) == tiersBefore,
              "NEITHER DECLARATION MOVES A TIER, A COUNT OR A CORRIDOR");

        // Both survive a round trip.
        SessionDiagnosticsModel *m2 = openView(dir);
        check(m2->focusConditionId() == focusId && m2->focusFromShot() == kShots,
              "the focus contract round-trips through diagnostics.json");
        check(m2->declaredMiss() == QLatin1String("slice"),
              "…and so does the declared miss");
        check(tiersOf(*m2) == tiersBefore, "…still without moving a tier");

        m2->clearFocus();
        check(m2->focusConditionId().isEmpty(), "the focus contract can be withdrawn");
        check(tiersOf(*m2) == tiersBefore, "…which also moves no tier");

        // A focus ADOPTED after the fact (declared on the SessionController at session start,
        // or on another surface's model) carries its own split: the row count now says
        // nothing about when it was declared.
        m2->declareFocusFrom(focusId, 2);
        check(m2->focusConditionId() == focusId && m2->focusFromShot() == 2,
              "an adopted focus keeps the split it was declared with");
        pinpoint::Session *focusSession = owner_rig::rigOfSession(dir).loadedAt(dir);
        const quint64 writesAdopted = focusSession && focusSession->diagnostics() ? focusSession->diagnostics()->counts().writes : 0;
        m2->declareFocusFrom(focusId, 2);
        owner_rig::ViewRig::settle(focusSession ? focusSession->diagnostics() : nullptr);
        check(focusSession && focusSession->diagnostics() && focusSession->diagnostics()->counts().writes == writesAdopted,
              "…and adopting the focus already held writes nothing");
        m2->declareFocusFrom(focusId, kShots + 40);
        check(m2->focusFromShot() == kShots, "a split past the last row is clamped to the rows");
        m2->declareFocusFrom(focusId, -3);
        check(m2->focusFromShot() == 0, "…and one before the first row to the first");
        m2->declareFocusFrom(focusId, 3);
        check(tiersOf(*m2) == tiersBefore, "…none of which moves a tier");

        SessionDiagnosticsModel *m3 = openView(dir);
        check(m3->focusConditionId() == focusId && m3->focusFromShot() == 3,
              "the adopted split round-trips through diagnostics.json");
        m3->declareFocusFrom(QString(), 1);
        check(m3->focusConditionId().isEmpty() && m3->focusFromShot() < 0,
              "adopting an empty focus withdraws it");

        SessionDiagnosticsModel *m4 = openView(dir);
        check(m4->focusConditionId().isEmpty() && m4->focusFromShot() < 0,
              "…and the withdrawal round-trips too");
        m4->declareFocusFrom(focusId, 1);
        m4->clearFocus();
        check(m4->focusConditionId().isEmpty() && m4->focusFromShot() < 0,
              "clearFocus still withdraws an adopted focus");
    }

    // (5.4a: §6 "no fault profile" went with the old engine: no reader of fault_profile.json is left in src/DomainModel,
    // src/App or src/Gui.)

    // ── 7. Review payloads ───────────────────────────────────────────────────────────
    std::printf("\nreview payloads (13a)\n");
    {
        const QString dir = makeSession(tmp, "athlete_g", "session_review");
        check(stageLayout(dir), "six swings staged");
        SessionDiagnosticsModel *m = openView(dir);
        endTheSession(*m);
        m->setReviewing(true);
        m->setSelectedShotId(3);

        check(m->stage() == QLatin1String("closing"), "review holds the final state");
        check(m->headerInfo().value(QStringLiteral("reviewBadge")).toString()
                  == QStringLiteral("REVIEWING · shot 3 of 6"),
              "the header badges the reviewed shot inside the finished ledger (no gap: today's text)");
        check(m->headerInfo().value(QStringLiteral("countLine")).toString()
                  .contains(QLatin1String("counted over all 6 shots")),
              "…and states that the counts are session totals");
        check(m->headerInfo().value(QStringLiteral("reviewFootLine")).toString()
                  == QLatin1String("The panel stays at the finished session: every count covers all 6 shots, and "
                                   "this shot is highlighted wherever it appears. At this number of shots a percentage "
                                   "would look more exact than it is, so each pattern says how many shots it came back on."),
              "…and the review foot line says the same in the same plain words (#17)");

        const QVariantMap ro = m->shotReadout(3);
        check(!ro.isEmpty(), "shotReadout returns a payload for a shot in the ledger");
        check(m->shotReadout(4242).isEmpty(), "…and nothing for one that is not");
        check(ro.value(QStringLiteral("headline")).toString()
                  .contains(QLatin1String("fired on this swing")),
              "the strip headline is one population");
        const QVariantList conds = ro.value(QStringLiteral("conditions")).toList();
        check(!conds.isEmpty(), "the strip lists this session's measurable conditions");

        // ── CHANGED: the headline's denominator is the MEASURABLE SET ────────────────
        // It used to be fired+clean — the conditions this swing answered — while the grid
        // below it drew every condition the session can measure. Two counts of the same thing
        // that do not agree read as a bug in the panel rather than as a distinction, and the
        // measurable set is the honest one because it is what is on screen.
        check(ro.value(QStringLiteral("measurableSetCount")).toInt() == int(conds.size()),
              "the measurable set is the count of what the strip publishes");
        check(ro.value(QStringLiteral("headline")).toString()
                  .contains(QStringLiteral(" of %1 conditions").arg(int(conds.size()))),
              "…and it is the headline's denominator, so headline and grid agree");

        // ── The information order, and the silent tail ───────────────────────────────
        // Fired here, then clean here, then not-readable here but a pattern or a watch this
        // session, then the tail — silent both ways. On a real capture the tail is most of the
        // set, and published in pack order it buries the handful of cells that mean something.
        {
            int phase = 0;              // 0 fired · 1 clean · 2 watched · 3 tail
            bool orderOk = true, tailOk = true;
            int tail = 0;
            for (const QVariant &cv : conds) {
                const QVariantMap c = cv.toMap();
                const QString st = c.value(QStringLiteral("state")).toString();
                const bool isTail = c.value(QStringLiteral("tail")).toBool();
                const int want = isTail ? 3
                               : st == QLatin1String("OUT") ? 0
                               : st == QLatin1String("IN")  ? 1
                                                            : 2;
                if (want < phase) orderOk = false;
                phase = want;
                if (isTail) {
                    ++tail;
                    // The tail is the CONJUNCTION of two silences, and nothing else may be in
                    // it: a condition that fired somewhere this session is what review is for.
                    if (st != QStringLiteral("—")
                        || c.value(QStringLiteral("tierTag")).toString()
                               != QLatin1String("clean all session"))
                        tailOk = false;
                }
            }
            check(orderOk, "the strip is ordered by information: fired, clean, watched, tail");
            check(tailOk, "…and the tail is only what was silent here AND all session");
            check(ro.value(QStringLiteral("tailCount")).toInt() == tail,
                  "the tail is counted for the one line that stands in for it");
            check(tail == 0 || ro.value(QStringLiteral("tailSummary")).toString()
                                   .contains(QLatin1String("clean all session")),
                  "…and that line names both silences rather than just counting them");
        }

        // ── The recorded stage, published beside the displayed one ───────────────────
        // `stage` is frozen at Closing under review and cannot say what the session achieved.
        // The panel's composition turns on that difference: a rail is the arrangement of a
        // session that EARNED a chain, and chains are published for every pattern regardless.
        check(m->headerInfo().contains(QStringLiteral("reachedEstablished")),
              "the header says whether the session ever established");
        check(m->headerInfo().value(QStringLiteral("recordedStage")).toString()
                  != QLatin1String("established")
              || m->headerInfo().value(QStringLiteral("reachedEstablished")).toBool(),
              "…and an Established recorded stage always answers yes");
        std::printf("      recorded stage %s · reachedEstablished %s (displayed %s)\n",
                    qPrintable(m->headerInfo().value(QStringLiteral("recordedStage")).toString()),
                    m->headerInfo().value(QStringLiteral("reachedEstablished")).toBool()
                        ? "true" : "false",
                    qPrintable(m->stage()));

        // ── §B7: the footer is definitive at the close ───────────────────────────────
        {
            const QVariantMap rdrv = m->driver();
            check(rdrv.value(QStringLiteral("final")).toBool(),
                  "a reviewed session's footer is in the finished tense");
            check(rdrv.value(QStringLiteral("waitingText")).toString().isEmpty(),
                  "…and never prints the live debounce's waiting line");
            check(rdrv.value(QStringLiteral("eligible")).toBool()
                      ? !rdrv.value(QStringLiteral("rootName")).toString().isEmpty()
                      : rdrv.value(QStringLiteral("finalText")).toString()
                            .startsWith(QLatin1String("No driver")),
                  "…it either names the driver or says there is not one");
        }

        bool shapeOk = true, minusOk = true, selectedOk = true;
        for (const QVariant &cv : conds) {
            const QVariantMap c = cv.toMap();
            const QString state = c.value(QStringLiteral("state")).toString();
            if (state != QLatin1String("OUT") && state != QLatin1String("IN")
                && state != QStringLiteral("—")) shapeOk = false;
            if (c.value(QStringLiteral("valueText")).toString().isEmpty()) shapeOk = false;
            // Never a blank in the corridor slot — a not-assessable row prints THE REASON there.
            if (c.value(QStringLiteral("corridorText")).toString().isEmpty()) shapeOk = false;
            if (c.value(QStringLiteral("tierTag")).toString().isEmpty()) shapeOk = false;
            if (state == QStringLiteral("—")
                && c.value(QStringLiteral("valueText")).toString() != QLatin1String("not measurable"))
                shapeOk = false;
            // A true minus (U+2212), never a hyphen, wherever a number is negative.
            const QString v = c.value(QStringLiteral("valueText")).toString();
            if (v.contains(QLatin1Char('-'))) minusOk = false;
            const QVariantList ticks = c.value(QStringLiteral("ticks")).toList();
            if (ticks.size() != kShots) shapeOk = false;
            if (!ticks.isEmpty() && !ticks.at(2).toMap().value(QStringLiteral("selected")).toBool())
                selectedOk = false;
            if (!c.contains(QStringLiteral("firingsAfterText"))) shapeOk = false;
        }
        check(shapeOk, "every row carries state, value, corridor-or-reason, tier and a tick run");
        check(minusOk, "negative values use a true minus, matching the corridor text");
        check(selectedOk, "the selected shot's tick is marked in every run");

        // ── C17: the parts beside the strings ARE the strings ───────────────────────────
        // valueNumber + valueUnit, corridorFigures and recurrenceFired/Of are what the registers set
        // instead of parsing valueText, corridorText and recurrence back; recomposed by the same
        // rules (figure_format.h withUnit, spreadCorridorWords' three forms, recurrenceText), every
        // one must give back its string exactly, on the readout's rows, the cards and Watching.
        {
            namespace F = pinpoint::figures;
            const auto corridorOf = [](const QVariantMap &p) {
                const auto e = [&](const char *k) { return p.value(QLatin1String(k)).toString(); };
                const QString form = e("form"), unit = e("unit");
                if (form == QLatin1String("ceiling"))
                    return F::withUnit(QStringLiteral("pass up to %1 · fault above %2").arg(e("passHi"), e("faultHi")), unit);
                if (form == QLatin1String("floor"))
                    return F::withUnit(QStringLiteral("pass from %1 up · fault below %2").arg(e("passLo"), e("faultLo")), unit);
                return F::withUnit(QStringLiteral("pass %1 to %2 · fault outside %3 to %4")
                                       .arg(e("passLo"), e("passHi"), e("faultLo"), e("faultHi")), unit);
            };
            int valued = 0, unvalued = 0, corridors = 0, counts = 0;
            bool valueOk = true, corridorOk = true, countOk = true, everyRowOk = true;
            const auto checkRow = [&](const QVariantMap &c, bool needsValue) {
                if (needsValue && (!c.contains(QStringLiteral("valueNumber")) || !c.contains(QStringLiteral("corridorFigures"))))
                    everyRowOk = false;
                if (c.contains(QStringLiteral("valueNumber"))) {
                    const QString num = c.value(QStringLiteral("valueNumber")).toString();
                    const QString unit = c.value(QStringLiteral("valueUnit")).toString();
                    const QString vt = c.value(QStringLiteral("valueText")).toString();
                    if (num == QLatin1String("-")) {
                        ++unvalued;
                        if (!unit.isEmpty()) valueOk = false;     // nothing read carries no unit
                    } else {
                        ++valued;
                        if (F::withUnit(num, unit) != vt) valueOk = false;
                    }
                }
                const QVariantMap p = c.value(QStringLiteral("corridorFigures")).toMap();
                if (!p.isEmpty()) {
                    ++corridors;
                    if (corridorOf(p) != c.value(QStringLiteral("corridorText")).toString()) corridorOk = false;
                }
                if (c.contains(QStringLiteral("recurrenceFired"))) {
                    ++counts;
                    if (recurrenceText(c.value(QStringLiteral("recurrenceFired")).toInt(), c.value(QStringLiteral("recurrenceOf")).toInt())
                        != c.value(QStringLiteral("recurrence")).toString())
                        countOk = false;
                }
            };
            for (const QVariant &cv : conds) checkRow(cv.toMap(), true);
            for (const QVariant &cv : m->cards()) checkRow(cv.toMap(), true);
            for (const QVariant &cv : m->watching()) checkRow(cv.toMap(), false);
            std::printf("      parts: %d figures, %d unread, %d corridors, %d recurrence counts\n",
                        valued, unvalued, corridors, counts);
            check(everyRowOk, "C17: every readout row and card publishes its value's parts and its corridor's");
            check(valued > 0 && valueOk, "…valueNumber joined to valueUnit is valueText; nothing read is \"-\" with no unit");
            check(corridorOk, "…corridorFigures in spreadCorridorWords' form is corridorText");
            check(counts > 0 && countOk, "…recurrenceFired of recurrenceOf is the recurrence line");
        }

        // The sparse capture is the one that has to explain itself: conditions the session
        // measured elsewhere and could not measure HERE. The corridor slot then carries the
        // REASON, and a blank there would read as a bug rather than as "we did not look".
        const QVariantList sparse = m->shotReadout(kShots)
                                        .value(QStringLiteral("conditions")).toList();
        int na = 0;
        bool reasonsOk = true;
        for (const QVariant &cv : sparse) {
            const QVariantMap c = cv.toMap();
            if (c.value(QStringLiteral("state")).toString() != QStringLiteral("—")) continue;
            ++na;
            if (c.value(QStringLiteral("valueText")).toString() != QLatin1String("not measurable")
                || c.value(QStringLiteral("reason")).toString().isEmpty())
                reasonsOk = false;
        }
        std::printf("      the sparse shot leaves %d of %lld conditions not assessable\n",
                    na, static_cast<long long>(sparse.size()));
        check(na > 0, "the sparse capture leaves genuinely not-assessable rows");
        check(reasonsOk, "…and every one of them prints WHY, never a blank");
        // …and no meter over any of them. A cell the capture could not answer drawn at step 0
        // would say "dead centre of the corridor" about a measure nobody read.
        bool naMeterOk = true;
        for (const QVariant &cv : sparse) {
            const QVariantMap c = cv.toMap();
            if (c.value(QStringLiteral("state")).toString() != QStringLiteral("—")) continue;
            if (c.value(QStringLiteral("strengthKnown")).toBool()) naMeterOk = false;
        }
        check(naMeterOk, "…and not one of them carries a strength for the meter to draw");
        // …and the converse, which is what says the meter appears at all on a real capture:
        // a corridor that came out of detection with no shape recorded would publish nothing
        // anywhere, and every assertion above would still pass over an empty panel.
        int measured = 0;
        for (const QVariant &cv : conds)
            if (cv.toMap().value(QStringLiteral("strengthKnown")).toBool()) ++measured;
        std::printf("      %d of %lld cells carry a strength the meter can draw\n",
                    measured, static_cast<long long>(conds.size()));
        check(measured > 0, "a real capture's graded rows do carry one");
        check(m->shotReadout(kShots).value(QStringLiteral("note")).toString()
                  .contains(QLatin1String("not assessable on this capture")),
              "…and the strip says how many, in words");

        const QVariantList pips = m->pipsFor(3);
        check(pips.size() == conds.size(),
              "the carousel pip row is the same population as the strip");
        bool pipsOk = !pips.isEmpty();
        for (const QVariant &pv : pips) {
            const QString s = pv.toMap().value(QStringLiteral("state")).toString();
            if (s != QLatin1String("fired") && s != QLatin1String("clean")
                && s != QLatin1String("notAssessable")) pipsOk = false;
        }
        check(pipsOk, "…and every pip is one of the three states");
        check(m->firedCountFor(3) >= 0 && m->pipsFor(4242).isEmpty(),
              "the fired count is offered per shot, and an unknown shot has no pips");
    }

    // ── 8. The condition detail (user-requested drill-in) ────────────────────────────
    //
    // THE CLAIM UNDER TEST IS THAT IT IS A READ. conditionDetail() answers a question about a
    // condition and must not be able to change the panel, the ledger or the file — a drill-in
    // that quietly re-ranked a card or re-wrote diagnostics.json because somebody LOOKED at a
    // condition would be the same class of defect as a cadence check in the ingest path.
    //
    // The rest is honesty: a headline that names a driver when there is one, says which cause is
    // strongest when there is not, offers the screen when nothing is measurable, and says there
    // is nothing when there is nothing. On a six-shot camera capture the last two are the common
    // cases, which is exactly why they are asserted rather than the happy path alone.
    std::printf("\ncondition detail\n");
    {
        // (5.4a) A live session, so the page is read live first and then in the ended session under review.
        owner_rig::ViewRig &detailRig = owner_rig::rigFor(QDir(tmp.path()).filePath(QStringLiteral("athlete_h")));
        pinpoint::Session *detailSession = detailRig.startLive();
        bool stagedLive = detailSession != nullptr;
        for (int i = 0; i < kShots && stagedLive; ++i)
            stagedLive = detailRig.addLive(detailSession, fixtureDoc(kLayout[i]), kStageEpochMs + qint64(i + 1) * 1000) != nullptr;
        check(stagedLive, "six swings staged");
        const QString dir = detailSession && detailSession->entry() ? detailSession->entry()->folder : QString();
        SessionDiagnosticsModel *m = detailRig.viewOf(detailSession);
        if (!m) return 1;

        check(!m->cards().isEmpty(), "there is a pattern to drill into");
        const QString id = m->cards().first().toMap().value(QStringLiteral("id")).toString();

        const QVariantMap d = m->conditionDetail(id);
        check(!d.isEmpty(), "conditionDetail returns a payload for a condition the pack authors");
        check(m->conditionDetail(QStringLiteral("no_such_condition")).isEmpty(),
              "…and nothing for one it does not");

        // ── the header is the panel's own card, for this condition ───────────────────
        const QVariantMap header = d.value(QStringLiteral("header")).toMap();
        check(header.value(QStringLiteral("id")).toString() == id, "the header names the condition");
        check(!header.value(QStringLiteral("name")).toString().isEmpty(), "…by name");
        check(header.value(QStringLiteral("recurrence")).toString()
                  .endsWith(QLatin1String("measurable shots")),
              "…with the SAME recurrence wording the card carries");
        check(header.value(QStringLiteral("ticks")).toList().size() == kShots,
              "…and one tick per shot, never a gap");
        check(!header.value(QStringLiteral("statePill")).toString().isEmpty(),
              "…and a state pill rather than a blank");
        {
            // The card map is shared with buildCards(), and that is the point: the same
            // condition drawn on the panel and on its own page must not be able to differ.
            QVariantMap panelCard;
            for (const QVariant &cv : m->cards())
                if (cv.toMap().value(QStringLiteral("id")).toString() == id) panelCard = cv.toMap();
            check(!panelCard.isEmpty(), "the same condition has a card on the panel");
            check(panelCard.value(QStringLiteral("recurrence"))
                      == header.value(QStringLiteral("recurrence"))
                  && panelCard.value(QStringLiteral("directionText"))
                         == header.value(QStringLiteral("directionText"))
                  && panelCard.value(QStringLiteral("ticks"))
                         == header.value(QStringLiteral("ticks")),
                  "THE PAGE AND THE PANEL CANNOT WORD THE SAME CONDITION DIFFERENTLY");
        }

        // ── the rails: the chain rail's own node and link vocabulary ─────────────────
        const QVariantList causes  = d.value(QStringLiteral("causes")).toList();
        const QVariantList effects = d.value(QStringLiteral("effects")).toList();
        std::printf("      %s: %lld cause paths, %lld effect paths\n",
                    qPrintable(id), static_cast<long long>(causes.size()),
                    static_cast<long long>(effects.size()));
        check(!causes.isEmpty() || !effects.isEmpty(),
              "a pattern-tier condition has an authored ancestry, a descent, or both");

        bool railsOk = true, primaryOk = true, orderedOk = true;
        int primaries = 0, lastLive = 1 << 30;
        const QVariantList sides[2] = { causes, effects };
        const bool driverLeads = !d.value(QStringLiteral("causeDriverId")).toString().isEmpty();
        for (const QVariantList &side : sides) {
            primaries = 0;
            lastLive  = 1 << 30;
            for (int i = 0; i < side.size(); ++i) {
                const QVariantMap rail = side.at(i).toMap();
                const QVariantList nodes = rail.value(QStringLiteral("nodes")).toList();
                if (nodes.size() < 2) railsOk = false;
                if (rail.value(QStringLiteral("primary")).toBool()) {
                    ++primaries;
                    // The primary is the FIRST, because the list is published in the order the
                    // panel draws it — most-evidenced first, railBefore()'s rule.
                    if (i != 0) primaryOk = false;
                }
                // Most-evidenced first: the live count never rises as the list goes on. The one
                // exception is a named driver's path, which leads the causes whatever its rank.
                const int live = rail.value(QStringLiteral("liveCount")).toInt();
                if (!(i == 0 && driverLeads && &side == &sides[0])) {
                    if (live > lastLive) orderedOk = false;
                    lastLive = live;
                }

                for (const QVariant &nv : nodes) {
                    const QVariantMap n = nv.toMap();
                    const QString kind = n.value(QStringLiteral("kind")).toString();
                    // FIVE KINDS, and `watched` is the one this list was missing: a condition
                    // the capture measured that has not reached the pattern gate. It was added
                    // with the kind itself and this assertion never saw one until the card order
                    // changed which condition the detail opens on — a reminder that a list of
                    // accepted values is only as good as the fixture that walks past it.
                    if (kind != QLatin1String("live") && kind != QLatin1String("watched")
                        && kind != QLatin1String("ghost")
                        && kind != QLatin1String("screenedRoot") && kind != QLatin1String("outcome"))
                        railsOk = false;
                    // Every honesty device the rail carries, carried here: a node the capture
                    // never measured SAYS SO, and every node has a pill rather than a blank.
                    // A watched node says so too — "measured · not yet a pattern" — which is why
                    // it is held to the same rule as the kinds that carry no reading.
                    if (kind != QLatin1String("live")
                        && n.value(QStringLiteral("mark")).toString().isEmpty()) railsOk = false;
                    if (n.value(QStringLiteral("statePill")).toString().isEmpty()) railsOk = false;
                }
                for (const QVariant &lv : rail.value(QStringLiteral("links")).toList()) {
                    const QVariantMap l = lv.toMap();
                    if (l.value(QStringLiteral("word")).toString().isEmpty()
                        || l.value(QStringLiteral("stroke")).toString().isEmpty()
                        || l.value(QStringLiteral("note")).toString().isEmpty()) railsOk = false;
                    const QString g = l.value(QStringLiteral("grade")).toString();
                    if (l.value(QStringLiteral("arrow")).toBool()
                        != (g == QLatin1String("movedTogether")
                            || g == QLatin1String("conditionallyDependent"))) railsOk = false;
                }
            }
            if (!side.isEmpty() && primaries != 1) primaryOk = false;
        }
        check(railsOk, "every detail node carries its kind, mark and pill; every link its word, "
                       "stroke and note — the rail's vocabulary, unchanged");
        check(primaryOk, "exactly one path per side is the primary, and it is the first");
        check(orderedOk, "…and the paths are published most-evidenced first");

        // ── the two headlines ────────────────────────────────────────────────────────
        const QString causeLine   = d.value(QStringLiteral("causeHeadline")).toString();
        const QString outcomeLine = d.value(QStringLiteral("outcomeHeadline")).toString();
        std::printf("      cause:   %s\n", qPrintable(causeLine));
        std::printf("      outcome: %s\n", qPrintable(outcomeLine));
        check(!causeLine.isEmpty() && !outcomeLine.isEmpty(),
              "both headlines are always said, never left blank");
        check(causeLine.startsWith(QLatin1String("Likely driver:"))
                  || causeLine.startsWith(QLatin1String("Strongest authored cause this session:"))
                  || causeLine.contains(QLatin1String("would anchor this chain"))
                  || causeLine == QLatin1String("No cause the capture can see today."),
              "…and the cause headline is one of the four honest answers");
        check(outcomeLine.startsWith(QLatin1String("Most likely outcome:"))
                  || outcomeLine.startsWith(QLatin1String("No authored outcome"))
                  || outcomeLine.startsWith(QLatin1String("This is the outcome")),
              "…and the outcome headline is one of the three");
        // NO PROBABILITY LANGUAGE, EVER. The only number either sentence may carry is a count,
        // and "likely" is the ordering's claim rather than an estimate — brief §5.1's rule
        // applied to the one place on this panel where a model output is closest to a forecast.
        check(!outcomeLine.contains(QLatin1String("%"))
                  && !outcomeLine.contains(QLatin1String("chance"))
                  && !outcomeLine.contains(QLatin1String("probab")),
              "…and neither invents a probability");
        // The LM-anchored form is a count over shots, and it says which shots.
        if (outcomeLine.startsWith(QLatin1String("Most likely outcome:")))
            check(outcomeLine.contains(QLatin1String("measurable shots"))
                      || outcomeLine.contains(QLatin1String("not measurable with this capture")),
                  "…an anchored outcome quotes its count; an unanchored one says it has none");

        // ── the named driver is on a drawn path (issue #15) ──────────────────────────
        // The headline and the paths used to be ranked separately and the paths capped, so a page
        // could open "Likely driver: Across the line at the top" over eight paths that never
        // touched it. Swept over every condition the session holds, ancestry included, because
        // the defect lives on whichever page the cap happens to bite.
        {
            QSet<QString> ids;
            for (const QVariant &cv : m->cards())
                ids.insert(cv.toMap().value(QStringLiteral("id")).toString());
            for (const auto &row : m->ledgerRows()) ids.insert(row.id);
            int named = 0;
            bool onPath = true, wordedOk = true;
            for (const QString &cid : ids) {
                const QVariantMap dd = m->conditionDetail(cid);
                const QString line   = dd.value(QStringLiteral("causeHeadline")).toString();
                const QString driver = dd.value(QStringLiteral("causeDriverId")).toString();
                if (line.contains(QLatin1String("of your pattern."))
                    || line.contains(QLatin1String(" 1 of your"))) wordedOk = false;
                if (line.startsWith(QLatin1String("Likely driver:")) != !driver.isEmpty())
                    onPath = false;
                if (driver.isEmpty()) continue;
                ++named;
                const QVariantList cs = dd.value(QStringLiteral("causes")).toList();
                const QVariantMap first = cs.isEmpty() ? QVariantMap() : cs.first().toMap();
                bool has = false;
                for (const QVariant &nv : first.value(QStringLiteral("nodes")).toList())
                    if (nv.toMap().value(QStringLiteral("id")).toString() == driver) has = true;
                if (!has || !first.value(QStringLiteral("primary")).toBool()
                    || cs.size() > 8) {
                    onPath = false;
                    std::printf("      ✗ %s: driver %s not on the first, primary path\n",
                                qPrintable(cid), qPrintable(driver));
                }
            }
            std::printf("      %d of %lld condition pages name a likely driver\n", named,
                        static_cast<long long>(ids.size()));
            check(onPath, "a named likely driver is always on a drawn path: the first, the primary, "
                          "within the cap");
            check(wordedOk, "…and its coverage reads \"one of your patterns\", never \"1 of your "
                            "pattern\"");
        }

        // ── determinism ──────────────────────────────────────────────────────────────
        // The walk chooses branches by grade, then authored strength, then id, exactly as the
        // rail does. A page that reshuffled between two calls over one ledger would be a page
        // nobody could quote back.
        check(canon(d) == canon(m->conditionDetail(id)),
              "the same condition over the same ledger yields a byte-identical page");

        // ── the detail is a PURE READ ────────────────────────────────────────────────
        const QByteArray surfaceBefore = surfaceOf(*m);
        const QByteArray tiersBefore   = tiersOf(*m);
        const QByteArray ledgerBefore  = ledgerBytesOf(dir);
        const QString    stageBefore   = m->stage();

        for (const QVariant &cv : m->cards())
            m->conditionDetail(cv.toMap().value(QStringLiteral("id")).toString());
        m->openDetail(id);
        check(m->detailConditionId() == id, "openDetail publishes which condition is open");
        check(!m->detail().isEmpty(), "…and the page with it");
        m->openDetail(QStringLiteral("no_such_condition"));
        check(m->detailConditionId() == id,
              "…and declines a condition the pack does not author, silently");

        check(surfaceOf(*m) == surfaceBefore, "OPENING A DETAIL MOVES NO ZONE OF THE PANEL");
        check(tiersOf(*m) == tiersBefore,     "…no tier, no count, no corridor");
        check(ledgerBytesOf(dir) == ledgerBefore, "…and writes nothing to disk");
        check(m->stage() == stageBefore, "…and cannot move the stage ratchet");

        m->closeDetail();
        check(m->detailConditionId().isEmpty() && m->detail().isEmpty(),
              "closeDetail puts the page away");
        check(surfaceOf(*m) == surfaceBefore, "…and closing moves nothing either");

        // ── live and review are the same page ────────────────────────────────────────
        // The detail takes no cadence decision and holds no tense of its own; the only thing
        // review changes is WHICH tick is the wide one, which is ticksFor()'s job and is shared.
        m->openDetail(id);
        const QVariantMap liveDetail = m->detail();
        m->setCadence(QStringLiteral("bandwidth"));
        check(canon(m->detail()) == canon(liveDetail), "cadence cannot reach the page");
        m->setCadence(QStringLiteral("everyShot"));
        endTheSession(*m);          // a re-pointing puts the page away (activateSession), so it is opened again
        m->openDetail(id);
        m->setReviewing(true);
        m->setSelectedShotId(3);
        const QVariantMap reviewDetail = m->detail();
        check(!reviewDetail.isEmpty(), "the page reads in the ended session, under review");
        {
            // The one honest difference: the reviewed shot is highlighted, here as everywhere.
            const QVariantList ticks =
                reviewDetail.value(QStringLiteral("header")).toMap()
                            .value(QStringLiteral("ticks")).toList();
            check(ticks.size() == kShots, "…with its run intact");
            check(!ticks.isEmpty()
                      && ticks.at(2).toMap().value(QStringLiteral("selected")).toBool(),
                  "…and the reviewed shot marked in it, reusing ticksFor()");
            const QVariantList liveTicks =
                liveDetail.value(QStringLiteral("header")).toMap()
                          .value(QStringLiteral("ticks")).toList();
            bool anySelectedLive = false;
            for (const QVariant &tv : liveTicks)
                if (tv.toMap().value(QStringLiteral("selected")).toBool()) anySelectedLive = true;
            check(!anySelectedLive, "…and a LIVE page selects no tick, because nothing is picked");
        }
    }

    // ── 9. Honest when the capture can see nothing ───────────────────────────────────
    std::printf("\ncondition detail on a sparse capture\n");
    {
        // ONE sparse swing: nothing reaches pattern tier, explain() has ranked nothing, and most
        // of the pack is unmeasurable. This is the state the wording has to survive — the panel's
        // whole discipline is that an absence is said out loud rather than filled in.
        const QString dir = makeSession(tmp, "athlete_i", "session_sparse");
        check(stageShot(dir, 1, "sparse_noclub"), "one sparse swing");
        SessionDiagnosticsModel *m = openView(dir);

        // A condition the pack authors and this capture said nothing about. missCandidates() is
        // the pack's own outcome layer, so its first entry is an authored condition by
        // construction — and an outcome is the interesting case, because its page has no
        // downstream at all.
        const QVariantList outcomes = m->missCandidates();
        check(!outcomes.isEmpty(), "the pack authors outcomes to drill into");
        const QString outcomeId = outcomes.first().toMap().value(QStringLiteral("id")).toString();

        const QVariantMap d = m->conditionDetail(outcomeId);
        check(!d.isEmpty(), "a condition with no ledger still has a page");
        const QVariantMap header = d.value(QStringLiteral("header")).toMap();
        check(header.value(QStringLiteral("valueText")).toString()
                  == QLatin1String("not measurable"),
              "…whose card says it is not measurable rather than blanking");
        check(header.value(QStringLiteral("statePill")).toString()
                  == QLatin1String("NOT MEASURED"),
              "…in the pill as well");
        check(!header.value(QStringLiteral("mark")).toString().isEmpty(),
              "…and carries the honesty mark for what KIND of node it is");

        const QString causeLine   = d.value(QStringLiteral("causeHeadline")).toString();
        const QString outcomeLine = d.value(QStringLiteral("outcomeHeadline")).toString();
        std::printf("      cause:   %s\n", qPrintable(causeLine));
        std::printf("      outcome: %s\n", qPrintable(outcomeLine));
        // NOT "Likely driver": explain() ranked nothing over an empty pattern set, and a page
        // that named one anyway would be inventing the model's one conclusion.
        check(!causeLine.startsWith(QLatin1String("Likely driver:")),
              "with no pattern set there is no ranked driver to name");
        check(causeLine.contains(QLatin1String("would anchor this chain"))
                  || causeLine == QLatin1String("No cause the capture can see today.")
                  || causeLine.startsWith(QLatin1String("Strongest authored cause this session:")),
              "…so the page offers the screen, or says there is nothing to see");
        check(!outcomeLine.isEmpty(), "and the outcome line is still said");
        check(!outcomeLine.contains(QLatin1String("of 0 measurable shots")),
              "…never as a count over a population of nothing");

        check(canon(d) == canon(m->conditionDetail(outcomeId)),
              "…and it is deterministic on a sparse capture too");
    }

    {
        // ── Data-integrity exclusion ─────────────────────────────────────────────────
        // A shot whose recording is known broken (captureIntegrity failed: frames lost
        // during capture) is ingested and drawn — but every row is NotAssessable with the
        // capture reason, and the ledger's tiers are byte-identical to a session that
        // never had the shot at all. The 2026-08-18 s3 case: the stall was invisible and
        // the fabricated post-impact milestones counted like any other shot's.
        std::printf("\n-- data-integrity exclusion (captureIntegrity) --\n");
        const QString withDir = makeSession(tmp, "athlete_j", "session_with_hole");
        const QString cleanDir = makeSession(tmp, "athlete_j", "session_clean");
        check(stageShot(withDir, 1, "rich_7iron") && stageShot(withDir, 2, "rich_7iron")
                  && stageShot(withDir, 3, "rich_7iron"),
              "three rich swings staged");
        check(injectCaptureHole(withDir, 2), "shot 2's recording marked broken");
        check(stageShot(cleanDir, 1, "rich_7iron") && stageShot(cleanDir, 3, "rich_7iron"),
              "the same session without shot 2");

        SessionDiagnosticsModel *mw = openView(withDir);
        check(mw->shotCount() == 3, "the broken shot is still ingested (drawn, not hidden)");

        const QVariantList rows = mw->shotReadout(2).value(QStringLiteral("conditions")).toList();
        check(!rows.isEmpty(), "…and has a readout");
        bool allWithheld = true, reasonSaid = true;
        for (const QVariant &cv : rows) {
            const QVariantMap c = cv.toMap();
            if (c.value(QStringLiteral("stateKind")).toString() != QLatin1String("notAssessable"))
                allWithheld = false;
            if (!c.value(QStringLiteral("corridorText")).toString()
                     .contains(QLatin1String("frames were lost during capture")))
                reasonSaid = false;
        }
        check(allWithheld, "every row on the broken shot is withheld");
        check(reasonSaid,  "…and each says why, in the corridor slot");
        check(mw->firedCountFor(2) == 0, "it fires nothing");

        SessionDiagnosticsModel *mc = openView(cleanDir);
        check(tiersOf(*mw) == tiersOf(*mc),
              "shot 1's tier ledger is byte-identical with and without the broken shot");
        check(mw->shotReadout(1) != mw->shotReadout(2), "the clean shot is not withheld");

        // The verdict rides the ledger's persistence.
        SessionDiagnosticsModel *mr = openView(withDir);
        const QVariantList again = mr->shotReadout(2).value(QStringLiteral("conditions")).toList();
        bool stillWithheld = !again.isEmpty();
        for (const QVariant &cv : again)
            if (cv.toMap().value(QStringLiteral("stateKind")).toString() != QLatin1String("notAssessable"))
                stillWithheld = false;
        check(stillWithheld, "…and the exclusion survives a reload from the persisted ledger");
    }

    // ── How far, not only whether (session_spread.h, spreadOf, historyOf) ────────────
    //
    // The tick run says WHETHER; the strip and the value run say HOW FAR. What is asserted is the
    // arithmetic the QML is handed and must not redo: the band edges for each corridor shape, the
    // open side painted as not-graded rather than good, the dots being exactly the assessable
    // shots, the trailing median, the clipping rule, and the across-sessions read being
    // read-only. The ledger here is WRITTEN rather than detected, so every number is known.
    std::printf("\nhow far: the corridor strip, the value run, across sessions\n");
    {
        const GradePolicy std3{};   // standard: 1 / 2 / 3

        // The three shapes, reconstructed from a stored row (no norm) — the fallback path.
        ConditionRow two;
        two.corridorLo = 10.0; two.corridorHi = 20.0; two.corridorShape = CorridorShape::TwoSided;
        const SpreadCorridor c2 = spreadCorridorFromRow(two, std3);
        check(c2.known && std::fabs(c2.mu - 15.0) < 1e-9 && std::fabs(c2.sigmaLo - 5.0) < 1e-9,
              "two-sided: mu is the middle of the stored Ideal band, σ its half-width");
        check(std::fabs(c2.signalLo - 5.0) < 1e-9 && std::fabs(c2.signalHi - 25.0) < 1e-9
                  && std::fabs(c2.faultLo - 0.0) < 1e-9 && std::fabs(c2.faultHi - 30.0) < 1e-9,
              "…the signal fires at 2σ and the fault line sits at 3σ, on both sides");
        {
            const SpreadAxis a = spreadAxisFor(c2, { 15.0 });
            const std::vector<SpreadBand> b = spreadBands(c2, a);
            QStringList g;
            for (const SpreadBand &x : b) g << x.grade;
            check(g.join(QLatin1Char(',')) == QLatin1String("action,watch,good,ideal,good,watch,action"),
                  "…bands left to right: action watch good IDEAL good watch action (one Ideal, not two)");
            check(a.lo < 0.0 && a.hi > 30.0, "…and the axis reaches past both fault lines");
        }

        ConditionRow floorRow;
        floorRow.corridorLo = 1.4; floorRow.corridorHi = 1.5; floorRow.corridorShape = CorridorShape::Floor;
        const SpreadCorridor cf = spreadCorridorFromRow(floorRow, std3);
        check(cf.known && cf.highOpen && std::fabs(cf.mu - 1.5) < 1e-9
                  && std::fabs(cf.faultLo - 1.2) < 1e-9 && std::fabs(cf.faultHi - 1.5) < 1e-9,
              "floor: mu is the stored HIGH edge, the fault line is below it, the high side is open");
        {
            const SpreadAxis a = spreadAxisFor(cf, { 1.45 });
            QStringList g;
            for (const SpreadBand &x : spreadBands(cf, a)) g << x.grade;
            check(g.join(QLatin1Char(',')) == QLatin1String("action,watch,good,ideal,open"),
                  "…the open side is drawn as not graded, never as good");
        }

        // A norm with an explicit monitor band inside the Good edge: Watch is capped, the bands
        // still nest and nothing is drawn over anything else.
        Norm n;
        n.mu = 0.0; n.sigmaLo = n.sigmaHi = 10.0; n.monitorHi = 15.0;
        const SpreadCorridor cm = spreadCorridorFromNorm(n, Shape::Ceiling, std3);
        check(cm.known && cm.lowOpen && std::fabs(cm.faultHi - 15.0) < 1e-9
                  && std::fabs(cm.signalHi - 15.0) < 1e-9 && std::fabs(cm.idealHi - 10.0) < 1e-9,
              "a monitor bound at 1.5σ is the fault line, and the signal edge never passes it");

        // The trailing median: half the window before the first point, NaN shots skipped.
        const double NaN = std::numeric_limits<double>::quiet_NaN();
        const std::vector<double> run{ 12, 14, 3, 2, NaN, 9, 30, 11, 13, 200 };
        const std::vector<double> med = trailingMedians(run, 5);
        check(!std::isfinite(med[0]) && !std::isfinite(med[1]) && std::fabs(med[2] - 12.0) < 1e-9
                  && std::fabs(med[3] - 7.5) < 1e-9 && !std::isfinite(med[4])
                  && std::fabs(med[9] - 13.0) < 1e-9,
              "the rolling median is trailing over the last 5 assessable shots, from the 3rd one");

        // The clipping rule: three spreads past the quartiles.
        ConditionRow ceilRow;
        ceilRow.corridorLo = 0.0; ceilRow.corridorHi = 7.0 / 3.0; ceilRow.corridorShape = CorridorShape::Ceiling;
        const SpreadCorridor cc = spreadCorridorFromRow(ceilRow, std3);
        const SpreadAxis ax = spreadAxisFor(cc, { 12, 14, 3, 2, 9, 30, 11, 13, 200 });
        int clipped = 0;
        ax.fraction(200.0, &clipped);
        check(clipped == 1 && ax.hi < 30.0 && ax.hi > 14.0,
              "an outlier past the fence is pinned to the edge, not allowed to set the scale");
        ax.fraction(13.0, &clipped);
        check(clipped == 0, "…while an ordinary bad shot stays on the axis");

        // The open side reaches only as far as the shots on it — padding, not a fixed stretch.
        {
            const SpreadAxis none = spreadAxisFor(cc, { 3, 5, 9 });
            check(none.lo < cc.mu && none.lo >= cc.mu - 0.05 * (none.hi - none.lo),
                  "no shot below the aspiration point: the open side is the padding alone");
            const SpreadAxis some = spreadAxisFor(cc, { -2, 3, 5, 9 });
            check(some.lo < -2.0, "…a shot below it still gets its room");
        }

        // The corridor in words: the PASS band and the FAULT line the strip draws — never the
        // stored Ideal band ("pass 0.0 to 4.3" was mu to mu + σ, an edge nothing fires at).
        const QString hr = QStringLiteral("% hand rise");
        std::printf("      words: \"%s\" | \"%s\" | \"%s\"\n",
                    qPrintable(spreadCorridorWords(cc, hr)),
                    qPrintable(spreadCorridorWords(c2, QStringLiteral("mm"))),
                    qPrintable(spreadCorridorWords(cf, QString())));
        check(spreadCorridorWords(cc, hr) == QStringLiteral("pass up to 4.7 · fault above 7% hand rise"),
              "ceiling: \"pass up to <signal> · fault above <fault>\", trailing zeros dropped");
        check(spreadCorridorWords(c2, QStringLiteral("mm")) == QStringLiteral("pass 5 to 25 · fault outside 0 to 30\u00A0mm"),
              "two-sided: both pass edges and both fault lines");
        check(spreadCorridorWords(cf, QString()) == QStringLiteral("pass from 1.3 up · fault below 1.2"),
              "floor: the mirror, never assuming high is bad");
        // #16: a condition on ONE TAIL of that two-sided band states its own edge only, and the
        // other end opens — that end is its mirror condition's.
        {
            const SpreadCorridor hi = spreadCorridorOnSide(c2, FiringSide::High);
            const SpreadCorridor lo = spreadCorridorOnSide(c2, FiringSide::Low);
            check(spreadCorridorWords(hi, QStringLiteral("mm")) == QStringLiteral("pass up to 25 · fault above 30\u00A0mm"),
                  "#16: fires high only — \"pass up to 25 · fault above 30 mm\", no low fault line");
            check(spreadCorridorWords(lo, QStringLiteral("mm")) == QStringLiteral("pass from 5 up · fault below 0\u00A0mm"),
                  "#16: fires low only — \"pass from 5 up · fault below 0 mm\"");
            check(spreadCorridorWords(spreadCorridorOnSide(c2, FiringSide::Either), QStringLiteral("mm"))
                      == QStringLiteral("pass 5 to 25 · fault outside 0 to 30\u00A0mm"),
                  "#16: a condition on both tails keeps both edges");
            check(spreadPositionWords(hi, -8.0, 0) == QStringLiteral("inside the pass band")
                      && spreadPositionWords(c2, -8.0, 0) == QStringLiteral("8 past the fault line"),
                  "#16: far out on the end it never fires on is inside its pass band");
            const SpreadAxis ha = spreadAxisFor(hi, { -8.0, 12.0, 28.0 });
            const std::vector<SpreadBand> hb = spreadBands(hi, ha);
            check(!hb.empty() && hb.front().grade == QLatin1String("open") && hb.back().grade == QLatin1String("action"),
                  "#16: …and its strip paints that end open, not Watch and Action");
            check(spreadCorridorWords(spreadCorridorOnSide(cc, FiringSide::Low), hr) == spreadCorridorWords(cc, hr),
                  "#16: a side that would leave nothing graded (a ceiling watched low) changes nothing");
        }
        check(spreadPositionWords(cc, 10.0, 0) == QStringLiteral("3 past the fault line")
                  && spreadPositionWords(cc, 5.0, 0) == QStringLiteral("past the pass band, 2 short of the fault line")
                  && spreadPositionWords(cc, -3.0, 0) == QStringLiteral("inside the pass band")
                  && spreadPositionWords(cc, NaN, 0) == QStringLiteral("-")
                  && spreadPositionWords(cc, 7.04, 0) == QStringLiteral("at the fault line")
                  && spreadPositionWords(cc, 6.97, 0) == QStringLiteral("at the fault line")
                  && spreadPositionWords(cc, 7.04, 1) == QStringLiteral("at the fault line")
                  && spreadPositionWords(cc, 7.4, 1) == QStringLiteral("0.4 past the fault line"),
              "a reading placed in words: past the fault line by how much, at it (when the distance rounds to 0), past the pass band, inside, or -");

        // THE DISTANCE TO TRAVEL (refactor 5.8b; audit G-11): Detail's key figures, moved from PpDiagAnalyse.qml's
        // travelItems. Each expectation is what that QML gave on the same bands, fault lines, reading and precision
        // (run in node over the 6336a797 source: build/refactor/step-5/5.8b/rules-reference.js).
        {
            const auto B = [](const char *g, double lo, double hi) { return SpreadBand{ QString::fromLatin1(g), lo, hi }; };
            const std::vector<SpreadBand> ceil{ B("open", -1, 2), B("ideal", 2, 3), B("good", 3, 4.7), B("watch", 4.7, 7), B("action", 7, 12) };
            const std::vector<SpreadBand> two{ B("action", -5, 0), B("watch", 0, 5), B("good", 5, 10), B("ideal", 10, 20),
                                               B("good", 20, 25), B("watch", 25, 30), B("action", 30, 35) };
            const std::vector<SpreadBand> flr{ B("action", 0, 1.2), B("watch", 1.2, 1.3), B("good", 1.3, 1.6), B("ideal", 1.6, 2), B("open", 2, 3) };
            const auto said = [](const std::vector<SpreadTravelItem> &items) {
                QStringList out;
                for (const SpreadTravelItem &t : items)
                    out << t.label + QStringLiteral("=") + t.figure + (t.hasWord ? (t.word ? QStringLiteral(" (words)") : QStringLiteral(" (figure)")) : QString());
                return out.join(QStringLiteral(" | "));
            };
            const struct { const char *what; const std::vector<SpreadBand> *bands; std::vector<double> faults; double v; int dec; int shot; const char *qml; } cases[] = {
                { "ceiling, past the fault line", &ceil, { 7 }, 10, 0, 3,
                  "Shot 3 past the fault line=3 (figure) | Shot 3 from the pass edge=5" },
                { "ceiling, between the pass edge and the fault line", &ceil, { 7 }, 5, 0, 3,
                  "Shot 3 past the fault line=inside it (words) | Shot 3 from the pass edge=0" },
                { "ceiling, inside", &ceil, { 7 }, 3.5, 1, 3, "Shot 3 inside the pass edge by=1.2" },
                { "ceiling, at the fault line by a rounding", &ceil, { 7 }, 7.04, 0, 3,
                  "Shot 3 past the fault line=at the fault line (words) | Shot 3 from the pass edge=2" },
                { "ceiling, at the fault line by a rounding, 1 dp", &ceil, { 7 }, 7.04, 1, 12,
                  "Shot 12 past the fault line=at the fault line (words) | Shot 12 from the pass edge=2.3" },
                { "ceiling, no fault line inside the axis", &ceil, {}, 9, 1, 4, "Shot 4 from the pass edge=4.3" },
                { "ceiling, far out on the open end", &ceil, { 7 }, -0.5, 1, 2, "Shot 2 inside the pass edge by=5.2" },
                { "two-sided, past the high fault line", &two, { 0, 30 }, 33, 0, 5,
                  "Shot 5 past the fault line=3 (figure) | Shot 5 from the pass edge=8" },
                { "two-sided, past the low fault line", &two, { 0, 30 }, -2.4, 1, 7,
                  "Shot 7 past the fault line=2.4 (figure) | Shot 7 from the pass edge=7.4" },
                { "two-sided, low in Watch", &two, { 0, 30 }, 3, 0, 1,
                  "Shot 1 past the fault line=inside it (words) | Shot 1 from the pass edge=2" },
                { "two-sided, inside", &two, { 0, 30 }, 12, 0, 9, "Shot 9 inside the pass edge by=7" },
                { "floor, past the fault line", &flr, { 1.2 }, 1.0, 2, 6,
                  "Shot 6 past the fault line=0.20 (figure) | Shot 6 from the pass edge=0.30" },
                { "floor, inside", &flr, { 1.2 }, 2.5, 2, 6, "Shot 6 inside the pass edge by=1.20" },
            };
            for (const auto &k : cases) {
                const QString got = said(spreadTravelItems(*k.bands, k.faults, k.v, k.dec, k.shot));
                if (got != QString::fromUtf8(k.qml)) std::printf("      travel %s: \"%s\"\n", k.what, qPrintable(got));
                check(got == QString::fromUtf8(k.qml), k.what);
            }
            const std::vector<SpreadBand> allOpen{ B("open", 0, 1), B("open", 1, 2) };
            const std::vector<SpreadBand> noPass{ B("watch", 0, 1), B("action", 1, 2) };
            check(spreadTravelItems(allOpen, {}, 0.5, 1, 1).empty() && spreadTravelItems(noPass, { 1 }, 1.5, 1, 1).empty()
                      && spreadTravelItems(ceil, { 7 }, NaN, 0, 3).empty() && spreadTravelItems({}, {}, 1.0, 0, 1).empty(),
                  "the distance to travel: nothing with no graded pass band, no pass band, no reading or no strip, as the QML gave");
        }

        // WHERE A READING SITS, FOR THE FIGURES (C21): the zone edges each band starts at, and the common
        // scale the session tiles share — decided off the corridor, not rebuilt in QML from the band words.
        {
            using SDM = SessionDiagnosticsModel;
            const auto kindsOf = [](const SpreadCorridor &c, const SpreadAxis &a) {
                const std::vector<SpreadBand> b = spreadBands(c, a);
                QStringList k;
                for (size_t i = 1; i < b.size(); ++i) k << SDM::edgeKindAt(c, b[i].lo);
                return k.join(QLatin1Char(','));
            };
            const auto sameZ = [](double a, double b) { return std::isfinite(a) && std::fabs(a - b) < 1e-9; };
            check(kindsOf(c2, spreadAxisFor(c2, { 15.0 })) == QLatin1String("fault,pass,grid,grid,pass,fault"),
                  "C21 edges, two-sided: fault, pass, the Ideal edges, pass, fault");
            check(kindsOf(cc, spreadAxisFor(cc, { 3, 5, 9 })) == QLatin1String("aim,grid,pass,fault"),
                  "C21 edges, ceiling: the aspiration point where the open side meets Ideal, then Ideal, pass, fault");
            check(kindsOf(cf, spreadAxisFor(cf, { 1.45 })) == QLatin1String("fault,pass,grid,aim"),
                  "C21 edges, floor: the mirror");
            check(kindsOf(cm, spreadAxisFor(cm, { 5.0 })) == QLatin1String("aim,grid,fault"),
                  "C21 edges: a monitor bound that empties Watch leaves ONE edge, and it is the fault line "
                  "(the QML's grade-pair rule called \"action|good\" a plain grid line)");

            check(sameZ(SDM::ladderZ(c2, 15.0), 0.0) && sameZ(SDM::ladderZ(c2, 20.0), 1.0) && sameZ(SDM::ladderZ(c2, 25.0), 2.0)
                      && sameZ(SDM::ladderZ(c2, 30.0), 3.0) && sameZ(SDM::ladderZ(c2, 35.0), 4.0) && sameZ(SDM::ladderZ(c2, 0.0), -3.0)
                      && sameZ(SDM::ladderZ(c2, 0.0, -1), 3.0),
                  "C21 ladder, two-sided: 1 at the Ideal edge, 2 at the pass edge, 3 at the fault line, on past it; folded by side");
            check(SDM::ladderSide(c2, 12.0) == -1 && SDM::ladderSide(c2, 18.0) == +1,
                  "C21 fold, two-sided: the side the session median is on goes up");
            check(sameZ(SDM::ladderZ(cm, 15.0), 3.0), "C21 ladder: where the pass edge and the fault line coincide, a reading there is at the fault line");
            // TWO-SIDED, a monitor bound that empties the high Watch band (the QML's ladder put that shared edge at 2),
            // and one that empties Good and Watch both (the QML put it at 1): the edge is the fault line, at 3
            {
                SpreadCorridor tw;
                tw.known = true; tw.shape = CorridorShape::TwoSided; tw.mu = 0.0; tw.sigmaLo = tw.sigmaHi = 10.0;
                tw.idealLo = -10.0; tw.signalLo = -20.0; tw.faultLo = -30.0;
                tw.idealHi = 10.0;  tw.signalHi = 15.0;  tw.faultHi = 15.0;
                check(kindsOf(tw, spreadAxisFor(tw, { 0.0 })) == QLatin1String("fault,pass,grid,grid,fault")
                          && sameZ(SDM::ladderZ(tw, 15.0), 3.0) && sameZ(SDM::ladderZ(tw, 10.0), 1.0) && SDM::ladderZ(tw, 16.0) > 3.0,
                      "C21 two-sided, Watch emptied by a monitor bound: one edge, the fault line, at 3 on the ladder");
                SpreadCorridor tg = tw;
                tg.signalHi = tg.faultHi = 10.0;
                check(kindsOf(tg, spreadAxisFor(tg, { 0.0 })) == QLatin1String("fault,pass,grid,fault")
                          && sameZ(SDM::ladderZ(tg, 10.0), 3.0) && sameZ(SDM::ladderZ(tg, -10.0), -1.0),
                      "C21 two-sided, Good and Watch emptied: the Ideal edge is the fault line, at 3");
            }

            // ONE-SIDED: the graded tail is up whatever the median does, and the open side is no distance.
            // The QML folded by the median's sign: with it on the open side the tile was drawn upside down.
            const SpreadCorridor hi = spreadCorridorOnSide(c2, FiringSide::High);
            check(SDM::ladderSide(hi, 5.0) == +1 && SDM::ladderSide(cc, -1.0) == +1,
                  "C21 fold, one-sided high (#16 tail, ceiling): up, even with the session median on the open side");
            check(SDM::ladderZ(hi, 32.0, SDM::ladderSide(hi, 5.0)) > 3.0 && sameZ(SDM::ladderZ(hi, 5.0, +1), 0.0)
                      && sameZ(SDM::ladderZ(hi, 15.0, +1), 0.0) && sameZ(SDM::ladderZ(hi, 30.0, +1), 3.0),
                  "…a firing past the fault line reads above 3, a reading out on the open side reads 0, never below it");
            check(SDM::ladderSide(cf, 1.6) == -1 && SDM::ladderZ(cf, 1.15, -1) > 3.0 && sameZ(SDM::ladderZ(cf, 1.6, -1), 0.0)
                      && sameZ(SDM::ladderZ(cf, 1.2, -1), 3.0),
                  "C21 fold, floor: the low tail is folded up, the open high side reads 0");
            SpreadCorridor none;
            check(!std::isfinite(SDM::ladderZ(none, 1.0)) && SDM::edgeKindAt(none, 1.0).isEmpty(),
                  "C21: no corridor, no ladder and no edges");
        }

        // ── The model's published surface, over a WRITTEN ledger ──────────────────────
        //
        // An athlete with three sessions that have ledgers and one that does not. The current one
        // carries ten shots of over_the_top on the shipped m_handPathLoop norm (a ceiling, σ 13/3,
        // so the fault line is 13 % of the hand rise and the signal fires past 2σ ≈ 8.7 %).
        auto writeLedger = [](const QString &dir, const std::vector<double> &vals, qint64 t0) {
            std::vector<ShotRecord> shots;
            for (size_t i = 0; i < vals.size(); ++i) {
                ShotRecord s;
                s.shotId = int(i) + 1;
                s.timestampMs = t0 + qint64(i) * 60000;
                s.contextId = QStringLiteral("iron_7");
                ConditionRow r;
                r.conditionId = QStringLiteral("over_the_top");
                r.drivingMeasureId = QStringLiteral("m_handPathLoop");
                r.contextId = QStringLiteral("iron_7");
                if (std::isfinite(vals[i])) {
                    r.value = vals[i];
                    r.corridorLo = 0.0; r.corridorHi = 13.0 / 3.0;
                    r.corridorShape = CorridorShape::Ceiling;
                    r.z = vals[i] / (13.0 / 3.0);
                    r.state = vals[i] > 26.0 / 3.0 ? ShotState::Fired : ShotState::Clean;
                    r.direction = r.state == ShotState::Fired ? 1 : 0;
                } else {
                    r.state = ShotState::NotAssessable;
                    r.notAssessableReason = QStringLiteral("hands not tracked");
                }
                s.rows.push_back(r);
                shots.push_back(s);
            }
            QJsonObject root;
            root[QStringLiteral("schemaVersion")] = 1;
            root[QStringLiteral("ledger")] = toJson(shots);
            return writeDiagnosticsJson(dir, root);
        };
        const qint64 day = 86400000LL;
        const QString cur  = makeSession(tmp, "athlete_spread", "2026-10-07_A_Wrist_01");
        const QString old1 = makeSession(tmp, "athlete_spread", "2026-07-04_A_Wrist_01");
        const QString old2 = makeSession(tmp, "athlete_spread", "2026-09-09_A_Wrist_01");
        const QString bare = makeSession(tmp, "athlete_spread", "2026-08-01_A_Wrist_01");
        QDir().mkpath(QDir(bare).filePath(QStringLiteral("swing_0001")));
        check(writeLedger(cur, run, kStageEpochMs + 280 * day)
                  && writeLedger(old1, { 20, 22, 24 }, kStageEpochMs + 184 * day)
                  && writeLedger(old2, { 18, 19, 20, NaN }, kStageEpochMs + 250 * day),
              "three written ledgers in one athlete folder");
        const QByteArray old1Before = diagnosticsJsonOf(old1).isEmpty() ? QByteArray()
            : QJsonDocument(diagnosticsJsonOf(old1)).toJson(QJsonDocument::Compact);

        SessionDiagnosticsModel *ms = openView(cur);
        const QVariantMap sp = ms->spreadOf(QStringLiteral("over_the_top"));
        check(!sp.isEmpty(), "spreadOf answers for a condition with a ledger");
        check(sp.value(QStringLiteral("shape")).toString() == QLatin1String("ceiling")
                  && sp.value(QStringLiteral("corridorKnown")).toBool(),
              "…graded against the shipped ceiling norm");
        const QVariantList faults = sp.value(QStringLiteral("faultLines")).toList();
        check(faults.size() == 1
                  && std::fabs(faults.first().toMap().value(QStringLiteral("value")).toDouble() - 13.0) < 1e-6,
              "…with ONE fault line, at the norm's Action edge of 13 % of the hand rise");
        check(!faults.isEmpty()
                  && faults.first().toMap().value(QStringLiteral("text")).toString() == QLatin1String("fault at 13% hand rise")
                  && faults.first().toMap().value(QStringLiteral("shortText")).toString() == QLatin1String("13% hand rise"),
              "…worded in whole units, with the bare number for a narrow strip");
        std::printf("      fault line: \"%s\"  caption: \"%s\"  tag: \"%s\"\n",
                    qPrintable(faults.isEmpty() ? QString() : faults.first().toMap().value(QStringLiteral("text")).toString()),
                    qPrintable(sp.value(QStringLiteral("caption")).toString()),
                    qPrintable(sp.value(QStringLiteral("normTag")).toString()));
        check(sp.value(QStringLiteral("normSource")).toString() == QLatin1String("heuristic")
                  && sp.value(QStringLiteral("normTag")).toString().contains(QLatin1String("judgement")),
              "…and its corridor is tagged as coaching judgement, not data");
        QStringList bandGrades;
        for (const QVariant &b : sp.value(QStringLiteral("bands")).toList())
            bandGrades << b.toMap().value(QStringLiteral("grade")).toString();
        check(bandGrades.join(QLatin1Char(',')) == QLatin1String("open,ideal,good,watch,action"),
              "…bands: the open low side, then ideal good watch action on the graded high side");
        {
            // C21: each band names the edge it starts at, and every run point its place on the common scale —
            // a ceiling, so folded high whatever the median does: 1 at the Ideal edge (13/3), 2 at the pass
            // edge (26/3), 3 at the fault line (13)
            QStringList bandEdges;
            for (const QVariant &b : sp.value(QStringLiteral("bands")).toList())
                bandEdges << b.toMap().value(QStringLiteral("edge")).toString();
            check(bandEdges.join(QLatin1Char(',')) == QLatin1String(",aim,grid,pass,fault"),
                  "C21: the published bands start at the aspiration point, the Ideal edge, the pass edge and the fault line");
            const QVariantList rp = sp.value(QStringLiteral("run")).toList();
            const auto zOf = [&](int i) { const QVariantMap m = rp.at(i).toMap(); return m.contains(QStringLiteral("z")) ? m.value(QStringLiteral("z")).toDouble() : std::numeric_limits<double>::quiet_NaN(); };
            check(rp.size() == 10 && std::fabs(zOf(3) - 2.0 / (13.0 / 3.0)) < 1e-6 && std::fabs(zOf(0) - (2.0 + 10.0 / 13.0)) < 1e-6
                      && !rp.at(4).toMap().contains(QStringLiteral("z")),
                  "C21: run z — 2 % sits inside Ideal (0.46), 12 % between the pass edge and the fault line (2.77); none for the unmeasured shot");
            bool medZ = !sp.value(QStringLiteral("median")).toList().isEmpty();
            for (const QVariant &m : sp.value(QStringLiteral("median")).toList()) medZ = medZ && m.toMap().contains(QStringLiteral("z"));
            check(medZ, "C21: …and every rolling-median point carries its z");
        }

        const QVariantList dots = sp.value(QStringLiteral("dots")).toList();
        check(dots.size() == 9, "a dot for each of the 9 assessable shots — the unmeasured one is not placed");
        check(sp.value(QStringLiteral("notAssessable")).toInt() == 1,
              "…and is counted for the caption instead");
        int clippedDots = 0, current = 0, recent = 0;
        for (const QVariant &d : dots) {
            const QVariantMap m = d.toMap();
            if (m.value(QStringLiteral("clipped")).toInt() == 1) ++clippedDots;
            if (m.value(QStringLiteral("current")).toBool()) ++current;
            if (m.value(QStringLiteral("recent")).toBool()) ++recent;
        }
        check(clippedDots == 2, "the two outliers (30, 200) are pinned to the edge with their values");
        check(sp.value(QStringLiteral("clipHiCount")).toInt() == 2
                  && sp.value(QStringLiteral("clipHiText")).toString().contains(QLatin1String("200"))
                  && sp.value(QStringLiteral("clipLoCount")).toInt() == 0,
              "…and the edge marker names the furthest one and how many share the edge");
        check(current == 1 && dots.last().toMap().value(QStringLiteral("current")).toBool(),
              "live, the current shot is the newest");
        check(recent == 5, "the last five are the emphasised ones");
        check(sp.value(QStringLiteral("pastFault")).toInt() == 3, "3 readings past the fault line (14, 30, 200)");
        check(sp.value(QStringLiteral("caption")).toString().contains(QLatin1String("3 past the fault line"))
                  && sp.value(QStringLiteral("caption")).toString().contains(QLatin1String("7 of 9 outside"))
                  && sp.value(QStringLiteral("caption")).toString().contains(QLatin1String("1 not measured")),
              "the caption says it in words: median · past the fault line · outside · not measured");

        const QVariantList runPts = sp.value(QStringLiteral("run")).toList();
        check(runPts.size() == 10, "the value run has a point for EVERY shot");
        check(!runPts.at(4).toMap().value(QStringLiteral("assessable")).toBool()
                  && runPts.at(4).toMap().value(QStringLiteral("state")).toString() == QLatin1String("notAssessable"),
              "…the unmeasured one included, as not assessable (never a gap)");
        const QVariantList medPts = sp.value(QStringLiteral("median")).toList();
        check(medPts.size() == 7
                  && std::fabs(medPts.last().toMap().value(QStringLiteral("value")).toDouble() - 13.0) < 1e-9
                  && sp.value(QStringLiteral("medianWindow")).toInt() == 5,
              "…with the rolling median over the ledger's resolving window (5)");

        // The hover readout, a line per shot, and the arrows off the corridor's shape.
        check(runPts.at(4).toMap().value(QStringLiteral("readout")).toString()
                  == QStringLiteral("shot 5 · - · not measured"),
              "the readout of an unmeasured shot is \"-\", never a zero");
        std::printf("      readout shot 1: \"%s\"\n",
                    qPrintable(runPts.at(0).toMap().value(QStringLiteral("readout")).toString()));
        check(runPts.at(0).toMap().value(QStringLiteral("readout")).toString()
                  == QStringLiteral("shot 1 · 12% hand rise · past the pass band, 1 short of the fault line · fired"),
              "a measured shot's readout: number, reading, place against the corridor, verdict");
        check(sp.value(QStringLiteral("currentReadout")).toString()
                  == runPts.last().toMap().value(QStringLiteral("readout")).toString(),
              "with nothing hovered the line reads the current shot");
        // The distance to travel rides on the strip (refactor 5.8b): what PpDiagAnalyse's travelItems worked out from
        // these same bands, fault lines and current reading, now the model's.
        {
            std::vector<SpreadBand> bs;
            for (const QVariant &b : sp.value(QStringLiteral("bands")).toList())
                bs.push_back(SpreadBand{ b.toMap().value(QStringLiteral("grade")).toString(),
                                         b.toMap().value(QStringLiteral("lo")).toDouble(), b.toMap().value(QStringLiteral("hi")).toDouble() });
            std::vector<double> fl;
            for (const QVariant &f : sp.value(QStringLiteral("faultLines")).toList()) fl.push_back(f.toMap().value(QStringLiteral("value")).toDouble());
            const QVariantMap cur = runPts.last().toMap();
            const std::vector<SpreadTravelItem> want = spreadTravelItems(bs, fl, cur.value(QStringLiteral("value")).toDouble(),
                                                                         sp.value(QStringLiteral("decimals")).toInt(), cur.value(QStringLiteral("index")).toInt() + 1);
            const QVariantList got = sp.value(QStringLiteral("travel")).toList();
            bool same = !want.empty() && got.size() == int(want.size());
            for (int i = 0; same && i < got.size(); ++i)
                same = got.at(i).toMap().value(QStringLiteral("label")).toString() == want[size_t(i)].label
                    && got.at(i).toMap().value(QStringLiteral("figure")).toString() == want[size_t(i)].figure;
            std::printf("      travel: %s\n", got.isEmpty() ? "none" : qPrintable(got.first().toMap().value(QStringLiteral("label")).toString()
                                                                         + QStringLiteral(" ") + got.first().toMap().value(QStringLiteral("figure")).toString()));
            check(same && sp.value(QStringLiteral("travelShot")).toString() == QStringLiteral("Shot 10"),
                  "the strip carries the current shot's distance to travel, off its own bands and fault lines");
        }
        {
            SpreadAxis ta; ta.lo = -7.9; ta.hi = 29.3; ta.decimals = 0;
            const std::vector<double> tv = spreadTickValues(ta);
            QStringList tt; for (double v : tv) tt << spreadNumber(v, 0, true);
            std::printf("      ticks over −7.9…29.3: %s\n", qPrintable(tt.join(QLatin1Char(' '))));
            // 37.2 / 5 = 7.44 a tick: past the one tick rule's 7 cut (figure_format.h tickValues), so a step of 10
            check(tt.join(QLatin1Char(' ')) == QStringLiteral("0 10 20"),
                  "the Y labels are round 1-2-5 steps inside the axis, on its decimals");
        }
        check(!sp.value(QStringLiteral("yTicks")).toList().isEmpty(), "the spread publishes its Y labels");
        check(sp.value(QStringLiteral("medianNumber")).toString() == QLatin1String("12")
                  && sp.value(QStringLiteral("currentNumber")).toString() == QLatin1String("200")
                  && sp.value(QStringLiteral("currentState")).toString() == QLatin1String("fired"),
              "the card's two figures: the session MEDIAN and this shot, unit-less, with its state");
        // THE BOX the Spread strip draws (PpBoxPlot) is the model's, from the one box implementation
        // (typeset/box_stats.h) — until 18 Oct 2026 the QML worked it out again from the dots.
        {
            const QVariantMap bx = sp.value(QStringLiteral("box")).toMap();
            const double fLo = bx.value(QStringLiteral("fLo")).toDouble(), fQ1 = bx.value(QStringLiteral("fQ1")).toDouble();
            const double fMed = bx.value(QStringLiteral("fMed")).toDouble(), fQ3 = bx.value(QStringLiteral("fQ3")).toDouble();
            const double fHi = bx.value(QStringLiteral("fHi")).toDouble();
            check(bx.value(QStringLiteral("n")).toInt() == 9, "the spread publishes its box over the 9 placed shots");
            check(fLo <= fQ1 && fQ1 <= fMed && fMed <= fQ3 && fQ3 <= fHi, "…its edges in order, as axis fractions");
            check(bx.value(QStringLiteral("texts")).toMap().value(QStringLiteral("med")).toString()
                      == sp.value(QStringLiteral("medianNumber")).toString(),
                  "…and its median label is the session median the card prints");
            QSet<int> dotIds;
            for (const QVariant &d : sp.value(QStringLiteral("dots")).toList()) dotIds.insert(d.toMap().value(QStringLiteral("shotId")).toInt());
            bool idsOk = bx.value(QStringLiteral("outlierCount")).toInt() == bx.value(QStringLiteral("outliers")).toList().size();
            for (const QVariant &o : bx.value(QStringLiteral("outliers")).toList()) idsOk = idsOk && dotIds.contains(o.toInt());
            check(idsOk, "…its outliers named by shot id, each one a placed shot");
        }
        {
            // the box rules on their own (the QML suite checked these until the strips stopped computing them):
            // type-7 quartiles, a whisker to the furthest value inside the fence and never inside the box
            const pinpoint::box::BoxStats b = pinpoint::box::boxStats({ 0.45, std::nan(""), 0.2, 0.5, 1.0 });
            check(b.n == 4 && std::fabs(b.q1 - 0.3875) < 1e-12 && std::fabs(b.med - 0.475) < 1e-12 && std::fabs(b.q3 - 0.625) < 1e-12,
                  "boxStats: Q1 0.3875, median 0.475, Q3 0.625 over 0.2 0.45 0.5 1.0 (the NaN skipped)");
            check(std::fabs(b.lo - 0.2) < 1e-12 && std::fabs(b.hi - 0.625) < 1e-12,
                  "…the low whisker to the lowest value inside the fence; no upper whisker (0.5 is inside the box)");
            check(b.outliers.size() == 1 && b.outliers[0] == 4, "…and 1.0 past the fence, by its index in the input");
        }
        check(sp.value(QStringLiteral("dirLeft")).toString() == QStringLiteral("← better")
                  && sp.value(QStringLiteral("dirRight")).toString() == QStringLiteral("worse →")
                  && sp.value(QStringLiteral("dirCentre")).toString().isEmpty(),
              "a ceiling reads \"← better   worse →\"");
        check(sp.value(QStringLiteral("caption")).toString().contains(QStringLiteral("2 off scale, to 200% hand rise")),
              "the off-scale readings are named in the caption, not over the dots");
        bool corridorWordsOk = false;
        for (const QVariant &cv : ms->cards())
            if (cv.toMap().value(QStringLiteral("id")).toString() == QLatin1String("over_the_top"))
                corridorWordsOk = cv.toMap().value(QStringLiteral("corridorText")).toString()
                                  == QStringLiteral("pass up to 8.7 · fault above 13% hand rise");
        check(corridorWordsOk, "the card's corridor line states the pass band and the fault line the strip draws");
        // …and its parts, published beside it so no register parses the sentence back (C17)
        bool corridorPartsOk = false;
        for (const QVariant &cv : ms->cards())
            if (cv.toMap().value(QStringLiteral("id")).toString() == QLatin1String("over_the_top")) {
                const QVariantMap c = cv.toMap(), p = c.value(QStringLiteral("corridorFigures")).toMap();
                corridorPartsOk = p.value(QStringLiteral("form")).toString() == QLatin1String("ceiling")
                               && p.value(QStringLiteral("passHi")).toString() == QLatin1String("8.7")
                               && p.value(QStringLiteral("faultHi")).toString() == QLatin1String("13")
                               && !p.contains(QStringLiteral("passLo")) && !p.contains(QStringLiteral("faultLo"))
                               && p.value(QStringLiteral("unit")).toString() == QLatin1String("% hand rise")
                               && (c.value(QStringLiteral("valueNumber")).toString() == QLatin1String("-")
                                   || (c.value(QStringLiteral("valueUnit")).toString() == QLatin1String("% hand rise")
                                       && c.value(QStringLiteral("valueNumber")).toString() + QStringLiteral("% hand rise")
                                              == c.value(QStringLiteral("valueText")).toString()));
            }
        check(corridorPartsOk, "…its parts: ceiling, pass up to 8.7, fault above 13, in % hand rise; the reading's figure and unit");

        // The card carries the same map.
        bool cardHasIt = false;
        for (const QVariant &cv : ms->cards())
            if (cv.toMap().value(QStringLiteral("id")).toString() == QLatin1String("over_the_top"))
                cardHasIt = canon(cv.toMap().value(QStringLiteral("spread"))) == canon(sp);
        check(cardHasIt, "the pattern card publishes exactly what spreadOf says");

        // Across sessions: oldest first, this one flagged, the ledgerless one counted.
        ms->setReviewing(true);
        ms->openDetail(QStringLiteral("over_the_top"));
        const QVariantMap hist = ms->detail().value(QStringLiteral("history")).toMap();
        const QVariantList cols = hist.value(QStringLiteral("columns")).toList();
        check(cols.size() == 3, "review: one column per session with a ledger (3)");
        if (cols.size() == 3) {
            check(cols[0].toMap().value(QStringLiteral("label")).toString() == QLatin1String("4 Jul")
                      && cols[1].toMap().value(QStringLiteral("label")).toString() == QLatin1String("9 Sep")
                      && cols[2].toMap().value(QStringLiteral("current")).toBool(),
                  "…oldest first, this session last and flagged");
            check(std::fabs(cols[0].toMap().value(QStringLiteral("median")).toDouble() - 22.0) < 1e-9
                      && std::fabs(cols[1].toMap().value(QStringLiteral("median")).toDouble() - 19.0) < 1e-9
                      && std::fabs(cols[2].toMap().value(QStringLiteral("median")).toDouble() - 12.0) < 1e-9
                      && cols[1].toMap().value(QStringLiteral("n")).toInt() == 3,
                  "…each column's median over its own assessable readings (22, 19, 12)");
            const QVariantMap b1 = cols[1].toMap().value(QStringLiteral("box")).toMap();
            check(b1.value(QStringLiteral("n")).toInt() == 3
                      && std::fabs(b1.value(QStringLiteral("fMed")).toDouble() - cols[1].toMap().value(QStringLiteral("fMedian")).toDouble()) < 1e-12
                      && b1.value(QStringLiteral("texts")).toMap().value(QStringLiteral("med")).toString() == QLatin1String("19"),
                  "…and each column's box, from the same implementation, agrees with its median");
        }
        std::printf("      history caption: \"%s\"\n", qPrintable(hist.value(QStringLiteral("caption")).toString()));
        check(hist.value(QStringLiteral("missing")).toInt() == 1,
              "…and the session with swings but no ledger is counted, not reduced");
        const QByteArray old1After =
            QJsonDocument(diagnosticsJsonOf(old1)).toJson(QJsonDocument::Compact);
        check(!old1Before.isEmpty() && old1Before == old1After, "the other sessions' ledgers are read, never written");
        check(!QFileInfo::exists(QDir(bare).filePath(QStringLiteral("diagnostics.json"))),
              "…and none is created for the session that had none");

        // Reviewing the unmeasured shot: its figure is "-", never 0.
        ms->setSelectedShotId(5);
        {
            const QVariantMap sp5 = ms->spreadOf(QStringLiteral("over_the_top"));
            check(sp5.value(QStringLiteral("currentNumber")).toString() == QLatin1String("-")
                      && sp5.value(QStringLiteral("currentState")).toString() == QLatin1String("notAssessable"),
                  "an unmeasured current shot's figure is \"-\", never 0");
            check(!hist.value(QStringLiteral("yTicks")).toList().isEmpty(), "the across-sessions chart has Y labels too");
        }
        ms->setSelectedShotId(-1);
        ms->setReviewing(false);
        check(ms->detail().value(QStringLiteral("history")).toMap().isEmpty(),
              "live, the detail carries no across-sessions columns");

        // ── THE OPEN DETAIL FOLLOWS THE CURRENT SHOT, live ───────────────────────────
        //
        // The bug: live, the detail took focusIndex(), which is always the newest shot, so picking
        // another swing in the carousel republished a detail still about the newest one. Every
        // shot-dependent field is read here off the PUBLISHED detail, as the page reads it.
        auto headerOf = [&]() { return ms->detail().value(QStringLiteral("header")).toMap(); };
        auto selectedIn = [](const QVariantList &xs, const char *key) {
            int at = -1;
            for (int i = 0; i < xs.size(); ++i) if (xs[i].toMap().value(QLatin1String(key)).toBool()) at = i;
            return at;
        };
        auto currentDotIndex = [](const QVariantMap &sp) {
            for (const QVariant &d : sp.value(QStringLiteral("dots")).toList())
                if (d.toMap().value(QStringLiteral("current")).toBool()) return d.toMap().value(QStringLiteral("index")).toInt();
            return -1;
        };
        ms->setSelectedShotId(3);                                   // live: pick shot 3 (value 3, clean)
        {
            const QVariantMap h = headerOf(), sp = h.value(QStringLiteral("spread")).toMap();
            check(ms->detailConditionId() == QLatin1String("over_the_top"), "live pick: the detail stays open on the same condition");
            check(sp.value(QStringLiteral("currentNumber")).toString() == QLatin1String("3")
                      && sp.value(QStringLiteral("currentState")).toString() == QLatin1String("clean"),
                  "…its figure is the picked shot's, in the picked shot's state");
            check(h.value(QStringLiteral("statePill")).toString() == QLatin1String("CLEAN HERE"),
                  "…the chip says CLEAN HERE");
            check(selectedIn(h.value(QStringLiteral("ticks")).toList(), "selected") == 2,
                  "…the tick run's highlighted shot is shot 3");
            check(selectedIn(sp.value(QStringLiteral("run")).toList(), "selected") == 2
                      && currentDotIndex(sp) == 2,
                  "…and so are the run's wide mark and the strip's ringed dot");
            check(sp.value(QStringLiteral("currentReadout")).toString().startsWith(QStringLiteral("shot 3 · ")),
                  "…and the readout's fallback reads shot 3");
            // (5.4a: "the live panel's own cards keep the present tense" needs a session in progress; this one is written by
            // the test, so it is an ended one. §8 reads the live page over a live session.)
        }
        ms->setSelectedShotId(-1);                                  // nothing picked: follow the newest
        {
            const QVariantMap h = headerOf(), sp = h.value(QStringLiteral("spread")).toMap();
            // (5.4a) An ended session (this one is written by the test): nothing picked reads the newest shot. The present
            // tense and the unselected tick run are a live page's: §8, over a live session.
            std::printf("      nothing picked: %s · %s · tick %d\n", qPrintable(sp.value(QStringLiteral("currentNumber")).toString()),
                        qPrintable(h.value(QStringLiteral("statePill")).toString()),
                        selectedIn(h.value(QStringLiteral("ticks")).toList(), "selected"));
            check(sp.value(QStringLiteral("currentNumber")).toString() == QLatin1String("200"),
                  "nothing picked: the detail is about the newest shot");
        }
        // A NEW SHOT ARRIVES while the detail is open and following the newest.
        // (5.4a) The session is held again with its new swing — a legacy session takes no new shot while held — and the
        // page opened again on the same condition, following the newest.
        check(stageShot(cur, 11, "rich_7iron"), "an eleventh swing staged");
        ms = openView(cur);
        ms->openDetail(QStringLiteral("over_the_top"));
        {
            const QVariantMap h = headerOf(), sp = h.value(QStringLiteral("spread")).toMap();
            const QVariantList run = sp.value(QStringLiteral("run")).toList();
            check(ms->detailConditionId() == QLatin1String("over_the_top") && run.size() == 11,
                  "a new shot: the detail stays open and its run grows to 11");
            check(run.last().toMap().value(QStringLiteral("current")).toBool()
                      && sp.value(QStringLiteral("currentReadout")).toString().startsWith(QStringLiteral("shot 11 · ")),
                  "…and it now reads the new shot");
            std::printf("      after the new shot: \"%s\" · %s\n",
                        qPrintable(sp.value(QStringLiteral("currentReadout")).toString()),
                        qPrintable(h.value(QStringLiteral("recurrence")).toString()));
        }
    }

    sequenceChecksSuite(tmp);
    sequenceConsistencySuite(tmp);
    compositePresentationSuite(tmp);
    variabilityMarksSuite(tmp);
    shotOutcomesSuite(tmp);
    flightCheckedStrikesSuite(tmp);
    adapterCommandsSuite(tmp);
    savSuite(tmp);
    heldMeasureOnAdapterSuite(tmp);   // last: it reloads the process's packs

    std::printf("\npatterns at close: %d\n", patternsAtClose);
    std::printf("\n%s\n", g_fail == 0 ? "OK" : "FAILURES");
    owner_rig::rigs().clear();   // every rig's Athlete before the application object
    return g_fail == 0 ? 0 : 1;
}
