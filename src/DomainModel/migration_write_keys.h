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

// THE MIGRATIONS' WRITE KEY (write_keys.h; R-REC-1, R-PERS-7): the one-off migrations rewrite old formats no domain
// object can load, so they reach RecordingRepository's writes without a Shot. Only the Shot's key, and only for the four
// migration files: tools/migrate/backfill_analysis_context.cpp, tools/migrate/migrate_step2.cpp (pps_migrate_step2),
// tools/storage/pps_convert_library.cpp and src/Stores/library_conversion_store.cpp. PP_MIGRATION_WRITE_KEYS comes only
// from their CMake lines (per target, or per source file), never from a source file (architecture_lint_test A14).
// Step 3.0 deletes this header with them, and the friend line in write_keys.h.

#ifndef PP_MIGRATION_WRITE_KEYS
#error "the migration write key is for the four migration files only (their CMake lines define PP_MIGRATION_WRITE_KEYS)"
#endif

#include "write_keys.h"

namespace pinpoint {

struct WriteKeysForMigrations
{
    static ShotWriteKey shot() { return {}; }
};

} // namespace pinpoint
