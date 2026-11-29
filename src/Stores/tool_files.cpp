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

#include "tool_files.h"

#include "session_files.h"            // SessionFiles::sessionFile (the session file's name)
#include "swing_paths.h"              // SwingPaths::swingNumberOf
#include "swing_store.h"              // SwingStore::hasDocument, load
#include "swing_store_repository.h"   // writeOutsideLibrary

#include "../Core/atomic_write.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSettings>
#include <QUuid>

#ifdef Q_OS_WIN
#include <algorithm>
#include <filesystem>
#include <system_error>
#endif

namespace pinpoint {

namespace {

QString absoluteClean(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

} // namespace

// ── The guard ───────────────────────────────────────────────────────────────────────────────────

bool ToolFiles::insideSwingFolder(const QString &path, QString *why)
{
    if (path.trimmed().isEmpty())
        return false;
    // The path itself and every folder above it: the first that is a swing folder refuses.
    QString dir = absoluteClean(path);
    while (!dir.isEmpty()) {
        const QFileInfo fi(dir);
        if (fi.isDir()) {
            const bool holdsDocument = SwingStore::hasDocument(dir);
            const bool allocated     = SwingPaths::swingNumberOf(fi.fileName()) > 0
                                   && QFileInfo::exists(SessionFiles::sessionFile(fi.path()));
            if (holdsDocument || allocated) {
                if (why)
                    *why = QStringLiteral("%1 is a swing folder%2: a tool's output never goes into a swing folder, and a "
                                          "shot's files are read only through its Shot")
                               .arg(dir, dir == absoluteClean(path) ? QString() : QStringLiteral(" (%1 is inside it)").arg(absoluteClean(path)));
                return true;
            }
        }
        const QString up = QFileInfo(dir).path();
        if (up == dir || up.isEmpty())
            break;
        dir = up;
    }
    return false;
}

bool ToolFiles::insideShotFolder(const QString &path, QString *why)
{
    if (path.trimmed().isEmpty())
        return false;
    QString dir = absoluteClean(path);
    while (!dir.isEmpty()) {
        const QFileInfo fi(dir);
        if (fi.isDir() && SwingPaths::swingNumberOf(fi.fileName()) > 0
            && (SwingStore::hasDocument(dir) || QFileInfo::exists(SessionFiles::sessionFile(fi.path())))) {
            if (why)
                *why = QStringLiteral("%1 is a shot's folder%2: a shot's files are read only through its Shot")
                           .arg(dir, dir == absoluteClean(path) ? QString() : QStringLiteral(" (%1 is inside it)").arg(absoluteClean(path)));
            return true;
        }
        const QString up = QFileInfo(dir).path();
        if (up == dir || up.isEmpty())
            break;
        dir = up;
    }
    return false;
}

bool ToolFiles::isSessionFile(const QString &path, QString *why)
{
    if (path.trimmed().isEmpty()) return false;
    const QString p = absoluteClean(path);
    if (QFileInfo(p).isDir()) return false;
    const QString     folder   = QFileInfo(p).path();
    const QStringList children = childFolders(folder);
    const bool session = QFileInfo::exists(SessionFiles::sessionFile(folder))
                      || std::any_of(children.cbegin(), children.cend(),
                                     [](const QString &n) { return SwingPaths::swingNumberOf(n) > 0; });
    if (session && why)
        *why = QStringLiteral("%1 is a session's own file: it is read only through its Session").arg(p);
    return session;
}

RunDocument ToolFiles::readRunDocument(const QString &folder, bool withText)
{
    RunDocument out;
    if (insideShotFolder(folder, &out.error))
        return out;
    const SwingStore::DocInfo doc = SwingStore::info(folder);
    if (!doc.exists())
        return out;
    out.exists  = true;
    out.mtimeMs = doc.mtimeMs;
    if (withText)
        out.text = SwingStore::loadText(folder, &out.error);
    return out;
}

std::function<std::optional<QJsonObject>(const QString &swingDir)> ToolFiles::sweptAnalysis(const QString &runRoot)
{
    return [root = QDir::cleanPath(runRoot)](const QString &swingDir) -> std::optional<QJsonObject> {
        const QString swing   = QDir::cleanPath(swingDir);
        const QString name    = swing.section(QLatin1Char('/'), -1, -1);
        const QString session = swing.section(QLatin1Char('/'), -2, -2);
        if (name.isEmpty() || session.isEmpty()) return std::nullopt;
        const std::optional<QByteArray> bytes = readInput(root + QLatin1Char('/') + session + QStringLiteral("__") + name
                                                          + QStringLiteral("/result.json"));
        if (!bytes) return std::nullopt;
        const QJsonObject analysis = QJsonDocument::fromJson(*bytes).object().value(QStringLiteral("analysis")).toObject();
        if (analysis.isEmpty()) return std::nullopt;
        return analysis;
    };
}

std::optional<QByteArray> ToolFiles::readInput(const QString &path, QString *why)
{
    if (insideShotFolder(path, why) || isSessionFile(path, why))
        return std::nullopt;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (why) *why = QStringLiteral("cannot read %1: %2").arg(path, f.errorString());
        return std::nullopt;
    }
    return f.readAll();
}

bool ToolFiles::inputExists(const QString &path, bool folder)
{
    const QFileInfo fi(path);
    return folder ? fi.isDir() : fi.isFile();
}

QStringList ToolFiles::inputFiles(const QString &folder, const QStringList &nameFilters)
{
    QStringList out;
    const QDir d(folder);
    for (const QString &name : d.entryList(nameFilters, QDir::Files, QDir::Name))
        out << d.filePath(name);
    return out;
}

bool ToolFiles::writeOutputFile(const QString &path, const QByteArray &bytes, QString *why)
{
    if (path.trimmed().isEmpty()) {
        if (why) *why = QStringLiteral("no output file was named");
        return false;
    }
    if (insideSwingFolder(QFileInfo(path).absolutePath(), why))
        return false;
    const AtomicWriteResult w = atomicWrite(path, bytes);
    if (!w.ok && why)
        *why = w.detail.isEmpty() ? w.error : w.error + QStringLiteral(" (") + w.detail + QLatin1Char(')');
    return w.ok;
}

std::optional<ToolFiles::Golfer> ToolFiles::golferBeside(const QString &sessionDir, QString *problem)
{
    const QString athleteDir    = QFileInfo(sessionDir).absolutePath();
    const QString athleteFolder = QFileInfo(athleteDir).fileName();
    const QString sessionName   = QFileInfo(sessionDir).fileName();
    QFile f(QDir(athleteDir).filePath(QStringLiteral("athletes.json")));
    if (!f.exists()) return std::nullopt;
    QJsonParseError pe{};
    const QJsonDocument doc = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll(), &pe) : QJsonDocument();
    const QJsonObject root = doc.object();
    const QString schema = root.value(QStringLiteral("schema")).toString();
    if (!doc.isObject() || schema != QLatin1String("pinpoint.athletes/1")) {
        if (problem)
            *problem = schema.startsWith(QLatin1String("pinpoint.athletes/"))
                           ? QStringLiteral("athletes.json is %1, a newer build's").arg(schema)
                           : QStringLiteral("athletes.json cannot be read");
        return std::nullopt;
    }
    QList<QJsonObject> matches;
    for (const QJsonValue &v : root.value(QStringLiteral("athletes")).toArray()) {
        const QJsonObject e = v.toObject();
        const QString token = SwingPaths::sanitise(e.value(QStringLiteral("name")).toString());
        if (token.isEmpty() || QUuid::fromString(e.value(QStringLiteral("athleteId")).toString()).isNull()) continue;
        if (token == athleteFolder || sessionName.contains(QLatin1Char('_') + token + QLatin1Char('_')))
            matches << e;
    }
    if (matches.size() != 1) {
        if (problem)
            *problem = matches.isEmpty() ? QStringLiteral("athletes.json names no golfer for it")
                                         : QStringLiteral("athletes.json names %1 golfers for it").arg(matches.size());
        return std::nullopt;
    }
    const QJsonObject &e = matches.first();
    Golfer g;
    g.athleteId = e.value(QStringLiteral("athleteId")).toString();
    g.name      = e.value(QStringLiteral("name")).toString();
    g.sex       = e.value(QStringLiteral("sex")).toString();
    g.dob       = e.value(QStringLiteral("dob")).toString();
    for (const QJsonValue &v : e.value(QStringLiteral("aliases")).toArray())
        if (!QUuid::fromString(v.toString()).isNull()) g.aliases << v.toString();
    return g;
}

