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

// THE TOOLS' ONE COMPOSITION ROOT (tool_entry.h). It constructs the stores and the owning objects over them and hands
// the objects out; every read and write is the objects' own. Named in architecture_lint_test's A13 beside Gui/main.cpp.

#include "tool_entry.h"

#include "../../src/Core/work_pool.h"
#include "../../src/DomainModel/athlete.h"
#include "../../src/DomainModel/rule_data.h"
#include "../../src/DomainModel/session.h"
#include "../../src/DomainModel/session_diagnostics.h"
#include "../../src/DomainModel/shot.h"
#ifdef PP_TOOL_ENTRY_DIAGNOSTICS   // a tool that grades or diagnoses (regrade_ledger, athlete_dump, …) links the doors
#include "../../src/Gui/diagnostics/diag_parallel_run.h"   // pinpoint::parallel::doors: the in-memory doors, the one place
#endif
#ifdef PP_TOOL_ENTRY_APP_DOORS   // post_shot_bench: the app's own doors
#include "../../src/Gui/diagnostics/session_diagnostics_adapter.h"   // appDiagnosticsDoors (main.cpp's)
#endif
#include "../../src/Stores/athlete_cache_repository.h"   // an athlete's own caches (athleteOfFolder)
#include "../../src/Stores/athlete_store.h"
#include "../../src/Stores/firing_reader_store.h"   // the firing reader, with a swept run's analysis (analysisRun)
#include "../../src/Stores/recording_loader.h"
#ifdef PP_TOOL_ENTRY_DIAGNOSTICS
#include "../../src/Stores/rule_data_install.h"
#endif
#ifdef PP_TOOL_ENTRY_NORMS   // the analysis's norm slot with no RuleData (swinglab_run)
#include "../../src/Stores/rule_data_store.h"
#endif
#include "../../src/Stores/session_store.h"
#include "../../src/Stores/swing_paths.h"
#include "../../src/Stores/swing_store_repository.h"
#include "../../src/Stores/tool_files.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <map>

namespace pinpoint::tools {

struct ToolEntry::Impl {
    ToolEntryOptions                                            options;
    ToolFilesStore                                              files;   // the tool's own files (the port)
    SessionStore                                                store;
    std::unique_ptr<SwingStoreRecordingRepository>              recordings;
    std::shared_ptr<SwingStoreRecordingReader>                  reader;
    std::unique_ptr<WorkReceiver>                               receiver;
    std::unique_ptr<WorkPool>                                   pool;   // the app's doors' pool (Diagnostics::App)
    RuleData                                                   *ruleData = nullptr;
    std::map<QString, std::unique_ptr<AthleteStore>>            libraries;   // by library root (athlete.json's athletes)
    std::map<QString, std::unique_ptr<Athlete>>                 made;        // "id|folder" → the athletes made here
    AthleteCacheRepository                                      caches;      // athleteOfFolder's athletes' caches
    std::map<QString, std::unique_ptr<Athlete>>                 byFolder;    // athleteOfFolder's, by id
    struct Held { Athlete *athlete = nullptr; QString source; QStringList aliases; };
    std::map<const Session *, Held>                             heldBy;      // the session → its athlete, its source, aliases

