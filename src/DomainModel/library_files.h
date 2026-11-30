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

// LibraryFiles — THE LIBRARY'S OWN FILES, AS ONE DOOR (the shot-ownership plan's phase 5, the owner's Q3 ruling, 30 Nov
// 2026; information_model.md FILE-LIB-01, DEC-167, DEC-188). The library folder as a whole, not any athlete's, session's or
// shot's files: its trash (FILE-LIB-01: what is in it, and the one purge of it, which Housekeeping keeps: DEC-80), its
// size, the free space on its volume, whether an archive location is a folder here, whether the library can be written,
// and what a swing costs in it (the Archiving tab's "hours left"). Implemented in src/Stores (LibraryFilesStore); the
// composition root constructs it and hands it to Housekeeping, which is how the app reaches it. Every member reads or
// acts on the folder it is given and keeps no state: SAFE FROM ANY THREAD.

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <atomic>

namespace pinpoint {

// What the one purge did.
struct TrashPurge {
    int removed = 0;
    int failed  = 0;
};

// What the library's trash holds: its entries (a trashed session, swing or athlete each) and their bytes.
struct TrashContents {
    int    entries = 0;
    double bytes   = 0;
};

// What a swing costs in this library (the Archiving tab's "hours left"): the mean bytes of the swings measured, and how
// many were measured (0: none, and no estimate).
struct SwingSizeSample {
    double bytesPerSwing = 0;
    int    measured      = 0;
};

class LibraryFiles
{
public:
    virtual ~LibraryFiles() = default;

    // THE ONE PURGE's file work (FILE-LIB-01): every entry of the library's own trash trashed before `cutoff` (invalid:
    // every entry) deleted for good; nothing outside the trash.
    virtual TrashPurge purgeTrash(const QString &libraryRoot, const QDateTime &cutoff) const = 0;
    // The trash's entries and their size, hidden files included.
    virtual TrashContents trashContents(const QString &libraryRoot) const = 0;
    // Every file under the library, hidden ones included; -1 when `abort` stopped it part-way.
    virtual qint64 libraryBytes(const QString &libraryRoot, const std::atomic_bool *abort) const = 0;
    // The bytes free on the library's volume now; -1 when the volume cannot be read.
    virtual qint64 freeBytes(const QString &libraryRoot) const = 0;
    // Whether `path` is a folder here (an archive location that is not one archives nothing).
    virtual bool isFolder(const QString &path) const = 0;
    // Whether the library can be written: a probe folder made in it and taken away again (nothing of it stays).
    virtual bool canWrite(const QString &libraryRoot) const = 0;
    // WHAT A SWING COSTS HERE: the mean size of the most recent `swings` swings still in the library, raw frames and all,
    // walking `sessionFolders` in the order given (newest first) and each one's swings newest first.
    virtual SwingSizeSample measureSwingSize(const QStringList &sessionFolders, int swings) const = 0;
};

} // namespace pinpoint
