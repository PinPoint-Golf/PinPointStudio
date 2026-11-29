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

#include "swing_store.h"

#include "ppsw_qt.h"

#include <ppswing/json.h>
#include <ppswing/ppswing.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>

#include <algorithm>
#include <string>
#include <vector>

namespace pinpoint::SwingStore {

namespace {

// The stream keys swingDeviceTokens() reads. Everything else a stream carries (frame stamps, IMU
// samples, capture settings) is dropped before conversion — that is the whole point of the read.
constexpr const char *kHeadKeys[] = { "kind", "alias", "file", "setup", "instrument" };

bool isHeadKey(const std::string &k)
{
    for (const char *h : kHeadKeys)
        if (k == h) return true;
    return false;
}

ppsw::Value trimmedStream(const ppsw::Value &el)
{
    if (el.kind() != ppsw::Value::Kind::Object) return {};
    ppsw::Object o;
    for (const auto &m : el.asObject().members)
        if (isHeadKey(m.first)) o.add(m.first, m.second);
    return ppsw::Value(std::move(o));
}

// { streams: [...trimmed...], launchMonitor: { kind } } out of a decoded root (see loadSummaryBlock).
QJsonObject deviceHeads(const ppsw::Reader &r, const ppsw::Value &root)
{
    QJsonObject out;
    if (root.kind() != ppsw::Value::Kind::Object) return out;

    ppsw::Value streams;
    if (const ppsw::Value *st = root.get("streams")) {
        // A writer may split a large streams array into its own chunk; follow it rather than
        // report a swing as having no devices. Rare, and only ever the pre-`devices` swings.
        const ppsw::Value v = st->kind() == ppsw::Value::Kind::Ref ? r.chunk(st->asRef().name) : *st;
        if (v.kind() == ppsw::Value::Kind::Table) {
            // Columnar: keep the head columns (and their presence bitmaps), drop the rest.
            const ppsw::Table &t = v.asTable();
            ppsw::Table k;
            k.rows     = t.rows;
            k.rownulls = t.rownulls;
            for (size_t i = 0; i < t.keys.size(); ++i) {
                if (!isHeadKey(t.keys[i])) continue;
                k.keys.push_back(t.keys[i]);
                k.columns.push_back(t.columns[i]);
                k.present.push_back(t.present[i]);
            }
            streams = ppsw::Value(std::move(k));
        } else if (v.kind() == ppsw::Value::Kind::Array) {
            ppsw::Array a;
            for (const ppsw::Value &el : v.asArray()) a.push_back(trimmedStream(el));
            streams = ppsw::Value(std::move(a));
        }
    }
    out.insert(QStringLiteral("streams"), ppswqt::toQt(streams));

    if (const ppsw::Value *lm = root.get("launchMonitor"); lm && lm->kind() == ppsw::Value::Kind::Object)
        if (const ppsw::Value *kind = lm->get("kind"); kind && kind->kind() == ppsw::Value::Kind::String)
            out.insert(QStringLiteral("launchMonitor"),
                       QJsonObject{ { QStringLiteral("kind"), QString::fromStdString(kind->asString()) } });

    // The club facts the board's legacy-stub exception reads (club_vocabulary.h swingDocIsLegacyClubStub; J-106, interim):
    // review.club, capture.club.name, capture.deviceClub.name and capture.shotSource, a few strings. Never persisted in the
    // summary block: derived here, read time only. A block split into its own chunk is followed, as `streams` is.
    const auto objectAt = [&r](const ppsw::Value *v) -> ppsw::Value {
        if (!v) return {};
        return v->kind() == ppsw::Value::Kind::Ref ? r.chunk(v->asRef().name) : *v;
    };
    const auto stringAt = [](const ppsw::Value &obj, const char *key) -> QString {
        if (obj.kind() != ppsw::Value::Kind::Object) return {};
        const ppsw::Value *v = obj.get(key);
        return v && v->kind() == ppsw::Value::Kind::String ? QString::fromStdString(v->asString()) : QString();
    };
    const ppsw::Value review  = objectAt(root.get("review"));
    const ppsw::Value capture = objectAt(root.get("capture"));
    if (const QString club = stringAt(review, "club"); !club.isEmpty())
        out.insert(QStringLiteral("review"), QJsonObject{ { QStringLiteral("club"), club } });
    if (capture.kind() == ppsw::Value::Kind::Object) {
        QJsonObject cap;
        if (const QString src = stringAt(capture, "shotSource"); !src.isEmpty())
            cap.insert(QStringLiteral("shotSource"), src);
        for (const char *key : { "club", "deviceClub" }) {
            const ppsw::Value club = objectAt(capture.get(key));
            if (const QString name = stringAt(club, "name"); !name.isEmpty())
                cap.insert(QLatin1String(key), QJsonObject{ { QStringLiteral("name"), name } });
        }
        if (!cap.isEmpty())
            out.insert(QStringLiteral("capture"), cap);
    }

    // The golfer's hand, for a summary block written before it recorded one (SwingSummary::handedness).
    if (const ppsw::Value *ath = root.get("athlete"); ath && ath->kind() == ppsw::Value::Kind::Object)
        if (const ppsw::Value *hand = ath->get("handedness"); hand && hand->kind() == ppsw::Value::Kind::String)
            out.insert(QStringLiteral("athlete"),
                       QJsonObject{ { QStringLiteral("handedness"), QString::fromStdString(hand->asString()) } });
    return out;
}

constexpr auto kSummaryKey = "summary";

// libppswing takes UTF-8 paths. On Windows it opens them through the wide API (file.cpp), so
// a library under a non-ASCII user name still works.
std::string nativePath(const QString &p) { return p.toStdString(); }

DocInfo infoOf(const QString &path, Format f)
{
    const QFileInfo fi(path);
    if (!fi.exists()) return {};
    DocInfo d;
    d.format  = f;
    d.path    = path;
    d.size    = fi.size();
    d.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    return d;
}

QJsonObject loadJsonFile(const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot read %1: %2").arg(path, f.errorString());
        return {};
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("cannot parse %1: %2").arg(path, pe.errorString());
        return {};
    }
    return doc.object();
}

QJsonObject loadPpswFile(const QString &path, QString *error)
{
    try {
        const ppsw::Reader r = ppsw::Reader::open(nativePath(path));
        const QJsonObject root = ppswqt::toQtObject(r.loadAll());
        if (root.isEmpty() && error)
            *error = QStringLiteral("%1 holds no document object").arg(path);
        return root;
    } catch (const std::exception &e) {
        if (error) *error = QStringLiteral("cannot read %1: %2").arg(path, QString::fromUtf8(e.what()));
        return {};
    }
}

// loadAnalysis(): the one chunk it wants, and the per-frame tracks it never returns.
constexpr auto kMetricsChunk = "/analysis/metrics";
constexpr const char *kTrackKeys[] = { "pose2d", "poseDtl", "skeleton3d", "club", "clubDtl",
                                       "club3d", "ball", "impact" };

// A chunk on the path to `target`: the chunk itself, anything inside it, or any chunk ABOVE it (the
// "/analysis" a big analysis block is split into).
bool onPath(const std::string &name, const std::string &target)
{
    return name == target || name.rfind(target + "/", 0) == 0 || target.rfind(name + "/", 0) == 0;
}

bool onAnyPath(const std::string &name, const std::vector<std::string> &targets)
{
    return std::any_of(targets.begin(), targets.end(),
                       [&](const std::string &t) { return onPath(name, t); });
}

// Resolve the refs on the wanted paths in place; drop every other ref unread (an object member is
// removed, an array element becomes null — no swing document puts a ref in an array).
void keepPaths(const ppsw::Reader &r, ppsw::Value &v, const std::vector<std::string> &targets)
{
    using K = ppsw::Value::Kind;
    if (v.kind() == K::Object) {
        auto &mem = v.asObject().members;
        for (auto it = mem.begin(); it != mem.end();) {
            if (it->second.kind() == K::Ref) {
                const std::string name = it->second.asRef().name;
                if (!onAnyPath(name, targets)) { it = mem.erase(it); continue; }
                it->second = r.chunk(name);
            }
            keepPaths(r, it->second, targets);
            ++it;
        }
    } else if (v.kind() == K::Array) {
        for (ppsw::Value &e : v.asArray()) {
            if (e.kind() == K::Ref) {
                const std::string name = e.asRef().name;
                e = onAnyPath(name, targets) ? r.chunk(name) : ppsw::Value();
            }
            keepPaths(r, e, targets);
        }
    }
}

} // namespace