namespace {

bool refusedCopy(const QString &to, const QString &libraryRoot, QString *why)
{
    const QString dest = QDir::cleanPath(QFileInfo(to).absoluteFilePath());
    const QString lib  = QDir::cleanPath(QFileInfo(libraryRoot).absoluteFilePath());
    if (!libraryRoot.isEmpty() && (dest == lib || dest.startsWith(lib + QLatin1Char('/')))) {
        if (why) *why = QStringLiteral("%1 is inside the library %2 the copy comes from: a tool copies only into a scratch "
                                       "library").arg(dest, lib);
        return true;
    }
    return ToolFiles::insideSwingFolder(dest, why);
}

bool copyKeepingTime(const QString &from, const QString &to, QString *why)
{
    QDir().mkpath(QFileInfo(to).absolutePath());
    if (!QFile::copy(from, to)) {
        if (why) *why = QStringLiteral("cannot copy %1 to %2").arg(from, to);
        return false;
    }
    QFile f(to);
    const QDateTime mt = QFileInfo(from).lastModified();
    if (!f.open(QIODevice::ReadWrite) || !f.setFileTime(mt, QFileDevice::FileModificationTime)) {
        if (why) *why = QStringLiteral("cannot keep the modification time of %1").arg(to);
        return false;
    }
    return true;
}

} // namespace

