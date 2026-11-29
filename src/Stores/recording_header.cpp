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

#include "recording_header.h"

#include "../Vocabulary/Recording/swing_export_job.h"   // SwingExportJob
#include "../Vocabulary/Club/club_standards.h"
#include "../Vocabulary/Club/club_vocabulary.h"
#include "../Vocabulary/Common/trunk_calib_provenance.h"

#include <QSet>
#include <variant>

namespace pinpoint {

namespace rec = pinpoint::recording;

namespace {

// "pinpoint.<kind>/<n>" → n; 0 when the tag is absent or is not of that kind.
int schemaVersionOf(const QJsonValue &tag, QLatin1String kind)
{
    const QString s = tag.toString();
    const QString prefix = QStringLiteral("pinpoint.") + kind + QLatin1Char('/');
    if (!s.startsWith(prefix))
        return 0;
    bool ok = false;
    const int v = s.mid(prefix.size()).toInt(&ok);
    return ok && v > 0 ? v : 0;
}

// handednessName / clubSetName / clubSetFromName: the one spelling, in src/Vocabulary/Recording/analysis_context.h
// (shared with the analysis' input stamp, step 1.6).
using rec::handednessName;
using rec::clubSetName;
using rec::clubSetFromName;

QJsonArray doubles(const std::vector<double> &v)
{
    QJsonArray a;
    for (double d : v) a.append(d);
    return a;
}

std::vector<double> doublesFrom(const QJsonArray &a)
{
    std::vector<double> v;
    v.reserve(size_t(a.size()));
    for (const QJsonValue &x : a) v.push_back(x.toDouble());
    return v;
}

QJsonObject geometryJson(const rec::ClubGeometry &g)
{
    return QJsonObject{
        { QStringLiteral("lengthMm"),        g.lengthMm },
        { QStringLiteral("lengthKnown"),     g.lengthKnown },
        { QStringLiteral("shaftType"),       g.shaftType },
        { QStringLiteral("bandCentersMm"),   doubles(g.bandCentersMm) },
        { QStringLiteral("hoselFromButtMm"), g.hoselFromButtMm },
        { QStringLiteral("shaftLengthMm"),   g.shaftLengthMm },
        { QStringLiteral("handsEndMm"),      g.handsEndMm },
    };
}

rec::ClubGeometry geometryFromJson(const QJsonObject &o)
{
    rec::ClubGeometry g;
    g.lengthMm        = o.value(QStringLiteral("lengthMm")).toDouble(0.0);
    g.lengthKnown     = o.value(QStringLiteral("lengthKnown")).toBool(g.lengthMm > 0.0);
    g.shaftType       = o.value(QStringLiteral("shaftType")).toString();
    g.bandCentersMm   = doublesFrom(o.value(QStringLiteral("bandCentersMm")).toArray());
    g.hoselFromButtMm = o.value(QStringLiteral("hoselFromButtMm")).toDouble(0.0);
    g.shaftLengthMm   = o.value(QStringLiteral("shaftLengthMm")).toDouble(0.0);
    g.handsEndMm      = o.value(QStringLiteral("handsEndMm")).toDouble(0.0);
    return g;
}

// The standard length of `clubName` AS STORED (trimmed, compared case-insensitively — today's
// re-analysis rule), for the set and height; 0 when it names no standard club.
double standardLengthOf(const QString &clubName, ClubSet set, double heightM)
{
    const ClubStandard st = standardClub(clubName.trimmed(), set, heightM);
    return st.valid ? double(st.lengthMm) : 0.0;
}

// The swing's date: the local day of its own capture instant, `clock.wallclock` (refactor step 2.7a). Before
// step 2.7a it was read off the first ten characters of `session.dir`, the folder's name, which held no date
// under the name-date-type pattern (F-06); a folder's name is provenance, never read as a fact (P7, lint A3).
// The same day as the folder's whenever the swing was captured on the day its session started (a session
// that runs past midnight is the one difference). Invalid when the document records no wallclock.
QDate sessionDateOf(const QJsonObject &root)
{
    const QDateTime wallclock = QDateTime::fromString(
        root.value(QStringLiteral("clock")).toObject().value(QStringLiteral("wallclock")).toString(), Qt::ISODateWithMs);
    return wallclock.isValid() ? wallclock.toLocalTime().date() : QDate();
}

} // namespace

int swingDocSchemaVersionOf(const QJsonObject &root)
{
    return schemaVersionOf(root.value(QStringLiteral("schema")), QLatin1String("swing"));
}

// ── The one header writer ─────────────────────────────────────────────────────────────────────

QJsonObject recordingHeaderJson(const RecordingHeader &h, const QJsonArray &streams)
{
    QJsonObject root;
    root[QStringLiteral("schema")] = QString::fromLatin1(kSwingDocSchema);
    if (h.kind)
        root[QStringLiteral("shotKind")] = QString::fromLatin1(rec::shotKindName(*h.kind));
    if (h.swing)
        root[QStringLiteral("swing")] = QJsonObject{
            { QStringLiteral("index"), h.swing->index },
            { QStringLiteral("id"),    h.swing->id },
        };
    if (h.athlete) {
        QJsonObject a{
            { QStringLiteral("name"), h.athlete->name },
            { QStringLiteral("uuid"), h.athlete->uuid },
        };
        if (h.athlete->handedness)
            a[QStringLiteral("handedness")] = *h.athlete->handedness;
        // Older readers' copy of the height (the analysis reads analysisContext). Absent when unknown.
        if (h.athlete->heightM > 0.0)
            a[QStringLiteral("heightM")] = h.athlete->heightM;
        root[QStringLiteral("athlete")] = a;
    }
    if (h.sessionDir)
        root[QStringLiteral("session")] = QJsonObject{ { QStringLiteral("dir"), *h.sessionDir } };
    if (h.clock)
        root[QStringLiteral("clock")] = QJsonObject{
            { QStringLiteral("t0_us"),     static_cast<qint64>(h.clock->t0Us) },
            { QStringLiteral("unit"),      QStringLiteral("us") },
            { QStringLiteral("wallclock"), h.clock->wallclock.toString(Qt::ISODateWithMs) },
        };
    if (h.window)
        root[QStringLiteral("window")] = QJsonObject{
            { QStringLiteral("start_us"), static_cast<qint64>(h.window->startUs) },
            { QStringLiteral("end_us"),   static_cast<qint64>(h.window->endUs) },
        };
    if (h.thumbnail)
        root[QStringLiteral("thumbnail")] = QJsonObject{
            { QStringLiteral("file"), h.thumbnail->file },
            { QStringLiteral("t_us"), static_cast<qint64>(h.thumbnail->tUs) },
        };
    if (!h.capture.isEmpty())
        root[QStringLiteral("capture")] = h.capture;
    if (h.analysisContext)
        root[QStringLiteral("analysisContext")] = analysisContextJson(*h.analysisContext);
    if (h.rig.state() != rig::RigReference::State::Unknown)
        root[QStringLiteral("rig")] = rigReferenceJson(h.rig);
    root[QStringLiteral("streams")] = streams;
    return root;
}

rig::RigReference rigReferenceOf(const rig::RigReference &whole, const QList<rig::DeviceKey> &cameras,
                                 const QStringList &placements)
{
    if (whole.state() != rig::RigReference::State::Known)
        return whole;
    QSet<QString> camKeys;
    for (const rig::DeviceKey &k : cameras)
        if (!k.isNull()) camKeys.insert(k.persistedCameraKey());
    const QSet<QString> sensorKeys(placements.begin(), placements.end());
    rig::RigState narrowed;
    narrowed.sinceUtc = whole.rigState().sinceUtc;
    for (const rig::CameraSetup &c : whole.rigState().cameras)
        if (camKeys.contains(c.key().persistedCameraKey())) narrowed.cameras.append(c);
    for (const rig::SensorSetup &sensor : whole.rigState().sensors)
        if (sensorKeys.contains(sensor.key.persisted())) narrowed.sensors.append(sensor);
    return rig::RigReference::known(whole.ref(), narrowed);
}

QJsonObject captureHeaderJson(const SwingExportJob &job, int64_t t0Us, int64_t durationUs, const CaptureStreams &in)
{
    RecordingHeader header = recordingHeaderFor(job, t0Us, durationUs);
    if (!in.thumbnailFile.isEmpty())
        header.thumbnail = RecordingHeader::Thumbnail{ in.thumbnailFile, in.thumbnailTUs };
    QJsonArray streams = in.video;
    for (const QJsonValue &v : in.sensors) streams.append(v);
    for (const QJsonValue &v : in.ballTracks) streams.append(v);
    // The shot kind (R-REC-8): captured, written only when the document carries streams, so it is true now and stays
    // true (no write removes a stream). With none it stays unwritten and the content rule reads it (above).
    if (!streams.isEmpty())
        header.kind = recording::ShotKind::Captured;
    // The rig devices whose data the document holds: each camera with its video, or with its ball track (the
    // detector's, kept whatever the encode did); each sensor lane with its stream.
    QList<rig::DeviceKey> cameras = in.camerasWritten;
    for (const QJsonValue &v : in.ballTracks) {
        const QString alias = v.toObject().value(QStringLiteral("alias")).toString();
        for (const SwingExportCamera &cam : job.cameras)
            if (cam.alias == alias && !cam.rigKey.isNull()) cameras.append(cam.rigKey);
    }
    QStringList placements;
    for (const QString &serial : in.sensorSerials)
        if (const QString p = job.imuPlacementBySerial.value(serial); !p.isEmpty()) placements.append(p);
    header.rig = rigReferenceOf(job.rig, cameras, placements);
    return recordingHeaderJson(header, streams);
}

RecordingHeader recordingHeaderFor(const SwingExportJob &job, int64_t t0Us, int64_t durationUs)
{
    RecordingHeader h;
    h.swing   = RecordingHeader::Identity{ job.swingId, job.swingIndex };
    h.athlete = RecordingHeader::Athlete{ job.athleteName, job.athleteUuid, job.handedness, job.athleteHeightM };
    h.sessionDir = job.sessionId;
    // Wallclock: the anchor was snapshotted when the window was captured, i.e. at monotonic
    // ~endTimestampUs(); subtracting the window duration gives an honest (ms-accurate) wallclock
    // for t0.
    h.clock  = RecordingHeader::Clock{ t0Us, job.wallclockAnchorUtc.addMSecs(-durationUs / 1000) };
    h.window = RecordingHeader::Window{ 0, durationUs };
    h.capture = captureBlockJson(job);
    h.analysisContext = job.analysisContext;
    return h;
}

QJsonObject captureBlockJson(const SwingExportJob &job)
{
    QJsonObject cap{
        {QStringLiteral("sessionType"), job.sessionType},
        {QStringLiteral("shotSource"),  job.shotSource},
        // Window-relative impact (-1 = unknown) — the re-analysis impact reference,
        // present even for analysis-skipped corpus swings (no analysis.phases block).
        {QStringLiteral("impactUs"),    static_cast<qint64>(job.impactUs)},
        {QStringLiteral("swingDetectionSensitivity"), job.swingDetectionSensitivity},
        {QStringLiteral("motionCaptureQuality"),      job.motionCaptureQuality},
        {QStringLiteral("latencyUs"), QJsonObject{
            {QStringLiteral("imuBle"),      static_cast<qint64>(job.imuBleLatencyUs)},
            {QStringLiteral("audioDevice"), job.audioDeviceLatencyUs},
            // Presence marks a travel-corrected anchor (see SwingExportJob).
            {QStringLiteral("micTravel"),   static_cast<qint64>(job.micTravelUs)},
        }},
        {QStringLiteral("host"), QJsonObject{
            {QStringLiteral("app"),         QStringLiteral("PinPointStudio")},
            {QStringLiteral("version"),     job.host.appVersion},
            {QStringLiteral("gitSha"),      job.host.gitSha},
            {QStringLiteral("hostname"),    job.host.hostname},
            {QStringLiteral("platform"),    job.host.platform},
            {QStringLiteral("poseBackend"), job.host.poseBackend},
        }},
    };
    // Club geometry (shaft-tracker E1 band matcher) — persisted so re-analysis of a document
    // older than analysisContext recovers it, and kept for provenance and older readers (the
    // analysis reads analysisContext). Omitted when unresolved (untaped/no active club). clubName
    // alone is enough to write the block: an untaped club with no recorded geometry still carries
    // the length-prior identity (club_length_fusion.h).
    if (job.clubLengthM > 0.0 || !job.bandCentersMm.empty() || !job.clubName.isEmpty()) {
        QJsonArray bands;
        for (double b : job.bandCentersMm) bands.append(b);
        QJsonObject club{
            {QStringLiteral("lengthMm"),        job.clubLengthM * 1000.0},
            {QStringLiteral("shaftType"),       job.shaftType},
            {QStringLiteral("bandCentersMm"),   bands},
            // Additive (Phase A5): hosel offset from the butt, mm. 0 = unknown —
            // absent on swings captured before this field existed.
            {QStringLiteral("hoselFromButtMm"), job.hoselFromButtMm},
            // Additive (markerless P4): exposed shaft length and the hands' end on
            // the grip, mm. 0 = unknown — absent on swings captured before.
            {QStringLiteral("shaftLengthMm"),   job.shaftLengthMm},
            {QStringLiteral("handsEndMm"),      job.handsEndMm},
            // Additive (club-length fusion): canonical club-vocabulary id — half
            // the persistent prior key (athleteUuid|clubName|cameraKey).
            {QStringLiteral("name"),            job.clubName},
        };
        // The prior the live analysis fuse ACTUALLY used for this shot (state
        // BEFORE this shot's update) — re-analysis replays it for a byte-exact
        // fuse instead of reading AppSettings (deterministic, cross-host).
        // Omitted when no prior joined (first shot / cold key / camera unfixed).
        if (job.priorClubLenN > 0 && job.priorClubLenPx > 0.0)
            club[QStringLiteral("lengthPrior")] = QJsonObject{
                {QStringLiteral("px"),    job.priorClubLenPx},
                {QStringLiteral("varPx"), job.priorClubLenVarPx},
                {QStringLiteral("n"),     job.priorClubLenN},
            };
        cap[QStringLiteral("club")] = club;
    }
    return cap;
}

// ── The analysis context: capture side ────────────────────────────────────────────────────────

rec::ClubGeometry clubGeometryFromRecord(const QVariantMap &r)
{
    rec::ClubGeometry g;
    g.lengthMm    = r.value(QStringLiteral("lengthMm")).toDouble();
    if (!(g.lengthMm > 0.0)) g.lengthMm = 0.0;
    g.lengthKnown = g.lengthMm > 0.0;
    g.shaftType   = r.value(QStringLiteral("shaftType")).toString();
    for (const QVariant &b : r.value(QStringLiteral("bandCentersMm")).toList())
        g.bandCentersMm.push_back(b.toDouble());
    const double hosel = r.value(QStringLiteral("hoselFromButtMm")).toDouble();
    g.hoselFromButtMm = hosel > 0.0 ? hosel : 0.0;
    g.shaftLengthMm   = r.value(QStringLiteral("shaftLengthMm")).toDouble();
    g.handsEndMm      = r.value(QStringLiteral("handsEndMm")).toDouble();
    return g;
}

rec::AnalysisContext captureAnalysisContext(const SwingExportJob &job, const QString &sex,
                                            const QString &dobIso, const QDate &on,
                                            const QVariantMap &bagRecords)
{
    rec::AnalysisContext c;
    c.handedness = rec::handednessFromName(job.handedness);
    c.heightM    = job.athleteHeightM > 0.0 ? job.athleteHeightM : 0.0;
    c.clubSet    = clubSetOn(sex, QDate::fromString(dobIso, Qt::ISODate), on);

    // The captured club: what the session was on, with the geometry and prior the export job
    // carries — the same values capture.club records. Empty = undeclared, never the stub.
    c.club.name = job.clubName.trimmed();
    rec::ClubGeometry &g = c.club.geometry;
    g.lengthMm        = job.clubLengthM > 0.0 ? job.clubLengthM * 1000.0 : 0.0;
    g.lengthKnown     = g.lengthMm > 0.0;
    g.shaftType       = job.shaftType;
    g.bandCentersMm   = job.bandCentersMm;
    g.hoselFromButtMm = job.hoselFromButtMm;
    g.shaftLengthMm   = job.shaftLengthMm;
    g.handsEndMm      = job.handsEndMm;
    if (job.priorClubLenN > 0 && job.priorClubLenPx > 0.0) {
        c.club.lengthPrior.px    = job.priorClubLenPx;
        c.club.lengthPrior.varPx = job.priorClubLenVarPx;
        c.club.lengthPrior.n     = job.priorClubLenN;
    }
    c.club.standardLengthMm = standardLengthOf(c.club.name, c.clubSet, c.heightM);

    for (auto it = bagRecords.cbegin(); it != bagRecords.cend(); ++it) {
        const QString id = canonicalClubId(it.key());
        if (!id.isEmpty())
            c.bag.insert(id, clubGeometryFromRecord(it.value().toMap()));
    }
    return c;
}

// ── The analysis context: on disk ─────────────────────────────────────────────────────────────

QJsonObject analysisContextJson(const rec::AnalysisContext &c)
{
    QJsonObject club = geometryJson(c.club.geometry);
    club[QStringLiteral("name")]             = c.club.name;
    club[QStringLiteral("standardLengthMm")] = c.club.standardLengthMm;
    if (c.club.lengthPrior.present())
        club[QStringLiteral("lengthPrior")] = QJsonObject{
            { QStringLiteral("px"),    c.club.lengthPrior.px },
            { QStringLiteral("varPx"), c.club.lengthPrior.varPx },
            { QStringLiteral("n"),     c.club.lengthPrior.n },
        };
    QJsonObject bag;
    for (auto it = c.bag.cbegin(); it != c.bag.cend(); ++it)
        bag[it.key()] = geometryJson(it.value());
    return QJsonObject{
        { QStringLiteral("schema"),  QString::fromLatin1(kAnalysisContextSchema) },
        { QStringLiteral("athlete"), QJsonObject{
              { QStringLiteral("handedness"), handednessName(c.handedness) },
              { QStringLiteral("heightM"),    c.heightM },
              { QStringLiteral("clubSet"),    clubSetName(c.clubSet) },
          } },
        { QStringLiteral("club"), club },
        { QStringLiteral("bag"),  bag },
    };
}

rec::AnalysisContext analysisContextFromJson(const QJsonObject &block)
{
    rec::AnalysisContext c;
    const QJsonObject a = block.value(QStringLiteral("athlete")).toObject();
    c.handedness = rec::handednessFromName(a.value(QStringLiteral("handedness")).toString());
    c.heightM    = a.value(QStringLiteral("heightM")).toDouble(0.0);
    c.clubSet    = clubSetFromName(a.value(QStringLiteral("clubSet")).toString());

    const QJsonObject club = block.value(QStringLiteral("club")).toObject();
    c.club.name             = club.value(QStringLiteral("name")).toString();
    c.club.geometry         = geometryFromJson(club);
    c.club.standardLengthMm = club.value(QStringLiteral("standardLengthMm")).toDouble(0.0);
    const QJsonObject prior = club.value(QStringLiteral("lengthPrior")).toObject();
    if (!prior.isEmpty()) {
        c.club.lengthPrior.px    = prior.value(QStringLiteral("px")).toDouble(-1.0);
        c.club.lengthPrior.varPx = prior.value(QStringLiteral("varPx")).toDouble(-1.0);
        c.club.lengthPrior.n     = prior.value(QStringLiteral("n")).toInt(0);
    }
    const QJsonObject bag = block.value(QStringLiteral("bag")).toObject();
    for (auto it = bag.constBegin(); it != bag.constEnd(); ++it)
        c.bag.insert(it.key(), geometryFromJson(it.value().toObject()));
    return c;
}

rec::AnalysisContext legacyAnalysisContext(const QJsonObject &root)
{
    rec::AnalysisContext c;
    const QJsonObject ath = root.value(QStringLiteral("athlete")).toObject();
    c.handedness = rec::handednessFromName(ath.value(QStringLiteral("handedness")).toString());
    c.heightM    = ath.value(QStringLiteral("heightM")).toDouble(0.0);
    // The club set as today's re-analysis derived it: athlete.sex and athlete.dob on the swing's
    // date (its capture's local day, clock.wallclock: step 2.7a). No writer has ever put sex or dob in
    // a document, so in practice this is the men's set — "unknown → men's, as today".
    const QDate on = sessionDateOf(root);
    c.clubSet = clubSetOn(ath.value(QStringLiteral("sex")).toString(),
                          QDate::fromString(ath.value(QStringLiteral("dob")).toString(), Qt::ISODate), on);

    const QJsonObject capture = root.value(QStringLiteral("capture")).toObject();
    const QJsonObject clubIn  = capture.value(QStringLiteral("club")).toObject();
    // The captured club name, TRIMMED and otherwise as stored (the standard length below is read
    // from exactly this spelling, as today's swingDocDeclaredClub does).
    c.club.name = clubIn.value(QStringLiteral("name")).toString().trimmed();
    if (!clubIn.isEmpty()) {
        rec::ClubGeometry &g = c.club.geometry;
        const double lmm = clubIn.value(QStringLiteral("lengthMm")).toDouble(0.0);
        g.lengthMm        = lmm > 0.0 ? lmm : 0.0;
        g.lengthKnown     = lmm > 0.0;
        g.shaftType       = clubIn.value(QStringLiteral("shaftType")).toString();
        g.hoselFromButtMm = clubIn.value(QStringLiteral("hoselFromButtMm")).toDouble(0.0);
        g.shaftLengthMm   = clubIn.value(QStringLiteral("shaftLengthMm")).toDouble(0.0);
        g.handsEndMm      = clubIn.value(QStringLiteral("handsEndMm")).toDouble(0.0);
        g.bandCentersMm   = doublesFrom(clubIn.value(QStringLiteral("bandCentersMm")).toArray());

        // The RECORDED prior — the state the live fuse actually used for THIS shot. Absent block
        // (or no updates folded in) ⇒ the shot ran prior-free.
        const QJsonObject priorIn = clubIn.value(QStringLiteral("lengthPrior")).toObject();
        const double px = priorIn.value(QStringLiteral("px")).toDouble(-1.0);
        const int    n  = priorIn.value(QStringLiteral("n")).toInt(0);
        if (px > 0.0 && n > 0) {
            c.club.lengthPrior.px    = px;
            c.club.lengthPrior.varPx = priorIn.value(QStringLiteral("varPx")).toDouble(-1.0);
            c.club.lengthPrior.n     = n;
        }
    }
    // The recorded standard length: the trimmed captured name's, only when it names a standard club
    // (HANDOFF, 1.1 review: the empty-popover case then matches today exactly).
    c.club.standardLengthMm = standardLengthOf(c.club.name, c.clubSet, c.heightM);
    return c;
}

rec::AnalysisContext backfilledAnalysisContext(const QJsonObject &root, double heightM,
                                               const QString &sex, const QString &dobIso)
{
    rec::AnalysisContext c = legacyAnalysisContext(root);
    if (!(c.heightM > 0.0) && heightM > 0.0)
        c.heightM = heightM;

    const QJsonObject ath = root.value(QStringLiteral("athlete")).toObject();
    const bool docSays = !ath.value(QStringLiteral("sex")).toString().isEmpty()
                      || !ath.value(QStringLiteral("dob")).toString().isEmpty();
    if (!docSays) {
        // The swing's date, as the legacy context reads it (its capture's local day: step 2.7a).
        const QDate on = sessionDateOf(root);
        c.clubSet = clubSetOn(sex, QDate::fromString(dobIso, Qt::ISODate), on);
    }
    c.club.standardLengthMm = standardLengthOf(c.club.name, c.clubSet, c.heightM);
    return c;
}

AnalysisContextRead readAnalysisContext(const QJsonObject &root)
{
    AnalysisContextRead out;
    const int docVersion = swingDocSchemaVersionOf(root);
    if (docVersion > kSwingDocSchemaVersion) {
        out.readOnly = true;
        out.readOnlyReason = QStringLiteral("this shot was saved by a newer PinPoint Studio "
                                            "(swing schema %1, this build reads up to %2)")
                                 .arg(docVersion).arg(kSwingDocSchemaVersion);
    }

    const QJsonValue blockValue = root.value(QStringLiteral("analysisContext"));
    if (!blockValue.isObject()) {
        out.context = legacyAnalysisContext(root);
        return out;
    }
    const QJsonObject block = blockValue.toObject();
    const int v = schemaVersionOf(block.value(QStringLiteral("schema")), QLatin1String("analysisContext"));
    if (v == 0) {
        // A block this build cannot place: not trusted as the recorded context, and the document is
        // not written back over it.
        out.context  = legacyAnalysisContext(root);
        out.readOnly = true;
        if (out.readOnlyReason.isEmpty())
            out.readOnlyReason = QStringLiteral("this shot's analysis context has no schema this build reads");
        return out;
    }
    out.context  = analysisContextFromJson(block);
    out.recorded = true;
    if (v > kAnalysisContextSchemaVersion) {
        out.readOnly = true;
        if (out.readOnlyReason.isEmpty())
            out.readOnlyReason = QStringLiteral("this shot's analysis context was saved by a newer PinPoint "
                                                "Studio (analysisContext schema %1, this build reads up to %2)")
                                     .arg(v).arg(kAnalysisContextSchemaVersion);
    }
    return out;
}

ShotKindRead readShotKind(const QJsonObject &root)
{
    ShotKindRead out;
    if (rec::shotKindFromName(root.value(QStringLiteral("shotKind")).toString(), &out.kind)) {
        out.recorded = true;
        return out;
    }
    // No recorded kind: the content rule every reader used before the field (the former
    // SwingDocWriter::isDeviceOnlySwing), so an old document is classified exactly as before.
    const bool deviceOnly = root.value(QStringLiteral("streams")).toArray().isEmpty()
                         && !root.value(QStringLiteral("launchMonitor")).toObject().isEmpty();
    out.kind = deviceOnly ? rec::ShotKind::DeviceOnly : rec::ShotKind::Captured;
    return out;
}

// ── The rig block (recording_header.h: its spelling and its reading rules) ──────────────────────────────────────

namespace {

namespace rg = pinpoint::rig;

// Why a block cannot be read; thrown from the parsers below and caught once, in readRigReference, so that ANY entry
// this build cannot read makes the whole block Unknown.
struct Unreadable { QString why; };
[[noreturn]] void unreadable(const QString &why) { throw Unreadable{ why }; }

QJsonValue rigTimeJson(const QDateTime &t)
{
    return t.isValid() ? QJsonValue(t.toUTC().toString(Qt::ISODateWithMs)) : QJsonValue();
}
// Absent or null: no time. A string that is not one, or any other type: unreadable.
QDateTime rigTimeFrom(const QJsonValue &v, const char *what)
{
    if (v.isUndefined() || v.isNull()) return {};
    if (!v.isString()) unreadable(QStringLiteral("%1 is not a time").arg(QLatin1String(what)));
    const QDateTime t = QDateTime::fromString(v.toString(), Qt::ISODateWithMs);
    if (!t.isValid()) unreadable(QStringLiteral("%1 is not a time: %2").arg(QLatin1String(what), v.toString()));
    return t.toUTC();
}
double rigNumber(const QJsonValue &v, const QString &what)
{
    if (!v.isDouble()) unreadable(QStringLiteral("%1 is not a number").arg(what));
    return v.toDouble();
}
// Absent: false. Anything but a flag: unreadable.
bool rigFlag(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined()) return false;
    if (!v.isBool()) unreadable(QStringLiteral("%1 is not a flag").arg(QLatin1String(key)));
    return v.toBool();
}
QString rigString(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (!v.isString()) unreadable(QStringLiteral("%1 is not text").arg(QLatin1String(key)));
    return v.toString();
}
QJsonArray rigArray(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull()) return {};
    if (!v.isArray()) unreadable(QStringLiteral("%1 is not a list").arg(QLatin1String(key)));
    return v.toArray();
}
QJsonObject rigObject(const QJsonValue &v, const QString &what)
{
    if (!v.isObject()) unreadable(QStringLiteral("%1 is not an object").arg(what));
    return v.toObject();
}

