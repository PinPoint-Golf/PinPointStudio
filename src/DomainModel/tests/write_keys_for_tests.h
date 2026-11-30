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

// THE TESTS' WRITE KEYS (write_keys.h). A test reaches a repository's write directly, the way no product code may: it
// takes the owner's key from here. This header compiles only in a test target: pp_add_test (tests/cmake/
// PinPointTests.cmake) defines PP_WRITE_KEYS_FOR_TESTS for test executables alone (the tools tree's one test,
// swing_window_parity_test, defines it for itself), never for a ring library, the app or a tool. No product file defines that macro or includes this header (architecture_lint_test A14).

#ifndef PP_WRITE_KEYS_FOR_TESTS
#error "write keys are for tests only: this header compiles only in a test target (PP_WRITE_KEYS_FOR_TESTS)"
#endif

#include "../write_keys.h"

namespace pinpoint {

struct WriteKeysForTests
{
    static ShotWriteKey               shot() { return {}; }
    static SessionWriteKey            session() { return {}; }
    static AthleteWriteKey            athlete() { return {}; }
    static SessionDiagnosticsWriteKey sessionDiagnostics() { return {}; }
    static AthleteDiagnosticsWriteKey athleteDiagnostics() { return {}; }
    // Any owner's key by its type: make<RigWriteKey>() (rig_repository.h names it; Rig is not declared here).
    template <class Key>
    static Key make() { return Key(); }
};

} // namespace pinpoint
