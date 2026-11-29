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

// THE TOOLS' PORT TO THEIR OWN FILES (the shot-ownership plan's phase 3; the owner, 29 Nov 2026: "no on-disk I/O in
// tools/", option (a)). A pure interface: it names no store and does no I/O. src/Stores/tool_files.h implements it, the
// tools' one composition root (tools/entry/tool_entry.cpp) makes it, and ToolEntry::files() hands it to a tool, as the
// repositories are handed to the owning objects (P4).
//
// A tool's OWN files only: the inputs it is pointed at (a params file, a pinned pose, a CSV, a run tree's result.json) and
// the outputs it writes. A shot's, a session's and an athlete's files are reached only through Athlete, Session and Shot.
// THE --out GUARD: an output folder, or an output file's folder, that is a swing folder or inside one is refused before
// anything is made or written; an input inside a swing folder is refused too.

#include "recording_repository.h"   // NewRecording, PersistOptions (the analysis document)
#include "session_repository.h"     // FileStamp

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

class QIODevice;

namespace pinpoint {

// A TOOL'S OWN RUN DOCUMENT: the swing-format document swinglab_run wrote into its output folder beside result.json in
// older run trees (a .ppsw or a swing.json), read as text in the interchange form. Never a shot's: refused in or inside a
// swing folder (a shot's document is read through its Shot).
struct RunDocument {
    bool       exists  = false;   // the folder holds such a document
    qint64     mtimeMs = 0;
    QByteArray text;              // empty unless asked for (and read)
    QString    error;
};

// A tool's output folder: its files written whole and atomically, a streamed file, its scratch removed.
class ToolOutputPort
{
public:
    virtual ~ToolOutputPort() = default;
    virtual QString folder() const = 0;
    virtual QString path(const QString &name) const = 0;
    virtual bool    write(const QString &name, const QByteArray &bytes, QString *why = nullptr) const = 0;
    virtual std::unique_ptr<QIODevice> openStream(const QString &name, QString *why = nullptr) const = 0;
    virtual bool    exists(const QString &name) const = 0;
    virtual bool    remove(const QString &name) const = 0;
    // The analysis as the store keeps it: the document `recording` would be, made by the production writer in a scratch
    // sub-folder of this folder, read back, the scratch removed. Empty, *why set, on a failure.
    virtual QJsonObject analysisDocument(const NewRecording &recording, const PersistOptions &options = {},
                                         QString *why = nullptr) const = 0;
};

class ToolFilesPort
{
public:
    virtual ~ToolFilesPort() = default;
    // True, *why set, when `path` is a swing folder or inside one.
    virtual bool insideSwingFolder(const QString &path, QString *why = nullptr) const = 0;
    // True, *why set, when `path` is a shot's folder or inside one (the read rule: ToolFiles::insideShotFolder).
    virtual bool insideShotFolder(const QString &path, QString *why = nullptr) const = 0;
    // True, *why set, when `path` is a session's own file (ToolFiles::isSessionFile): read only through its Session.
    virtual bool isSessionFile(const QString &path, QString *why = nullptr) const = 0;
    // A tool's input file, read whole; refused inside a swing folder.
    virtual std::optional<QByteArray> readInput(const QString &path, QString *why = nullptr) const = 0;
    virtual bool        inputExists(const QString &path, bool folder = false) const = 0;
    // The files (by name filters) or the folders directly in a tool's input folder, as paths, sorted.
    virtual QStringList inputFiles(const QString &folder, const QStringList &nameFilters) const = 0;
    virtual QStringList inputFolders(const QString &folder) const = 0;
    // An existing path with every link resolved (a symlink, and on Windows a directory junction): what a tool's "is this
    // a scratch copy?" guard compares (#243). Empty when it is not there.
    virtual QString realPath(const QString &path) const = 0;
    // A run folder's own document (RunDocument above): its stamp, and with `withText` its text. Refused (error set,
    // exists false) in or inside a swing folder.
    virtual RunDocument readRunDocument(const QString &folder, bool withText) const = 0;
    // Each path's size and modification time now (a stat, no read): what a tool's "the sources were left untouched"
    // check compares with the stamps a copy recorded (SessionCopyOptions' sources).
    virtual QVector<FileStamp> fileStamps(const QStringList &paths) const = 0;
    // One output file named on a command line, written whole and atomically; refused in a swing folder.
    virtual bool writeOutputFile(const QString &path, const QByteArray &bytes, QString *why = nullptr) const = 0;
    // An output folder, made when it is not there. Null, *why set, when it is a swing folder or inside one.
    virtual std::unique_ptr<ToolOutputPort> openOutput(const QString &folder, QString *why = nullptr) const = 0;
};

} // namespace pinpoint