    DiagnosticsDoors doors() const
    {
        if (options.diagnostics == ToolEntryOptions::Diagnostics::None) return {};
        if (options.diagnostics == ToolEntryOptions::Diagnostics::App) {
#ifdef PP_TOOL_ENTRY_APP_DOORS
            if (!options.write) qFatal("the app's doors persist: a tool that reads only cannot have them");
            return appDiagnosticsDoors(pool.get(), receiver.get(), ruleData, store, *recordings);
#else
            qFatal("this tool was built without the app's doors (PP_TOOL_ENTRY_APP_DOORS)");
            return {};
#endif
        }
#ifndef PP_TOOL_ENTRY_DIAGNOSTICS
        qFatal("this tool was built without the entry's diagnostics (PP_TOOL_ENTRY_DIAGNOSTICS)");
        return {};
#else
        DiagnosticsDoors d = parallel::doors(nullptr, receiver.get(), ruleData, store, *recordings);
        d.synchronous  = true;   // a tool runs the owner's work in line (R-HL-2)
        d.persist      = options.write && options.diagnostics == ToolEntryOptions::Diagnostics::Persist;
        d.writeSummary = d.persist && options.writeSummary;
        d.rebuild      = options.rebuild;
        d.freshAthleteLevel = options.freshAthleteLevel;
        d.withSigma    = options.withSigma;
        d.softTier     = options.softTier;
        if (!options.analysisRun.isEmpty()) {   // a swept run judged in memory: never persisted, nothing indexed
            if (options.diagnostics != ToolEntryOptions::Diagnostics::InMemory)
                qFatal("a swept run is judged in memory only (Diagnostics::InMemory)");
            d.reader = std::make_shared<SwingStoreFiringReader>(store, *recordings, /*writeSidecars=*/false,
                                                                ToolFiles::sweptAnalysis(options.analysisRun));
        }
        return d;
#endif
    }
    ShotDoors shotDoors() const { return { recordings.get(), reader }; }

    std::map<QString, Athlete *> recordOf;   // athlete folder → its athlete.json athlete (null: none), asked once
    QString refusal;                         // why athleteFor named no athlete (requireKnownAthlete)

    // The athlete.json athlete of an athlete folder, through the athlete store over the library that holds it.
    Athlete *libraryAthlete(const QString &athleteDir)
    {
        if (const auto known = recordOf.find(athleteDir); known != recordOf.end()) return known->second;
        Athlete *found = findLibraryAthlete(athleteDir);
        recordOf[athleteDir] = found;
        return found;
    }
    Athlete *findLibraryAthlete(const QString &athleteDir)
    {
        const QString root = QDir::cleanPath(QFileInfo(athleteDir).absolutePath());
        auto it = libraries.find(root);
        if (it == libraries.end()) {
            auto lib = std::make_unique<AthleteStore>([root] { return root; }, &store);
            lib->setOsTrashForTest(false);   // a tool trashes nothing, and never into the real Trash
            lib->setReadOnly(!options.write);
            lib->setShotDoors(shotDoors());
            lib->setDiagnosticsDoors(doors());
            it = libraries.emplace(root, std::move(lib)).first;
        }
        for (const AthleteId &id : it->second->list()) {
            Athlete *a = it->second->load(id);
            if (a && a->source() == Athlete::Source::Library && QDir::cleanPath(a->folder()) == QDir::cleanPath(athleteDir))
                return a;
        }
        return nullptr;
    }

    // An athlete made here over the folder (owner_harness.h's way): the golfer athletes.json names, or one of the folder's
    // own name.
    Athlete *madeAthlete(const AthleteId &id, const AthleteRecord &record, const QString &athleteDir)
    {
        const QString key = id.toString() + QLatin1Char('|') + athleteDir;
        auto it = made.find(key);
        if (it == made.end()) {
            auto a = std::make_unique<Athlete>(nullptr, &store, id);
            a->setStored(record, athleteDir, SessionOwner{ id, record.name, QFileInfo(athleteDir).absolutePath() },
                         Athlete::Source::Library, !options.write);
            a->setShotDoors(shotDoors());
            a->setDiagnosticsDoors(doors());
            it = made.emplace(key, std::move(a)).first;
        }
        return it->second.get();
    }