bool ToolFiles::copyFile(const QString &from, const QString &to, const QString &libraryRoot, QString *why)
{
    if (refusedCopy(to, libraryRoot, why)) return false;
    if (QFileInfo::exists(to)) {
        if (why) *why = QStringLiteral("%1 is already there").arg(to);
        return false;
    }
    return copyKeepingTime(from, to, why);
}

QString ToolFiles::streamFileName(const QJsonObject &stream, MediaPart part)
{
    switch (part) {
    case MediaPart::Video: return stream.value(QStringLiteral("file")).toString();
    case MediaPart::Raw:   return stream.value(QStringLiteral("raw")).toObject().value(QStringLiteral("file")).toString();
    case MediaPart::BallBaseline:
        return stream.value(QStringLiteral("setup")).toObject().value(QStringLiteral("ballDetection")).toObject()
            .value(QStringLiteral("baseline")).toObject().value(QStringLiteral("file")).toString();
    case MediaPart::Thumbnail: break;
    }
    return {};
}

QVector<FileStamp> ToolFiles::fileStamps(const QStringList &paths)
{
    QVector<FileStamp> out;
    out.reserve(paths.size());
    for (const QString &p : paths) {
        const QFileInfo fi(p);
        out.append({ p, fi.isFile(), fi.isFile() ? fi.size() : 0, fi.isFile() ? fi.lastModified().toMSecsSinceEpoch() : 0 });
    }
    return out;
}

namespace {

// The files of one swing folder a copy leaves out: for each stream entry of its document, the file it names for each
// part left out; for the raw sidecar also the video writer's own name, <camera>.raw (an entry written before the sidecar
// was named in it).
QSet<QString> leftOut(const QString &swingDir, const SessionCopyOptions &o)
{
    QSet<QString> out;
    if (!o.leaveOutRaw && !o.leaveOutBallBaseline) return out;
    const QJsonObject root = SwingStore::loadParts(swingDir, { QStringLiteral("/streams") });
    for (const QJsonValue &v : root.value(QStringLiteral("streams")).toArray()) {
        const QJsonObject s = v.toObject();
        if (o.leaveOutRaw) {
            out.insert(ToolFiles::streamFileName(s, MediaPart::Raw));
            const QString alias = s.value(QStringLiteral("alias")).toString();
            if (!alias.isEmpty()) out.insert(alias + QStringLiteral(".raw"));
        }
        if (o.leaveOutBallBaseline) out.insert(ToolFiles::streamFileName(s, MediaPart::BallBaseline));
    }
    out.remove(QString());
    return out;
}

} // namespace