QString ppswPath(const QString &swingDir)          { return swingDir + QStringLiteral("/swing.ppsw"); }
QString jsonPath(const QString &swingDir)          { return swingDir + QStringLiteral("/swing.json"); }
QString legacySummaryPath(const QString &swingDir) { return swingDir + QStringLiteral("/swing_summary.json"); }

DocInfo info(const QString &swingDir)
{
    if (swingDir.isEmpty()) return {};
    const DocInfo p = infoOf(ppswPath(swingDir), Format::Ppsw);
    if (p.exists()) return p;
    return infoOf(jsonPath(swingDir), Format::Json);
}

bool hasDocument(const QString &swingDir) { return info(swingDir).exists(); }

QJsonObject load(const QString &swingDir, QString *error)
{
    const DocInfo d = info(swingDir);
    switch (d.format) {
        case Format::Ppsw: return loadPpswFile(d.path, error);
        case Format::Json: return loadJsonFile(d.path, error);
        case Format::None: break;
    }
    if (error) *error = QStringLiteral("no swing document in %1").arg(swingDir);
    return {};
}

QByteArray loadText(const QString &swingDir, QString *error)
{
    const DocInfo d = info(swingDir);
    if (d.format == Format::Json) {
        QFile f(d.path);
        if (!f.open(QIODevice::ReadOnly)) {
            if (error) *error = QStringLiteral("cannot read %1: %2").arg(d.path, f.errorString());
            return {};
        }
        return f.readAll();
    }
    if (d.format == Format::Ppsw) {
        try {
            const std::string s = ppsw::toJson(ppsw::toPlain(ppsw::Reader::open(nativePath(d.path)).loadAll()));
            return QByteArray(s.data(), qsizetype(s.size()));
        } catch (const std::exception &e) {
            if (error) *error = QStringLiteral("cannot read %1: %2").arg(d.path, QString::fromUtf8(e.what()));
            return {};
        }
    }
    if (error) *error = QStringLiteral("no swing document in %1").arg(swingDir);
    return {};
}

