// Reading a MEASURE off a stored swing (src/Diagnostics/model/measure_sample.h).
//
// This is the half of norm_measure_source.h that nothing implemented until stage 6: the corridor
// editor's live histogram is the safety mechanism against a corridor that grades everyone Action,
// and it only works if there are real numbers under the band.
//
// Four behaviours carry it, each because its failure is silent:
//
//   1. A phase the segmenter never found yields NOTHING, not a nearest-sample guess. A measure
//      graded off a fabricated phase is a confident wrong answer, and the sidecar would cache it.
//   2. Extremum finds a peak the endpoints cannot see. That is the entire reason Extremum is
//      first-class (metric_reducer.h) — a pelvis that sways and recovers before the next phase is
//      invisible to At() and Delta().
//   3. An anchored Extremum is the SIGNED deviation, not |value - anchor|. An absolute deviation
//      cannot carry a `sense`, and every anchored Extremum in the shipped pack means the signed
//      reading.
//   4. The sidecar round-trips exactly AND refuses a stale guard. A cache that answered from a
//      superseded swing.json would be wrong in a way nothing on screen could reveal. A copy that kept
//      the document's mtime only to the whole second is NOT stale (issue #174).
//   5. A span extreme is the extreme of the WINDOWED MEAN, so one wild sample cannot be a peak
//      (schema 3, design §5.2) — and the engine's answer is the SAME NUMBER series_reduce.h gives
//      the review chart, checked here by calling reduceExtremum directly on the same fixture. The
//      corridor is authored by looking at the chart, so if those two ever drifted the band would be
//      drawn around a number the engine never grades against, and both surfaces would look fine.
//
//   cmake --build build/analyzer-tests --target measure_sample_test
//   ctest --test-dir build/analyzer-tests -R measure_sample --output-on-failure

#include "../model/measure_sample.h"
#include "../../Stores/swing_store.h"   // LazyDocument: the parse shared with the summary reader
#include "../../Stores/phase_grid_store.h"   // the phase grid's file door (P-3)

#include "../../Vocabulary/Metrics/series_reduce.h"
#include "../../Vocabulary/Metrics/line_angle.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "../../Core/tests/isolated_stores.h"   // #187: the suite links pp_stores, whose stores read the settings

using namespace pinpoint::analysis;

// THE FOLDER READ OF A SWING'S GRID, as this suite has always called it, AND THE KEEP OF WHAT IT REBUILT. The grid's file
// door writes nothing (the shot-ownership plan's phase 5): a grid a read parsed is kept by the shot's Shot, under the stamp
// of that parse and only while that document is still current (RecordingRepository::writeShotCaches, tested with its lock
// and archive window in session_diagnostics_test). This suite links no Shot, so `writeSidecar` true makes that keep here,
// with the door's own write, so the cases below read as before.
static SwingPhaseGrid readPhaseGrid(const QString &swingDir, bool writeSidecar = true, const PhaseGridConfig &cfg = {})
{
    pinpoint::SwingStore::LazyDocument doc(swingDir);
    const SwingPhaseGrid g = pinpoint::PhaseGridStore::read(swingDir, pinpoint::sidecarPolicyOf(writeSidecar), cfg, &doc);
    if (writeSidecar && doc.loaded() && doc.stillCurrent())
        (void)pinpoint::PhaseGridStore::write(swingDir, g, doc.parsedInfo().size, doc.parsedInfo().mtimeMs);
    return g;
}

static int  g_fail = 0;
static void check(bool c, const char *label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", label);
    if (!c) ++g_fail;
}
static void near(double a, double b, const char *label, double tol = 1e-9)
{
    const bool ok = std::fabs(a - b) <= tol;
    std::printf("  [%s] %s (got %.6f, want %.6f)\n", ok ? "PASS" : "FAIL", label, a, b);
    if (!ok) ++g_fail;
}

