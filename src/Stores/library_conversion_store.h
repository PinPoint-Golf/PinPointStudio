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

// LibraryConversionStore — the library's conversion to swing.ppsw (DomainModel/library_conversion.h; the shot-ownership
// plan's phase 5, Q1): the JSON-era swings found through SwingStore, each converted through this run's own recording
// repository over a session reader of its own. Keeps no state; any thread. Constructed once, by the composition root.

#include "../DomainModel/library_conversion.h"

namespace pinpoint {

class LibraryConversionStore : public LibraryConversion
{
public:
    int     pendingSwings(const QString &libraryRoot) const override;
    Outcome convertAll(const QString &libraryRoot, const std::atomic_bool &abort, const Progress &progress) const override;
};

} // namespace pinpoint
