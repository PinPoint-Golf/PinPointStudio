/*
 * Copyright (C) 2026 Mark Liversedge (liversedge@gmail.com)
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc., 51
 * Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include "athlete_store.h"
#include "tool_files.h"   // the tools-only copy (copyRecordTo)

#include "athlete_files.h"
#include "session_store.h"
#include "swing_paths.h"
#include "swing_store.h"               // SwingStore::hasDocument: a swing folder holding a document (the census)
#include "swing_store_repository.h"    // legacyOwnerOf: a session older than step 2 named as its golfer would name it
#include "session_files.h"             // the session file's name (the census)
#include "../Core/same_folder.h"
#include "../Core/atomic_write.h"
#include "../Core/pp_debug.h"
#include "../Core/pp_settings.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>

namespace pinpoint {

namespace {

const QString kSettingsGroup = QStringLiteral("athletes");

WriteResult failed(const QString &why) { return { WriteResult::Status::Failed, why }; }
WriteResult written() { return { WriteResult::Status::Written, {} }; }

// The record as athlete.json will hand it back: JSON's types, so a re-read compares equal.
AthleteRecord asStoredInJson(const AthleteRecord &r)
{
    return AthleteRecord::fromMap(QJsonObject::fromVariantMap(r.toMap()).toVariantMap());
}

// "Mark" → "Mark-2": the suffix fits inside sanitise's 64 characters, so the token survives a second
// pass through sanitise unchanged (the session store composes the folder from it).
QString numbered(const QString &base, int n)
{
    const QString suffix = QLatin1Char('-') + QString::number(n);
    QString stem = base.left(64 - suffix.size());
    while (stem.endsWith(QLatin1Char('-')) || stem.endsWith(QLatin1Char('.')))
        stem.chop(1);
    return (stem.isEmpty() ? QStringLiteral("athlete") : stem) + suffix;
}

} // namespace

AthleteStore::AthleteStore(std::function<QString()> libraryRoot, SessionRepository *sessions)
    : m_root(std::move(libraryRoot)), m_sessions(sessions)
{
}

AthleteStore::~AthleteStore() = default;

QString AthleteStore::libraryDir() const
{
    // As SessionStore::athleteFolder resolves the library: SET-03, else the app-data fallback.
    const QString root = m_root ? m_root().trimmed() : QString();
    return root.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/swings")
                          : root;
}

SessionOwner AthleteStore::ownerFor(const AthleteId &id, const QString &token) const
{
    return { id, token, m_root ? m_root() : QString() };
}

// ── Reading ──────────────────────────────────────────────────────────────────────────────────────

QList<AthleteStore::Found> AthleteStore::scan(LibraryCensusInput *census) const
{
    QList<Found> out;
    QSet<AthleteId> seen;
    QStringList others;   // top-level folders that are no golfer's (the census's: phase 5)

    // The library's athlete.json files, by folder name, through the top level's one listing: never the trash, on any
    // platform (#242).
    const QDir lib(libraryDir());
    for (const QString &name : SwingPaths::libraryFolders(lib.path())) {
        const QString dir = lib.filePath(name);
        // The one reader of the file (AthleteFiles::read; R-PERS-1, J-40).
        const AthleteFiles::Read rd = AthleteFiles::read(dir);
        if (rd.state == AthleteFiles::Read::State::Missing) {
            // Not an athlete's folder (yet): a settings athlete's, the corpus, a scratch folder — or a golfer's whose
            // athlete.json has gone. The census looks inside (not Unassigned's own, nor the no-golfer `unknown/`).
            if (name != SessionStore::unassignedFolderName() && !sameFolder(dir, SessionStore::legacyNoGolferFolder(lib.path())))
                others << dir;
            continue;
        }
        if (!rd.isRead()) {
            // Kept as it is for someone to look at: never listed, never overwritten. Its sessions: the census's.
            ppWarn() << "[AthleteStore]" << rd.why;
            others << dir;
            continue;
        }
        const QJsonObject &o  = rd.json;
        const AthleteId    id = rd.id;
        if (isUnassigned(id)) {
            // R-UNASSIGNED-2: found like any athlete's folder, but only in its own (its name is no sanitised name).
            if (name != SessionStore::unassignedFolderName() || seen.contains(id)) {
                ppWarn() << "[AthleteStore]" << AthleteFiles::athleteFile(dir)
                         << "names the Unassigned owner outside its own folder - not listed";
                continue;
            }
            seen.insert(id);
            out.append(unassignedFound(o, rd.readOnly));
            continue;
        }
        if (seen.contains(id)) {
            ppWarn() << "[AthleteStore]" << AthleteFiles::athleteFile(dir) << "names athlete" << id.toString()
                     << "whose record is already in another folder - not listed twice";
            continue;
        }
        if (SwingPaths::sanitise(name) != name)
            ppWarn() << "[AthleteStore] the athlete folder" << dir
                     << "is not a name this app makes: its sessions are looked for under"
                     << SwingPaths::sanitise(name);
        seen.insert(id);
        Found fd;
        fd.id       = id;
        fd.owner    = ownerFor(id, name);
        fd.folder   = SessionStore::athleteFolder(fd.owner);
        fd.record   = AthleteRecord::fromMap(o.value(QStringLiteral("record")).toObject().toVariantMap());
        fd.source   = Athlete::Source::Library;
        fd.readOnly = rd.readOnly;
        fd.file     = o;
        out.append(fd);
    }

    // THE UNASSIGNED OWNER HELD IN MEMORY (R-UNASSIGNED-4; J-66, J-67): no record of it yet, but the no-golfer `unknown/`
    // folder an older build captured into holds a session of it, or the census found session folders no golfer holds
    // (phase 5). Listed, and nothing written (a read never writes): its athlete.json is written at the first write — a
    // capture's Start or a move (unassigned(true)).
    if (!seen.contains(unassignedAthleteId()) && !m_unheld.isEmpty()) {
        seen.insert(unassignedAthleteId());
        out.append(unassignedFound({}, false));
    }
    if (!seen.contains(unassignedAthleteId())) {
        const Found u = unassignedFound({}, false);
        if (!u.otherFolders.isEmpty()) {
            SessionStore reader;   // a reader of its own (readActivity's rule): this store's identity map is untouched
            if (!reader.enumerate(u.owner).isEmpty()) {
                seen.insert(u.id);
                out.append(u);
            }
        }
    }

    // This machine's settings records that have no athlete.json yet (until M1).
    QSettings s = ppSettings();
    s.beginGroup(kSettingsGroup);
    for (const QString &key : s.childGroups()) {
        const AthleteId id = AthleteId::fromString(key);
        if (id.isNull() || seen.contains(id))
            continue;   // athlete.json wins
        s.beginGroup(key);
        QVariantMap m;
        for (const QString &k : s.childKeys())
            m.insert(k, s.value(k));
        s.endGroup();
        Found fd;
        fd.id          = id;
        fd.record      = AthleteRecord::fromMap(m);
        fd.owner       = { id, fd.record.name, m_root ? m_root() : QString() };
        fd.folder      = SessionStore::athleteFolder(fd.owner);   // today's derivation, in its one place
        fd.source      = Athlete::Source::Settings;
        fd.settingsKey = key;
        seen.insert(id);
        out.append(fd);
    }
    s.endGroup();
    if (census) {
        census->libraryRoot = lib.path();
        census->golferFolders.clear();
        for (const Found &f : std::as_const(out))
            if (!isUnassigned(f.id))
                census->golferFolders.append({ f.folder, f.id });
        // A settings athlete's folder has no athlete.json (until M1): it is that golfer's, never the census's.
        census->otherFolders.clear();
        for (const QString &o : std::as_const(others))
            if (std::none_of(census->golferFolders.cbegin(), census->golferFolders.cend(),
                             [&o](const QPair<QString, AthleteId> &g) { return sameFolder(g.first, o); }))
                census->otherFolders << o;
    }
    return out;
}

AthleteStore::Found AthleteStore::unassignedFound(const QJsonObject &file, bool readOnly) const
{
    Found fd;
    fd.id       = unassignedAthleteId();
    fd.owner    = ownerFor(fd.id, SessionStore::unassignedFolderName());
    fd.folder   = SessionStore::athleteFolder(fd.owner);   // `(unassigned)`, verbatim for the fixed id
    fd.record   = AthleteRecord::fromMap(file.value(QStringLiteral("record")).toObject().toVariantMap());
    if (fd.record.name.trimmed().isEmpty())
        fd.record.name = QStringLiteral("Unassigned");
    fd.source   = Athlete::Source::Library;
    fd.readOnly = readOnly;
    fd.file     = file;
    const QString legacy = SessionStore::legacyNoGolferFolder(m_root ? m_root() : QString());
    if (!legacy.isEmpty())
        fd.otherFolders << legacy;
    fd.owner.unheld = m_unheld;   // the census's session folders no golfer holds (phase 5)
    return fd;
}

Athlete *AthleteStore::unassigned(AthleteWriteKey, bool create, WriteResult *result)
{
    if (result)
        *result = written();
    const AthleteId id = unassignedAthleteId();
    const QList<AthleteId> ids = list();
    Athlete *a = ids.contains(id) ? m_held.value(id) : nullptr;
    const bool hasFile = a && !m_files.value(id).isEmpty();
    if (!create || hasFile)
        return a;
    if (m_readOnly) {
        if (result) *result = failed(QStringLiteral("this tool reads only: nothing is written"));
        return a;
    }
    // The record, written at the first write (J-67): only its id and its name (R-UNASSIGNED-2) — no sex or date of birth
    // (so no norm cohort: R-UNASSIGNED-5), no bag.
    const Found base   = unassignedFound({}, false);
    const QString folder = base.folder;
    if (!QDir().mkpath(folder)) {
        if (result)
            *result = failed(QStringLiteral("The folder %1 could not be made.").arg(folder));
        return nullptr;
    }
    const QJsonObject file{
        { QStringLiteral("schema"), QString::fromLatin1(kSchema) },
        { QStringLiteral("athleteId"), id.toString() },
        { QStringLiteral("record"), QJsonObject{ { QStringLiteral("name"), base.record.name } } },
    };
    FolderLock lock(folder);
    if (lock.lock(lockWait()) != FolderLock::Result::Acquired) {
        if (result)
            *result = failed(lock.errorString().isEmpty() ? QStringLiteral("The folder %1 is locked.").arg(folder)
                                                          : lock.errorString());
        return nullptr;
    }
    const AtomicWriteResult w = atomicWrite(AthleteFiles::athleteFile(folder),
                                            QJsonDocument(file).toJson(QJsonDocument::Indented),
                                            AtomicWriteOptions::intoExistingFolder());
    lock.unlock();
    if (!w.ok) {
        ppWarn() << "[AthleteStore] the Unassigned owner's record:" << w.error << w.detail;
        if (result)
            *result = failed(w.error);
        return nullptr;
    }
    ppInfo() << "[AthleteStore] the Unassigned owner's record written in" << folder;
    Found f = unassignedFound(file, false);
    return hold(f);
}

void AthleteStore::setShotDoors(const ShotDoors &doors)
{
    m_shotDoors = doors;
    for (const std::unique_ptr<Athlete> &a : m_owned)
        a->setShotDoors(doors);
}

void AthleteStore::setDiagnosticsDoors(const DiagnosticsDoors &doors)
{
    m_diagnosticsDoors = doors;
    for (const std::unique_ptr<Athlete> &a : m_owned)
        a->setDiagnosticsDoors(doors);
}

QList<Athlete *> AthleteStore::heldAthletes() const
{
    QList<Athlete *> out;
    for (const std::unique_ptr<Athlete> &a : m_owned)
        out << a.get();
    return out;
}

Session *AthleteStore::loadedSession(const SessionId &id) const
{
    for (const std::unique_ptr<Athlete> &a : m_owned)
        if (Session *s = a->loadedSession(id))
            return s;
    return nullptr;
}

Athlete *AthleteStore::hold(const Found &f)
{
    Athlete *a = m_held.value(f.id);
    if (!a) {
        m_owned.push_back(std::make_unique<Athlete>(this, m_sessions, f.id));
        a = m_owned.back().get();
        a->setShotDoors(m_shotDoors);
        a->setDiagnosticsDoors(m_diagnosticsDoors);
        m_held.insert(f.id, a);
    }
    if (f.source == Athlete::Source::Library) {
        m_files.insert(f.id, f.file);
        m_settingsKey.remove(f.id);
    } else {
        m_settingsKey.insert(f.id, f.settingsKey);
        m_files.remove(f.id);
    }
    a->setStored(f.record, f.folder, f.owner, f.source, f.readOnly || m_readOnly);
    a->setOtherFolders(f.otherFolders);
    return a;
}

namespace {
// Whether a census's session folder is in `root` (directly, or one level inside a top-level folder: the census's two
// depths), however it is spelled. False for another library's, after the library moved.
bool inLibrary(const QString &folder, const QString &root)
{
    const QString parent = QFileInfo(QDir::cleanPath(folder)).path();
    return !root.isEmpty() && (sameFolder(parent, root) || sameFolder(QFileInfo(parent).path(), root));
}

QVector<UnheldSession> onlyIn(const QVector<UnheldSession> &found, const QString &root)
{
    QVector<UnheldSession> out;
    for (const UnheldSession &u : found)
        if (inLibrary(u.folder, root))
            out.append(u);
    return out;
}
} // namespace

QList<AthleteId> AthleteStore::list()
{
    // The library moved: what the Unassigned owner held for the old one is not this library's (the next census finds
    // this one's).
    m_unheld = onlyIn(m_unheld, libraryDir());
    LibraryCensusInput listed;
    QList<Found> found = scan(&listed);
    // A golfer listed again takes its own folders back from the Unassigned owner, in this same turn (phase 5).
    const QVector<GivenBack> given = giveBackUnheld(listed);
    if (!given.isEmpty())
        found = scan(&listed);
    m_censusInput = listed;
    QList<AthleteId> ids;
    for (const Found &f : std::as_const(found)) {
        hold(f);
        ids.append(f.id);
    }
    // The Unassigned owner handed out before and not listed now (it holds nothing): what it holds is brought up to date
    // too, so a folder given back is no longer its (phase 5).
    if (m_held.contains(unassignedAthleteId()) && !ids.contains(unassignedAthleteId()))
        hold(unassignedFound({}, false));
    handBack(given);   // the golfers held now: the Unassigned owner's Sessions for them let go, and announced
    return ids;
}

// ── The library census (athlete_repository.h; the owner's ruling, 30 Nov 2026; the shot-ownership plan's phase 5) ──────

QVector<AthleteStore::GivenBack> AthleteStore::giveBackUnheld(const LibraryCensusInput &listed)
{
    QVector<GivenBack>     given;
    QVector<UnheldSession> kept;
    for (const UnheldSession &u : std::as_const(m_unheld)) {
        const QString parent = QFileInfo(QDir::cleanPath(u.folder)).path();
        const auto golfer = std::find_if(listed.golferFolders.cbegin(), listed.golferFolders.cend(),
                                         [&parent](const QPair<QString, AthleteId> &g) { return sameFolder(g.first, parent); });
        // Its golfer's own again: in a listed golfer's folder, its session file naming that golfer (or none: older than
        // step 2, named for the folder's golfer).
        if (golfer != listed.golferFolders.cend() && (u.names.isNull() || u.names == golfer->second))
            given.append({ u, golfer->second });
        else
            kept.append(u);
    }
    if (!given.isEmpty())
        m_unheld = kept;
    return given;
}

void AthleteStore::handBack(const QVector<GivenBack> &given)
{
    Athlete *unassigned = m_held.value(unassignedAthleteId());
    for (const GivenBack &g : given) {
        ppInfo() << "[AthleteStore] given back to its golfer:" << g.session.folder;
        Athlete *golfer = m_held.value(g.golfer);
        if (!unassigned || !golfer || !m_sessions)
            continue;   // nobody followed the Unassigned owner: nothing to let go or announce
        // Its id as its golfer names it (its session file's; for one older than step 2, D3's from the golfer).
        const SessionId id = m_sessions->openFolder(g.session.folder,
                                                    g.session.legacyOwner.isNull() ? g.golfer : g.session.legacyOwner);
        if (!id.isNull())
            unassigned->givenBackTo(id, *golfer);
    }
}

LibraryCensusInput AthleteStore::censusInput()
{
    list();   // the top level as it reads now
    return m_censusInput;
}

void AthleteStore::holdUnheld(const QVector<UnheldSession> &found)
{
    // Only this library's: a census started before the library moved lands with the old one's folders.
    m_unheld = onlyIn(found, libraryDir());
    list();   // the Unassigned owner held (listed while it holds any) with exactly these folders
}

QVector<UnheldSession> AthleteStore::census(const LibraryCensusInput &input) const
{
    // A reader of its own (readActivity's rule): this store's identity map is untouched; any thread.
    SessionStore                  reader;
    SwingStoreRecordingRepository door(reader);   // legacyOwnerOf: the athlete a session older than step 2 is named for
    struct Candidate {
        UnheldSession session;
        SessionId     id;
    };
    QSet<SessionId>   held;
    QList<Candidate>  candidates;
    // In each golfer's folder: every session is held there, but one whose session file names someone else.
    for (const QPair<QString, AthleteId> &g : input.golferFolders)
        for (const SessionIndexEntry &e : reader.enumerateFolder(g.first, g.second)) {
            if (e.identity.isNull())
                continue;
            if (e.hasSessionFile && !e.athlete.isNull() && e.athlete != g.second)
                candidates.append({ { e.folder, e.athlete, {}, e.id() }, e.id() });
            else
                held.insert(e.id());
        }
    // A folder is a session when it has a session file, or swing folders holding a document (never a name alone).
    const auto firstSwingWithDocument = [](const QString &dir) -> QString {
        for (const QString &name : SwingPaths::swingFolders(dir))
            if (SwingStore::hasDocument(dir + QLatin1Char('/') + name))
                return dir + QLatin1Char('/') + name;
        return {};
    };
    for (const QString &top : input.otherFolders) {
        // A session dropped into the library root: its own session file.
        if (QFileInfo::exists(SessionFiles::sessionFile(top))) {
            const SessionId id = reader.openFolder(top, {});
            if (const auto e = reader.open(id); e && e->hasSessionFile)
                candidates.append({ { e->folder, e->athlete, {}, id }, id });
            continue;
        }
        // One level inside a folder that is no golfer's — only when one of its sessions names a golfer (a golfer folder
        // whose athlete.json has gone, or cannot be read), so a corpus, scratch or release tree is never picked up.
        QList<Candidate> inside;
        bool namesGolfer = false;
        for (const QString &name : QDir(top).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString dir = top + QLatin1Char('/') + name;
            if (QFileInfo::exists(SessionFiles::sessionFile(dir))) {
                const SessionId id = reader.openFolder(dir, {});
                const auto e = reader.open(id);
                if (!e || !e->hasSessionFile)
                    continue;
                namesGolfer = namesGolfer || (!e->athlete.isNull() && !isUnassigned(e->athlete));
                inside.append({ { e->folder, e->athlete, {}, id }, id });
                continue;
            }
            const QString swing = firstSwingWithDocument(dir);
            if (swing.isEmpty())
                continue;
            const AthleteId owner = door.legacyOwnerOf(top, swing);   // athlete.json, else the athlete its swings record
            const SessionId id    = reader.openFolder(dir, owner.isNull() ? unassignedAthleteId() : owner);
            if (!id.isNull())
                inside.append({ { QDir::cleanPath(dir), {}, owner, id }, id });
        }
        if (namesGolfer)
            candidates.append(inside);
    }
    QVector<UnheldSession> out;
    QSet<SessionId>        taken;
    for (const Candidate &c : std::as_const(candidates)) {
        if (held.contains(c.id) || taken.contains(c.id)) {
            ppWarn() << "[AthleteStore] the session in" << c.session.folder << "is a copy of one already held - not held again";
            continue;
        }
        taken.insert(c.id);
        out.append(c.session);
    }
    std::sort(out.begin(), out.end(), [](const UnheldSession &a, const UnheldSession &b) { return a.folder < b.folder; });
    if (!out.isEmpty())
        ppInfo() << "[AthleteStore] the library census: session folders no golfer holds:" << out.size();
    return out;
}

QList<SessionDate> AthleteStore::readSessionDates(const SessionOwner &owner) const
{
    // A reader of its own (readActivity's rule); any thread.
    SessionStore reader;
    QList<SessionDate> out;
    for (const SessionIndexEntry &e : reader.enumerate(owner)) {
        if (SwingPaths::swingFolders(e.folder).isEmpty())
            continue;   // nothing was hit in it: nothing to archive (as the Archiving tab lists them)
        SessionDate d;
        d.id       = e.id();
        d.folder   = QDir::cleanPath(e.folder);
        // Its day's start, else its folder's modification time (as the Archiving tab dates a row).
        d.dateMs   = e.identity.localDay().isValid() ? e.identity.localDay().startOfDay().toMSecsSinceEpoch()
                                                     : QFileInfo(e.folder).lastModified().toMSecsSinceEpoch();
        d.archived = e.archived;
        out.append(d);
    }
    return out;
}

Athlete *AthleteStore::load(const AthleteId &id)
{
    if (id.isNull())
        return nullptr;
    if (Athlete *a = m_held.value(id))
        return a;
    list();
    return m_held.value(id);
}

AthleteActivity AthleteStore::readActivity(const SessionOwner &owner) const
{
    // A reader of its own: SessionStore keeps an identity map and belongs to one thread.
    SessionStore reader;
    const QList<SessionIndexEntry> index = reader.enumerate(owner);
    return Athlete::activityOf(index, reader);
}

QList<SessionIndexEntry> AthleteStore::readIndexWithSummaries(const SessionOwner &owner) const
{
    // A reader of its own, as readActivity's: SessionStore keeps an identity map and belongs to one thread.
    SessionStore reader;
    reader.setSummaryReads(m_summaryReads);
    QList<SessionIndexEntry> index = reader.enumerate(owner);
    for (SessionIndexEntry &e : index)
        if (const std::function<SessionIndexSummary()> read = reader.deferredSummary(e.id()))
            e.summary = read();   // the entry's summary through its one door (P1)
    return index;
}

// ── Writing ──────────────────────────────────────────────────────────────────────────────────────

bool AthleteStore::folderTaken(const QString &token) const
{
    if (QFileInfo::exists(QDir(libraryDir()).filePath(token)))
        return true;
    // A settings athlete's folder that is not made yet (no session so far) is still theirs.
    for (const Athlete *a : m_held)
        if (QFileInfo(a->folder()).fileName().compare(token, Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

WriteResult AthleteStore::writeFile(const AthleteId &id, const QString &folder, const AthleteRecord &record)
{
    QJsonObject file = m_files.value(id);   // unknown top-level keys kept
    file.insert(QStringLiteral("schema"), QString::fromLatin1(kSchema));
    file.insert(QStringLiteral("athleteId"), id.toString());
    file.insert(QStringLiteral("record"), QJsonObject::fromVariantMap(record.toMap()));

    FolderLock lock(folder);
    if (lock.lock(lockWait()) != FolderLock::Result::Acquired)
        return failed(lock.errorString().isEmpty() ? QStringLiteral("The athlete folder %1 is locked.").arg(folder)
                                                   : lock.errorString());
    const AtomicWriteResult w = atomicWrite(AthleteFiles::athleteFile(folder),
                                            QJsonDocument(file).toJson(QJsonDocument::Indented),
                                            AtomicWriteOptions::intoExistingFolder());
    if (!w.ok) {
        ppWarn() << "[AthleteStore]" << w.error << w.detail;
        return failed(w.error);
    }
    m_files.insert(id, file);
    return written();
}

WriteResult AthleteStore::writeSettings(const QString &key, const AthleteRecord &before, const AthleteRecord &after)
{
    // Only the keys that changed, as today's writers did: a key never set stays unset.
    const QVariantMap was = before.toMap();
    const QVariantMap now = after.toMap();
    QSettings s = ppSettings();
    s.beginGroup(kSettingsGroup);
    s.beginGroup(key);
    for (auto it = now.cbegin(); it != now.cend(); ++it)
        if (!was.contains(it.key()) || was.value(it.key()) != it.value())
            s.setValue(it.key(), it.value());
    for (auto it = was.cbegin(); it != was.cend(); ++it)
        if (!now.contains(it.key()))
            s.remove(it.key());
    s.endGroup();
    s.endGroup();
    s.sync();
    if (s.status() != QSettings::NoError)
        return failed(QStringLiteral("The athlete's record could not be saved to the settings file %1.").arg(s.fileName()));
    return written();
}

AthleteCreateResult AthleteStore::create(AthleteWriteKey, const AthleteRecord &record)
{
    AthleteCreateResult out;
    if (m_readOnly) {
        out.result = failed(QStringLiteral("this tool reads only: nothing is written"));
        return out;
    }
    if (record.name.trimmed().isEmpty()) {
        out.result = failed(QStringLiteral("An athlete needs a name."));
        return out;
    }
    list();   // the folders taken, as they are now

    // The folder, ONCE (DEC-04, D4): the sanitised name, numbered when taken.
    const QString base  = SwingPaths::sanitise(record.name);
    QString       token = base;
    for (int n = 2; folderTaken(token); ++n)
        token = numbered(base, n);

    const AthleteId    id(QUuid::createUuid());
    const SessionOwner owner  = ownerFor(id, token);
    const QString      folder = SessionStore::athleteFolder(owner);
    if (!QDir().mkpath(folder)) {
        out.result = failed(QStringLiteral("The athlete folder %1 could not be made.").arg(folder));
        return out;
    }
    const AthleteRecord stored = asStoredInJson(record);
    out.result = writeFile(id, folder, stored);
    if (!out.result.ok()) {
        QDir().rmdir(folder);   // only if nothing else is in it
        return out;
    }
    Found f;
    f.id = id; f.folder = folder; f.owner = owner; f.record = stored; f.file = m_files.value(id);
    out.athlete = hold(f);
    ppInfo() << "[AthleteStore] created" << record.name.trimmed() << id.toString() << "in" << folder;
    return out;
}

WriteResult AthleteStore::save(AthleteWriteKey, Athlete &athlete, const AthleteRecord &record)
{
    if (athlete.isUnassigned())   // R-UNASSIGNED-2/5: its record is its id and name only, never a golfer's facts
        return failed(QStringLiteral("The Unassigned sessions' record is not edited; move its sessions to a golfer."));
    if (athlete.readOnly())
        return { WriteResult::Status::ReadOnly,
                 QStringLiteral("The record of %1 was saved by a newer PinPoint Studio and is not changed by this one.")
                     .arg(athlete.record().name) };
    if (record.name.trimmed().isEmpty())
        return failed(QStringLiteral("An athlete needs a name."));
    if (record == athlete.record())
        return { WriteResult::Status::Unchanged, {} };

    if (athlete.source() == Athlete::Source::Settings) {
        const QString key = m_settingsKey.value(athlete.id(), athlete.id().toString());
        const WriteResult w = writeSettings(key, athlete.record(), record);
        if (!w.ok())
            return w;
        // Today's derivation: a settings athlete's folder follows its name until M1 (E-02's last case).
        const SessionOwner owner{ athlete.id(), record.name, m_root ? m_root() : QString() };
        athlete.setStored(record, SessionStore::athleteFolder(owner), owner, Athlete::Source::Settings, false);
        return w;
    }

    const AthleteRecord stored = asStoredInJson(record);
    const WriteResult   w      = writeFile(athlete.id(), athlete.folder(), stored);
    if (w.ok())   // the folder never moves: a rename changes the name only (E-02)
        athlete.setStored(stored, athlete.folder(), athlete.sessionOwner(), Athlete::Source::Library, false);
    return w;
}

bool AthleteStore::trashPath(const QString &path, const QString &athleteDir, QString *where, QString *why) const
{
    if (m_osTrash && SwingPaths::systemTrashAllowed() && QFile::moveToTrash(path)) {
        *where = QStringLiteral("the system trash");
        return true;
    }
    // No trash on this volume (a share): the library's own, as housekeeping lists and purges it
    // (FILE-LIB-01): <library>/.pinpoint-trash/<athlete>/<stamp>_<name>, one entry.
    const QFileInfo dir(athleteDir);
    const QString   library  = QDir::cleanPath(dir.absolutePath());
    const QString   token    = dir.fileName();
    const QString   name     = QFileInfo(path).fileName();
    const QString   trashDir = library + QLatin1Char('/') + SwingPaths::trashFolderName() + QLatin1Char('/') + token;
    if (!QDir().mkpath(trashDir)) {
        *why = QStringLiteral("No trash on this volume, and %1 could not be made.").arg(trashDir);
        return false;
    }
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString base  = trashDir + QLatin1Char('/') + stamp + QLatin1Char('_')
                        + (name == token ? token : token + QLatin1Char('_') + name);
    QString dest = base;
    for (int n = 2; QFileInfo::exists(dest) && n < 100; ++n)
        dest = base + QLatin1Char('-') + QString::number(n);
    if (!QDir().rename(path, dest)) {
        *why = QStringLiteral("No trash on this volume, and %1 could not be moved to %2.").arg(path, dest);
        return false;
    }
    *where = dest;
    return true;
}

AthleteRemoval AthleteStore::trash(AthleteWriteKey, const AthleteId &id)
{
    AthleteRemoval out;
    if (m_readOnly) {
        out.result = failed(QStringLiteral("this tool reads only: nothing is written"));
        return out;
    }
    if (isUnassigned(id)) {   // its sessions are moved to golfers, never deleted with it
        out.result = failed(QStringLiteral("The Unassigned sessions are not deleted as an athlete; move or trash each session."));
        return out;
    }
    list();   // every athlete as it is now: who else resolves to this folder
    Athlete *a = load(id);
    if (!a) {
        out.result = failed(QStringLiteral("No such athlete."));
        return out;
    }
    if (a->readOnly()) {
        out.result = { WriteResult::Status::ReadOnly,
                       QStringLiteral("The record of %1 was saved by a newer PinPoint Studio and is not changed by this one.")
                           .arg(a->record().name) };
        out.note = out.result.error;
        return out;
    }

    const QString name       = a->record().name;
    const QString folder     = a->folder();
    const QString file       = AthleteFiles::athleteFile(folder);
    const bool    hasFolder  = QFileInfo(folder).isDir();
    const bool    inSettings = a->source() == Athlete::Source::Settings;
    const auto    removeSettingsGroup = [this, &id] {
        QSettings s = ppSettings();
        s.beginGroup(kSettingsGroup);
        s.remove(m_settingsKey.value(id, id.toString()));
        s.endGroup();
        s.sync();
    };
    const auto evict = [this, &id] {
        m_held.remove(id);   // the Athlete itself lives on (m_owned) for any holder that still points at it
        m_files.remove(id);
        m_settingsKey.remove(id);
    };

    if (hasFolder) {
        // J-30 (a): the folder's athlete.json names ANOTHER athlete — never move someone else's folder.
        if (QFileInfo::exists(file)) {
            const AthleteId owner = AthleteFiles::read(folder).id;   // the one reader (J-40); null if unreadable
            if (owner != id) {
                QString other = QStringLiteral("another athlete");
                if (const Athlete *o = m_held.value(owner)) other = o->record().name;
                out.result = failed(QStringLiteral("%1 was not deleted: the folder %2 holds the record of %3.")
                                        .arg(name, folder, other));
                out.note = out.result.error;
                ppWarn() << "[AthleteStore]" << out.note;
                return out;
            }
        }
        // J-30 (b): another athlete resolves to the same folder — drop only this athlete's record.
        const QString here = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
        for (const Athlete *o : std::as_const(m_held)) {
            if (o == a || QDir::cleanPath(QFileInfo(o->folder()).absoluteFilePath()).compare(here, Qt::CaseInsensitive) != 0)
                continue;
            if (!inSettings) {   // its record is the athlete.json in the shared folder
                QString where, why;
                if (!trashPath(file, folder, &where, &why)) {
                    out.result = failed(why);
                    out.note   = why;
                    ppWarn() << "[AthleteStore]" << why;
                    return out;
                }
            }
            removeSettingsGroup();
            evict();
            out.result      = written();
            out.folderMoved = false;
            out.note = QStringLiteral("%1 was deleted, but the folder %2 was kept: it is shared with %3, whose sessions are in it.")
                           .arg(name, folder, o->record().name);
            ppInfo() << "[AthleteStore]" << out.note;
            return out;
        }

        // The folder is this athlete's alone: the whole of it goes (DEC-79). A settings athlete's record
        // travels with it, so a restore brings the athlete back.
        bool wroteFile = false;
        if (inSettings && !QFileInfo::exists(file)) {
            out.result = writeFile(id, folder, asStoredInJson(a->record()));
            if (!out.result.ok()) {
                out.note = out.result.error;
                return out;
            }
            wroteFile = true;
        }
        QString where, why;
        if (!trashPath(folder, folder, &where, &why)) {
            if (wroteFile)
                QFile::remove(file);   // as it was: M1 writes it, not a failed delete
            ppWarn() << "[AthleteStore]" << why;
            out.result = failed(why);
            out.note   = why;
            return out;
        }
        out.folderMoved = true;
        ppInfo() << "[AthleteStore] deleted" << name << id.toString() << "- its folder" << folder << "moved to" << where;
    }

    // The settings record goes last, only once the folder has moved (a stale copy of a moved athlete's,
    // too: it would bring the athlete back from settings).
    removeSettingsGroup();
    evict();
    out.result = written();
    return out;
}

WriteResult AthleteStore::appendTuningLog(const QString &logFile, const QByteArray &line, int lockWaitMs)
{
    const AtomicWriteResult w = AthleteFiles::appendTuningLine(logFile, line, lockWaitMs);
    return w.ok ? written() : failed(w.detail.isEmpty() ? w.error : w.error + QStringLiteral(" (") + w.detail + QLatin1Char(')'));
}

WriteResult AthleteStore::copyRecordTo(AthleteWriteKey, const Athlete &athlete, const QString &destAthleteFolder, bool allFiles,
                                       QStringList *copied)
{
    if (!m_isTool) return failed(QStringLiteral("An athlete's record is copied only by a tool, into a scratch library."));
    if (m_readOnly) return failed(QStringLiteral("this tool reads only: nothing is copied"));
    const QString from = athlete.folder();
    if (from.isEmpty() || !QFileInfo::exists(AthleteFiles::athleteFile(from)))
        return failed(QStringLiteral("The athlete has no athlete.json to copy."));
    const QString library = QFileInfo(from).absolutePath();
    QStringList names{ AthleteFiles::athleteFileName() };
    if (allFiles)
        for (const QString &n : QDir(from).entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name))
            if (n != AthleteFiles::athleteFileName() && !n.startsWith(QLatin1Char('.')) && !QFileInfo(QDir(from).filePath(n)).isSymLink())
                names << n;
    QDir().mkpath(destAthleteFolder);
    for (const QString &n : names) {
        QString why;
        if (!ToolFiles::copyFile(QDir(from).filePath(n), QDir(destAthleteFolder).filePath(n), library, &why)) return failed(why);
        if (copied) *copied << QDir(destAthleteFolder).filePath(n);
    }
    return { WriteResult::Status::Written, {} };
}

WriteResult AthleteStore::appendTuningLine(AthleteWriteKey, const Athlete &athlete, const QByteArray &line)
{
    if (m_readOnly)
        return failed(QStringLiteral("this tool reads only: nothing is written"));
    if (athlete.folder().isEmpty())
        return failed(QStringLiteral("The athlete has no folder for its tuning log."));
    return appendTuningLog(AthleteFiles::tuningLogFile(athlete.folder()), line, lockWait());
}

QString AthleteStore::cachePath(const QString &athleteDir, Cache which, const QStringList &keys)
{
    return which == Cache::Tendencies ? AthleteFiles::tendenciesFile(athleteDir) : AthleteFiles::themesFile(athleteDir, keys);
}

JsonFileRead AthleteStore::readCache(const Athlete &athlete, Cache which, const QStringList &keys)
{
    JsonFileRead out;
    if (athlete.folder().isEmpty())
        return out;
    const AthleteFiles::CacheRead r = AthleteFiles::readCache(cachePath(athlete.folder(), which, keys));
    out.exists = r.exists;
    out.ok     = r.ok;
    out.root   = r.root;
    out.error  = r.error;
    return out;
}

WriteResult AthleteStore::writeCache(AthleteDiagnosticsWriteKey, const Athlete &athlete, Cache which, const QJsonObject &root, const QStringList &keys)
{
    if (m_readOnly)
        return failed(QStringLiteral("this tool reads only: nothing is written"));
    if (athlete.folder().isEmpty())
        return failed(QStringLiteral("The athlete has no folder for its derived files."));
    // THE UNASSIGNED OWNER HELD IN MEMORY (J-67; phase 5): no record of it in the library yet, so its derived files are
    // kept in memory only — a read (the census's holding, its sessions' firing) never makes its folder.
    if (athlete.isUnassigned() && !QFileInfo::exists(AthleteFiles::athleteFile(athlete.folder())))
        return { WriteResult::Status::Unchanged, {} };
    QString why;
    if (!AthleteFiles::writeCache(cachePath(athlete.folder(), which, keys), root, &why))
        return failed(why);
    return { WriteResult::Status::Written, {} };
}

} // namespace pinpoint
