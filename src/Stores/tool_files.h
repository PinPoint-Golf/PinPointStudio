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

#pragma once

// A TOOL'S OWN FILES (the shot-ownership plan's phase 3; the owner, 29 Nov 2026: "no on-disk I/O in tools/").
//
// The tools under tools/ reach a shot's, a session's and an athlete's files only through Athlete, Session and Shot
// (R-REC-1). What is left is the tool's OWN files: the inputs it is pointed at (a params file, a pinned pose, a trunk
// ceremony, a CSV, a run tree's result.json) and the outputs it writes (result.json, runmeta.json, a trace, a report).
// Those are read and written here, in src/Stores, so no tool does file I/O itself.
//
// THE --out GUARD. A tool's output never goes into a swing folder: an output folder, or an output file's folder, that IS
// a swing folder or is inside one is refused (insideSwingFolder), before anything is made or written. A swing folder is
// a folder holding a swing document (swing.ppsw / swing.json), or a swing_NNNN folder in a session folder (one holding
// session.json, so a swing allocated and not yet written counts). A run tree's own swing_NNNN folders hold neither and
// are not refused. SwingStoreRecordingRepository::writeOutsideLibrary refuses by the same rule.
//
// An input inside a swing folder is refused too: a shot's files are read through its Shot.
//
// The tools reach it only through its port (src/DomainModel/tool_files_port.h; the owner, 29 Nov 2026, option (a)):
// ToolFilesStore implements ToolFilesPort, the tools' one composition root makes it, ToolEntry::files() hands it out.
//
// Adapters ring (src/Stores).
//
//   cmake --build build/tests --target tool_files_test -j 6
//   ctest --test-dir build/tests -R '^tool_files_test$' --output-on-failure

#include "../DomainModel/recording_repository.h"   // NewRecording, PersistOptions (the analysis document)
#include "../DomainModel/recording_reader.h"       // MediaPart (streamFileName)
#include "../DomainModel/tool_files_port.h"       // the port it implements (ToolFilesPort, ToolOutputPort)

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

class QIODevice;

namespace pinpoint {

class ToolFiles
{
public:
    // True, *why set, when `path` (a folder or a file, there or not yet) is a swing folder or inside one. Reads only.
    static bool insideSwingFolder(const QString &path, QString *why = nullptr);
    // THE READ RULE (narrower than the --out guard above): true, *why set, when `path` is a SHOT's folder or inside one —
    // a folder named swing_NNNN that holds a swing document, or swing_NNNN in a session folder (session.json). A tool's
    // own folder that holds an older run's document (a run tree's <session>__<swing>/) is not a shot: its result.json
    // and its run document are the tool's to read. A shot's files are read only through its Shot.
    static bool insideShotFolder(const QString &path, QString *why = nullptr);
    // A SESSION'S OWN FILE (true, *why set): a file directly in a session folder, one holding session.json or swing_NNNN
    // folders (the corpus's have no session.json). It is read only through its Session; a tool's input never is one.
    static bool isSessionFile(const QString &path, QString *why = nullptr);

    // A tool's input file, read whole. nullopt, *why set, when it cannot be read or lies inside a swing folder.
    static std::optional<QByteArray> readInput(const QString &path, QString *why = nullptr);
    // Whether a tool's input is there: a file, or (folder = true) a folder. Reads only.
    static bool inputExists(const QString &path, bool folder = false);
    // The files directly in a tool's input folder whose names match `nameFilters` (e.g. "*.json"), sorted, as paths.
    static QStringList inputFiles(const QString &folder, const QStringList &nameFilters);

    // One output file named on a command line (a CSV, --dag, --pool-out), written whole and atomically into a folder
    // that is there (or is made). False, *why set, when its folder is a swing folder or inside one, or the write fails.
    static bool writeOutputFile(const QString &path, const QByteArray &bytes, QString *why = nullptr);

    // THE CORPUS'S GOLFER LIST (refactor 5.3): `athletes.json`, schema pinpoint.athletes/1, in a folder of several golfers'
    // sessions that has no athlete.json (corpus/swings). Not a domain file: the corpus's own list of who its golfers are.
    // An entry names a session when its sanitised name is the athlete folder's name, or sits between underscores in the
    // session folder's name (2026-10-20_<Name>_Wrist_01). Read only.
    struct Golfer {
        QString     athleteId;   // the uuid, as text
        QString     name, sex, dob;
        QStringList aliases;     // other ids the golfer's swings record (the same golfer, another machine's record)
    };
    // The one golfer athletes.json beside `sessionDir` names for it. nullopt when there is no such file (*problem empty),
    // or it is unreadable, a newer schema's, names none or names several (*problem says which).
    static std::optional<Golfer> golferBeside(const QString &sessionDir, QString *problem = nullptr);
    // THE LAST FALLBACK, for a library not yet migrated (regrade_ledger --athletes-ini): a COPY of the app's settings, its
    // [athletes]/<uuid> record whose sanitised name is the athlete folder's name, else the one named in the session
    // folder's name (the corpus). nullopt when the copy names none. Read only.
    static std::optional<Golfer> golferFromIni(const QString &sessionDir, const QString &iniPath);
    // The folders directly in `folder` (names), sorted; dot-folders (the trash) left out. Reads only.
    static QStringList childFolders(const QString &folder);
    // A run folder's own document (RunDocument, tool_files_port.h): never a swing folder's.
    static RunDocument readRunDocument(const QString &folder, bool withText);