QJsonObject namedJson(const rg::NamedValues &v)
{
    QJsonObject o;
    for (const auto &e : v.values()) o.insert(e.first, e.second);
    return o;
}
rg::NamedValues namedFrom(const QJsonObject &o, const char *what)
{
    rg::NamedValues v;
    for (auto it = o.begin(); it != o.end(); ++it)
        v.set(it.key(), rigNumber(it.value(), QStringLiteral("%1.%2").arg(QLatin1String(what), it.key())));
    return v;
}

QJsonArray quatJson(const QQuaternion &q) { return { double(q.scalar()), double(q.x()), double(q.y()), double(q.z()) }; }
QQuaternion quatFrom(const QJsonValue &v, const char *what)
{
    if (!v.isArray() || v.toArray().size() != 4)
        unreadable(QStringLiteral("%1 is not [w, x, y, z]").arg(QLatin1String(what)));
    const QJsonArray a = v.toArray();
    const QString w = QLatin1String(what);
    return QQuaternion(float(rigNumber(a[0], w)), float(rigNumber(a[1], w)), float(rigNumber(a[2], w)),
                       float(rigNumber(a[3], w)));
}

// The five role names, or "" for none; anything else is a role this build does not know.
analysis::SegmentRole rigRoleFrom(const QString &name)
{
    if (name.isEmpty()) return analysis::SegmentRole::Unknown;
    const analysis::SegmentRole r = analysis::segmentRoleForPlacementRole(name);
    if (r == analysis::SegmentRole::Unknown) unreadable(QStringLiteral("a role this build does not know: %1").arg(name));
    return r;
}