namespace {

QJsonObject phaseEvent(Phase p, qint64 tUs)
{
    QJsonObject o;
    o.insert(QStringLiteral("phase"), int(p));
    o.insert(QStringLiteral("t_us"),  tUs);
    o.insert(QStringLiteral("conf"),  0.9);
    return o;
}

// A metric curve sampled every 1 ms over [0, spanUs], value = f(t_us).
QJsonObject metricCurve(const QString &key, const QString &unit, qint64 spanUs,
                        double (*f)(qint64))
{
    QJsonArray t, v;
    for (qint64 x = 0; x <= spanUs; x += 1000) {
        t.append(qint64(x));
        v.append(f(x));
    }
    QJsonObject o;
    o.insert(QStringLiteral("key"),   key);
    o.insert(QStringLiteral("unit"),  unit);
    o.insert(QStringLiteral("t_us"),  t);
    o.insert(QStringLiteral("value"), v);
    return o;
}

// Flat at 10 everywhere a phase is read, with a trough to -20 and a crest to +30 buried strictly
// BETWEEN P4 and P7. Both excursions are invisible to At() and Delta() at every phase — which is
// the whole point of the Extremum assertions below.
double dipCurve(qint64 t)
{
    if (t <   500'000) return  10.0;
    if (t <   600'000) return  10.0 - 30.0 * double(t -   500'000) / 100'000.0;   // -> -20
    if (t <   700'000) return -20.0 + 30.0 * double(t -   600'000) / 100'000.0;   // -> +10
    if (t <   800'000) return  10.0 + 20.0 * double(t -   700'000) / 100'000.0;   // -> +30
    if (t <   900'000) return  30.0 - 20.0 * double(t -   800'000) / 100'000.0;   // -> +10
    return 10.0;
}

double rampCurve(qint64 t) { return double(t) / 100'000.0; }   // 1 at 100 ms, 11 at 1100 ms

// ── The dip fixture's P4→P7 span extremes under the WINDOWED-MEAN rule ───────────────────────────
//
// Derived, not observed, because a number copied out of a failing run pins nothing. The window is
// tuned::reduce::kExtremumWindowUs = 40 ms centred, so ±20 ms, and the curve is sampled every 1 ms:
// 41 samples per window.
//
// These three survive both of reduceExtremum's semantics — the unclamped window, and the clamped
// ≥3-sample window — BY CONSTRUCTION, and that is why the fixture is shaped this way: every extreme
// here sits 200 ms inside its span, so no window is ever truncated by the search bounds, and 41
// samples is far past any minimum. Only the RAMP's span extremes move under clamping (its extremes
// are its endpoints, e.g. P1→P4 min 1.00 → 1.10), and nothing below asserts those as constants —
// the agreement block compares engine to reducer, which holds either way.
//
// The trough is a symmetric tent apexing at −20 at 600 ms with slope 0.3 per ms, so the mean is
// lowest with the window centred exactly on the apex: the 20 samples either side run −14.0 … −19.7
// in 0.3 steps, giving 2·(20·−14 − 0.3·190) + (−20) = −694 over 41 samples.
//   BEFORE (raw-sample extreme): −20.0 exactly, the apex itself.
constexpr double kDipSpanMin = -694.0 / 41.0;    // −16.926829…
// The crest is the same shape apexing at +30 at 800 ms with slope 0.2 per ms:
// 2·(20·26 + 0.2·190) + 30 = 1146 over 41.
//   BEFORE: +30.0 exactly.
constexpr double kDipSpanMax = 1146.0 / 41.0;    //  27.951220…
// With 595…605 ms masked the apex is gone and the deepest window is the one centred on the nearest
// surviving sample (594 ms, symmetrically 606 ms): 30 valid samples summing to −472.2.
//   BEFORE: −18.2, the deepest surviving SAMPLE.
constexpr double kDipSpanMinMasked = -472.2 / 30.0;   // −15.74

// A borrowed view of one metric object's curve, so a test can call the SHARED reducer on exactly the
// samples buildPhaseGrid fed it. The vectors must outlive the view, hence the out-parameters.
SeriesView viewOfMetric(const QJsonObject &metric, std::vector<int64_t> &t,
                        std::vector<double> &v)
{
    const QJsonArray tArr = metric.value(QStringLiteral("t_us")).toArray();
    const QJsonArray vArr = metric.value(QStringLiteral("value")).toArray();
    const int        n    = std::min(tArr.size(), vArr.size());
    t.clear();
    v.clear();
    for (int i = 0; i < n; ++i) {
        t.push_back(tArr.at(i).toVariant().toLongLong());
        v.push_back(vArr.at(i).toDouble());
    }
    SeriesView s;
    s.t = t.data();
    s.v = v.data();
    s.n = t.size();
    return s;
}

QJsonObject metricNamed(const QJsonObject &analysis, const QString &key)
{
    for (const QJsonValue &mv : analysis.value(QStringLiteral("metrics")).toArray())
        if (mv.toObject().value(QStringLiteral("key")).toString() == key)
            return mv.toObject();
    return {};
}

// The same curve plus the parallel `valid` mask of design 5.1: 0 on every sample inside
// [fromUs, toUs] (inclusive), 1 elsewhere. A 0 marks a sample the producer BRIDGED across a gated
// or absent run — the value is interpolation, not measurement, so no reducer may read it.
//
// Synthetic on purpose. The fixtures under tests/data are recorded swings and must keep saying what
// they said; a mask nobody recorded has to be built here.
QJsonObject metricCurveMasked(const QString &key, const QString &unit, qint64 spanUs,
                              double (*f)(qint64), qint64 fromUs, qint64 toUs)
{
    QJsonObject o = metricCurve(key, unit, spanUs, f);
    QJsonArray  valid;
    for (qint64 x = 0; x <= spanUs; x += 1000)
        valid.append((x >= fromUs && x <= toUs) ? 0 : 1);
    o.insert(QStringLiteral("valid"), valid);
    return o;
}

// A flat curve at 4.0 sampled every 8 ms (the pose grid's DENSE spacing) with exactly ONE sample
// replaced by 99 — the Phase 1 spike, the shape the design was written about. 696 ms is chosen
// because it is on the 8 ms grid, sits strictly inside the P4→P7 span, and is more than a phase
// window away from every phase instant, so the spike can only ever reach the SPANS. If it also
// moved a phase median the test would be proving two things and pinning neither.
QJsonObject metricSpike(const QString &key, const QString &unit)
{
    QJsonArray t, v;
    for (qint64 x = 0; x <= 1'200'000; x += 8'000) {
        t.append(qint64(x));
        v.append(x == 696'000 ? 99.0 : 4.0);
    }
    QJsonObject o;
    o.insert(QStringLiteral("key"),   key);
    o.insert(QStringLiteral("unit"),  unit);
    o.insert(QStringLiteral("t_us"),  t);
    o.insert(QStringLiteral("value"), v);
    return o;
}

// Replace one metric object in an analysis by key. The fixture is shared, so every masked case below
// is "the same swing with one channel masked" rather than a second fixture that could drift.
QJsonObject withMetric(QJsonObject an, const QJsonObject &replacement)
{
    const QString key = replacement.value(QStringLiteral("key")).toString();
    QJsonArray    ms  = an.value(QStringLiteral("metrics")).toArray();
    for (int i = 0; i < ms.size(); ++i)
        if (ms.at(i).toObject().value(QStringLiteral("key")).toString() == key)
            ms.replace(i, replacement);
    an.insert(QStringLiteral("metrics"), ms);
    return an;
}

// P1 / P4 / P7 — the three phases the local corpus actually carries on every swing, so the fixture
// has the shape real data has.
//
// The curve deliberately extends 100 ms PAST P7 and starts 100 ms BEFORE P1, so every phase gets a
// SYMMETRIC ±15 ms median window. Sampling at a curve's own first or last point truncates the
// window to one side and biases the median inward — real behaviour, asserted on its own below, but
// mixing it into the reducer arithmetic would test two things at once and pin neither.
QJsonObject fixtureAnalysis()
{
    QJsonArray phases;
    phases.append(phaseEvent(Phase::Address,   100'000));
    phases.append(phaseEvent(Phase::Top,       400'000));
    phases.append(phaseEvent(Phase::Impact,  1'100'000));

    QJsonArray metrics;
    metrics.append(metricCurve(QStringLiteral("pelvisSway"),     QStringLiteral("mm"), 1'200'000, dipCurve));
    metrics.append(metricCurve(QStringLiteral("thoraxRotation"), QStringLiteral("°"),  1'200'000, rampCurve));

    QJsonObject an;
    an.insert(QStringLiteral("phases"),  phases);
    an.insert(QStringLiteral("metrics"), metrics);
    return an;
}

// A DEGENERATE metric: no curve at all, just one labelled scalar. This is the
// representation every point-in-time producer uses (foot_metrics.h, tempo_metrics.cpp,
// and shaft_plane's ShaftPlaneStage), and it reduces by a different code path from a
// sampled curve — buildPhaseGrid's `labelled` fallback rather than a windowed median.
QJsonObject metricScalar(const QString &key, const QString &unit,
                         Phase phase, qint64 tUs, double value)
{
    QJsonObject ps;
    ps.insert(QStringLiteral("phase"), int(phase));
    ps.insert(QStringLiteral("t_us"),  tUs);
    ps.insert(QStringLiteral("value"), value);

    QJsonObject o;
    o.insert(QStringLiteral("key"),          key);
    o.insert(QStringLiteral("unit"),         unit);
    o.insert(QStringLiteral("t_us"),         QJsonArray{});
    o.insert(QStringLiteral("value"),        QJsonArray{});
    o.insert(QStringLiteral("phaseSamples"), QJsonArray{ ps });
    return o;
}

Reducer at(Phase p)
{
    Reducer r;
    r.kind   = ReducerKind::At;
    r.anchor = p;
    return r;
}

Reducer delta(Phase from, Phase to)
{
    Reducer r;
    r.kind   = ReducerKind::Delta;
    r.anchor = from;
    r.window = { from, to };
    return r;
}

Reducer rate(Phase from, Phase to)
{
    Reducer r = delta(from, to);
    r.kind    = ReducerKind::Rate;
    return r;
}

Reducer extremum(Phase from, Phase to, ExtremumSense s, std::optional<Phase> anchor = std::nullopt)
{
    Reducer r;
    r.kind   = ReducerKind::Extremum;
    r.window = { from, to };
    r.sense  = s;
    r.anchor = anchor;
    return r;
}

} // namespace

int main()
{
    pinpoint::test::IsolatedStores stores;   // #187: every per-user store points at a scratch folder, first
    std::printf("measure_sample_test\n");

    const SwingPhaseGrid grid = buildPhaseGrid(fixtureAnalysis());

    // ── The grid itself ─────────────────────────────────────────────────────
    std::printf("\ngrid construction\n");
    check(grid.metrics.size() == 2, "both metrics present");
    const MetricPhaseGrid *sway = grid.metric(QStringLiteral("pelvisSway"));
    check(sway != nullptr, "pelvisSway resolves by key");
    check(grid.metric(QStringLiteral("noSuchMetric")) == nullptr, "unknown key resolves to nothing");
    if (sway) {
        check(sway->values.size() == 3, "three segmented phases yield three values");
        check(sway->spans.size() == 2, "three values yield two adjacent spans");
        check(sway->unit == QStringLiteral("mm"), "unit carried through");
        check(sway->at(Phase::Release) == nullptr, "an unsegmented phase has no value");
    }

    // ── At ──────────────────────────────────────────────────────────────────
    std::printf("\nat\n");
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"), at(Phase::Address)).value_or(-999), 10.0,
         "at P1 reads the windowed median");
    near(reduceOverGrid(grid, QStringLiteral("thoraxRotation"), at(Phase::Top)).value_or(-999), 4.0,
         "at P4 on the ramp");
    check(!reduceOverGrid(grid, QStringLiteral("pelvisSway"), at(Phase::Finish)).has_value(),
          "at an UNSEGMENTED phase is unavailable, not a nearest-sample guess");
    check(!reduceOverGrid(grid, QStringLiteral("nope"), at(Phase::Address)).has_value(),
          "at on a metric the swing does not carry is unavailable");

    // ── A labelled scalar at a phase the LADDER does not carry ──────────────
    // m_transitionPlaneDelta reduces `at` the `transition` anchor, and real swings
    // do not reliably emit a Transition event — the observed ladder on a corpus
    // swing runs Address/Takeaway/ShaftParallelBack/MidBackswing/Top/… with no
    // Transition at all. What binds the reducer is therefore the PHASE LABEL the
    // producer stamps on its own phaseSample, not anything the segmenter found.
    // Pin both halves: the label resolves, and the timestamp alone does not.
    // Stamping Phase::Top here (the same instant) would silently resolve nothing.
    {
        QJsonObject an = fixtureAnalysis();
        QJsonArray metrics = an.value(QStringLiteral("metrics")).toArray();
        metrics.append(metricScalar(QStringLiteral("transitionPlaneDelta"),
                                    QStringLiteral("°"), Phase::Transition, 400'000, 13.76));
        an.insert(QStringLiteral("metrics"), metrics);
        const SwingPhaseGrid g = buildPhaseGrid(an);

        near(reduceOverGrid(g, QStringLiteral("transitionPlaneDelta"),
                            at(Phase::Transition)).value_or(-999), 13.76,
             "a labelled scalar resolves `at` its own phase, with no ladder event there");
        check(!reduceOverGrid(g, QStringLiteral("transitionPlaneDelta"),
                              at(Phase::Top)).has_value(),
              "...and NOT at the segmented phase sharing its timestamp — the label binds");
    }

    // ── Delta and Rate ──────────────────────────────────────────────────────
    std::printf("\ndelta / rate\n");
    near(reduceOverGrid(grid, QStringLiteral("thoraxRotation"),
                        delta(Phase::Address, Phase::Impact)).value_or(-999), 10.0,
         "delta P1->P7 on the ramp");
    near(reduceOverGrid(grid, QStringLiteral("thoraxRotation"),
                        delta(Phase::Top, Phase::Impact)).value_or(-999), 7.0,
         "delta runs from the ANCHOR, not the window start");
    near(reduceOverGrid(grid, QStringLiteral("thoraxRotation"),
                        rate(Phase::Address, Phase::Impact)).value_or(-999), 10.0,
         "rate divides by elapsed SECONDS (10 deg over 1.0 s)");
    check(!reduceOverGrid(grid, QStringLiteral("thoraxRotation"),
                          delta(Phase::Address, Phase::Release)).has_value(),
          "delta to an unsegmented end is unavailable");

    // The median window is TRUNCATED at a curve's own endpoints — a real property of the
    // convention, pinned here rather than left to surprise someone. A phase landing on the last
    // sample sees only the preceding half-window, so the median is biased inward: on a ramp
    // reaching 12.0 at 1200 ms, the last 15 ms average to 11.925, not 12.0.
    std::printf("\nendpoint truncation\n");
    {
        QJsonObject an = fixtureAnalysis();
        QJsonArray  ph;
        ph.append(phaseEvent(Phase::Impact, 1'200'000));   // exactly the curve's last sample
        an.insert(QStringLiteral("phases"), ph);
        const SwingPhaseGrid g = buildPhaseGrid(an);
        near(reduceOverGrid(g, QStringLiteral("thoraxRotation"), at(Phase::Impact)).value_or(-999),
             11.925, "a one-sided window biases the median inward, and says so");
    }

    // ── Extremum ────────────────────────────────────────────────────────────
    std::printf("\nextremum\n");
    // The trough bottoms at -20 and the crest tops at +30, both strictly between P4 (400 ms) and
    // P7 (1100 ms). Every phase reads 10, so ONLY the span aggregation can see either.
    //
    // The REPORTED extreme is the windowed mean at the apex, not the apex sample (schema 3): -16.93
    // rather than -20, and +27.95 rather than +30, both derived above. A tent 100 ms wide loses
    // about 3 of its 30 to a 40 ms window, which is the honest cost of the rule — a real excursion
    // is still nearly all there, while a one-sample spike (below) loses four fifths of itself.
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                        extremum(Phase::Top, Phase::Impact, ExtremumSense::Min)).value_or(-999),
         kDipSpanMin, "extremum finds a trough NO endpoint sees");
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"), at(Phase::Top)).value_or(-999), 10.0,
         "…and P4 really does read 10, so the trough was not free");
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"), at(Phase::Impact)).value_or(-999), 10.0,
         "…nor does P7 give it away");
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                        extremum(Phase::Top, Phase::Impact, ExtremumSense::Max)).value_or(-999),
         kDipSpanMax, "the max over the same window is the crest, equally invisible to the endpoints");
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                        extremum(Phase::Address, Phase::Top, ExtremumSense::Min)).value_or(-999),
         10.0, "a window that ENDS before the dip does not see it");

