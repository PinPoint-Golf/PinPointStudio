// measure_dump_test — the dump reads what the app reads, writes nothing beside the swings, and never
// prints a missing number as a number.
//
// Two copies of the same two fixtures (live_measure_source_test's lm_7iron and sparse_noclub) are
// staged as sessions. Session A goes through measure_dump's core; session B through THE SESSION OWNER'S
// path as the app runs it (refactor 5.3): its firing reader's grid read with the app's policy
// (PhaseGridStore::readForMeasures, SidecarPolicy::ParseAndWrite — it parses a miss and writes nothing: the app's Shot
// keeps the sidecar, the shot-ownership plan's phase 5), fireFindings' LiveMeasureSource over that grid, and
// NormMeasureSource. Then:
//
//   1. every plain measure's value, grade and corridor flag agree, row for row, on both swings;
//   1b. the shot's readings fireFindings records (ShotRecord's carry, ball speed, smash, … — the owner's own
//       read, shotReadingFields) equal the dump's values for those measures, wherever the dump has one;
//   2. one known reading (the first that grades with a corridor) is spot-checked with its z against
//      the resolved norm's side σ, printed with both numbers;
//   3. session A's files are byte-for-byte what was staged: no sidecar, no ledger (read-only);
//   4. NaN prints empty — csvNumber, and the value cell of a measure that did not read;
//   5. a composite in the pack (if the pack carries one yet) emits its row plus one per part.
//
// No ids are pinned: the pack is being authored as this test is written.

#include "../measure_dump_core.h"
#include "../../entry/tool_entry.h"   // the fixtures opened as shots (phase 3)
#include "../../../src/DomainModel/shot.h"
#include "../../../src/Stores/phase_grid_store.h"   // the phase grid's file door (P-3)
#include "../../../src/Stores/rule_data_install.h"
#include "../../../src/DomainModel/rule_data.h"   // the packs and norms: RuleData's snapshot (refactor step 3.2)

#include "Diagnostics/engine/fire_findings.h"
#include "Diagnostics/engine/norm_measure_source.h"
#include "Diagnostics/content/pack_provider.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "../../../src/Core/tests/isolated_stores.h"   // pinpoint::test::IsolatedStores (#187)

using namespace pinpoint::analysis;

#ifndef PP_LIVE_SWINGS_DIR
#  define PP_LIVE_SWINGS_DIR "."
#endif

static int  g_fail = 0;
static void check(bool c, const char *label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", label);
    if (!c) ++g_fail;
}

static bool sameNumber(double a, double b)
{
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    return a == b;   // bit-identical arithmetic: no tolerance
}

static bool stage(const QString &sessionDir, int n, const char *fixture)
{
    const QString dst = sessionDir + QStringLiteral("/swing_%1").arg(n, 4, 10, QLatin1Char('0'));
    if (!QDir().mkpath(dst)) return false;
    return QFile::copy(QDir(QLatin1String(PP_LIVE_SWINGS_DIR)).filePath(QLatin1String(fixture) + QStringLiteral("/swing.json")),
                       dst + QStringLiteral("/swing.json"));
}

// path -> sha1 of every file under `dir`.
static QMap<QString, QByteArray> snapshot(const QString &dir)
{
    QMap<QString, QByteArray> out;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString p = it.next();
        QFile f(p);
        if (f.open(QIODevice::ReadOnly))
            out.insert(p, QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha1));
    }
    return out;
}

