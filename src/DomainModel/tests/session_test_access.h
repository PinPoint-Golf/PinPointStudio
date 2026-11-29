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

// TEST HELPER (#379 step 15): a suite that stages a shot by copying a fixture document into its folder — a test's
// stand-in for the Shot's first write — announces it (EVT-01) through here, as the Shot does when its first document
// lands. Session::shotDocumentWritten is private: only the Shot reports a first document in product code.

#include "../session.h"

namespace pinpoint {

struct SessionTestAccess {
    static bool announce(Session &session, const ShotRef &ref) { return session.shotDocumentWritten(ref); }
};

} // namespace pinpoint
