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


#include "library_files_store.h"
#include "session_archiver.h"   // SessionArchiver::folderBytes: every file under a folder
#include "swing_paths.h"

#include <QDir>
#include <QFileInfo>
#include <QStorageInfo>

#include <algorithm>

namespace pinpoint {

TrashPurge LibraryFilesStore::purgeTrash(const QString &libraryRoot, const QDateTime &cutoff) const
{
    const SwingPaths::Purged p = SwingPaths::purgeTrash(libraryRoot, cutoff);
    return { p.removed, p.failed };
}

TrashContents LibraryFilesStore::trashContents(const QString &libraryRoot) const
{
    TrashContents t;
    for (const QString &e : SwingPaths::trashEntries(libraryRoot)) {
        ++t.entries;
        t.bytes += QFileInfo(e).isDir() ? double(SessionArchiver::folderBytes(e)) : double(QFileInfo(e).size());
    }
    return t;
}

qint64 LibraryFilesStore::libraryBytes(const QString &libraryRoot, const std::atomic_bool *abort) const
{
    return SwingPaths::libraryBytes(libraryRoot, abort);
}

qint64 LibraryFilesStore::freeBytes(const QString &libraryRoot) const
{
    const QStorageInfo si(libraryRoot);
    return si.isValid() ? si.bytesAvailable() : -1;
}

bool LibraryFilesStore::isFolder(const QString &path) const
{
    return !path.isEmpty() && QFileInfo(path).isDir();
}

bool LibraryFilesStore::canWrite(const QString &libraryRoot) const
{
    // §7.7's one mkpath: cheap, and it answers the only question that matters — can a session write where it is about to
    // write. The probe folder is taken away again at once.
    const QString probe    = libraryRoot + QStringLiteral("/.pinpoint-write-probe");
    const bool    writable = QDir().mkpath(probe);
    if (writable)
        QDir(probe).removeRecursively();
    return writable;
}

SwingSizeSample LibraryFilesStore::measureSwingSize(const QStringList &sessionFolders, int swings) const
{
    qint64 bytes    = 0;
    int    measured = 0;
    for (const QString &folder : sessionFolders) {
        QStringList names = SwingPaths::swingFolders(folder);
        std::sort(names.begin(), names.end());
        std::reverse(names.begin(), names.end());
        for (const QString &sw : names) {
            if (measured >= swings) break;
            bytes += SessionArchiver::folderBytes(folder + QLatin1Char('/') + sw);
            ++measured;
        }
        if (measured >= swings) break;
    }
    return { measured > 0 ? double(bytes) / measured : 0.0, measured };
}

} // namespace pinpoint
