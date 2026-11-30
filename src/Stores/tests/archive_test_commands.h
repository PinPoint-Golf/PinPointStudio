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

// THE SHOTS' ARCHIVE COMMANDS, FOR A TEST THAT ARCHIVES A SESSION FOLDER WITH NO SESSION OF ITS OWN (the shot-ownership
// plan's phase 5). In the app every write the archive makes into a swing is its Shot's (Shot::archiveCommands, collected by
// Session::archiveJob / restoreJob). A store-level test that drives SessionRepository::archive or restore directly stands in
// for those Shots here: one command set per swing folder of `sessionDir`, each doing what the Shot's own does (the same
// repository write, for its own shot only: `session` and its swing's number, the whole identity). `skip`: swing numbers
// left without commands (a swing no Shot holds).

#include "../../DomainModel/recording_repository.h"   // ShotArchiveCommands
#include "../swing_paths.h"
#include "../../DomainModel/tests/write_keys_for_tests.h"   // the tests' write keys (phase 3b)

#include <QSet>
#include <QString>

namespace pinpoint::test {

inline ShotArchiveCommandSet everyShotCommands(const QString &sessionDir, const SessionId &session, const QSet<int> &skip = {})
{
    ShotArchiveCommandSet out;
    for (const QString &name : SwingPaths::swingFolders(sessionDir)) {
        const int n = SwingPaths::swingNumberOf(name);
        if (n <= 0 || skip.contains(n)) continue;
        ShotArchiveCommands c;
        c.shot = ShotRef(session, n);
        const ShotRef self = c.shot;
        const auto    mine = [self](const ShotRef &at) { return !at.isNull() && at == self; };
        c.convertFirst = [mine](RecordingRepository &via, const ShotRef &at) {
            ConversionResult refused;
            refused.error = QStringLiteral("not this swing");
            return mine(at) ? via.convert(pinpoint::WriteKeysForTests::shot(), at, /*deleteJson=*/true) : refused;
        };
        c.writeStub = [mine](RecordingRepository &via, const ShotRef &at, const QJsonObject &stub) {
            return mine(at) ? via.writeArchiveStub(pinpoint::WriteKeysForTests::shot(), at, stub) : WriteResult{ WriteResult::Status::Failed, QStringLiteral("not this swing") };
        };
        c.mergeReview = [mine](RecordingRepository &via, const ShotRef &at, const ReviewEdit &edit) {
            return mine(at) ? via.editReview(pinpoint::WriteKeysForTests::shot(), at, edit) : WriteResult{ WriteResult::Status::Failed, QStringLiteral("not this swing") };
        };
        c.keepReview = [mine](RecordingRepository &via, const ShotRef &at, const KeptStubReview &kept) {
            return mine(at) ? via.keepStubReview(pinpoint::WriteKeysForTests::shot(), at, kept) : WriteResult{ WriteResult::Status::Failed, QStringLiteral("not this swing") };
        };
        c.keptReview = [mine](RecordingRepository &via, const ShotRef &at) -> std::optional<KeptStubReview> {
            return mine(at) ? via.keptStubReview(at) : std::nullopt;
        };
        c.releaseReview = [mine](RecordingRepository &via, const ShotRef &at) {
            return mine(at) ? via.releaseStubReview(pinpoint::WriteKeysForTests::shot(), at) : WriteResult{ WriteResult::Status::Failed, QStringLiteral("not this swing") };
        };
        out << c;
    }
    return out;
}

} // namespace pinpoint::test
