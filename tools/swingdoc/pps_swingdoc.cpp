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

// pps_swingdoc — THE C++ BACKEND OF tools/pp_swingdoc.py (the shot-ownership plan's phase 3). Python reads a shot's, a
// session's and an athlete's files only through pp_swingdoc.py, and pp_swingdoc.py reads them only through this: the
// tools' one entry (tools/entry/tool_entry.h), so every read is the owning object's own (Shot::documentText,
// Shot::markupTruth, …). It READS ONLY — the entry's read mode, in which every store refuses every write — but for one op,
// copy_sessions, a tools-only copy into a scratch library (below).
//
//   pps_swingdoc --serve [--allow-in-progress]
//
// One request per line on stdin, one compact JSON reply per line on stdout, in order. Each request is a JSON object with
// "op" and its arguments; each reply is {"ok":true, …} or {"ok":false,"error":"…"}:
//
//   {"op":"hello"}                          → {"ok":true,"protocol":2}
//   {"op":"held"}                           → {"ok":true,"held":<sessions held between requests>}   (0: every request's
//                                             sessions are let go after it)
//   {"op":"doc","swing":<swing folder>}     → {"ok":true,"doc":<the document, as its file holds it>}
//   {"op":"has","swing":<swing folder>}     → {"ok":true,"has":true|false}   (a shot with a document)
//   {"op":"stamp","swing":…}                → {"ok":true,"exists":…,"size":…,"mtimeMs":…}   (Shot::documentStamp: its
//                                             document's size and mtime, to tell a rewrite)
//   {"op":"truth","swing":…,"view":"faceon"|"dtl"} → {"ok":true,"truth":<object>|null}
//   {"op":"swings","root":<folder>}         → {"ok":true,"swings":[<swing folder>…],"skipped":[<why>…]}
//   {"op":"media","swing":…,"stream":<camera alias or view>,"part":"video"|"raw"|"ballbase"|"thumbnail"}
//                                           → {"ok":true,"path":<read-only path>}   (Python tools only: Shot::mediaPath, the
//                                             file the shot's own stream entry names)
//   {"op":"phase_grid","swing":…}           → {"ok":true,"grid":<the grid in its sidecar's form>|null}   (Shot::phaseGrid,
//                                             parsed if need be, nothing written)
//   {"op":"diagnostics","session":<folder>} → {"ok":true,"diagnostics":<the session's diagnostics.json>|null,"state":…}
//                                             (Session::readDiagnostics)
//   {"op":"work_ons","session":<folder>}   → {"ok":true,"workOns":<the session's work_ons.json>|null,"why":…}
//                                             (Session::readWorkOns)
//   {"op":"run_document","folder":<run folder>,"withDoc":true|false}
//                                           → {"ok":true,"exists":…,"mtimeMs":…,"doc":<its document>|null}   (a TOOL'S OWN
//                                             run folder's swing-format document, an older run tree's, through ToolFiles;
//                                             refused in or inside a swing folder: a shot's is "doc")
//   {"op":"inside","path":<path>}           → {"ok":true,"inside":true|false,"why":…}   (is it a swing folder or inside one:
//                                             the --out guard's rule)
//   {"op":"inside_shot","path":<path>}      → the same, by the read rule: a SHOT's folder or inside one (an older run
//                                             folder holding its own document is not)
//   {"op":"copy_sessions","sessions":[<session folder>…],"dest":<scratch library>,"athleteFiles":true|false,
//    "shots":[<swing_NNNN>…],"leaveOut":["raw","ballbase"],"intoAthleteFolder":true|false}
//                                           → {"ok":true,"sessions":[<copy>…],"athleteFiles":[<copied file>…],
//                                              "sources":[[<source file>,size,mtimeMs]…]}   (shots: only those carried;
//                                             leaveOut: each stream's raw sidecar / ball baseline not copied;
//                                             intoAthleteFolder: dest is the copies' athlete folder, no record copied)
//   {"op":"stamps","paths":[<path>…]}       → {"ok":true,"stamps":[[<path>,exists,size,mtimeMs]…]}   (a stat of each: what
//                                             a "the sources were left untouched" check compares with a copy's sources)
//                                             THE ONE OP THAT WRITES, and only into a scratch library: a TOOLS-ONLY COPY
//                                             (Session::copyTo, Athlete::copyRecordTo; the owner, 29 Nov 2026), through a
//                                             second entry that may write; refused into the library it came from or a
//                                             swing folder. The sources are only read.
//
// "doc" is the document's own text (Shot::documentText): libppswing's writer for a .ppsw, so the int / double distinction
// the file holds is kept and json.loads gives what pp_swingdoc's old pure-Python reader gave; a swing.json's bytes.
// A session in progress is refused (D11) unless --allow-in-progress.