    // A SWEEP'S ANALYSES, for a tool's analysis in memory (SwingStoreFiringReader's AnalysisOf; diag_uncertainty_report
    // --run): by a shot's swing folder, the "analysis" of `<runRoot>/<its session folder's name>__<its swing folder's
    // name>/result.json`, the run tree swinglab_run's sweep writes. None when the run holds no result for that shot, or
    // its result holds no analysis. Reads only the run tree; never inside a swing folder.
    static std::function<std::optional<QJsonObject>(const QString &swingDir)> sweptAnalysis(const QString &runRoot);

    // A TOOLS-ONLY COPY INTO A SCRATCH LIBRARY (Session::copyTo, Athlete::copyRecordTo; the owner, 29 Nov 2026): `from`
    // copied to `to`, each file's modification time kept (the sidecars' stamps are guarded on it), a folder whole. Refused,
    // *why set, when `to` is already there, is a swing folder or inside one, or lies inside `libraryRoot` (the library the
    // copy came from). A copy that fails part way removes what it made.
    // `options` (a session copy's): only the named swing folders, without the media parts it leaves out; `sources`: every
    // source file of what it carried, those left out included, as read before the copy.
    static bool copyTree(const QString &from, const QString &to, const QString &libraryRoot, QString *why = nullptr,
                         const SessionCopyOptions &options = {}, QVector<FileStamp> *sources = nullptr);
    // THE NAME A STREAM'S ENTRY GIVES ONE OF ITS FILES (`part`; never Thumbnail): the video's "file", the raw sidecar's
    // "raw.file", the ball baseline's "setup.ballDetection.baseline.file". Shot::mediaPath and the copy's leave-outs read
    // it here alone. Empty when the entry names none.
    static QString streamFileName(const QJsonObject &stream, MediaPart part);
    static QVector<FileStamp> fileStamps(const QStringList &paths);
    static bool copyFile(const QString &from, const QString &to, const QString &libraryRoot, QString *why = nullptr);
};

// A tool's output folder: its files written whole and atomically, its scratch sub-folders made and removed. Never a swing
// folder or inside one (open refuses it).
class ToolOutput final : public ToolOutputPort
{
public:
    ToolOutput() = default;
    // The folder, made when it is not there. Invalid, *why set, when it is a swing folder or inside one, or cannot be made.
    static ToolOutput open(const QString &folder, QString *why = nullptr);

    bool    isValid() const { return !m_folder.isEmpty(); }
    QString folder() const override { return m_folder; }
    QString path(const QString &name) const override;   // a file's path in it ("trace.jsonl", "doc/x.json")

    // Written whole, atomically; a sub-folder in `name` is made. False, *why set, on a failure.
    bool write(const QString &name, const QByteArray &bytes, QString *why = nullptr) const override;
    // A file streamed as a tool writes it (a per-frame trace): opened for writing (truncated), closed by its owner. Null,
    // *why set, on a failure.
    std::unique_ptr<QIODevice> openStream(const QString &name, QString *why = nullptr) const override;
    // Whether a file of this output folder is there (a tool's own earlier output).
    bool exists(const QString &name) const override;
    // A file or a sub-folder of this output folder removed, with everything in it. True when it is not there afterwards.
    bool remove(const QString &name) const override;

    // THE ANALYSIS AS THE STORE KEEPS IT: the document `recording` would be, made by the production writer
    // (SwingStoreRecordingRepository::writeOutsideLibrary) in a scratch sub-folder of this output folder, read back, and
    // the scratch removed, so it is exactly what a library write would store (its encoding included). Empty, *why set,
    // on a failure.
    QJsonObject analysisDocument(const NewRecording &recording, const PersistOptions &options = {},
                                 QString *why = nullptr) const override;

private:
    QString m_folder;
};

// AN EXISTING PATH WITH EVERY LINK RESOLVED: the one resolver every tool's "inside the library / under scratch?"
// guard compares with (#243), the migration tools' included. On Windows QFileInfo::canonicalFilePath follows no
// directory junction, so the file system's own final path (std::filesystem::canonical) is used, its \\?\ prefix
// taken off; elsewhere QFileInfo::canonicalFilePath. Empty when the path is not there or cannot be resolved.
QString resolvedRealPath(const QString &path);

// THE PORT'S IMPLEMENTATION (ToolFilesPort), over ToolFiles and ToolOutput above.
class ToolFilesStore final : public ToolFilesPort
{
public:
    bool insideSwingFolder(const QString &path, QString *why = nullptr) const override
    {
        return ToolFiles::insideSwingFolder(path, why);
    }
    bool insideShotFolder(const QString &path, QString *why = nullptr) const override
    {
        return ToolFiles::insideShotFolder(path, why);
    }
    bool isSessionFile(const QString &path, QString *why = nullptr) const override
    {
        return ToolFiles::isSessionFile(path, why);
    }
    std::optional<QByteArray> readInput(const QString &path, QString *why = nullptr) const override
    {
        return ToolFiles::readInput(path, why);
    }
    bool inputExists(const QString &path, bool folder = false) const override { return ToolFiles::inputExists(path, folder); }
    QStringList inputFiles(const QString &folder, const QStringList &nameFilters) const override
    {
        return ToolFiles::inputFiles(folder, nameFilters);
    }
    QStringList inputFolders(const QString &folder) const override;
    bool writeOutputFile(const QString &path, const QByteArray &bytes, QString *why = nullptr) const override
    {
        return ToolFiles::writeOutputFile(path, bytes, why);
    }
    std::unique_ptr<ToolOutputPort> openOutput(const QString &folder, QString *why = nullptr) const override;
    QString realPath(const QString &path) const override;
    RunDocument readRunDocument(const QString &folder, bool withText) const override
    {
        return ToolFiles::readRunDocument(folder, withText);
    }
    QVector<FileStamp> fileStamps(const QStringList &paths) const override { return ToolFiles::fileStamps(paths); }
};

} // namespace pinpoint
