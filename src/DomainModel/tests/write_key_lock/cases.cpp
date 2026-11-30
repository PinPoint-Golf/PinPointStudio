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

// write_key_lock_test's cases (the shot-ownership plan's phase 3b; write_keys.h): each is compiled on its own by
// write_key_lock_check.cmake. Case 0 is the control: every call below with a key made the legal way, through the same
// includes, so it MUST compile; cases 1-7 each make one illegal call and MUST fail to compile, for the reason the check
// names (a private constructor, a key of the wrong owner, the #error of a key header outside its targets).
//
//   0  control: the tests' keys and the migration key, every repository's write
//   1  a Shot write from a free function, its key made with {} (the aggregate hole a defaulted constructor would open)
//   2  a Session write from a free function, its key named
//   3  the Unassigned owner's record from a free function (AthleteRepository::unassigned)
//   4  a Rig save from a free function
//   5  another owner's key: the Session's key handed to a Shot write
//   6  the tests' key header in a target that is not a test
//   7  the migration key header in a file that is not a migration

#ifndef WK_CASE
#error "write_key_lock_test: WK_CASE is not set"
#endif

#if WK_CASE == 0 || WK_CASE == 5 || WK_CASE == 6
#include "../write_keys_for_tests.h"
#endif
#if WK_CASE == 0 || WK_CASE == 7
#include "../../migration_write_keys.h"
#endif

#include "../../athlete_repository.h"
#include "../../recording_repository.h"
#include "../../rig_repository.h"
#include "../../session_repository.h"

namespace wk_case {

using namespace pinpoint;

void call(RecordingRepository &recordings, SessionRepository &sessions, AthleteRepository &athletes, RigRepository &rig)
{
#if WK_CASE == 0
    recordings.editReview(WriteKeysForTests::shot(), ShotRef(), ReviewEdit{});
    sessions.end(WriteKeysForTests::session(), SessionId());
    athletes.unassigned(WriteKeysForTests::athlete(), true);
    rig.save(WriteKeysForTests::make<RigWriteKey>(), RigId(), rig::RigParts{});
    recordings.convert(WriteKeysForMigrations::shot(), ShotRef(), true);
#elif WK_CASE == 1
    recordings.editReview({}, ShotRef(), ReviewEdit{});
#elif WK_CASE == 2
    sessions.end(SessionWriteKey(), SessionId());
#elif WK_CASE == 3
    athletes.unassigned(AthleteWriteKey{}, true);
#elif WK_CASE == 4
    RigWriteKey key;
    rig.save(key, RigId(), rig::RigParts{});
#elif WK_CASE == 5
    recordings.editReview(WriteKeysForTests::session(), ShotRef(), ReviewEdit{});
#endif
    (void)recordings; (void)sessions; (void)athletes; (void)rig;
}

} // namespace wk_case