QJsonObject loadSummaryBlock(const QString &swingDir, QJsonObject *heads)
{
    const QString path = ppswPath(swingDir);
    if (!QFileInfo::exists(path)) return {};
    try {
        const ppsw::Reader r = ppsw::Reader::open(nativePath(path));
        const ppsw::Value root = r.root();
        if (heads)
            *heads = deviceHeads(r, root);
        const ppsw::Value *s = root.get(kSummaryKey);
        if (!s) return {};
        // A summary is a few KB and always lands in the root chunk, but a chunk boundary is the
        // writer's decision (splitBytes), not a promise — follow a ref rather than assume.
        if (s->kind() == ppsw::Value::Kind::Ref)
            return ppswqt::toQtObject(r.chunk(s->asRef().name));
        return ppswqt::toQtObject(*s);
    } catch (const std::exception &) {
        return {};
    }
}

QJsonObject loadAnalysis(const QString &swingDir, QString *error)
{
    const DocInfo d = info(swingDir);
    if (d.format == Format::Json) {
        // No chunks to skip: the whole parse, then the same removal, so the shape matches.
        QJsonObject root = loadJsonFile(d.path, error);
        if (root.contains(QStringLiteral("analysis"))) {
            QJsonObject an = root.value(QStringLiteral("analysis")).toObject();
            for (const char *k : kTrackKeys) an.remove(QLatin1String(k));
            root.insert(QStringLiteral("analysis"), an);
        }
        return root;
    }
    if (d.format == Format::None) {
        if (error) *error = QStringLiteral("no swing document in %1").arg(swingDir);
        return {};
    }
    try {
        const ppsw::Reader r = ppsw::Reader::open(nativePath(d.path));
        ppsw::Value root = r.root();
        keepPaths(r, root, { kMetricsChunk });
        if (root.kind() == ppsw::Value::Kind::Object) {
            if (ppsw::Value *an = root.asObject().find("analysis");
                an && an->kind() == ppsw::Value::Kind::Object) {
                auto &mem = an->asObject().members;
                mem.erase(std::remove_if(mem.begin(), mem.end(), [](const auto &m) {
                              for (const char *k : kTrackKeys)
                                  if (m.first == k) return true;
                              return false;
                          }), mem.end());
            }
        }
        const QJsonObject out = ppswqt::toQtObject(root);
        if (out.isEmpty() && error)
            *error = QStringLiteral("%1 holds no document object").arg(d.path);
        return out;
    } catch (const std::exception &e) {
        if (error) *error = QStringLiteral("cannot read %1: %2").arg(d.path, QString::fromUtf8(e.what()));
        return {};
    }
}