#include "../entry/tool_entry.h"
#include "../../src/Core/tests/isolated_stores.h"

#include "../../src/DomainModel/athlete.h"
#include "../../src/DomainModel/session.h"
#include "../../src/DomainModel/tool_files_port.h"
#include "../../src/DomainModel/shot.h"
#include "../../src/Diagnostics/model/measure_sample.h"   // savePhaseGrid: the grid in its sidecar's form (pure)

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>
#include <iostream>
#include <string>

using namespace pinpoint;

namespace {

constexpr int kProtocol = 2;   // 2: phase 3's stage-4 ops (stamp, work_ons, run_document, inside_shot, stamps, held) and the copy options

void reply(const QByteArray &line)
{
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void replyObject(const QJsonObject &o) { reply(QJsonDocument(o).toJson(QJsonDocument::Compact)); }

// A refused request: the reply, and the same line on stderr, which is the caller's (pp_swingdoc inherits it).
void replyError(const QString &why)
{
    std::fprintf(stderr, "pps_swingdoc: %s\n", qPrintable(why));
    std::fflush(stderr);
    replyObject({ { "ok", false }, { "error", why } });
}

std::unique_ptr<tools::ToolEntry> g_writer;   // the copy's entry, made on its first use
bool g_allowInProgress = false;

QByteArray handle(tools::ToolEntry &entry, const QJsonObject &req, bool *handled)
{
    *handled = true;
    const QString op = req.value(QStringLiteral("op")).toString();
    QString why;
    if (op == QLatin1String("held"))   // how many sessions the entries hold between requests: always 0 (pp_swingdoc_test)
        return QJsonDocument(QJsonObject{ { "ok", true },
                                          { "held", entry.heldSessions() + (g_writer ? g_writer->heldSessions() : 0) } })
            .toJson(QJsonDocument::Compact);
    if (op == QLatin1String("hello"))
        return QJsonDocument(QJsonObject{ { "ok", true }, { "protocol", kProtocol } }).toJson(QJsonDocument::Compact);
    if (op == QLatin1String("doc") || op == QLatin1String("has") || op == QLatin1String("truth")
        || op == QLatin1String("stamp")) {
        Shot *shot = entry.shot(req.value(QStringLiteral("swing")).toString(), &why);
        // has: false only for a path that names no shot (the read rule: not a swing_NNNN folder with a document or in a
        // session folder); a shot that cannot be opened (its session in progress, unopenable) is an error, as for doc.
        if (op == QLatin1String("has") && !shot
            && !entry.files().insideShotFolder(req.value(QStringLiteral("swing")).toString()))
            return QJsonDocument(QJsonObject{ { "ok", true }, { "has", false }, { "why", why } }).toJson(QJsonDocument::Compact);
        if (!shot) {
            *handled = false;
            replyError(why);
            return {};
        }
        if (op == QLatin1String("has"))
            return QJsonDocument(QJsonObject{ { "ok", true }, { "has", shot->summary().ok } }).toJson(QJsonDocument::Compact);
        if (op == QLatin1String("stamp")) {
            const DocumentStamp st = shot->documentStamp();
            return QJsonDocument(QJsonObject{ { "ok", true }, { "exists", st.exists }, { "size", double(st.size) },
                                              { "mtimeMs", double(st.mtimeMs) } }).toJson(QJsonDocument::Compact);
        }
        if (op == QLatin1String("truth")) {
            const TruthView view = req.value(QStringLiteral("view")).toString() == QLatin1String("dtl") ? TruthView::DownTheLine
                                                                                                        : TruthView::FaceOn;
            const QJsonObject t = shot->markupTruth(view);
            return QJsonDocument(QJsonObject{ { "ok", true }, { "truth", t.isEmpty() ? QJsonValue() : QJsonValue(t) } })
                .toJson(QJsonDocument::Compact);
        }
        const QByteArray text = shot->documentText(&why);
        if (text.isEmpty()) {
            *handled = false;
            replyError(why);
            return {};
        }
        // The document's own text, spliced in whole (re-encoding it would lose the int / double distinction). A JSON-era
        // file is indented: a raw line break in valid JSON is only ever whitespace (one inside a string is escaped), so
        // each becomes a space and the reply stays one line.
        QByteArray out;
        out.reserve(text.size() + 20);
        out += "{\"ok\":true,\"doc\":";
        QByteArray body = text.trimmed();
        body.replace('\n', ' ').replace('\r', ' ');
        out += body;
        out += '}';
        entry.release(qobject_cast<Session *>(shot->parent()));   // one at a time: a sweep's memory stays flat
        return out;
    }
    if (op == QLatin1String("media") || op == QLatin1String("phase_grid")) {
        Shot *shot = entry.shot(req.value(QStringLiteral("swing")).toString(), &why);
        if (!shot) {
            *handled = false;
            replyError(why);
            return {};
        }
        if (op == QLatin1String("media")) {
            const QString partName = req.value(QStringLiteral("part")).toString();
            const MediaPart part = partName == QLatin1String("raw")         ? MediaPart::Raw
                                 : partName == QLatin1String("ballbase")    ? MediaPart::BallBaseline
                                 : partName == QLatin1String("thumbnail")   ? MediaPart::Thumbnail
                                                                             : MediaPart::Video;
            const QString path = shot->mediaPath(req.value(QStringLiteral("stream")).toString(), part, &why);
            if (path.isEmpty()) {
                *handled = false;
                replyError(why);
                return {};
            }
            return QJsonDocument(QJsonObject{ { "ok", true }, { "path", path } }).toJson(QJsonDocument::Compact);
        }
        const auto grid = shot->phaseGrid({}, SidecarPolicy::ParseNoWrite);
        const bool any = grid && !grid->swingDir.isEmpty();
        return QJsonDocument(QJsonObject{ { "ok", true },
                                          { "grid", any ? QJsonValue(analysis::savePhaseGrid(*grid, 0, 0)) : QJsonValue() } })
            .toJson(QJsonDocument::Compact);
    }
    if (op == QLatin1String("diagnostics")) {
        Session *s = entry.session(req.value(QStringLiteral("session")).toString(), &why);
        if (!s) {
            *handled = false;
            replyError(why);
            return {};
        }
        const DiagnosticsRead r = s->readDiagnostics();
        static const char *kStates[] = { "missing", "read", "newer", "unparseable", "unopenable" };
        QJsonValue doc;
        if (r.parsed()) {
            QJsonObject o = r.envelope.other;
            for (auto it = r.envelope.legacyGolferInput.constBegin(); it != r.envelope.legacyGolferInput.constEnd(); ++it)
                o.insert(it.key(), it.value());
            o.insert(QStringLiteral("schemaVersion"), r.envelope.schemaVersion);
            o.insert(QStringLiteral("session"), r.envelope.session);
            o.insert(QStringLiteral("ledger"), r.envelope.ledger);
            doc = o;
        }
        const QJsonObject out{ { "ok", true }, { "diagnostics", doc }, { "state", kStates[int(r.state)] }, { "why", r.error } };
        entry.release(s);
        return QJsonDocument(out).toJson(QJsonDocument::Compact);
    }
    if (op == QLatin1String("work_ons")) {
        Session *s = entry.session(req.value(QStringLiteral("session")).toString(), &why);
        if (!s) {
            *handled = false;
            replyError(why);
            return {};
        }
        const JsonFileRead r = s->readWorkOns();
        const QJsonObject out{ { "ok", true }, { "workOns", r.ok ? QJsonValue(r.root) : QJsonValue() }, { "why", r.error } };
        entry.release(s);
        return QJsonDocument(out).toJson(QJsonDocument::Compact);
    }
    if (op == QLatin1String("run_document")) {
        const bool        withDoc = req.value(QStringLiteral("withDoc")).toBool(true);
        const RunDocument r = entry.files().readRunDocument(req.value(QStringLiteral("folder")).toString(), withDoc);
        if (!r.error.isEmpty() && !r.exists) {
            *handled = false;
            replyError(r.error);
            return {};
        }
        QByteArray body = r.text.trimmed();
        if (body.isEmpty()) body = "null";
        body.replace('\n', ' ').replace('\r', ' ');   // a JSON-era file's line breaks: whitespace only (see "doc")
        QByteArray out = "{\"ok\":true,\"exists\":";
        out += r.exists ? "true" : "false";
        out += ",\"mtimeMs\":" + QByteArray::number(r.mtimeMs) + ",\"doc\":" + body + "}";
        return out;
    }
    if (op == QLatin1String("inside") || op == QLatin1String("inside_shot")) {
        const QString path = req.value(QStringLiteral("path")).toString();
        const bool in = op == QLatin1String("inside") ? entry.files().insideSwingFolder(path, &why)
                                                      : entry.files().insideShotFolder(path, &why);
        return QJsonDocument(QJsonObject{ { "ok", true }, { "inside", in }, { "why", why } }).toJson(QJsonDocument::Compact);
    }
    if (op == QLatin1String("copy_sessions")) {
        if (!g_writer) {
            tools::ToolEntryOptions w;
            w.write           = true;   // the copy writes, into the scratch library only; the sources are only read
            w.allowInProgress = g_allowInProgress;
            g_writer = std::make_unique<tools::ToolEntry>(w);
        }
        const QString dest = req.value(QStringLiteral("dest")).toString();
        const bool    all  = req.value(QStringLiteral("athleteFiles")).toBool();
        const bool    into = req.value(QStringLiteral("intoAthleteFolder")).toBool();   // dest is the copies' athlete folder
        SessionCopyOptions opts;
        for (const QJsonValue &v : req.value(QStringLiteral("shots")).toArray()) opts.shots << v.toString();
        for (const QJsonValue &v : req.value(QStringLiteral("leaveOut")).toArray()) {
            if (v.toString() == QLatin1String("raw")) opts.leaveOutRaw = true;
            else if (v.toString() == QLatin1String("ballbase")) opts.leaveOutBallBaseline = true;
            else {
                *handled = false;
                replyError(QStringLiteral("leaveOut takes \"raw\" and \"ballbase\", not \"%1\"").arg(v.toString()));
                return {};
            }
        }
        QJsonArray copied, files, sources;
        QSet<const Athlete *> recordsDone;
        for (const QJsonValue &v : req.value(QStringLiteral("sessions")).toArray()) {
            Session *s = g_writer->session(v.toString(), &why);
            if (!s) {
                *handled = false;
                replyError(why);
                return {};
            }
            Athlete *a = g_writer->athleteOf(s);
            // <dest>/<the session's athlete folder's name>: path text only.
            const QString athleteName = QDir::cleanPath(v.toString()).section(QLatin1Char('/'), -2, -2);
            const QString destAthlete = into ? QDir::cleanPath(dest) : QDir(dest).filePath(athleteName);
            QString to;
            QVector<FileStamp> read;
            const WriteResult w = s->copyTo(destAthlete, opts, &to, &read);
            if (!w.ok()) {
                *handled = false;
                replyError(w.error);
                return {};
            }
            copied.append(to);
            for (const FileStamp &f : read)
                sources.append(QJsonArray{ f.path, double(f.size), double(f.mtimeMs) });
            // The athlete's record, once per athlete, when it has one (athlete.json): what the athlete level reads. Not
            // into a destination that is itself the copies' athlete folder (it is the caller's, not a library's).
            if (!into && a && !recordsDone.contains(a) && g_writer->athleteSource(s) == QLatin1String("athlete.json")) {
                recordsDone.insert(a);
                QStringList done;
                const WriteResult r = a->copyRecordTo(destAthlete, all, &done);
                if (!r.ok()) {
                    *handled = false;
                    replyError(r.error);
                    return {};
                }
                for (const QString &f : done) files.append(f);
            }
            g_writer->release(s);
        }
        return QJsonDocument(QJsonObject{ { "ok", true }, { "sessions", copied }, { "athleteFiles", files },
                                          { "sources", sources } })
            .toJson(QJsonDocument::Compact);
    }
    if (op == QLatin1String("stamps")) {
        QStringList paths;
        for (const QJsonValue &v : req.value(QStringLiteral("paths")).toArray()) paths << v.toString();
        QJsonArray out;
        for (const FileStamp &f : entry.files().fileStamps(paths))
            out.append(QJsonArray{ f.path, f.exists, double(f.size), double(f.mtimeMs) });
        return QJsonDocument(QJsonObject{ { "ok", true }, { "stamps", out } }).toJson(QJsonDocument::Compact);
    }
    if (op == QLatin1String("swings")) {
        QStringList skipped;
        QJsonArray swings;
        const QList<Session *> sessions = entry.sessionsUnder(req.value(QStringLiteral("root")).toString(), &skipped);
        QStringList folders;
        for (Session *s : sessions) {
            for (Shot *shot : s->shots())
                if (shot->summary().ok) folders << shot->folder();
        }
        folders.sort();
        for (const QString &f : folders) swings.append(f);
        QJsonArray sk;
        for (const QString &k : skipped) sk.append(k);
        return QJsonDocument(QJsonObject{ { "ok", true }, { "swings", swings }, { "skipped", sk } }).toJson(QJsonDocument::Compact);
    }
    *handled = false;
    replyError(QStringLiteral("unknown op \"%1\"").arg(op));
    return {};
}

} // namespace

int main(int argc, char **argv)
{
    pinpoint::test::IsolatedStores isolated;   // this tool reads no settings, so it runs isolated (owner, 29 Nov)
    QCoreApplication app(argc, argv);
    bool serve = false, allowInProgress = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--serve") serve = true;
        else if (a == "--allow-in-progress") allowInProgress = true;
        else {
            std::fprintf(stderr, "pps_swingdoc: unknown argument %s\nusage: pps_swingdoc --serve [--allow-in-progress]\n", argv[i]);
            return 2;
        }
    }
    if (!serve) {
        std::fprintf(stderr, "usage: pps_swingdoc --serve [--allow-in-progress]\n");
        return 2;
    }
    g_allowInProgress = allowInProgress;
    tools::ToolEntryOptions o;
    o.allowInProgress = allowInProgress;
    tools::ToolEntry entry(o);   // read only: every store refuses every write
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        QJsonParseError pe{};
        const QJsonDocument req = QJsonDocument::fromJson(QByteArray::fromStdString(line), &pe);
        if (pe.error != QJsonParseError::NoError || !req.isObject()) {
            replyError(QStringLiteral("not a JSON object request: %1").arg(pe.errorString()));
            continue;
        }
        bool handled = false;
        const QByteArray out = handle(entry, req.object(), &handled);
        // EVERY SESSION LET GO AFTER EVERY REQUEST, the reply built first: a long scan holds nothing between requests,
        // so its memory stays flat (the next request opens what it needs again).
        entry.releaseAll();
        if (g_writer) g_writer->releaseAll();
        if (handled) reply(out);
    }
    return 0;
}