std::optional<rg::CalibrationKind> rigKindFrom(const QString &s)
{
    for (rg::CalibrationKind k : { rg::CalibrationKind::Intrinsics, rg::CalibrationKind::Extrinsics,
                                   rg::CalibrationKind::Focus, rg::CalibrationKind::SensorAlignment })
        if (rg::calibrationKindName(k) == s) return k;
    return std::nullopt;
}
std::optional<rg::CalibrationMethod> rigMethodFrom(const QString &s)
{
    for (rg::CalibrationMethod m : { rg::CalibrationMethod::Factory, rg::CalibrationMethod::PerFrame,
                                     rg::CalibrationMethod::Solved, rg::CalibrationMethod::UserMeasured,
                                     rg::CalibrationMethod::EstimatedOnline, rg::CalibrationMethod::Assumed,
                                     rg::CalibrationMethod::DeviceHeld })
        if (rg::calibrationMethodName(m) == s) return m;
    return std::nullopt;
}

// A record, without its subject (the entry's key is the subject).
QJsonObject recordJson(const rg::CalibrationRecord &r)
{
    QJsonObject o;
    o.insert(QStringLiteral("kind"), rg::calibrationKindName(r.kind));
    o.insert(QStringLiteral("method"), rg::calibrationMethodName(r.method));
    if (const auto *p = std::get_if<rg::SensorAlignmentParameters>(&r.parameters)) {
        QJsonObject params;
        params.insert(QStringLiteral("role"), analysis::placementRoleName(p->role));
        if (p->alignment) {
            params.insert(QStringLiteral("alignA"), quatJson(p->alignment->alignA));
            params.insert(QStringLiteral("mountM"), quatJson(p->alignment->mountM));
            params.insert(QStringLiteral("mountDeviationDeg"), p->alignment->mountDeviationDeg);
            params.insert(QStringLiteral("mountGravityErrorDeg"), p->alignment->mountGravityErrorDeg);
        }
        writeTrunkCalibProvenance(params, p->trunkSolve);   // streams[].device's two keys, when present
        o.insert(QStringLiteral("parameters"), params);
    } else {
        o.insert(QStringLiteral("parameters"), namedJson(std::get<rg::NamedValues>(r.parameters)));
    }
    o.insert(QStringLiteral("uncertainty"), r.uncertainty.isKnown() ? QJsonValue(namedJson(r.uncertainty.values()))
                                                                    : QJsonValue());   // null: not known
    o.insert(QStringLiteral("observedAtUtc"), rigTimeJson(r.observedAtUtc));
    if (r.evidence)
        o.insert(QStringLiteral("evidence"), QJsonObject{ { QStringLiteral("sessionId"), r.evidence->sessionId.toString() },
                                                          { QStringLiteral("fileName"), r.evidence->fileName } });
    return o;
}