QJsonObject loadParts(const QString &swingDir, const QStringList &chunkPaths, QString *error)
{
    const DocInfo d = info(swingDir);
    if (d.format == Format::Json) return loadJsonFile(d.path, error);
    if (d.format == Format::None) {
        if (error) *error = QStringLiteral("no swing document in %1").arg(swingDir);
        return {};
    }
    try {
        std::vector<std::string> targets;
        targets.reserve(size_t(chunkPaths.size()));
        for (const QString &p : chunkPaths) targets.push_back(p.toStdString());
        const ppsw::Reader r = ppsw::Reader::open(nativePath(d.path));
        ppsw::Value root = r.root();
        keepPaths(r, root, targets);
        const QJsonObject out = ppswqt::toQtObject(root);
        if (out.isEmpty() && error)
            *error = QStringLiteral("%1 holds no document object").arg(d.path);
        return out;
    } catch (const std::exception &e) {
        if (error) *error = QStringLiteral("cannot read %1: %2").arg(d.path, QString::fromUtf8(e.what()));
        return {};
    }
}

// The documented exception to the one atomic-write helper (src/Core/atomic_write.h, R-PERS-2; D8):
// libppswing's own writeFileAtomic, which also syncs the folder.
bool writeFile(const QString &path, const QJsonObject &root, QString *error)
{
    try {
        // Lossless (the Phase 2 decision): no precision hints, so every value reads back exactly.
        ppsw::writeFile(nativePath(path), ppswqt::fromQt(root));
        return true;
    } catch (const std::exception &e) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path, QString::fromUtf8(e.what()));
        return false;
    }
}

bool save(const QString &swingDir, const QJsonObject &root, QString *error)
{
    if (!writeFile(ppswPath(swingDir), root, error))
        return false;
    // The rewrite supersedes a JSON-era document and its sidecar. Left behind, a stale swing.json
    // would be invisible (swing.ppsw wins) but would still be copied, backed up and grepped.
    QFile::remove(jsonPath(swingDir));
    QFile::remove(legacySummaryPath(swingDir));
    return true;
}