int main(int argc, char **argv)
{
    pinpoint::test::IsolatedStores stores;   // #187: every per-user store points at a scratch folder, first
    QCoreApplication app(argc, argv);
    // The packs and norms: this process's one RuleData, over the files the PINPOINT_CORE_* seams name
    // (refactor step 3.2). Made here, on the main thread, before anything grades.
    pinpoint::installProcessRuleData();
    pinpoint::tools::ToolEntry entry;   // reads only: the fixtures are opened as Athlete, Session and Shot
    // One swing's rows through its Shot (none when the folder is not a shot).
    const auto rowsOf = [&entry](const QString &session, const QString &swing, const auto &pack, const auto &norms,
                                 const QStringList &ids, const auto &policy) {
        pinpoint::Shot *shot = entry.shot(swing);
        return shot ? measure_dump::readSwing(*shot, session, pack, norms, ids, policy) : std::vector<measure_dump::Row>{};
    };
    if (qEnvironmentVariableIsEmpty("PINPOINT_CORE_PACK")) {
        std::printf("measure_dump_test: PINPOINT_CORE_PACK unset - run through ctest\n");
        return 1;
    }

    QTemporaryDir tmp;
    check(tmp.isValid(), "temporary directory");
    const QString sessA = tmp.filePath(QStringLiteral("athlete/sessA"));
    const QString sessB = tmp.filePath(QStringLiteral("athlete/sessB"));
    const char *fixtures[] = { "lm_7iron", "sparse_noclub" };
    bool staged = true;
    for (int i = 0; i < 2; ++i)
        staged = staged && stage(sessA, i + 1, fixtures[i]) && stage(sessB, i + 1, fixtures[i]);
    check(staged, "two fixtures staged twice");
    if (!staged) return 1;

    const std::shared_ptr<const ICharacteristicPackProvider> packProv = makeCharacteristicPackProvider();
    const auto norms    = sharedNormProvider();
    const CharacteristicPack &pack = packProv->pack();
    const GradePolicy policy = gradePolicyByName(QStringLiteral("standard"));

    measure_dump::Options opt;
    const QStringList ids = measure_dump::selectMeasures(pack, opt);
    check(ids.size() > 50, "the whole pack is selected by default");

    const QMap<QString, QByteArray> before = snapshot(sessA);
    QStringList swingsA;
    for (pinpoint::Shot *shot : measure_dump::shotsOf(entry, sessA)) swingsA << shot->folder();
    check(swingsA.size() == 2, "both swing directories listed");

    std::printf("\n1-2. the dump agrees with the session owner's reader\n");
    int compared = 0, mismatched = 0, valued = 0;
    int recordCompared = 0, recordMismatched = 0;
    bool spotDone = false;
    for (int s = 0; s < swingsA.size(); ++s) {
        const std::vector<measure_dump::Row> rows =
            rowsOf(sessA, swingsA.at(s), pack, norms, ids, policy);
        QMap<QString, const measure_dump::Row *> byId;
        for (const measure_dump::Row &r : rows) byId.insert(r.measure, &r);

        // The owner's path as the app runs it, on the twin copy.
        const QString swingB = sessB + QLatin1Char('/') + QFileInfo(swingsA.at(s)).fileName();
        const SwingPhaseGrid gridB = pinpoint::PhaseGridStore::readForMeasures(swingB, pack.measures, pinpoint::SidecarPolicy::ParseAndWrite);
        const LiveMeasureSource values(gridB, pack);
        const NormMeasureSource graded(values, norms, values.contextId(), policy, &pack, Cohort{});

        // 1b. fireFindings' record of the shot: its readings are the owner's own read of these measures.
        {
            FiringReadings readings;
            readings.grid = gridB;
            FiringInputs inputs;
            inputs.pack        = packProv;
            inputs.norms       = norms;
            inputs.gradePolicy = QStringLiteral("standard");
            const FiredShot fired = fireFindings(readings, inputs);
            check(fired.ok, qPrintable(QStringLiteral("fireFindings fires %1").arg(QFileInfo(swingB).fileName())));
            for (const ShotReadingField &f : shotReadingFields()) {
                const measure_dump::Row *row = byId.value(QLatin1String(f.measureId), nullptr);
                // Where the dump has a value (a graded read refused — not live, say — prints none, while the record
                // keeps the plain reading: fireFindings' measuredOrNaN).
                if (!row || !std::isfinite(row->value)) continue;
                ++recordCompared;
                if (!sameNumber(row->value, fired.record.*(f.field))) {
                    ++recordMismatched;
                    std::printf("  RECORD MISMATCH %s %s: dump %s, fired record %s\n", qPrintable(QFileInfo(swingB).fileName()),
                                f.measureId, qPrintable(measure_dump::csvNumber(row->value)),
                                qPrintable(measure_dump::csvNumber(fired.record.*(f.field))));
                }
            }
        }

        for (const QString &id : ids) {
            const Measure *m = pack.measure(id);
            if (!m || m->kind == MeasureKind::Composite) continue;
            const measure_dump::Row *row = byId.value(id, nullptr);
            const std::optional<MeasureReading> rd = graded.read(id);
            ++compared;
            const double want = rd ? rd->value : measure_dump::kNaN;
            const QString wantGrade = (rd && rd->hasCorridor) ? gradeName(rd->grade) : QString();
            const bool ok = row && sameNumber(row->value, want) && row->grade == wantGrade
                         && row->hasCorridor == (rd ? (rd->hasCorridor ? 1 : 0) : -1);
            if (!ok) {
                ++mismatched;
                std::printf("  MISMATCH %s %s: dump %s/%s, app %s/%s\n", qPrintable(QFileInfo(swingsA.at(s)).fileName()),
                            qPrintable(id), row ? qPrintable(measure_dump::csvNumber(row->value)) : "(no row)",
                            row ? qPrintable(row->grade) : "", qPrintable(measure_dump::csvNumber(want)),
                            qPrintable(wantGrade));
            }
            if (rd && std::isfinite(rd->value)) ++valued;

            if (!spotDone && rd && rd->hasCorridor && row) {
                const NormResolution res = norms->resolve(id, values.contextId(), Cohort{});
                if (res.found()) {
                    const double side = rd->value < res.norm->mu ? res.norm->sigmaLo : res.norm->sigmaHi;
                    const double z = (rd->value - res.norm->mu) / side;
                    std::printf("  spot: %s on %s = %.9g (app %.9g), z %.6g (from norm mu %.6g side sigma %.6g: %.6g)\n",
                                qPrintable(id), qPrintable(QFileInfo(swingsA.at(s)).fileName()), row->value,
                                rd->value, row->z, res.norm->mu, side, z);
                    check(row->value == rd->value, "spot: value equals NormMeasureSource's");
                    check(std::fabs(row->z - z) < 1e-12, "spot: z is (value - mu) / side sigma of the resolved norm");
                    spotDone = true;
                }
            }
        }

        // 5. composites, when the pack has any.
        for (const QString &id : ids) {
            const Measure *m = pack.measure(id);
            if (!m || m->kind != MeasureKind::Composite) continue;
            int compRows = 0, partRows = 0;
            for (const measure_dump::Row &r : rows) {
                if (r.measure == id) ++compRows;
                if (r.measure.startsWith(id + QLatin1Char('/')) && r.kind == QLatin1String("part")) ++partRows;
            }
            check(compRows == 1 && partRows == int(m->composite.parts.size()),
                  qPrintable(QStringLiteral("composite %1: one row and one per part on %2")
                                 .arg(id, QFileInfo(swingsA.at(s)).fileName())));
        }
    }
    std::printf("  compared %d readings, %d with a value, %d mismatched\n", compared, valued, mismatched);
    check(compared > 100 && mismatched == 0, "every plain reading matches the owner's reader, value and grade");
    std::printf("  compared %d of the fired record's readings, %d mismatched\n", recordCompared, recordMismatched);
    check(recordCompared >= 5 && recordMismatched == 0, "the shot readings fireFindings records equal the dump's");
    check(valued > 0, "some readings have values (the fixtures are not empty)");
    check(spotDone, "a reading with a corridor was spot-checked");

    std::printf("\n3. read-only\n");
    const QMap<QString, QByteArray> after = snapshot(sessA);
    check(before == after, "session A: no file added, removed or changed");
    const QMap<QString, QByteArray> twin = snapshot(sessB);
    std::printf("  (the owner's reader left %lld files in session B, the dump %lld in A)\n",
                static_cast<long long>(twin.size()), static_cast<long long>(after.size()));

    std::printf("\n4. NaN prints empty\n");
    check(measure_dump::csvNumber(measure_dump::kNaN).isEmpty(), "csvNumber(NaN) is empty");
    check(measure_dump::csvNumber(std::numeric_limits<double>::infinity()).isEmpty(), "csvNumber(inf) is empty");
    check(measure_dump::csvNumber(0.0) == QLatin1String("0"), "csvNumber(0) is 0 - a real zero stays");
    {
        const std::vector<measure_dump::Row> rows =
            rowsOf(sessA, swingsA.at(1), pack, norms, ids, policy);
        const int valueCol = measure_dump::csvColumns().indexOf(QStringLiteral("value"));
        const int zCol     = measure_dump::csvColumns().indexOf(QStringLiteral("z"));
        int missing = 0, badCells = 0, nanText = 0;
        for (const measure_dump::Row &r : rows) {
            const QStringList f = measure_dump::rowFields(r);
            if (f.size() != measure_dump::csvColumns().size()) ++badCells;
            for (const QString &cell : f) {
                const QString c = cell.toLower();
                if (c == QLatin1String("nan") || c == QLatin1String("-nan") || c == QLatin1String("inf")
                    || c == QLatin1String("-inf"))
                    ++nanText;
            }
            if (!std::isnan(r.value)) continue;
            ++missing;
            if (!f.at(valueCol).isEmpty() || !f.at(zCol).isEmpty() || r.refusal.isEmpty()) ++badCells;
        }
        std::printf("  sparse_noclub: %lld rows, %d with no value\n", static_cast<long long>(rows.size()), missing);
        check(missing > 0, "sparse_noclub has measures that do not read");
        check(badCells == 0, "every unread row has empty value and z cells and names its refusal");
        check(nanText == 0, "no cell reads nan or inf");
    }

    // 6. A `windowMs` measure reads (plane stack D5): the dump builds the pack's millisecond spans, as
    //    PhaseGridStore::readForMeasures does. A face-on lead elbow at 15° to impact (500 ms), then rising
    //    14° over 60 ms and held, so m_leadElbowFoldAfterImpact (P7 + 0…100 ms, from P7) is exactly 14.
    std::printf("\n6. a millisecond-window measure reads\n");
    {
        const QString sessC = tmp.filePath(QStringLiteral("athlete/sessC"));
        const QString swingC = sessC + QStringLiteral("/swing_0001");
        QJsonArray t, v;
        for (int ms = 0; ms <= 1000; ++ms) {
            t.append(qint64(ms) * 1000);
            v.append(ms <= 500 ? 15.0 : 15.0 + 14.0 * std::min(1.0, (ms - 500) / 60.0));
        }
        const auto ph = [](Phase p, qint64 us) {
            return QJsonObject{ { QStringLiteral("phase"), int(p) }, { QStringLiteral("t_us"), us }, { QStringLiteral("conf"), 0.9 } };
        };
        const QJsonObject an{
            { QStringLiteral("phases"), QJsonArray{ ph(Phase::Address, 100'000), ph(Phase::Top, 300'000),
                                                    ph(Phase::Impact, 500'000), ph(Phase::Finish, 900'000) } },
            { QStringLiteral("metrics"), QJsonArray{ QJsonObject{
                  { QStringLiteral("key"), QStringLiteral("leadArmFlexion") }, { QStringLiteral("unit"), QStringLiteral("°") },
                  { QStringLiteral("t_us"), t }, { QStringLiteral("value"), v }, { QStringLiteral("routeId"), QStringLiteral("faceOn") } } } } };
        bool wrote = QDir().mkpath(swingC);
        {
            QFile o(swingC + QStringLiteral("/swing.json"));
            const QByteArray bytes = QJsonDocument(QJsonObject{ { QStringLiteral("analysis"), an } }).toJson(QJsonDocument::Compact);
            wrote = wrote && o.open(QIODevice::WriteOnly | QIODevice::Truncate) && o.write(bytes) == bytes.size();
        }
        check(wrote, "a swing with a face-on lead elbow staged");
        const QString id = QStringLiteral("m_leadElbowFoldAfterImpact");
        const QMap<QString, QByteArray> beforeC = snapshot(sessC);
        const std::vector<measure_dump::Row> rows = rowsOf(sessC, swingC, pack, norms, { id }, policy);
        const measure_dump::Row *row = nullptr;
        for (const measure_dump::Row &r : rows)
            if (r.measure == id) row = &r;
        std::printf("  dump: %s\n", row ? qPrintable(measure_dump::csvNumber(row->value)) : "(no row)");
        check(row && std::fabs(row->value - 14.0) < 1e-9, "the dump reads the fold after impact (14°)");
        check(snapshot(sessC) == beforeC, "…without writing a sidecar");
        const LiveMeasureSource values(pinpoint::PhaseGridStore::readForMeasures(swingC, pack.measures, pinpoint::SidecarPolicy::ParseAndWrite), pack);
        const std::optional<IMeasureValueSource::Value> app = values.value(id);
        check(app && row && sameNumber(row->value, app->value), "…and agrees with the owner's reader");
    }

    std::printf("\n%s (%d failure%s)\n", g_fail == 0 ? "ALL PASS" : "FAILURES", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