TrunkCalibProvenance trunkSolveFrom(const QJsonObject &params)
{
    const QJsonValue src = params.value(QStringLiteral("calibrationSource"));
    if (src.isUndefined()) {
        if (params.contains(QStringLiteral("trunkSolve"))) unreadable(QStringLiteral("trunkSolve with no calibrationSource"));
        return {};
    }
    if (src.toString() != QLatin1String(kTrunkStandTallCalibSource))
        unreadable(QStringLiteral("a calibration source this build does not know: %1").arg(src.toVariant().toString()));
    const QJsonObject t = rigObject(params.value(QStringLiteral("trunkSolve")), QStringLiteral("trunkSolve"));
    if (!t.value(QStringLiteral("deltaTier")).isString()) unreadable(QStringLiteral("trunkSolve.deltaTier is not text"));
    for (const char *k : { "sigmaDeltaDeg", "sampleFraction", "maxAbsGyroDps", "gravityErrPct", "longAxisFromUpDeg",
                           "faceFromHorizontalDeg" })
        rigNumber(t.value(QLatin1String(k)), QStringLiteral("trunkSolve.%1").arg(QLatin1String(k)));
    return readTrunkCalibProvenance(params);
}

rg::CalibrationRecord recordFrom(const QJsonValue &v, const std::variant<rg::DeviceKey, rg::PlacementKey> &subject)
{
    const QJsonObject o = rigObject(v, QStringLiteral("a calibration record"));
    const QString kindName = rigString(o, "kind"), methodName = rigString(o, "method");
    const auto kind = rigKindFrom(kindName);
    const auto method = rigMethodFrom(methodName);
    if (!kind) unreadable(QStringLiteral("a calibration kind this build does not know: %1").arg(kindName));
    if (!method) unreadable(QStringLiteral("a calibration method this build does not know: %1").arg(methodName));
    const bool isSensor = std::holds_alternative<rg::PlacementKey>(subject);
    if (isSensor != (*kind == rg::CalibrationKind::SensorAlignment))
        unreadable(QStringLiteral("a %1 record on a %2").arg(kindName, isSensor ? QStringLiteral("sensor")
                                                                                 : QStringLiteral("camera")));
    const QJsonObject params = rigObject(o.value(QStringLiteral("parameters")), QStringLiteral("parameters"));

    const QJsonValue u = o.value(QStringLiteral("uncertainty"));
    if (!u.isUndefined() && !u.isNull() && !u.isObject()) unreadable(QStringLiteral("uncertainty is not σ by name"));
    rg::Uncertainty uncertainty = u.isObject() ? rg::Uncertainty::sigmas(namedFrom(u.toObject(), "uncertainty"))
                                               : rg::Uncertainty::notKnown();
    const QDateTime observed = rigTimeFrom(o.value(QStringLiteral("observedAtUtc")), "observedAtUtc");

    rg::CalibrationRecord r = [&] {
        if (!isSensor)
            return rg::CalibrationRecord::forCamera(std::get<rg::DeviceKey>(subject), *kind, *method,
                                                    namedFrom(params, "parameters"), uncertainty, observed);
        rg::SensorAlignmentParameters p;
        p.role = rigRoleFrom(rigString(params, "role"));
        const bool hasA = params.contains(QStringLiteral("alignA")), hasM = params.contains(QStringLiteral("mountM"));
        const bool hasDev = params.contains(QStringLiteral("mountDeviationDeg"));
        const bool hasGrav = params.contains(QStringLiteral("mountGravityErrorDeg"));
        if (hasA || hasM || hasDev || hasGrav) {
            if (!(hasA && hasM && hasDev && hasGrav))
                unreadable(QStringLiteral("an alignment without all of alignA, mountM and the two mount checks"));
            rg::SensorAlignment a;
            a.alignA               = quatFrom(params.value(QStringLiteral("alignA")), "alignA");
            a.mountM               = quatFrom(params.value(QStringLiteral("mountM")), "mountM");
            a.mountDeviationDeg    = rigNumber(params.value(QStringLiteral("mountDeviationDeg")), QStringLiteral("mountDeviationDeg"));
            a.mountGravityErrorDeg = rigNumber(params.value(QStringLiteral("mountGravityErrorDeg")), QStringLiteral("mountGravityErrorDeg"));
            p.alignment = a;
        }
        p.trunkSolve = trunkSolveFrom(params);
        return rg::CalibrationRecord::forSensor(std::get<rg::PlacementKey>(subject), *method, std::move(p),
                                                uncertainty, observed);
    }();
    const QJsonValue e = o.value(QStringLiteral("evidence"));
    if (!e.isUndefined() && !e.isNull()) {
        const QJsonObject eo = rigObject(e, QStringLiteral("evidence"));
        r.evidence = rg::CalibrationEvidence{ SessionId::fromString(rigString(eo, "sessionId")), rigString(eo, "fileName") };
    }
    return r;
}