ConvertResult convertDir(const QString &swingDir, const SummaryFn &summaryFn, bool deleteJson)
{
    ConvertResult r;
    const QString json = jsonPath(swingDir);
    const QString ppswFile = ppswPath(swingDir);
    const bool haveJson = QFileInfo::exists(json);
    if (QFileInfo::exists(ppswFile) && !haveJson) {
        r.outcome   = ConvertResult::Outcome::AlreadyPpsw;
        r.ppswBytes = QFileInfo(ppswFile).size();
        return r;
    }
    if (!haveJson) {
        r.outcome = ConvertResult::Outcome::NoDocument;
        return r;
    }

    QFile f(json);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = QStringLiteral("cannot read %1: %2").arg(json, f.errorString());
        return r;
    }
    const QByteArray text = f.readAll();
    f.close();
    r.jsonBytes = text.size();

    // A swing.ppsw beside a swing.json is a previous attempt that did not finish (it would have
    // deleted the JSON). The JSON is the original; start again from it, and on any failure remove
    // whatever .ppsw is there — while the JSON exists, the .ppsw is only ever derived from it.
    try {
        ppsw::Value original = ppsw::parseJson(std::string_view(text.constData(), size_t(text.size())));
        if (original.kind() != ppsw::Value::Kind::Object) {
            r.error = QStringLiteral("%1 is not a JSON object").arg(json);
            return r;
        }
        if (original.get(kSummaryKey)) {
            r.error = QStringLiteral("%1 already carries a top-level \"summary\"").arg(json);
            return r;
        }

        // The summary is built from Qt's reading of the same text — it is the app's function, and
        // it only ever sees what the app would see.
        QJsonObject summary;
        if (summaryFn) {
            QJsonParseError pe{};
            const QJsonObject qroot = QJsonDocument::fromJson(text, &pe).object();
            if (pe.error == QJsonParseError::NoError)
                summary = summaryFn(qroot, swingDir);
        }

        ppsw::Value tree = original;
        if (!summary.isEmpty())
            tree.asObject().add(kSummaryKey, ppswqt::fromQt(summary));
        ppsw::writeFile(nativePath(ppswFile), tree);

        // Verify from the file, with a reader that shares nothing with the writer's state.
        ppsw::Value back = ppsw::Reader::open(nativePath(ppswFile)).loadAll();
        if (back.kind() != ppsw::Value::Kind::Object) {
            QFile::remove(ppswFile);
            r.error = QStringLiteral("%1 read back as a non-object").arg(ppswFile);
            return r;
        }
        auto &members = back.asObject().members;
        bool sawSummary = false;
        for (auto it = members.begin(); it != members.end(); ++it) {
            if (it->first == kSummaryKey) { members.erase(it); sawSummary = true; break; }
        }
        std::string diff;
        if (sawSummary == summary.isEmpty() || !ppsw::semanticEqual(back, original, &diff)) {
            QFile::remove(ppswFile);
            r.error = sawSummary == summary.isEmpty()
                          ? QStringLiteral("summary block lost in the round trip")
                          : QStringLiteral("round trip differs at %1")
                                .arg(QString::fromStdString(diff.empty() ? std::string("/") : diff));
            return r;
        }
    } catch (const std::exception &e) {
        QFile::remove(ppswFile);
        r.error = QStringLiteral("%1: %2").arg(json, QString::fromUtf8(e.what()));
        return r;
    }

    r.ppswBytes = QFileInfo(ppswFile).size();
    if (deleteJson) {
        if (!QFile::remove(json)) {
            r.error = QStringLiteral("converted and verified, but cannot delete %1").arg(json);
            return r;
        }
        QFile::remove(legacySummaryPath(swingDir));
    }
    r.outcome = ConvertResult::Outcome::Converted;
    return r;
}

namespace {
void collectSwingDirs(const QString &dir, QStringList &out, int depth)
{
    if (hasDocument(dir))
        out << dir;
    if (depth > 8) return;   // library/athlete/session/swing is four; never follow a loop forever
    // An explicit walk, not QDirIterator::Subdirectories: that RECURSES into hidden directories even
    // when QDir::Hidden keeps them out of the listing, and .pinpoint-trash must stay out of it.
    const QStringList subs = QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QString &name : subs)
        if (!name.startsWith(QLatin1Char('.')))
            collectSwingDirs(dir + QLatin1Char('/') + name, out, depth + 1);
}
} // namespace

QStringList swingDirsUnder(const QString &root)
{
    QStringList dirs;
    collectSwingDirs(QDir::cleanPath(root), dirs, 0);
    dirs.sort();
    return dirs;
}

QByteArray toJsonText(const QJsonObject &root)
{
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

} // namespace pinpoint::SwingStore
