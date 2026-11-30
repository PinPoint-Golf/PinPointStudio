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


#pragma once

// LibraryFilesStore — the library's own files (DomainModel/library_files.h; the shot-ownership plan's phase 5, Q3): the
// trash's listing and purge and the library's size through SwingPaths (FILE-LIB-01: the trash skipped by name on every
// platform, #242), a folder's size through SessionArchiver, the volume's free space, and the write probe the launch makes
// (§7.7's one mkpath). Keeps no state; safe from any thread. Constructed once, by the composition root.

#include "../DomainModel/library_files.h"

namespace pinpoint {

class LibraryFilesStore : public LibraryFiles
{
public:
    TrashPurge      purgeTrash(const QString &libraryRoot, const QDateTime &cutoff) const override;
    TrashContents   trashContents(const QString &libraryRoot) const override;
    qint64          libraryBytes(const QString &libraryRoot, const std::atomic_bool *abort) const override;
    qint64          freeBytes(const QString &libraryRoot) const override;
    bool            isFolder(const QString &path) const override;
    bool            canWrite(const QString &libraryRoot) const override;
    SwingSizeSample measureSwingSize(const QStringList &sessionFolders, int swings) const override;
};

} // namespace pinpoint