    // Whose session a folder is: its session file's athlete (athlete.json's record), else athletes.json's golfer, else
    // an athlete of the athlete folder's name.
    Held athleteFor(const QString &sessionDir)
    {
        const QString athleteDir = QDir::cleanPath(QFileInfo(sessionDir).absolutePath());
        if (Athlete *a = libraryAthlete(athleteDir)) return { a, QStringLiteral("athlete.json"), {} };
        QString listProblem;
        const auto fromGolfer = [&](const ToolFiles::Golfer &g, const QString &source) -> Held {
            AthleteRecord r;
            r.name = g.name;
            r.sex  = g.sex;
            r.dob  = g.dob;
            return { madeAthlete(AthleteId::fromString(g.athleteId), r, athleteDir), source, g.aliases };
        };
        if (const auto g = ToolFiles::golferBeside(sessionDir, &listProblem)) return fromGolfer(*g, QStringLiteral("athletes.json"));
        if (const auto g = ToolFiles::golferFromIni(sessionDir, options.athletesIni)) return fromGolfer(*g, QStringLiteral("ini"));
        if (options.requireKnownAthlete) {
            const QString folder = QFileInfo(athleteDir).fileName();
            refusal = options.athletesIni.isEmpty()
                ? QStringLiteral("no athlete.json in %1, no athletes.json beside it and no --athletes-ini names its athlete: "
                                 "refused, so no golfer is pooled").arg(folder)
                : QStringLiteral("neither %1/athlete.json, athletes.json beside it nor --athletes-ini names its athlete: "
                                 "refused, so no golfer is pooled").arg(folder);
            if (!listProblem.isEmpty()) refusal += QStringLiteral(" (%1)").arg(listProblem);
            return {};
        }
        // The session file's own athlete id, so the Athlete holds the session (Athlete::hold refuses another athlete's);
        // a folder with no session file: an id of the athlete folder's name (owner_harness.h's legacy rule).
        AthleteId id;
        if (const SessionId sid = store.openFolder(sessionDir, AthleteId()); !sid.isNull())
            if (const auto e = store.open(sid)) id = e->athlete;
        if (id.isNull())
            id = AthleteId::fromString(QStringLiteral("00000000-0000-4000-8000-%1")
                                           .arg(QString::fromLatin1(QCryptographicHash::hash(
                                                    QFileInfo(athleteDir).fileName().toUtf8(), QCryptographicHash::Sha1)
                                                                        .toHex()
                                                                        .left(12))));
        AthleteRecord r;
        r.name = QFileInfo(athleteDir).fileName();
        return { madeAthlete(id, r, athleteDir), QStringLiteral("folder"), {} };
    }
};

ToolEntry::ToolEntry(ToolEntryOptions options) : d(std::make_unique<Impl>())
{
    d->options = options;
    d->store.setOsTrashForTest(false);   // a tool trashes nothing, and never into the real Trash
    d->store.setToolAccess({ !options.write, !options.allowInProgress, options.closeGolferListBaselines });
    d->recordings = std::make_unique<SwingStoreRecordingRepository>(d->store);
    d->recordings->setReadOnly(!options.write);
#ifdef PP_TOOL_ENTRY_PHASE_GRID   // a tool that reads a shot's phase grid (pps_swingdoc) links the grid's reader
    d->reader = std::make_shared<SwingStorePhaseGridReader>(d->store);
#else
    d->reader = std::make_shared<SwingStoreRecordingReader>(d->store);
#endif
#ifdef PP_TOOL_ENTRY_NORMS
    if (options.normFiles)
        analysis::installNormFileFactory();   // the norm slot reads the shipped and user norms (no RuleData)
#else
    if (options.normFiles) qFatal("this tool was built without the entry's norm files (PP_TOOL_ENTRY_NORMS)");
#endif
#ifdef PP_TOOL_ENTRY_DIAGNOSTICS
    if (options.ruleData)
        d->ruleData = &installProcessRuleData();
#else
    if (options.ruleData) qFatal("this tool was built without the entry's diagnostics (PP_TOOL_ENTRY_DIAGNOSTICS)");
#endif
    if (options.diagnostics == ToolEntryOptions::Diagnostics::App)
        d->pool = std::make_unique<WorkPool>();
    // A job's result goes to the session its athlete holds now (any athlete made or loaded here).
    d->receiver = std::make_unique<WorkReceiver>([this](const WorkAddress &a) {
        const SessionId id = SessionId::fromString(a.owner);
        for (const auto &it : d->made)
            if (Session *s = it.second->loadedSession(id)) return diagnosticsWorkTarget(s, a);
        for (const auto &it : d->byFolder)
            if (Session *s = it.second->loadedSession(id)) return diagnosticsWorkTarget(s, a);
        for (const auto &lib : d->libraries)
            for (const AthleteId &aid : lib.second->list())
                if (Athlete *ath = lib.second->load(aid))
                    if (Session *s = ath->loadedSession(id)) return diagnosticsWorkTarget(s, a);
        return diagnosticsWorkTarget(nullptr, a);
    });
}

ToolEntry::~ToolEntry()
{
    d->heldBy.clear();
    d->byFolder.clear();
    d->made.clear();
    d->libraries.clear();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

const ToolEntryOptions &ToolEntry::options() const { return d->options; }

Session *ToolEntry::session(const QString &sessionFolder, QString *why)
{
    const QString dir = QDir::cleanPath(QFileInfo(sessionFolder).absoluteFilePath());
    if (!QFileInfo(dir).isDir()) {
        if (why) *why = QStringLiteral("%1: no such folder").arg(dir);
        return nullptr;
    }
    d->refusal.clear();
    const Impl::Held held = d->athleteFor(dir);
    Session *s = held.athlete ? held.athlete->sessionAt(dir) : nullptr;
    if (!s) {
        if (why)
            *why = !d->refusal.isEmpty() ? d->refusal
                 : !d->store.refusal().isEmpty()
                       ? d->store.refusal()
                       : QStringLiteral("%1 is not a session folder this tool can open (a session folder of an athlete "
                                        "folder, or of a folder of golfers' sessions)").arg(dir);
        return nullptr;
    }
    d->heldBy[s] = held;
    if (SessionDiagnostics *diag = s->diagnostics())
        diag->flush();
    return s;
}

Shot *ToolEntry::shot(const QString &swingFolder, QString *why)
{
    const QString dir = QDir::cleanPath(QFileInfo(swingFolder).absoluteFilePath());
    if (SwingPaths::swingNumberOf(QFileInfo(dir).fileName()) < 1) {
        if (why)
            *why = QStringLiteral("%1 is not a swing folder (a swing_NNNN folder in a session folder)").arg(dir);
        return nullptr;
    }
    Session *s = session(QFileInfo(dir).absolutePath(), why);
    if (!s) return nullptr;
    Shot *shot = s->shotAtFolder(dir);
    if (!shot && why)
        *why = QStringLiteral("%1 is not a shot of its session").arg(dir);
    return shot;
}

QList<Session *> ToolEntry::sessionsUnder(const QString &folder, QStringList *skipped)
{
    return sessionsUnderLevel(folder, skipped, 0);
}

QList<Session *> ToolEntry::sessionsUnderLevel(const QString &folder, QStringList *skipped, int depth)
{
    const QString root = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
    QList<Session *> out;
    auto tryOne = [&](const QString &dir) {
        QString why;
        if (Session *s = session(dir, &why)) {
            out << s;
            return true;
        }
        if (skipped && !d->store.refusal().isEmpty()) *skipped << why;
        return false;
    };
    // A session folder: one holding swing_NNNN folders.
    const QStringList children = ToolFiles::childFolders(root);
    const bool isSession = std::any_of(children.cbegin(), children.cend(),
                                       [](const QString &n) { return SwingPaths::swingNumberOf(n) > 0; });
    if (isSession) {
        tryOne(root);
        return out;
    }
    // An athlete folder (the corpus's swings/ included): its sessions; else a library root: each athlete folder's.
    bool any = false;
    for (const QString &c : children) {
        const QString dir = QDir(root).filePath(c);
        const QStringList grand = ToolFiles::childFolders(dir);
        if (std::any_of(grand.cbegin(), grand.cend(), [](const QString &n) { return SwingPaths::swingNumberOf(n) > 0; })) {
            any = true;
            tryOne(dir);
        }
    }
    if (!any && depth == 0)   // a library root: each athlete folder, one level down
        for (const QString &c : children)
            out << sessionsUnderLevel(QDir(root).filePath(c), skipped, depth + 1);
    return out;
}

Athlete *ToolEntry::newAthlete(const QString &library, const QString &folderName, const QString &athleteId,
                               const QString &name, QString *why)
{
    if (!d->options.write) {
        if (why) *why = QStringLiteral("this tool reads only: no athlete is made");
        return nullptr;
    }
    const ToolOutput folder = ToolOutput::open(QDir(library).filePath(folderName), why);
    if (!folder.isValid()) return nullptr;
    AthleteRecord r;
    r.name = name;
    return d->madeAthlete(AthleteId::fromString(athleteId), r, folder.folder());
}

Athlete *ToolEntry::athleteOfFolder(const QString &athleteDir, QString *from, QString *why)
{
    const QString dir  = QDir::cleanPath(QFileInfo(athleteDir).absoluteFilePath());
    const QString name = QFileInfo(dir).fileName();
    QSet<QString> named;
    for (const QString &s : ToolFiles::childFolders(dir)) {
        const SessionId sid = d->store.openFolder(QDir(dir).filePath(s));   // reads only (SessionRepository::openFolder)
        if (sid.isNull()) continue;
        if (const std::optional<SessionIndexEntry> e = d->store.open(sid); e && e->hasSessionFile && !e->athlete.isNull())
            named.insert(e->athlete.toString());
    }
    if (named.size() > 1) {
        QStringList ids = named.values();
        ids.sort();
        if (why)
            *why = QStringLiteral("its sessions' session.json files name %1 athletes (%2): refused, whose they are "
                                  "is not the tool's to choose").arg(ids.size()).arg(ids.join(QStringLiteral(", ")));
        return nullptr;
    }
    const AthleteId id = named.size() == 1
        ? AthleteId::fromString(*named.cbegin())
        : AthleteId::fromString(QStringLiteral("00000000-0000-4000-8000-%1")
              .arg(QString::fromLatin1(QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha1).toHex().left(12))));
    if (from)
        *from = named.size() == 1 ? QStringLiteral("session.json") : QStringLiteral("the folder's name (no session file)");
    auto it = d->byFolder.find(id.toString());
    if (it != d->byFolder.end()) return it->second.get();
    auto a = std::make_unique<Athlete>(&d->caches, &d->store, id);
    AthleteRecord rec;
    rec.name = name;
    a->setStored(rec, dir, SessionOwner{ id, name, QFileInfo(dir).absolutePath() }, Athlete::Source::Library, !d->options.write);
    a->setShotDoors(d->shotDoors());
    a->setDiagnosticsDoors(d->doors());
    Athlete *raw = a.get();
    d->byFolder.emplace(id.toString(), std::move(a));
    return raw;
}

QList<Athlete *> ToolEntry::madeAthletes() const
{
    QList<Athlete *> out;
    for (const auto &it : d->byFolder) out << it.second.get();
    return out;
}

Athlete *ToolEntry::athleteOf(const Session *session) const
{
    const auto it = d->heldBy.find(session);
    return it == d->heldBy.end() ? nullptr : it->second.athlete;
}

QString ToolEntry::athleteSource(const Session *session) const
{
    const auto it = d->heldBy.find(session);
    return it == d->heldBy.end() ? QString() : it->second.source;
}

QStringList ToolEntry::athleteAliases(const Session *session) const
{
    const auto it = d->heldBy.find(session);
    return it == d->heldBy.end() ? QStringList() : it->second.aliases;
}

RuleData *ToolEntry::ruleData() const { return d->ruleData; }

const ToolFilesPort &ToolEntry::files() const { return d->files; }

void ToolEntry::settle()
{
    for (const auto &it : d->heldBy)
        if (it.first)
            if (SessionDiagnostics *diag = const_cast<Session *>(it.first)->diagnostics()) diag->flush();
    QCoreApplication::sendPostedEvents();
}

void ToolEntry::releaseAll()
{
    std::vector<Session *> held;
    held.reserve(d->heldBy.size());
    for (const auto &[s, h] : d->heldBy) held.push_back(const_cast<Session *>(s));
    for (Session *s : held) release(s);
}

int ToolEntry::heldSessions() const
{
    return int(d->heldBy.size());
}

void ToolEntry::release(Session *session)
{
    if (!session) return;
    Athlete *a = athleteOf(session);
    d->heldBy.erase(session);
    if (a) a->releaseSession(session->id());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

} // namespace pinpoint::tools
