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


#include "library_conversion_store.h"
#include "session_store.h"
#include "swing_store.h"
#include "swing_store_repository.h"
#include "../DomainModel/migration_write_keys.h"   // the migration key: this conversion goes with step 3.0 (R-REC-1)
#include "../Core/pp_debug.h"

#include <QFileInfo>
#include <QStringList>

namespace pinpoint {

namespace {
// The JSON-era swings: a swing.json and no swing.ppsw beside it (a pair is a conversion that did not finish, and
// convertToPpsw starts it again from the JSON — so it counts as pending too).
QStringList jsonSwings(const QString &root)
{
    QStringList out;
    for (const QString &d : SwingStore::swingDirsUnder(root))
        if (QFileInfo::exists(SwingStore::jsonPath(d)))
            out << d;
    return out;
}
} // namespace

int LibraryConversionStore::pendingSwings(const QString &libraryRoot) const
{
    return int(jsonSwings(libraryRoot).size());
}

LibraryConversion::Outcome LibraryConversionStore::convertAll(const QString &libraryRoot, const std::atomic_bool &abort,
                                                              const Progress &progress) const
{
    // This run's own door (step 2.4): a session reader of its own on this worker, so translating each folder to its
    // ShotRef (DEC-90) never touches the app's identity map off its thread.
    SessionStore                  sessions;
    SwingStoreRecordingRepository door(sessions);
    RecordingRepository          *repo = &door;
    const QStringList dirs = jsonSwings(libraryRoot);
    if (progress.started)
        progress.started(int(dirs.size()));
    Outcome out;
    int done = 0;
    for (const QString &d : dirs) {
        if (abort.load())
            break;
        const ConversionResult r = repo->convert(pinpoint::WriteKeysForMigrations::shot(), repo->shotOfFolder(d), /*deleteJson=*/true);
        ++done;
        QString err;
        if (r.outcome == ConversionResult::Outcome::Converted) {
            ++out.converted;
        } else if (r.outcome == ConversionResult::Outcome::Failed) {
            ++out.failed;
            err = r.error;
            ppWarn() << "[LibraryConverter] left as JSON:" << d << "—" << r.error;
        }
        if (progress.step)
            progress.step(done, out.failed, err);
    }
    return out;
}

} // namespace pinpoint
