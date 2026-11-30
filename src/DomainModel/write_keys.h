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

// THE WRITE KEYS (the shot-ownership plan's phase 3b): every write method of RecordingRepository, SessionRepository,
// AthleteRepository and RigRepository takes, as its first parameter, the key of the one object the information model
// names as that file's writer. Only that object can make its key, so a write that goes round its owner does not compile.
//
//   WriteKey<Shot>                a shot's files (RecordingRepository)
//   WriteKey<Session>             a session's own files (SessionRepository), its archive and restore included
//   WriteKey<Athlete>             the athlete's record and tuning log (AthleteRepository); a session's start, resume and
//                                 trash (SessionRepository: LC-SESSION, the Athlete's)
//   WriteKey<SessionDiagnostics>  diagnostics.json, work_ons.json (FILE-SESS-03, FILE-SESS-05)
//   WriteKey<AthleteDiagnostics>  the athlete level's caches (FILE-ATH-02, FILE-ATH-03)
//   WriteKey<Rig>                 rig.json (FILE-APP-07)
//
// A key is passed by value. A store forwards a key it was handed (a write that calls another write, an archive job that
// runs later); it never makes one, and no store is a friend. The tests make keys only through WriteKeysForTests
// (tests/write_keys_for_tests.h, which compiles only in a test target); the one-off migrations only through
// WriteKeysForMigrations (migration_write_keys.h: the Shot's key, for the four migration files alone; it goes with
// step 3.0). The compiler locks the four repository interfaces; the stores' own concrete entry points stay under the
// ownership lint (A13) until step 3.0. The friend list below is pinned by architecture_lint_test (A14).
//
// Domain model ring (src/DomainModel): names no store type.

namespace pinpoint {

struct WriteKeysForTests;
struct WriteKeysForMigrations;

template <class Owner>
class WriteKey
{
    WriteKey() {}   // user-provided, never "= default": a defaulted one would let anyone write WriteKey<Shot>{} (C++17)

    friend Owner;
    friend struct WriteKeysForTests;
    friend struct WriteKeysForMigrations;
};

class Shot;
class Session;
class Athlete;
class SessionDiagnostics;
class AthleteDiagnostics;

using ShotWriteKey               = WriteKey<Shot>;
using SessionWriteKey            = WriteKey<Session>;
using AthleteWriteKey            = WriteKey<Athlete>;
using SessionDiagnosticsWriteKey = WriteKey<SessionDiagnostics>;
using AthleteDiagnosticsWriteKey = WriteKey<AthleteDiagnostics>;
// RigWriteKey (WriteKey<Rig>) is named in rig_repository.h, which only the Rig, its store and their tests include: Rig is
// not declared here, so a file that names a Rig of its own beside `using namespace pinpoint` keeps its meaning.

} // namespace pinpoint