    // Anchored: signed deviation from the anchor's value, NOT |value - anchor|. Under an absolute
    // reading the Min below would be 0 (the flat stretch is exactly at the anchor); signed, it is
    // the trough's distance beneath address.
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                        extremum(Phase::Top, Phase::Impact, ExtremumSense::Min, Phase::Address))
             .value_or(-999),
         kDipSpanMin - 10.0, "anchored extremum is the SIGNED deviation (trough - 10), not |.|");
    near(reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                        extremum(Phase::Top, Phase::Impact, ExtremumSense::Max, Phase::Address))
             .value_or(-999),
         kDipSpanMax - 10.0, "…and the Max tail of the same anchored window");
    check(!reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                          extremum(Phase::Top, Phase::Finish, ExtremumSense::Min)).has_value(),
          "extremum over a window whose end was never segmented is unavailable");

    // ── ONE WILD SAMPLE IS NOT A PEAK ───────────────────────────────────────
    //
    // The case the whole of design §5.2 exists for. Before this, a span's extreme was the extreme
    // RAW SAMPLE, so a single frame of pose noise became the cached peak, got graded against a
    // corridor, and printed on the card as the golfer's number. Nothing about a max says how long
    // its value was held, so nothing could tell that reading from a real excursion.
    //
    // Arithmetic, so this pins a rule and not a run: the curve is flat at 4.0 every 8 ms with one
    // sample at 99. A ±20 ms window on an 8 ms grid holds offsets 0, ±8, ±16 — FIVE samples — so the
    // best any window can do with one spike in it is (4·4 + 99) / 5 = 4 + 95/5 = 23. It is attained:
    // every centre within 16 ms of the spike sees exactly 5 samples, one of them 99.
    std::printf("\nthe spike: a peak has to be there for 40 ms\n");
    {
        QJsonObject an      = fixtureAnalysis();
        QJsonArray  metrics = an.value(QStringLiteral("metrics")).toArray();
        metrics.append(metricSpike(QStringLiteral("spiked"), QStringLiteral("%")));
        an.insert(QStringLiteral("metrics"), metrics);
        const SwingPhaseGrid   g = buildPhaseGrid(an);
        const MetricPhaseGrid *m = g.metric(QStringLiteral("spiked"));

        check(m != nullptr && m->values.size() == 3 && m->spans.size() == 2,
              "the spiked metric grids over the same three phases");
        if (m) {
            near(m->values[0].value, 4.0, "the spike is far from every phase window: P1 reads 4");
            near(m->values[2].value, 4.0, "…and so does P7");
            // spans[1] is P4->P7, the span the spike sits inside.
            near(m->spans[1].max, 23.0, "the span max is the windowed-mean bound, 4 + 95/5");
            check(m->spans[1].max < 30.0,
                  "…which is WELL below the 99 the raw-sample rule would have cached");
            near(m->spans[1].min, 4.0, "…and the min is the flat curve, untouched by the spike");
            near(m->spans[0].max, 4.0, "the span the spike is NOT in stays flat");
        }
        near(reduceOverGrid(g, QStringLiteral("spiked"),
                            extremum(Phase::Top, Phase::Impact, ExtremumSense::Max)).value_or(-999),
             23.0, "…and that is the number a Measure reduces to, not 99");
    }

    // ── CARD-VS-ENGINE AGREEMENT, UNCONDITIONALLY ───────────────────────────
    //
    // Design §7 item 5: for every authored extremum measure the chart summary over the same window
    // must report the same number. The chart calls reduceExtremum once over the window; the engine
    // aggregates the cached spans. Those must be the SAME number for every metric, every window and
    // both senses — no exemptions, which is the point. An earlier version of this block excused
    // itself with "equality holds where the span extreme dominates the endpoint medians", and that
    // exemption WAS the defect: the engine seeded its aggregate with ±15 ms medians, so on a real
    // swing it disagreed with the card on 36 of 170 cases and by up to 9.4°.
    //
    // Three properties make the equality exact, and each is a decision in measure_sample.cpp:
    // the spans are CLOSED (so the union of their candidates is the window's candidate set), the
    // aggregate has NO endpoint seed (so only windowed means meet in the min/max), and min/max are
    // idempotent (so the shared boundary sample being in two spans changes nothing).
    std::printf("\nagreement with the shared reducer, every case\n");
    {
        const QJsonObject an = fixtureAnalysis();

        struct PhaseAtUs { Phase p; int64_t tUs; const char *name; };
        const PhaseAtUs kPhases[] = { { Phase::Address,  100'000, "P1" },
                                     { Phase::Top,      400'000, "P4" },
                                     { Phase::Impact, 1'100'000, "P7" } };
        const char *kMetrics[] = { "pelvisSway", "thoraxRotation" };

        ReduceConfig rc;                   // the engine's defaults, unmodified
        int cases = 0;

        for (const char *keyC : kMetrics) {
            const QString        key = QString::fromLatin1(keyC);
            std::vector<int64_t> ts;
            std::vector<double>  vs;
            const SeriesView     view = viewOfMetric(metricNamed(an, key), ts, vs);

            for (const PhaseAtUs &from : kPhases) {
                for (const PhaseAtUs &to : kPhases) {
                    if (to.tUs <= from.tUs)
                        continue;
                    for (const ExtremumSense sense : { ExtremumSense::Min, ExtremumSense::Max }) {
                        const bool wantMax = (sense == ExtremumSense::Max);

                        // The card's call: ONE reduction over the whole closed window.
                        const Reduced card = reduceExtremum(view, from.tUs, to.tUs, wantMax, rc);
                        // The engine's: the cached spans, aggregated.
                        const std::optional<double> eng =
                            reduceOverGrid(grid, key, extremum(from.p, to.p, sense));

                        char label[160];
                        std::snprintf(label, sizeof label, "%s %s->%s %s: engine == reduceExtremum",
                                      keyC, from.name, to.name, wantMax ? "max" : "min");
                        check(eng.has_value() && card.ok, label);
                        if (eng && card.ok)
                            near(*eng, card.value, label);
                        ++cases;

                        // The ANCHORED (signed-deviation) form too, since that is what the shipped
                        // pack authors: extremum - the anchor's own reduceAt median.
                        const Reduced anchor = reduceAt(view, from.tUs, rc);
                        const std::optional<double> engA =
                            reduceOverGrid(grid, key, extremum(from.p, to.p, sense, from.p));
                        if (anchor.ok && card.ok) {
                            std::snprintf(label, sizeof label,
                                          "%s %s->%s %s anchored: == extremum - reduceAt(anchor)",
                                          keyC, from.name, to.name, wantMax ? "max" : "min");
                            check(engA.has_value(), label);
                            if (engA)
                                near(*engA, card.value - anchor.value, label);
                        }

                        // And the phase values themselves are the shared reducer's, not a second
                        // median convention living in the engine.
                        const std::optional<double> engAt = reduceOverGrid(grid, key, at(to.p));
                        const Reduced               cardAt = reduceAt(view, to.tUs, rc);
                        if (cardAt.ok) {
                            std::snprintf(label, sizeof label, "%s at %s: engine == reduceAt",
                                          keyC, to.name);
                            check(engAt.has_value(), label);
                            if (engAt)
                                near(*engAt, cardAt.value, label);
                        }
                    }
                }
            }
        }
        check(cases == 12, "all 2 metrics x 3 windows x 2 senses were actually exercised");
    }

    // ── TWO PHASES AT ONE INSTANT ───────────────────────────────────────────
    //
    // Not hypothetical: the rich_7iron corpus fixture segments Address and Takeaway at the same
    // t_us. Two things have to hold, and both failed before schema 4.
    //
    // The span between them is ZERO-WIDTH and must not be stored. [t, t] is not a search window —
    // it holds one candidate scored over a near-raw reading — so caching it drops a different
    // smoothing scale into an aggregate that is otherwise all 40 ms windowed means. On rich_7iron
    // that one span was the whole of the worst disagreement with the card, 9.4° on
    // shaftAngleVsHorizontal P1->P4.
    //
    // And the two values must come out in DOCUMENT order, which is what stable_sort buys: an
    // unstable sort over equal keys orders them however the implementation feels like, so the same
    // swing.json could grid to two different sidecars on two machines.
    std::printf("\ntwo phases at one instant\n");
    {
        QJsonArray phases;
        phases.append(phaseEvent(Phase::Address,   100'000));
        phases.append(phaseEvent(Phase::Takeaway,  100'000));   // the same instant, as rich_7iron
        phases.append(phaseEvent(Phase::Top,       400'000));
        phases.append(phaseEvent(Phase::Impact,  1'100'000));

        QJsonObject an = fixtureAnalysis();
        an.insert(QStringLiteral("phases"), phases);
        const SwingPhaseGrid   g = buildPhaseGrid(an);
        const MetricPhaseGrid *m = g.metric(QStringLiteral("pelvisSway"));

        check(m != nullptr && m->values.size() == 4, "both coincident phases get a value");
        check(m != nullptr && m->spans.size() == 2,
              "the zero-width span between them is NOT stored: 4 values, 2 spans");
        if (m) {
            check(m->values[0].phase == Phase::Address && m->values[1].phase == Phase::Takeaway,
                  "coincident phases keep DOCUMENT order — stable_sort, not sort");
            bool degenerate = false;
            for (const PhaseGridSpan &sp : m->spans)
                if (sp.from == sp.to) degenerate = true;
            check(!degenerate, "no stored span begins and ends at the same phase");
        }

        // And the card still agrees across the window that contains the coincident pair.
        std::vector<int64_t> ts;
        std::vector<double>  vs;
        const SeriesView     view = viewOfMetric(metricNamed(an, QStringLiteral("pelvisSway")),
                                                 ts, vs);
        ReduceConfig rc;
        near(reduceOverGrid(g, QStringLiteral("pelvisSway"),
                            extremum(Phase::Address, Phase::Impact, ExtremumSense::Min))
                 .value_or(-999),
             reduceExtremum(view, 100'000, 1'100'000, /*wantMax=*/false, rc).value,
             "…and P1->P7 still equals the card across the coincident pair");
        near(reduceOverGrid(g, QStringLiteral("pelvisSway"),
                            extremum(Phase::Address, Phase::Impact, ExtremumSense::Max))
                 .value_or(-999),
             reduceExtremum(view, 100'000, 1'100'000, /*wantMax=*/true, rc).value,
             "…in the max sense too");
    }

    // ── phaseSamples: the only data a whole class of metric has ─────────────
    //
    // Every setup metric in a real swing.json (stanceWidth, ballPosition, tempoRatio, foot flare,
    // toe line) ships with an EMPTY curve and nothing but phaseSamples. A builder that read only
    // `value[]` produced nothing for all of them, and the symptom is indistinguishable from "no
    // swing carries this measure" — which is exactly how it was missed.
    std::printf("\nphaseSamples fallback\n");
    {
        QJsonArray ps;
        QJsonObject s1;
        s1.insert(QStringLiteral("phase"), int(Phase::Address));
        s1.insert(QStringLiteral("t_us"),  100'000);
        s1.insert(QStringLiteral("value"), 41.5);
        ps.append(s1);
        // A phase the LADDER does not carry, labelled by the metric's own producer.
        QJsonObject s2;
        s2.insert(QStringLiteral("phase"), int(Phase::Delivery));
        s2.insert(QStringLiteral("t_us"),  900'000);
        s2.insert(QStringLiteral("value"), 12.0);
        ps.append(s2);

        QJsonObject curveless;
        curveless.insert(QStringLiteral("key"),          QStringLiteral("stanceWidth"));
        curveless.insert(QStringLiteral("unit"),         QStringLiteral("%"));
        curveless.insert(QStringLiteral("t_us"),         QJsonArray{});
        curveless.insert(QStringLiteral("value"),        QJsonArray{});
        curveless.insert(QStringLiteral("phaseSamples"), ps);

        QJsonObject an      = fixtureAnalysis();
        QJsonArray  metrics = an.value(QStringLiteral("metrics")).toArray();
        metrics.append(curveless);
        an.insert(QStringLiteral("metrics"), metrics);

        const SwingPhaseGrid g = buildPhaseGrid(an);
        check(g.metric(QStringLiteral("stanceWidth")) != nullptr,
              "a metric with an EMPTY curve is still in the grid");
        near(reduceOverGrid(g, QStringLiteral("stanceWidth"), at(Phase::Address)).value_or(-999),
             41.5, "…and reads its phaseSample");
        near(reduceOverGrid(g, QStringLiteral("stanceWidth"), at(Phase::Delivery)).value_or(-999),
             12.0, "a phaseSample at a phase the LADDER lacks is still answerable");
        check(!reduceOverGrid(g, QStringLiteral("stanceWidth"), at(Phase::Top)).has_value(),
              "…but a phase with neither curve nor phaseSample stays unavailable");

        // THE WHOLE-AGGREGATION FALLBACK, on the class of metric that needs it. stanceWidth has no
        // curve at all, so no span can answer and none is stored — yet an Extremum over its two
        // labelled phases must still report the better of them rather than darkening the measure.
        // This used to happen per span, which meant medians leaked into aggregates that had real
        // windowed-mean answers elsewhere; hoisted into reduceOverGrid it fires only here, where
        // there is genuinely nothing else.
        check(g.metric(QStringLiteral("stanceWidth")) != nullptr
                  && g.metric(QStringLiteral("stanceWidth"))->spans.empty(),
              "a curveless metric stores NO span — there is no interval to search");
        near(reduceOverGrid(g, QStringLiteral("stanceWidth"),
                            extremum(Phase::Address, Phase::Delivery, ExtremumSense::Min))
                 .value_or(-999),
             12.0, "…and its Extremum still answers, from the endpoint values, as a last resort");
        near(reduceOverGrid(g, QStringLiteral("stanceWidth"),
                            extremum(Phase::Address, Phase::Delivery, ExtremumSense::Max))
                 .value_or(-999),
             41.5, "…in the max sense too");

        // The curve WINS where it has samples: one convention, not two. thoraxRotation carries a
        // real curve, so a contradictory phaseSample must not displace the median.
        QJsonArray  lie;
        QJsonObject l;
        l.insert(QStringLiteral("phase"), int(Phase::Top));
        l.insert(QStringLiteral("t_us"),  400'000);
        l.insert(QStringLiteral("value"), -999.0);
        lie.append(l);
        QJsonArray m2 = an.value(QStringLiteral("metrics")).toArray();
        for (int i = 0; i < m2.size(); ++i) {
            QJsonObject o = m2.at(i).toObject();
            if (o.value(QStringLiteral("key")).toString() == QLatin1String("thoraxRotation")) {
                o.insert(QStringLiteral("phaseSamples"), lie);
                m2.replace(i, o);
            }
        }
        an.insert(QStringLiteral("metrics"), m2);
        const SwingPhaseGrid g2 = buildPhaseGrid(an);
        near(reduceOverGrid(g2, QStringLiteral("thoraxRotation"), at(Phase::Top)).value_or(-999),
             4.0, "the windowed median WINS over a phaseSample where the curve has samples");
    }

    // ── The validity mask ───────────────────────────────────────────────────
    //
    // A `valid` 0 says the sample was BRIDGED across a gated or absent run, not measured (design
    // 5.1 / metric_channel.h). The curve keeps its continuity for the renderer; the number does not
    // get to be graded. Three things follow, and each fails silently if it is wrong: the median
    // must skip masked samples, a span's extremes must skip them, and a phase whose whole window is
    // masked must take the existing "no entry" path rather than reporting a bridged number.
    std::printf("\nvalidity mask\n");
    {
        // (a) The MEDIAN. P4 sits at 400 ms on a 1-ms ramp reading t/100 ms, so its +-15 ms window
        // spans 385..415 ms and medians to exactly 4.00. Mask 400..415 ms — the phase instant and
        // everything after it — and only 385..399 survive, 15 samples medianing to 3.92. Two
        // different numbers, so the skip cannot be a no-op that happens to agree.
        const SwingPhaseGrid masked = buildPhaseGrid(withMetric(
            fixtureAnalysis(),
            metricCurveMasked(QStringLiteral("thoraxRotation"), QStringLiteral("°"),
                              1'200'000, rampCurve, 400'000, 415'000)));
        near(reduceOverGrid(grid,   QStringLiteral("thoraxRotation"), at(Phase::Top)).value_or(-999),
             4.00, "unmasked, P4 medians the whole +-15 ms window");
        near(reduceOverGrid(masked, QStringLiteral("thoraxRotation"), at(Phase::Top)).value_or(-999),
             3.92, "masked, the bridged half of the window is not in the median");

        // (b) The SPAN EXTREMES. The dip bottoms at -20 at 600 ms, strictly between P4 and P7 and
        // invisible to both endpoints — it is the only thing the span aggregation can see. Mask
        // 595..605 ms and both the apex and its whole neighbourhood are gone: the deepest window is
        // the one centred on the nearest surviving sample, 594 ms (or 606 ms, symmetrically), and it
        // averages -15.74 over the 30 samples that remain inside it. A reducer that still answered
        // the unmasked -16.93 would be reading bridged samples and nothing else would show it.
        const SwingPhaseGrid dipMasked = buildPhaseGrid(withMetric(
            fixtureAnalysis(),
            metricCurveMasked(QStringLiteral("pelvisSway"), QStringLiteral("mm"),
                              1'200'000, dipCurve, 595'000, 605'000)));
        near(reduceOverGrid(grid, QStringLiteral("pelvisSway"),
                            extremum(Phase::Top, Phase::Impact, ExtremumSense::Min)).value_or(-999),
             kDipSpanMin, "unmasked, the trough reads the windowed mean at its apex");
        near(reduceOverGrid(dipMasked, QStringLiteral("pelvisSway"),
                            extremum(Phase::Top, Phase::Impact, ExtremumSense::Min)).value_or(-999),
             kDipSpanMinMasked,
             "masked, the extreme is the deepest VALID window, not one holding bridged samples");
        near(reduceOverGrid(dipMasked, QStringLiteral("pelvisSway"),
                            extremum(Phase::Top, Phase::Impact, ExtremumSense::Max)).value_or(-999),
             kDipSpanMax, "…and the crest, far from the mask, is untouched");
        near(reduceOverGrid(dipMasked, QStringLiteral("pelvisSway"), at(Phase::Top)).value_or(-999),
             10.0, "…as are the phase medians either side of it");

        // (c) A PHASE WHOSE WHOLE WINDOW IS MASKED gets NO ENTRY. Not a zero, not the nearest valid
        // sample: "assessed and fine" and "not assessed" are different statements. P1 is at 100 ms,
        // so masking 85..115 ms empties its window entirely, and pelvisSway carries no phaseSamples
        // to fall back on.
        const SwingPhaseGrid noP1 = buildPhaseGrid(withMetric(
            fixtureAnalysis(),
            metricCurveMasked(QStringLiteral("pelvisSway"), QStringLiteral("mm"),
                              1'200'000, dipCurve, 85'000, 115'000)));
        const MetricPhaseGrid *ms = noP1.metric(QStringLiteral("pelvisSway"));
        check(ms != nullptr && ms->at(Phase::Address) == nullptr,
              "a phase whose whole +-15 ms window is bridged has NO grid entry");
        check(!reduceOverGrid(noP1, QStringLiteral("pelvisSway"), at(Phase::Address)).has_value(),
              "…so reading it is unavailable, not a bridged number");
        check(ms != nullptr && ms->values.size() == 2 && ms->spans.size() == 1,
              "…and the grid re-spans over the two phases that remain");
        // The channel is not written off: the phases with valid windows still answer.
        near(reduceOverGrid(noP1, QStringLiteral("pelvisSway"), at(Phase::Impact)).value_or(-999),
             10.0, "…while P7, whose window is clean, still reads");

        // (d) ABSENT MEANS EVERY SAMPLE COUNTS. The key is written only when something is invalid
        // (the `sigma` discipline), so reading a swing that carries no mask must give EXACTLY the
        // grid an all-ones mask gives: that equivalence is what makes the mask additive, and it is
        // the reason a `valid` array appearing in a swing.json does not by itself change a number.
        // (It is no longer a claim about the previous RELEASE — schema 3 moved every span. The
        // `values` are untouched, and those are what the mask can reach.) An all-ones mask is never
        // written, but reading one has to be harmless, and comparing the serialised sidecars proves
        // it field by field rather than value by value.
        const SwingPhaseGrid allOnes = buildPhaseGrid(withMetric(
            fixtureAnalysis(),
            metricCurveMasked(QStringLiteral("pelvisSway"), QStringLiteral("mm"),
                              1'200'000, dipCurve, -2, -1)));   // no sample in [-2,-1] => all valid
        check(savePhaseGrid(allOnes, 1, 1) == savePhaseGrid(grid, 1, 1),
              "an all-valid mask grids byte-identically to no mask at all");

        // (e) A SHORT MASK IS NO MASK. `valid` is contractually parallel to `t_us`, so an array
        // that does not reach the end of the curve is a malformed document rather than a partial
        // statement — and there is no honest way to read one. Treating the missing tail as VALID
        // invents measurements nobody vouched for; treating it as INVALID throws away readings
        // nobody impeached; and either guess depends on assuming which end was truncated. So the
        // whole mask is ignored and the metric grids exactly as an unmasked one, which is the
        // answer that claims nothing. Pinned because the alternative fails silently: a mask short
        // by one would otherwise shift every sample's validity by one position.
        QJsonObject shortMask = metricCurveMasked(QStringLiteral("pelvisSway"),
                                                  QStringLiteral("mm"), 1'200'000, dipCurve,
                                                  595'000, 605'000);
        QJsonArray  trimmed = shortMask.value(QStringLiteral("valid")).toArray();
        trimmed.removeLast();                      // n - 1: one short of t_us
        shortMask.insert(QStringLiteral("valid"), trimmed);
        const SwingPhaseGrid shorted = buildPhaseGrid(withMetric(fixtureAnalysis(), shortMask));
        check(savePhaseGrid(shorted, 1, 1) == savePhaseGrid(grid, 1, 1),
              "a `valid` array one entry short of t_us is ignored entirely — the grid is the "
              "unmasked one, not the masked one shifted by a sample");
        // And it really is the UNMASKED answer, not a coincidence: the same mask at full length
        // moves the trough, which (b) above proved.
        near(reduceOverGrid(shorted, QStringLiteral("pelvisSway"),
                            extremum(Phase::Top, Phase::Impact, ExtremumSense::Min)).value_or(-999),
             kDipSpanMin, "…so the trough it would have masked is still there");
    }

    // ── A Measure, not just a reducer ───────────────────────────────────────
    std::printf("\nmeasure binding\n");
    {
        Measure m;
        m.id        = QStringLiteral("m_test");
        m.kind      = MeasureKind::Provided;
        m.metricKey = QStringLiteral("thoraxRotation");
        m.reducer   = at(Phase::Impact);
        near(reduceOverGrid(grid, m).value_or(-999), 11.0, "a Provided measure reduces by metricKey");

        Measure composed;
        composed.id      = QStringLiteral("m_composed");
        composed.kind    = MeasureKind::Composed;
        composed.reducer = at(Phase::Impact);
        check(!reduceOverGrid(grid, composed).has_value(),
              "a Composed measure names facets, not a catalogue key — unavailable here");
    }

    // ── Unsegmented swing ───────────────────────────────────────────────────
    std::printf("\nunsegmented swing\n");
    {
        QJsonObject an = fixtureAnalysis();
        an.insert(QStringLiteral("phases"), QJsonArray{});
        const SwingPhaseGrid g = buildPhaseGrid(an);
        check(g.isEmpty(), "no phases means nothing is producible — not a grid of zeroes");
    }

    // A phase int that is not a real enumerator must be dropped, never cast into its neighbour.
    std::printf("\nbad phase int\n");
    {
        QJsonObject an = fixtureAnalysis();
        QJsonArray  ph = an.value(QStringLiteral("phases")).toArray();
        QJsonObject bogus;
        bogus.insert(QStringLiteral("phase"), 99);
        bogus.insert(QStringLiteral("t_us"),  500'000);
        ph.append(bogus);
        an.insert(QStringLiteral("phases"), ph);
        const SwingPhaseGrid g = buildPhaseGrid(an);
        const MetricPhaseGrid *m = g.metric(QStringLiteral("pelvisSway"));
        check(m && m->values.size() == 3, "an unknown phase int is dropped, not admitted as a phase");
    }

    // ── Sidecar round-trip and its guard ────────────────────────────────────
    std::printf("\nsidecar\n");
    {
        const qint64 size = 12345, mtime = 1700000000000LL;
        SwingPhaseGrid src = grid;
        src.sessionId   = QStringLiteral("2026-07-10_Session_01");
        src.club        = QStringLiteral("7 IRON");
        src.ordinal     = 4;
        src.wallclockMs = 1700000001234LL;
        // schema 8: the swing's gate records ride along
        src.gatesVersion = 1;
        src.gates.push_back({ QStringLiteral("sequence.sightedBand"), QStringLiteral("ks.pelvis"), GateEffect::Bounded,
                              { { QStringLiteral("sightLostMs"), -129.0 } }, { { QStringLiteral("noEarlierThanMs"), 129.0 } }, {} });

        const QJsonObject doc = savePhaseGrid(src, size, mtime);

        bool ok = false;
        const SwingPhaseGrid back = loadPhaseGrid(doc, size, mtime, &ok);
        check(ok, "a matching guard loads");
        check(back.sessionId == src.sessionId && back.club == src.club
                  && back.ordinal == src.ordinal && back.wallclockMs == src.wallclockMs,
              "identity fields round-trip");
        check(back.metrics.size() == src.metrics.size(), "metric count round-trips");
        check(back.gatesVersion == 1 && back.gates.size() == 1 && back.gates[0].gate == QLatin1String("sequence.sightedBand")
                  && back.gates[0].effect == GateEffect::Bounded && back.gates[0].subject == QLatin1String("ks.pelvis"),
              "schema 8: the gate records round-trip through the sidecar");
        near(reduceOverGrid(back, QStringLiteral("pelvisSway"),
                            extremum(Phase::Top, Phase::Impact, ExtremumSense::Min)).value_or(-999),
             kDipSpanMin, "the trough survives the round-trip — spans are persisted, not recomputed");

        bool stale = true;
        const SwingPhaseGrid s1 = loadPhaseGrid(doc, size + 1, mtime, &stale);
        check(!stale && s1.isEmpty(), "a changed SIZE invalidates the cache");
        stale = true;
        const SwingPhaseGrid s2 = loadPhaseGrid(doc, size, mtime + 1, &stale);
        check(!stale && s2.isEmpty(), "a changed MTIME invalidates the cache");

        // A COPY KEEPS WHOLE SECONDS (issue #174). macOS's rsync -a (openrsync) brought 1794051638750 back as
        // 1794051638000: the same document, so the same grid. Only the document's side is relaxed, and only
        // within its second; a different second, or a document that still has its milliseconds, is a rewrite.
        {
            const qint64 stamped = mtime + 750;                       // the grid was built at …000750
            const QJsonObject atMs = savePhaseGrid(src, size, stamped);
            stale = false;
            const SwingPhaseGrid c1 = loadPhaseGrid(atMs, size, mtime, &stale);
            check(stale && !c1.isEmpty(), "a document copied to the whole second still matches its grid");
            stale = true;
            const SwingPhaseGrid c2 = loadPhaseGrid(atMs, size, mtime + 1000, &stale);
            check(!stale && c2.isEmpty(), "...but the NEXT whole second is a rewrite");
            stale = true;
            const SwingPhaseGrid c3 = loadPhaseGrid(atMs, size, mtime + 751, &stale);
            check(!stale && c3.isEmpty(), "...and so is a document that kept its milliseconds and moved by one");
            stale = true;
            const SwingPhaseGrid c4 = loadPhaseGrid(atMs, size + 1, mtime, &stale);
            check(!stale && c4.isEmpty(), "...and a copy of another size is another document");
            check(pinpoint::SwingStore::sameDocumentStamp(size, mtime, size, mtime)
                      && !pinpoint::SwingStore::sameDocumentStamp(size, mtime, size, mtime + 1)
                      && !pinpoint::SwingStore::sameDocumentStamp(size, mtime + 1000, size, mtime)
                      && pinpoint::SwingStore::sameDocumentStamp(size, mtime + 999, size, mtime),
                  "the stamp rule: exact, or the document's whole second; never the stamp's side relaxed");
        }

        QJsonObject future = doc;
        future.insert(QStringLiteral("schema"), kPhaseGridSchemaVersion + 1);
        stale = true;
        const SwingPhaseGrid s3 = loadPhaseGrid(future, size, mtime, &stale);
        check(!stale && s3.isEmpty(), "a NEWER schema is rebuilt, never partially read");

        // THE SCHEMA BUMP IS THE ONLY THING THAT RETIRES AN OLDER SIDECAR, and that is why it is
        // asserted rather than left to a code review. Schema 3 changed every span (the windowed-mean
        // extreme) and schema 4 changed them again (closed spans, no zero-width span, no
        // endpoint-median seed) — but neither rewrote a swing.json, so an old sidecar's size+mtime
        // guard still MATCHES. Without the bump every cached grid in the library would keep serving
        // superseded peaks to the corridor editor with nothing anywhere saying so.
        // Schema 5 (session_diagnostics_design.md §A8.3) added each value's measurement σ — additive,
        // numbers unchanged, but a v4 sidecar has no σ to serve, so it too must be retired.
        // Schema 6 (trunk_imu_sequence_grf_design.md §10.7 E3) added each metric's route: a v5
        // sidecar serves none, and "no route on either half" PERMITS a ratio, so a stale cache would
        // let through the cross-scale quotient the same-scale rule refuses.
        // Schema 7 (KB-18) added `withheld`: a v6 sidecar serves none, so a stale cache would let the
        // camera club peak fire the verdicts its producer withholds.
        // Schema 8 added the swing's gate records: a v7 sidecar serves none, so every refusal would read
        // as a plain missing metric (trust_and_gates_design.md §4.4).
        // Schema 9 (issue #1) moved the extremes at a masked end (the window's line read at its anchor,
        // clamped): a v8 sidecar's guard still matches, so only the bump retires them.
        // Schema 10 reads the two plane curves at the phase instant (fitted_curve.h).
        // Schema 11 (refactor 6.2): `club` is the shot's effective club, the board's correction included.
        check(kPhaseGridSchemaVersion == 11,
              "the sidecar schema is 11: the effective club, closed spans, no zero-width span, no endpoint seed, σ, route, withheld, gate records, masked-end extremes");
        for (const int old : { 2, 3, 8 }) {
            QJsonObject prev = doc;
            prev.insert(QStringLiteral("schema"), old);
            stale = true;
            const SwingPhaseGrid sPrev = loadPhaseGrid(prev, size, mtime, &stale);
            check(!stale && sPrev.isEmpty(),
                  old == 2   ? "…and a v2 sidecar is discarded despite a matching size+mtime guard"
                  : old == 3 ? "…and so is a v3 one, whose spans were the OTHER boundary convention"
                             : "…and a v8 one, whose extremes at a masked end were one-sided means");
        }

        // THE REDUCTION GUARD. size and mtime cannot see the reduction parameters, so sweeping one
        // leaves every sidecar in the library matching its swing.json byte-for-byte while holding
        // numbers computed the old way. That is the one failure a cache must not have: a wrong answer
        // wearing a valid guard. All three parameters that move a number are checked.
        {
            PhaseGridConfig wider;
            wider.extremumWindowUs = 80'000;
            stale = true;
            const SwingPhaseGrid sw = loadPhaseGrid(doc, size, mtime, &stale, wider);
            check(!stale && sw.isEmpty(),
                  "a sidecar built at a 40 ms extremum window is NOT served to an 80 ms run");

            PhaseGridConfig tighter;
            tighter.windowHalfUs = 8'000;
            stale = true;
            const SwingPhaseGrid st = loadPhaseGrid(doc, size, mtime, &stale, tighter);
            check(!stale && st.isEmpty(),
                  "…nor is a +-15 ms median grid served to a +-8 ms run");

            // minValidSamples is in the guard for a reason of its own: raising it makes phases
            // DISAPPEAR from the grid, so a cache built at 1 would re-admit every phase a run
            // configured for 3 had deliberately refused — the values AND the spans differ.
            PhaseGridConfig stricter;
            stricter.minValidSamples = 3;
            stale = true;
            const SwingPhaseGrid sv = loadPhaseGrid(doc, size, mtime, &stale, stricter);
            check(!stale && sv.isEmpty(),
                  "…nor is a 1-sample grid served to a run that demands 3 valid samples");

            // And the matching case still loads, so the guard is not simply refusing everything.
            stale = false;
            const SwingPhaseGrid ss = loadPhaseGrid(doc, size, mtime, &stale, PhaseGridConfig{});
            check(stale && !ss.isEmpty(), "…while the configuration it was built at still loads");
            check(sameGridReduction(ss.config, PhaseGridConfig{}),
                  "…and the loaded grid reports the reduction it is valid for");
        }
    }

    // ── The instrument ladder: Measure::preferKeys ──────────────────────────────
    //
    // A measure may name better instruments to try before its own key. The rule that carries the
    // weight is that the ladder walks until one ANSWERS, not until one EXISTS — a launch monitor
    // can report a shot and omit a column, and a preferred key that is present but silent at this
    // phase has to fall through rather than dark the measure.
    {
        const auto ladderMeasure = [](const char *own, std::initializer_list<const char *> prefer) {
            Measure m;
            m.id             = QStringLiteral("m_test");
            m.kind           = MeasureKind::Provided;
            m.metricKey      = QString::fromLatin1(own);
            for (const char *k : prefer) m.preferKeys << QString::fromLatin1(k);
            m.reducer.kind   = ReducerKind::At;
            m.reducer.anchor = Phase::Address;
            return m;
        };

        // pelvisSway reads 10.0 at Address in the fixture; thoraxRotation is present but has no
        // Address sample, and `nope` is absent entirely.
        near(reduceOverGrid(grid, ladderMeasure("pelvisSway", {})).value_or(-999), 10.0,
             "no ladder: the measure's own key, exactly as before");
        near(reduceOverGrid(grid, ladderMeasure("pelvisSway", { "nope" })).value_or(-999), 10.0,
             "a preferred key that does not exist falls through to our own");

        // THE CASE THE WHOLE DESIGN TURNS ON. `partial` is in the grid, but it carries only a
        // Transition sample — the shape of a device that reported the shot and omitted this column
        // at the phase we want. A lookup that stopped at "the preferred metric exists" would take
        // it, find nothing at Address, and report the measure unavailable while a perfectly good
        // reading sat on the very next rung.
        {
            QJsonObject an      = fixtureAnalysis();
            QJsonArray  metrics = an.value(QStringLiteral("metrics")).toArray();
            metrics.append(metricScalar(QStringLiteral("partial"), QStringLiteral("mm"),
                                        Phase::Transition, 400'000, 99.0));
            an.insert(QStringLiteral("metrics"), metrics);
            const SwingPhaseGrid g = buildPhaseGrid(an);

            check(g.metric(QStringLiteral("partial")) != nullptr,
                  "the preferred metric really is present in the grid");
            near(reduceOverGrid(g, ladderMeasure("pelvisSway", { "partial" })).value_or(-999), 10.0,
                 "a preferred key present but silent at this phase falls through too");
        }

        // And when the preferred rung does answer, it wins — that is the point of preferring it.
        Measure top = ladderMeasure("pelvisSway", { "thoraxRotation" });
        top.reducer.anchor = Phase::Top;
        near(reduceOverGrid(grid, top).value_or(-999), 4.0,
             "…and where the preferred key answers, it is the one that answers");

        check(!reduceOverGrid(grid, ladderMeasure("nope", { "alsoNope" })).has_value(),
              "no rung answers, no value");
    }

    // ── An angle of a line (issue #116) ──────────────────────────────────────
    //
    // 2026-10-08 Wrist_01 s3's shaft lean, in shape: a continuous curve a whole turn out — 383° at
    // address, up through 572.5° at the top, down to 354.5° at the ladder's (early) impact. Marked
    // `lineAngle`, every VALUE the grid holds is folded into (−180°, 180°] after the median, while
    // the SPANS stay on the continuous curve; unmarked, the same curve grids exactly as before.
    std::printf("\nline angle (shaft lean)\n");
    {
        near(wrapLeanDeg(354.5), -5.5, "wrapLeanDeg: 354.5° is −5.5°", 1e-12);
        check(wrapLeanDeg(180.0) == 180.0 && wrapLeanDeg(-180.0) == 180.0,
              "wrapLeanDeg: ±180° is +180° — the range is (−180°, 180°]");
        check(wrapLeanDeg(540.0) == 180.0 && wrapLeanDeg(-540.0) == 180.0, "wrapLeanDeg: ±540° is +180°");
        check(wrapLeanDeg(8.4) == 8.4 && wrapLeanDeg(-11.0) == -11.0 && wrapLeanDeg(0.0) == 0.0
                  && wrapLeanDeg(179.9) == 179.9 && wrapLeanDeg(-179.9) == -179.9,
              "wrapLeanDeg: a value already in range is unchanged");
        near(wrapLeanDeg(-362.0), -2.0, "wrapLeanDeg: a turn off a negative value", 1e-12);

        const auto curveAt = [](double ms) {
            return ms <= 400.0 ? 383.0 + (572.5 - 383.0) * ms / 400.0
                               : 572.5 + (354.5 - 572.5) * (ms - 400.0) / 700.0;
        };
        const auto leanAnalysis = [&](bool lineAngle) {
            QJsonArray t, v;
            for (int ms = 0; ms <= 1200; ms += 5) { t.append(qint64(ms) * 1000); v.append(curveAt(ms)); }
            QJsonObject mo{ { QStringLiteral("key"), QStringLiteral("impactShaftLean") },
                            { QStringLiteral("unit"), QStringLiteral("°") },
                            { QStringLiteral("t_us"), t }, { QStringLiteral("value"), v },
                            { QStringLiteral("phaseSamples"), QJsonArray{} } };
            if (lineAngle) mo.insert(QStringLiteral("lineAngle"), true);
            QJsonArray ph;
            ph.append(phaseEvent(Phase::Address, 50'000));
            ph.append(phaseEvent(Phase::Top, 400'000));
            ph.append(phaseEvent(Phase::Impact, 1'100'000));
            return QJsonObject{ { QStringLiteral("phases"), ph }, { QStringLiteral("metrics"), QJsonArray{ mo } } };
        };
        const SwingPhaseGrid folded = buildPhaseGrid(leanAnalysis(true));
        const SwingPhaseGrid plain  = buildPhaseGrid(leanAnalysis(false));
        near(reduceOverGrid(folded, QStringLiteral("impactShaftLean"), at(Phase::Impact)).value_or(-999),
             354.5 - 360.0, "a lineAngle series reads −5.5° at impact, not 354.5°", 1e-9);
        near(reduceOverGrid(folded, QStringLiteral("impactShaftLean"), at(Phase::Address)).value_or(-999),
             curveAt(50.0) - 360.0, "…and its address a turn down too (406.7° → 46.7°)", 1e-9);
        // The top is a kink, so its ±15 ms median sits a little under 572.5°: the fold takes two
        // whole turns off whatever the unmarked grid reads there, and nothing else.
        near(reduceOverGrid(folded, QStringLiteral("impactShaftLean"), at(Phase::Top)).value_or(-999),
             reduceOverGrid(plain, QStringLiteral("impactShaftLean"), at(Phase::Top)).value_or(999) - 720.0,
             "…and the top two whole turns, the median otherwise untouched", 1e-9);
        const MetricPhaseGrid *fm = folded.metric(QStringLiteral("impactShaftLean"));
        const MetricPhaseGrid *pm = plain.metric(QStringLiteral("impactShaftLean"));
        bool spansSame = fm && pm && fm->spans.size() == pm->spans.size() && !fm->spans.empty();
        for (size_t i = 0; spansSame && i < fm->spans.size(); ++i)
            spansSame = fm->spans[i].min == pm->spans[i].min && fm->spans[i].max == pm->spans[i].max;
        check(spansSame, "the spans stay on the continuous curve (its 572.5° top is still the max)");
        near(reduceOverGrid(plain, QStringLiteral("impactShaftLean"), at(Phase::Impact)).value_or(-999),
             354.5, "unmarked, the same curve grids as it always did (354.5°)", 1e-9);
    }

    // ── One parse shared with the summary reader (issue #142) ─────────────────────────────────
    // the firing read (SwingStoreFiringReader, then fireFindings) hands readPhaseGrid() and the summary reader one
    // SwingStore::LazyDocument. "Shared" below means the other reader already paid for the parse;
    // the grid must be exactly what its own parse gives, and a sidecar is only ever written under
    // the guard of the document the grid was built from.
    std::printf("\nreadPhaseGrid with a shared parse\n");
    {
        QTemporaryDir tmp;
        check(tmp.isValid(), "a temporary library");
        const QJsonObject swingDoc{
            { QStringLiteral("swing"),    QJsonObject{ { QStringLiteral("index"), 4 } } },
            { QStringLiteral("clock"),    QJsonObject{ { QStringLiteral("wallclock"),
                                                         QStringLiteral("2026-07-10T09:15:02.250Z") } } },
            { QStringLiteral("review"),   QJsonObject{ { QStringLiteral("club"), QStringLiteral("7 IRON") } } },
            { QStringLiteral("analysis"), fixtureAnalysis() } };
        const auto mkSwing = [&](const char *name) {
            const QString d = tmp.filePath(QStringLiteral("2026-07-10_Session_01/") + QLatin1String(name));
            QDir().mkpath(d);
            return d;
        };
        const auto writeJson = [](const QString &d, const QByteArray &bytes) {
            QFile o(pinpoint::SwingStore::jsonPath(d));
            return o.open(QIODevice::WriteOnly | QIODevice::Truncate) && o.write(bytes) == bytes.size();
        };
        const auto same = [](const SwingPhaseGrid &a, const SwingPhaseGrid &b) {
            return a.swingDir == b.swingDir && savePhaseGrid(a, 1, 1) == savePhaseGrid(b, 1, 1);
        };
        using pinpoint::SwingStore::LazyDocument;

        // (a) parity, both formats
        const QString j = mkSwing("swing_0001");
        writeJson(j, QJsonDocument(swingDoc).toJson(QJsonDocument::Compact));
        const SwingPhaseGrid ownJ = readPhaseGrid(j);
        check(!ownJ.isEmpty() && ownJ.ordinal == 4 && QFile::exists(pinpoint::PhaseGridStore::sidecarPath(j)),
              "JSON: its own parse builds the grid and indexes it");
        QFile::remove(pinpoint::PhaseGridStore::sidecarPath(j));
        LazyDocument docJ(j);
        check(!docJ.root().isEmpty(), "JSON: the other reader parsed first");
        check(same(pinpoint::PhaseGridStore::read(j, pinpoint::SidecarPolicy::ParseAndWrite, {}, &docJ), ownJ), "JSON: the shared parse gives the identical grid");
        check(!QFile::exists(pinpoint::PhaseGridStore::sidecarPath(j)), "...and the door writes nothing itself (phase 5: its Shot keeps it)");

        const QString b = mkSwing("swing_0002");
        check(pinpoint::SwingStore::save(b, swingDoc), ".ppsw: written");
        const SwingPhaseGrid ownB = readPhaseGrid(b);
        QFile::remove(pinpoint::PhaseGridStore::sidecarPath(b));
        LazyDocument docB(b);
        docB.root();
        check(!ownB.isEmpty() && same(pinpoint::PhaseGridStore::read(b, pinpoint::SidecarPolicy::ParseAndWrite, {}, &docB), ownB) && !QFile::exists(pinpoint::PhaseGridStore::sidecarPath(b)),
              ".ppsw: the shared parse gives the identical grid, and writes nothing");

        // (b) a corrupt document: nothing read, nothing latched, nothing indexed
        const QString c = mkSwing("swing_0003");
        const char *bodies[] = { "", "{\"analysis\":{\"phases\":[", "not json at all", "[]" };
        const char *names[]  = { "empty", "truncated", "garbage", "an array, not an object" };
        for (int i = 0; i < 4; ++i) {
            writeJson(c, QByteArray(bodies[i]));
            const SwingPhaseGrid own = readPhaseGrid(c);
            LazyDocument doc(c);
            doc.root();
            const SwingPhaseGrid shared = pinpoint::PhaseGridStore::read(c, pinpoint::SidecarPolicy::ParseAndWrite, {}, &doc);
            const QByteArray label = QByteArray("corrupt (") + names[i]
                                     + "): empty both ways, nothing latched, no sidecar";
            check(own.isEmpty() && shared.isEmpty() && !doc.loaded() && !QFile::exists(pinpoint::PhaseGridStore::sidecarPath(c)),
                  label.constData());
        }

        // (c) the summary's parse failed first (no document yet); the grid's read retries
        const QString r = mkSwing("swing_0004");
        LazyDocument docR(r);
        check(docR.root().isEmpty() && !docR.loaded(), "first reader: no document yet");
        writeJson(r, QJsonDocument(swingDoc).toJson(QJsonDocument::Compact));
        const SwingPhaseGrid late = pinpoint::PhaseGridStore::read(r, pinpoint::SidecarPolicy::ParseAndWrite, {}, &docR);
        check(!late.isEmpty() && late.ordinal == 4 && docR.loaded() && !QFile::exists(pinpoint::PhaseGridStore::sidecarPath(r)),
              "second reader: the document is parsed after all, and read (nothing written)");

        // (d) a rewrite after the shared parse
        const QString m = mkSwing("swing_0005");
        writeJson(m, QJsonDocument(swingDoc).toJson(QJsonDocument::Compact));
        LazyDocument docM(m);
        docM.root();
        QJsonObject next = swingDoc;
        next.insert(QStringLiteral("swing"), QJsonObject{ { QStringLiteral("index"), 104 },
                                                          { QStringLiteral("padding"), QStringLiteral("new size") } });
        writeJson(m, QJsonDocument(next).toJson(QJsonDocument::Compact));
        const SwingPhaseGrid old = pinpoint::PhaseGridStore::read(m, pinpoint::SidecarPolicy::ParseAndWrite, {}, &docM);
        check(!old.isEmpty() && old.ordinal == 4, "a rewrite since the shared parse: that parse is what is returned");
        check(!QFile::exists(pinpoint::PhaseGridStore::sidecarPath(m)), "...but it is NOT indexed under the rewritten document's guard");
        const SwingPhaseGrid fresh = readPhaseGrid(m);
        check(fresh.ordinal == 104 && QFile::exists(pinpoint::PhaseGridStore::sidecarPath(m)),
              "the next read builds from the new document and indexes that");

        // (e) a copied or restored swing (issue #174): its document comes back with the mtime to the whole
        // second. The grid is served from the sidecar — no rebuild, nothing rewritten — until the document is
        // genuinely rewritten.
        const QString cp = mkSwing("swing_0006");
        check(pinpoint::SwingStore::save(cp, swingDoc), "copy: written");
        const QDateTime at = QDateTime::fromMSecsSinceEpoch(1794051638750LL, QTimeZone::UTC);
        const auto setMtime = [](const QString &path, const QDateTime &t) {
            QFile f(path);
            return f.open(QIODevice::ReadWrite) && f.setFileTime(t, QFileDevice::FileModificationTime);
        };
        check(setMtime(pinpoint::SwingStore::ppswPath(cp), at)
                  && pinpoint::SwingStore::info(cp).mtimeMs == 1794051638750LL, "copy: the document at …638750");
        check(!readPhaseGrid(cp).isEmpty() && QFile::exists(pinpoint::PhaseGridStore::sidecarPath(cp)), "copy: graded and indexed at …638750");
        const QDateTime gridAt = QFileInfo(pinpoint::PhaseGridStore::sidecarPath(cp)).lastModified();
        check(setMtime(pinpoint::SwingStore::ppswPath(cp), at.addMSecs(-750))
                  && pinpoint::SwingStore::info(cp).mtimeMs == 1794051638000LL, "copy: the document comes back at …638000");
        const SwingPhaseGrid copied = readPhaseGrid(cp, /*writeSidecar=*/false);
        check(!copied.isEmpty() && copied.ordinal == 4, "copy: the grid is served from the sidecar, never fat-parsed");
        check(QFileInfo(pinpoint::PhaseGridStore::sidecarPath(cp)).lastModified() == gridAt, "copy: ...and the sidecar is not rewritten");
        QJsonObject reanalysed = swingDoc;
        reanalysed.insert(QStringLiteral("swing"), QJsonObject{ { QStringLiteral("index"), 106 },
                                                                { QStringLiteral("padding"), QStringLiteral("re-analysed") } });
        check(pinpoint::SwingStore::save(cp, reanalysed), "copy: then re-analysed");
        check(readPhaseGrid(cp, /*writeSidecar=*/false).isEmpty(), "copy: the re-analysed swing's old grid is stale");
        check(readPhaseGrid(cp).ordinal == 106, "copy: ...and rebuilt from the new document");

        // (f) PARSE WITHOUT WRITING (refactor 3.7-0, the D22 fix): the one bool split. CachedOnly is the old false
        // (never parse), ParseAndWrite the old true; ParseNoWrite parses a miss or a stale sidecar into the same grid
        // and writes nothing — the parallel run's firing reader (§4.9, "in memory only").
        using pinpoint::SidecarPolicy;
        const QString pn = mkSwing("swing_0007");
        check(pinpoint::SwingStore::save(pn, swingDoc), "parse-no-write: written, no sidecar");
        check(pinpoint::PhaseGridStore::read(pn, pinpoint::SidecarPolicy::CachedOnly).isEmpty(), "parse-no-write: CachedOnly reads nothing for an unindexed swing");
        const SwingPhaseGrid parsedNoWrite = pinpoint::PhaseGridStore::read(pn, pinpoint::SidecarPolicy::ParseNoWrite);
        check(!parsedNoWrite.isEmpty() && parsedNoWrite.ordinal == 4, "parse-no-write: ParseNoWrite parses the document");
        check(!QFile::exists(pinpoint::PhaseGridStore::sidecarPath(pn)), "parse-no-write: ...and writes no sidecar");
        const SwingPhaseGrid asAndWrite = pinpoint::PhaseGridStore::read(pn, pinpoint::SidecarPolicy::ParseAndWrite);
        check(!QFile::exists(pinpoint::PhaseGridStore::sidecarPath(pn))
                  && QJsonDocument(savePhaseGrid(asAndWrite, 1, 1)).toJson() == QJsonDocument(savePhaseGrid(parsedNoWrite, 1, 1)).toJson(),
              "parse-no-write: the same grid ParseAndWrite builds, and the door writes nothing for it either (phase 5)");
        const SwingPhaseGrid indexed = readPhaseGrid(pn);
        check(QFile::exists(pinpoint::PhaseGridStore::sidecarPath(pn))
                  && QJsonDocument(savePhaseGrid(indexed, 1, 1)).toJson() == QJsonDocument(savePhaseGrid(parsedNoWrite, 1, 1)).toJson(),
              "parse-no-write: ...and kept (as the Shot keeps it), the same grid indexed");
        const auto sidecarBytes = [&] {
            QFile f(pinpoint::PhaseGridStore::sidecarPath(pn));
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const QByteArray sideBefore = sidecarBytes();
        const QDateTime  sideAt     = QFileInfo(pinpoint::PhaseGridStore::sidecarPath(pn)).lastModified();
        QJsonObject rewritten = swingDoc;
        rewritten.insert(QStringLiteral("swing"), QJsonObject{ { QStringLiteral("index"), 107 },
                                                               { QStringLiteral("padding"), QStringLiteral("a late reading folded in") } });
        check(pinpoint::SwingStore::save(pn, rewritten), "parse-no-write: the document rewritten (its sidecar now stale)");
        check(pinpoint::PhaseGridStore::read(pn, pinpoint::SidecarPolicy::CachedOnly).isEmpty(), "parse-no-write: CachedOnly reads the stale sidecar as nothing");
        check(pinpoint::PhaseGridStore::read(pn, pinpoint::SidecarPolicy::ParseNoWrite).ordinal == 107, "parse-no-write: ParseNoWrite parses the rewritten document");
        check(sidecarBytes() == sideBefore && QFileInfo(pinpoint::PhaseGridStore::sidecarPath(pn)).lastModified() == sideAt,
              "parse-no-write: ...and leaves the stale sidecar untouched");
        check(readPhaseGrid(pn, /*writeSidecar=*/false).isEmpty() && readPhaseGrid(pn, /*writeSidecar=*/true).ordinal == 107,
              "parse-no-write: the bool form keeps its old meaning (false = CachedOnly, true = ParseAndWrite)");
    }

    // A curve that is already a fit is read at the phase's instant; any other curve keeps its window.
    {
        QJsonArray t, v;
        const double vals[] = { 0, 0, 0, 0, 10, 10, 30, 50, 50 };
        for (int i = 0; i < 9; ++i) { t.append(qint64(i) * 5000); v.append(vals[i]); }
        const auto metric = [&](const char *key) {
            return QJsonObject{ { QStringLiteral("key"), QString::fromLatin1(key) }, { QStringLiteral("t_us"), t }, { QStringLiteral("value"), v } };
        };
        const QJsonObject an{ { QStringLiteral("phases"),
                                QJsonArray{ QJsonObject{ { QStringLiteral("phase"), int(Phase::MidBackswing) }, { QStringLiteral("t_us"), 30000 } } } },
                              { QStringLiteral("metrics"), QJsonArray{ metric("swingPlaneCurve"), metric("handPlaneCurve"), metric("pelvisRotation") } } };
        const SwingPhaseGrid g = buildPhaseGrid(an);
        const auto at = [&](const char *key) {
            const MetricPhaseGrid *m = g.metric(QString::fromLatin1(key));
            const PhaseGridValue *x = m ? m->at(Phase::MidBackswing) : nullptr;
            return x ? x->value : -1.0;
        };
        check(at("swingPlaneCurve") == 30.0 && at("handPlaneCurve") == 30.0, "the plane curves read their value AT the phase");
        check(at("pelvisRotation") == 20.0, "any other curve keeps the ±15 ms median");
    }

    // ── A window in MILLISECONDS after the anchor (windowMs, plane stack D5) ─────────────────────
    //
    // The lead elbow at 10° to impact (100 ms), a fold to 25° at +60 ms that relaxes to 12° by +100 ms,
    // then a LARGER fold to 60° at +150 ms. [0, 100] ms after P7 must take the first and never the
    // second: the big fold's rise starts at +130 ms, outside every candidate's ±20 ms support.
    std::printf("\nwindowMs\n");
    {
        const auto fold = [](qint64 t) -> double {
            const double ms = double(t) / 1000.0;
            if (ms < 100) return 10.0;
            if (ms < 160) return 10.0 + 15.0 * (ms - 100) / 60.0;
            if (ms < 200) return 25.0 - 13.0 * (ms - 160) / 40.0;
            if (ms < 230) return 12.0;
            if (ms < 250) return 12.0 + 48.0 * (ms - 230) / 20.0;
            if (ms < 270) return 60.0 - 50.0 * (ms - 250) / 20.0;
            return 10.0;
        };
        QJsonArray t, v;
        std::vector<int64_t> tv;  std::vector<double> vv;
        for (qint64 x = 0; x <= 400000; x += 1000) { t.append(x); v.append(fold(x)); tv.push_back(x); vv.push_back(fold(x)); }
        const QJsonObject elbow{ { QStringLiteral("key"), QStringLiteral("leadArmFlexion") }, { QStringLiteral("unit"), QStringLiteral("°") },
                                 { QStringLiteral("t_us"), t }, { QStringLiteral("value"), v },
                                 { QStringLiteral("sigma"), 2.0 }, { QStringLiteral("sigmaKind"), 1 } };
        const auto analysisWith = [&](bool withImpact) {
            QJsonArray ph{ phaseEvent(Phase::Address, 20000) };
            if (withImpact) ph.append(phaseEvent(Phase::Impact, 100000));
            ph.append(phaseEvent(Phase::Finish, 390000));
            return QJsonObject{ { QStringLiteral("phases"), ph }, { QStringLiteral("metrics"), QJsonArray{ elbow } } };
        };
        Reducer r;
        r.kind = ReducerKind::Extremum;  r.anchor = Phase::Impact;  r.sense = ExtremumSense::Max;
        r.window = { Phase::Impact, Phase::Impact };  r.windowMs = std::pair<int, int>{ 0, 100 };
        Measure m;
        m.id = QStringLiteral("m_fold");  m.kind = MeasureKind::Provided;  m.metricKey = QStringLiteral("leadArmFlexion");
        m.reducer = r;
        const PhaseGridConfig cfg = withMsWindows({}, msWindowsOf({ m }));
        check(cfg.msWindows.size() == 1 && cfg.msWindows.front() == PhaseGridMsWindow{ Phase::Impact, 0, 100 },
              "msWindowsOf names the measure's span");
        const SwingPhaseGrid g = buildPhaseGrid(analysisWith(true), cfg);

        // The reducer's own answer over the same curve and span, minus the ±15 ms median at impact.
        SeriesView view;
        view.t = tv.data();  view.v = vv.data();  view.n = tv.size();
        const Reduced peak = reduceExtremum(view, 100000, 200000, /*wantMax=*/true);
        const Reduced atImp = reduceAt(view, 100000);
        const std::optional<double> got = reduceOverGrid(g, m);
        std::printf("    peak %.4f at %lld ms, impact %.4f\n", peak.value, (long long)(peak.atUs / 1000), atImp.value);
        check(got.has_value(), "[0, 100] ms after P7: read");
        near(got.value_or(-999), peak.value - atImp.value, "…the windowed-mean peak inside it, less the value at impact");
        check(got && *got > 10.0 && *got < 15.0 + 1e-9, "…the fold at +60 ms (≈ 13°), not the 50° one at +150 ms");
        Measure wide = m;  wide.reducer.windowMs = std::pair<int, int>{ 0, 200 };
        const std::optional<double> w = reduceOverGrid(buildPhaseGrid(analysisWith(true), withMsWindows({}, msWindowsOf({ wide }))), wide);
        check(w && got && *w > *got + 10.0, "…while [0, 200] ms does reach the larger fold");
        check(!reduceOverGrid(buildPhaseGrid(analysisWith(true)), m).has_value(),
              "a grid built without the span answers nothing for it (the reader names its spans)");
        check(!reduceOverGrid(buildPhaseGrid(analysisWith(false), cfg), m).has_value(),
              "no P7 on the ladder ⇒ not assessable");

        // σ: the span's (the larger of the series σ and the anchor's, 2) ⊕ the anchor's (2).
        const std::optional<GridReading> gr = reduceOverGridReading(g, m);
        check(gr && std::isfinite(gr->sigma), "the reading carries a σ");
        near(gr ? gr->sigma : -1.0, std::sqrt(8.0), "…√(2² + 2²): the span's σ and the anchor's in quadrature");

        // Delta over the span: value(+100 ms) − value(+0 ms), both ±15 ms medians (+0 is the anchor's).
        Measure d = m;  d.reducer.kind = ReducerKind::Delta;
        const SwingPhaseGrid gd = buildPhaseGrid(analysisWith(true), withMsWindows({}, msWindowsOf({ d })));
        near(reduceOverGrid(gd, d).value_or(-999), reduceAt(view, 200000).value - atImp.value,
             "Delta: the value 100 ms after P7 less the value at P7");
        Measure d2 = d;  d2.reducer.windowMs = std::pair<int, int>{ 50, 100 };
        const SwingPhaseGrid gd2 = buildPhaseGrid(analysisWith(true), withMsWindows({}, msWindowsOf({ d2 })));
        near(reduceOverGrid(gd2, d2).value_or(-999), reduceAt(view, 200000).value - reduceAt(view, 150000).value,
             "Delta: [50, 100] reads +100 ms less +50 ms");
        const std::optional<GridReading> gdr = reduceOverGridReading(gd2, d2);
        near(gdr ? gdr->sigma : -1.0, std::sqrt(8.0), "…its σ: the series σ at each end, in quadrature");

        // The validator (measure_facets.cpp): a negative, reversed or empty window, a window on `at` or
        // `rate`, and a window with no anchor are refused; the domain check reads the anchor.
        const auto valid = [](Reducer x) { return validateReducer(x).valid; };
        Reducer bad = r;
        check(valid(r), "validator: [0, 100] after P7 is valid");
        bad.windowMs = std::pair<int, int>{ -10, 100 };  check(!valid(bad), "validator: a negative start is refused");
        bad.windowMs = std::pair<int, int>{ 100, 0 };    check(!valid(bad), "validator: a reversed window is refused");
        bad.windowMs = std::pair<int, int>{ 40, 40 };    check(!valid(bad), "validator: an empty window is refused");
        bad = r;  bad.kind = ReducerKind::At;            check(!valid(bad), "validator: refused on `at`");
        bad = r;  bad.kind = ReducerKind::Rate;          check(!valid(bad), "validator: refused on `rate`");
        bad = r;  bad.anchor.reset();                    check(!valid(bad), "validator: refused with no anchor");
        PhaseDomain toImpact;  toImpact.first = Phase::Address;  toImpact.last = Phase::Impact;
        check(validateReducer(r, toImpact).valid, "validator: an anchor inside the domain is enough");

        // The sidecar: the spans round-trip, and the guard is a SUBSET test.
        const QJsonObject doc = savePhaseGrid(g, 777, 1700000000000LL);
        bool ok = false;
        std::vector<PhaseGridMsWindow> held;
        const SwingPhaseGrid back = loadPhaseGrid(doc, 777, 1700000000000LL, &ok, cfg, &held);
        check(ok && held.size() == 1, "sidecar: a reader asking for the stored span loads it");
        near(reduceOverGrid(back, m).value_or(-999), got.value_or(-998), "sidecar: …and reads the same number");
        bool okNone = false;
        loadPhaseGrid(doc, 777, 1700000000000LL, &okNone);
        check(okNone, "sidecar: a reader naming no span accepts it");
        bool okOther = true;
        held.clear();
        loadPhaseGrid(doc, 777, 1700000000000LL, &okOther, withMsWindows({}, { { Phase::Impact, 0, 50 } }), &held);
        check(!okOther && held.size() == 1 && held.front() == PhaseGridMsWindow{ Phase::Impact, 0, 100 },
              "sidecar: a reader asking for another span is refused, told what it held (to rebuild the union)");
        // A span stored with no coverage (a sidecar written before the coverage rule) is not held: a
        // reader asking for it is refused and rebuilds, rather than reading it as uncovered for ever.
        {
            QJsonObject old = doc;
            QJsonArray ms = old.value(QStringLiteral("metrics")).toArray();
            for (qsizetype i = 0; i < ms.size(); ++i) {
                QJsonObject mo = ms.at(i).toObject();
                QJsonArray spans = mo.value(QStringLiteral("msSpans")).toArray();
                for (qsizetype k = 0; k < spans.size(); ++k) {
                    QJsonObject so = spans.at(k).toObject();
                    so.remove(QStringLiteral("maxGapUs"));
                    spans.replace(k, so);
                }
                if (!spans.isEmpty()) mo.insert(QStringLiteral("msSpans"), spans);
                ms.replace(i, mo);
            }
            old.insert(QStringLiteral("metrics"), ms);
            bool okOld = true;
            std::vector<PhaseGridMsWindow> heldOld{ { Phase::Address, 1, 2 } };
            loadPhaseGrid(old, 777, 1700000000000LL, &okOld, cfg, &heldOld);
            check(!okOld && heldOld.empty(), "sidecar: a span stored with no coverage is not held, so it is rebuilt");
        }
        const SwingPhaseGrid plain = buildPhaseGrid(analysisWith(true));
        check(!savePhaseGrid(plain, 777, 1).value(QStringLiteral("source")).toObject().contains(QStringLiteral("ms_windows")),
              "sidecar: a grid with no span serialises as before");

        // readPhaseGrid rebuilds a sidecar that lacks a span with the UNION, so two packs' readers
        // do not keep overwriting each other.
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("2026-11-13_Session_01/swing_0001"));
        QDir().mkpath(dir);
        {
            QFile o(pinpoint::SwingStore::jsonPath(dir));
            const QByteArray bytes = QJsonDocument(QJsonObject{ { QStringLiteral("analysis"), analysisWith(true) } })
                                         .toJson(QJsonDocument::Compact);
            check(o.open(QIODevice::WriteOnly | QIODevice::Truncate) && o.write(bytes) == bytes.size(), "union: a swing on disk");
        }
        const PhaseGridConfig cfgB = withMsWindows({}, { { Phase::Impact, 0, 50 } });
        const SwingPhaseGrid ga = readPhaseGrid(dir, true, cfg);
        const SwingPhaseGrid gb = readPhaseGrid(dir, true, cfgB);
        QFile side(pinpoint::PhaseGridStore::sidecarPath(dir));
        const QJsonArray stored = side.open(QIODevice::ReadOnly)
            ? QJsonDocument::fromJson(side.readAll()).object().value(QStringLiteral("source")).toObject()
                  .value(QStringLiteral("ms_windows")).toArray()
            : QJsonArray{};
        check(reduceOverGrid(ga, m).has_value() && gb.config.msWindows.size() == 2 && stored.size() == 2,
              "union: the second reader's rebuild holds both spans, on disk too");
        const SwingPhaseGrid again = readPhaseGrid(dir, false, cfg);   // no fat parse allowed: the sidecar must serve
        check(!again.isEmpty() && reduceOverGrid(again, m).has_value(), "union: …and the first reader is served from it");
        // A reader that may not fat-parse and asks for a span the sidecar lacks still gets the swing:
        // every other number is current, only that span is missing.
        Measure other = m;  other.reducer.windowMs = std::pair<int, int>{ 10, 90 };
        const SwingPhaseGrid noParse = readPhaseGrid(dir, false, withMsWindows({}, msWindowsOf({ other })));
        check(!noParse.isEmpty() && reduceOverGrid(noParse, m).has_value() && !reduceOverGrid(noParse, other).has_value(),
              "no fat parse: the held grid is served, without the span it lacks");
    }

    std::printf("\n%s (%d failures)\n", g_fail ? "FAILED" : "OK", g_fail);
    return g_fail ? 1 : 0;
}