rg::CameraSetup cameraFrom(const QJsonValue &v)
{
    const QJsonObject o = rigObject(v, QStringLiteral("a camera entry"));
    const QString keyText = rigString(o, "key");
    const rg::DeviceKey key = rg::DeviceKey::fromPersistedCameraKey(keyText);
    if (!key.isCamera()) unreadable(QStringLiteral("a camera key this build cannot read: %1").arg(keyText));
    rg::CameraSetup c(key);
    const QJsonValue p = o.value(QStringLiteral("perspective"));
    if (!p.isUndefined()) {
        const double code = rigNumber(p, QStringLiteral("perspective"));
        if (code != double(int(code))) unreadable(QStringLiteral("perspective is not a code"));
        c.setPerspectiveCode(int(code));   // kept as its number, a code this build does not know included
    }
    c.mirrored     = rigFlag(o, "mirrored");
    c.fixedInPlace = rigFlag(o, "fixedInPlace");
    const QJsonValue area = o.value(QStringLiteral("hittingArea"));
    if (!area.isUndefined() && !area.isNull()) {
        if (!area.isArray() || area.toArray().size() != 4) unreadable(QStringLiteral("hittingArea is not [x, y, w, h]"));
        const QJsonArray a = area.toArray();
        const QString w = QStringLiteral("hittingArea");
        c.hittingArea = QRectF(rigNumber(a[0], w), rigNumber(a[1], w), rigNumber(a[2], w), rigNumber(a[3], w));
    }
    for (const QJsonValue &r : rigArray(o, "calibrations")) c.calibrations.append(recordFrom(r, key));
    return c;
}