bool ToolFiles::copyTree(const QString &from, const QString &to, const QString &libraryRoot, QString *why,
                         const SessionCopyOptions &options, QVector<FileStamp> *sources)
{
    if (refusedCopy(to, libraryRoot, why)) return false;
    if (QFileInfo::exists(to)) {
        if (why) *why = QStringLiteral("%1 is already there").arg(to);
        return false;
    }
    if (!QDir().mkpath(to)) {
        if (why) *why = QStringLiteral("cannot make %1").arg(to);
        return false;
    }
    const QDir src(from);
    QHash<QString, QSet<QString>> leaveOut;   // swing folder name → the files of it left out
    QDirIterator it(from, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo fi(path);
        if (fi.fileName() == QLatin1String(".pinpoint-lock")) continue;   // a lock is never copied
        const QString rel   = src.relativeFilePath(path);
        const QString first = rel.section(QLatin1Char('/'), 0, 0);
        const bool    inSwing = rel.contains(QLatin1Char('/')) && SwingPaths::swingNumberOf(first) > 0;
        if (inSwing && !options.shots.isEmpty() && !options.shots.contains(first)) continue;   // a shot not carried
        if (sources) sources->append({ path, true, fi.size(), fi.lastModified().toMSecsSinceEpoch() });
        if (inSwing && rel.count(QLatin1Char('/')) == 1) {
            auto lo = leaveOut.find(first);
            if (lo == leaveOut.end()) lo = leaveOut.insert(first, leftOut(src.filePath(first), options));
            if (lo->contains(fi.fileName())) continue;   // a media part left out
        }
        if (!copyKeepingTime(path, QDir(to).filePath(rel), why)) {
            QDir(to).removeRecursively();
            return false;
        }
    }
    return true;
}

std::optional<ToolFiles::Golfer> ToolFiles::golferFromIni(const QString &sessionDir, const QString &iniPath)
{
    if (iniPath.isEmpty() || !QFileInfo(iniPath).isFile()) return std::nullopt;
    const QString athleteFolder = QFileInfo(QFileInfo(sessionDir).absolutePath()).fileName();
    const QString sessionName   = QFileInfo(sessionDir).fileName();
    QSettings s(iniPath, QSettings::IniFormat);
    s.beginGroup(QStringLiteral("athletes"));
    QString match;
    for (const QString &uuid : s.childGroups()) {
        const QString token = SwingPaths::sanitise(s.value(uuid + QStringLiteral("/name")).toString());
        if (token.isEmpty()) continue;
        if (token == athleteFolder || sessionName.contains(QLatin1Char('_') + token + QLatin1Char('_'))) {
            match = uuid;
            if (token == athleteFolder) break;
        }
    }
    if (match.isEmpty()) return std::nullopt;
    Golfer g;
    g.athleteId = match;
    g.name      = s.value(match + QStringLiteral("/name")).toString();
    g.dob       = s.value(match + QStringLiteral("/dob")).toString();
    g.sex       = s.value(match + QStringLiteral("/sex")).toString();
    return g;
}

