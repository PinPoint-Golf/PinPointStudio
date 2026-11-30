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

// LibraryConversion — THE LIBRARY'S CONVERSION TO swing.ppsw, AS ONE DOOR (the Storage panel's "Convert library"; the
// shot-ownership plan's phase 5, Q1: its disk work moved out of the settings page; the action goes with step 3.0). Every
// JSON-era swing under the library (a swing.json; a swing.json beside a swing.ppsw is a conversion that did not finish,
// and is pending too) converted through RecordingRepository::convert, the same verified conversion pps_convert_library
// runs: each swing proven against its original before its JSON is deleted, a failure leaving that swing exactly as it was.
// Implemented in src/Stores (LibraryConversionStore), constructed by the composition root. Keeps no state: any thread.

#include <QString>

#include <atomic>
#include <functional>

namespace pinpoint {

class LibraryConversion
{
public:
    virtual ~LibraryConversion() = default;

    // How many JSON-era swings the library holds now.
    virtual int pendingSwings(const QString &libraryRoot) const = 0;

    // Converts them all, one swing at a time, stopping between swings once `abort` is set. `started` is told how many
    // there are; `step` after each swing (done so far, failed so far, why the last one failed or ""). On the caller's
    // thread (a worker), through a session reader of its own (never the app's identity map).
    struct Progress {
        std::function<void(int total)>                                       started;
        std::function<void(int done, int failed, const QString &lastError)> step;
    };
    struct Outcome {
        int converted = 0;
        int failed    = 0;
    };
    virtual Outcome convertAll(const QString &libraryRoot, const std::atomic_bool &abort, const Progress &progress) const = 0;
};

} // namespace pinpoint