rg::SensorSetup sensorFrom(const QJsonValue &v)
{
    const QJsonObject o = rigObject(v, QStringLiteral("a sensor entry"));
    const QString keyText = rigString(o, "key"), deviceText = rigString(o, "device");
    const rg::PlacementKey placement = rg::PlacementKey::fromPersisted(keyText);
    const rg::DeviceKey device = rg::DeviceKey::fromPersistedWithDescription(deviceText);
    if (placement.isNull() || !device.isSensor() || device.persistedId() != placement.device().persistedId())
        unreadable(QStringLiteral("a sensor this build cannot read: %1 / %2").arg(keyText, deviceText));
    rg::SensorSetup s;
    s.key  = rg::PlacementKey(device, placement.lane());   // the device with its description
    s.role = rigRoleFrom(rigString(o, "role"));
    const QJsonValue cal = o.value(QStringLiteral("calibration"));
    if (!cal.isUndefined() && !cal.isNull()) s.calibration = recordFrom(cal, s.key);
    return s;
}

} // namespace

RigReferenceRead readRigReference(const QJsonObject &root)
{
    RigReferenceRead out;
    const QJsonValue v = root.value(QStringLiteral("rig"));
    if (v.isUndefined())
        return out;   // no block: Unknown, and nothing to say
    try {
        const QJsonObject block = rigObject(v, QStringLiteral("the rig block"));
        const QJsonValue schema = block.value(QStringLiteral("schema"));
        if (schema.toString() != QLatin1String(kRigBlockSchema))
            unreadable(QStringLiteral("a rig block tag this build does not read: %1").arg(schema.toVariant().toString()));
        const QJsonValue state = block.value(QStringLiteral("state"));
        if (state.toString() == QLatin1String("none")) {
            out.reference = rg::RigReference::none();
            return out;
        }
        if (state.toString() != QLatin1String("known"))
            unreadable(QStringLiteral("a rig state this build does not know: %1").arg(state.toVariant().toString()));
        const QString idText = rigString(block, "id"), stateText = rigString(block, "stateId");
        const RigRef ref(RigId::fromString(idText), RigStateId::fromString(stateText));
        if (ref.isNull()) unreadable(QStringLiteral("a rig id this build cannot read: %1 / %2").arg(idText, stateText));
        rg::RigState rigState;
        rigState.sinceUtc = rigTimeFrom(block.value(QStringLiteral("sinceUtc")), "sinceUtc");
        for (const QJsonValue &c : rigArray(block, "cameras")) rigState.cameras.append(cameraFrom(c));
        for (const QJsonValue &s : rigArray(block, "sensors")) rigState.sensors.append(sensorFrom(s));
        out.reference = rg::RigReference::known(ref, std::move(rigState));
    } catch (const Unreadable &u) {
        out.reference  = rg::RigReference::unknown();
        out.whyUnknown = u.why;
    }
    return out;
}