QStringList ToolFiles::childFolders(const QString &folder)
{
    QStringList out;
    for (const QString &name : QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        if (!name.startsWith(QLatin1Char('.'))) out << name;
    return out;
}

// ── The output folder ───────────────────────────────────────────────────────────────────────────

ToolOutput ToolOutput::open(const QString &folder, QString *why)
{
    ToolOutput out;
    if (folder.trimmed().isEmpty()) {
        if (why) *why = QStringLiteral("no output folder was named");
        return out;
    }
    if (ToolFiles::insideSwingFolder(folder, why))
        return out;
    const QString clean = absoluteClean(folder);
    if (!QDir().mkpath(clean)) {
        if (why) *why = QStringLiteral("cannot make the output folder %1").arg(clean);
        return out;
    }
    out.m_folder = clean;
    return out;
}

QString ToolOutput::path(const QString &name) const
{
    return m_folder.isEmpty() ? QString() : QDir(m_folder).filePath(name);
}

bool ToolOutput::write(const QString &name, const QByteArray &bytes, QString *why) const
{
    if (!isValid()) {
        if (why) *why = QStringLiteral("no output folder");
        return false;
    }
    const AtomicWriteResult w = atomicWrite(path(name), bytes);
    if (!w.ok && why)
        *why = w.detail.isEmpty() ? w.error : w.error + QStringLiteral(" (") + w.detail + QLatin1Char(')');
    return w.ok;
}

std::unique_ptr<QIODevice> ToolOutput::openStream(const QString &name, QString *why) const
{
    if (!isValid()) {
        if (why) *why = QStringLiteral("no output folder");
        return nullptr;
    }
    const QString p = path(name);
    QDir().mkpath(QFileInfo(p).absolutePath());
    auto f = std::make_unique<QFile>(p);
    if (!f->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (why) *why = QStringLiteral("cannot write %1: %2").arg(p, f->errorString());
        return nullptr;
    }
    return f;
}

bool ToolOutput::exists(const QString &name) const
{
    return isValid() && QFileInfo::exists(path(name));
}

bool ToolOutput::remove(const QString &name) const
{
    if (!isValid() || name.isEmpty())
        return false;
    const QString p = path(name);
    const QFileInfo fi(p);
    if (fi.isDir())
        QDir(p).removeRecursively();
    else if (fi.exists())
        QFile::remove(p);
    return !QFileInfo::exists(p);
}

QJsonObject ToolOutput::analysisDocument(const NewRecording &recording, const PersistOptions &options, QString *why) const
{
    if (!isValid()) {
        if (why) *why = QStringLiteral("no output folder");
        return {};
    }
    static const QString kScratch = QStringLiteral(".analysis-document");
    remove(kScratch);
    const QString scratch = path(kScratch);
    QDir().mkpath(scratch);
    const WriteResult w = SwingStoreRecordingRepository::writeOutsideLibrary(scratch, recording, options);
    QJsonObject doc;
    if (!w.ok()) {
        if (why) *why = w.error;
    } else {
        doc = SwingStore::load(scratch, why);
    }
    remove(kScratch);
    return doc;
}

// ── The port ────────────────────────────────────────────────────────────────────────────────────

QStringList ToolFilesStore::inputFolders(const QString &folder) const
{
    QStringList out;
    for (const QString &name : ToolFiles::childFolders(folder)) out << QDir(folder).filePath(name);
    return out;
}

QString ToolFilesStore::realPath(const QString &path) const
{
    return resolvedRealPath(path);
}

QString resolvedRealPath(const QString &path)
{
#ifdef Q_OS_WIN
    // QFileInfo::canonicalFilePath follows no directory junction there: the file system's own final path (#243).
    std::error_code ec;
    const std::filesystem::path in(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdU16String());
    const std::filesystem::path out = std::filesystem::canonical(in, ec);
    if (ec) return QString();
    QString s = QDir::fromNativeSeparators(QString::fromStdU16String(out.u16string()));
    if (s.startsWith(QStringLiteral("//?/UNC/"))) s = QStringLiteral("//") + s.mid(8);
    else if (s.startsWith(QStringLiteral("//?/"))) s = s.mid(4);
    return s.isEmpty() ? QString() : QDir::cleanPath(s);
#else
    return QFileInfo(path).canonicalFilePath();
#endif
}

std::unique_ptr<ToolOutputPort> ToolFilesStore::openOutput(const QString &folder, QString *why) const
{
    ToolOutput out = ToolOutput::open(folder, why);
    if (!out.isValid()) return nullptr;
    return std::make_unique<ToolOutput>(out);
}

} // namespace pinpoint
