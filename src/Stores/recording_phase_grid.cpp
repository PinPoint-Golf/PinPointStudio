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

// SwingStorePhaseGridReader::phaseGrid (recording_loader.h; platform refactor P-3): the Recording's reader's phase grid,
// in a file of its own so only the targets that make this reader link the sampler.

#include "recording_loader.h"

#include "phase_grid_store.h"      // the phase grid's file door (FILE-SHOT-07)
#include "swing_store.h"
#include "../DomainModel/session_repository.h"

namespace pinpoint {

std::optional<analysis::SwingPhaseGrid> SwingStorePhaseGridReader::phaseGrid(const ShotRef &shot,
                                                                             const analysis::PhaseGridConfig &config,
                                                                             SidecarPolicy policy, ShotCaches *rebuilt)
{
    // The folder ONLY through SessionRepository::swingFolder (any thread). "": the session is not open (trashed,
    // released, its library gone) — no door to the shot, so nothing is read.
    const QString swingDir = sessions().swingFolder(shot);
    if (swingDir.isEmpty())
        return std::nullopt;

    // The read never writes (the shot-ownership plan's phase 5): under ParseAndWrite a grid it had to parse is handed
    // back, stamped by that parse, for the shot's Shot to keep (Shot::phaseGrid, Shot::phaseGridReader).
    SwingStore::LazyDocument parsed(swingDir);
    analysis::SwingPhaseGrid grid = PhaseGridStore::read(swingDir, policy, config, &parsed);
    if (rebuilt && mayWriteSidecar(policy) && parsed.loaded() && !parsed.overridden()) {
        const SwingStore::DocInfo &at = parsed.parsedInfo();
        rebuilt->stamp = { at.exists(), at.size, at.mtimeMs };
        rebuilt->grid  = grid;
    }
    parsed.release();
    return grid;
}

} // namespace pinpoint