QJsonObject rigReferenceJson(const rig::RigReference &reference)
{
    using State = rig::RigReference::State;
    if (reference.state() == State::Unknown)
        return {};
    QJsonObject o{ { QStringLiteral("schema"), QString::fromLatin1(kRigBlockSchema) } };
    if (reference.state() == State::None) {
        o.insert(QStringLiteral("state"), QStringLiteral("none"));
        return o;
    }
    const rig::RigState &s = reference.rigState();
    o.insert(QStringLiteral("state"), QStringLiteral("known"));
    o.insert(QStringLiteral("id"), reference.ref().rig().toString());
    o.insert(QStringLiteral("stateId"), reference.ref().state().toString());
    if (s.sinceUtc.isValid()) o.insert(QStringLiteral("sinceUtc"), rigTimeJson(s.sinceUtc));
    QJsonArray cameras;
    for (const rig::CameraSetup &c : s.cameras) {
        QJsonObject e;
        e.insert(QStringLiteral("key"), c.key().persistedCameraKey());
        e.insert(QStringLiteral("perspective"), c.perspectiveCode());
        e.insert(QStringLiteral("mirrored"), c.mirrored);
        e.insert(QStringLiteral("fixedInPlace"), c.fixedInPlace);
        if (c.hittingArea)
            e.insert(QStringLiteral("hittingArea"), QJsonArray{ c.hittingArea->x(), c.hittingArea->y(),
                                                                c.hittingArea->width(), c.hittingArea->height() });
        QJsonArray records;
        for (const rig::CalibrationRecord &r : c.calibrations) records.append(recordJson(r));
        e.insert(QStringLiteral("calibrations"), records);
        cameras.append(e);
    }
    o.insert(QStringLiteral("cameras"), cameras);
    QJsonArray sensors;
    for (const rig::SensorSetup &x : s.sensors) {
        QJsonObject e;
        e.insert(QStringLiteral("key"), x.key.persisted());
        e.insert(QStringLiteral("device"), x.key.device().persistedWithDescription());
        e.insert(QStringLiteral("role"), analysis::placementRoleName(x.role));
        if (x.calibration) e.insert(QStringLiteral("calibration"), recordJson(*x.calibration));
        sensors.append(e);
    }
    o.insert(QStringLiteral("sensors"), sensors);
    return o;
}

analysis::ClubReview clubReviewOf(const QJsonObject &root)
{
    const QJsonObject review = root.value(QStringLiteral("review")).toObject();
    analysis::ClubReview r;
    r.correction = review.value(QStringLiteral("clubOverride")).toString();
    r.declared   = review.value(QStringLiteral("club")).toString();
    const QJsonObject device = root.value(QStringLiteral("capture")).toObject().value(QStringLiteral("deviceClub")).toObject();
    r.device.name     = device.value(QStringLiteral("name")).toString().trimmed();
    r.device.geometry = geometryFromJson(device);
    return r;
}

} // namespace pinpoint
