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

#include "firing_reader_store.h"

#include "swing_doc.h"
#include "swing_store.h"
#include "../DomainModel/recording_repository.h"
#include "../DomainModel/session_repository.h"
#include "../Diagnostics/engine/live_measure_source.h"
#include "phase_grid_store.h"   // the phase grid's file door (FILE-SHOT-07; platform refactor P-3)
#include "../Diagnostics/derived/session_day_readings_rules.h"   // sessionCamerasOf: the cameras' one rule (refactor 5.5d)

#include <QJsonDocument>

namespace pinpoint {

// WHAT A SHOT-KEYED READ REBUILT, HANDED BACK FOR ITS SHOT TO KEEP (the shot-ownership plan's phase 5): the phase grid
// (when the read parsed it) and a JSON-era summary, under the stamp of the parse they came from. Nothing is written here:
// the Shot's keeper writes them through RecordingRepository::writeShotCaches (the session's lock, the archive marker, the
// document still the one stamped). An overridden document (a tool's analysis in memory) is never kept.
static ShotCaches rebuiltCaches(const SwingStore::LazyDocument &parsed, const analysis::SwingPhaseGrid *grid,
                                const SwingSummary *summary)
{
    ShotCaches out;
    if (!parsed.loaded() || parsed.overridden())
        return out;
    const SwingStore::DocInfo &at = parsed.parsedInfo();
    out.stamp = { at.exists(), at.size, at.mtimeMs };
    if (grid)
        out.grid = *grid;
    if (summary && summary->ok && at.format == SwingStore::Format::Json)
        out.summary = SwingDocReader::summarySidecarBody(*summary);
    return out;
}

DocumentStamp SwingStoreFiringReader::stamp(const ShotRef &shot) const
{
    const QString swingDir = m_sessions.swingFolder(shot);
    if (swingDir.isEmpty())
        return {};
    const SwingStore::DocInfo doc = SwingStore::info(swingDir);
    return { doc.exists(), doc.size, doc.mtimeMs };
}

ShotReview SwingStoreFiringReader::review(const ShotRef &shot) const
{
    return m_recordings.readReview(shot);   // safe from any thread (golferInput reads reviews on a pool)
}

FiringRead SwingStoreFiringReader::read(const ShotRef &shot, const analysis::CharacteristicPack &pack) const
{
    FiringRead out;
    const QString swingDir = m_sessions.swingFolder(shot);
    if (swingDir.isEmpty()) {
        out.error = QStringLiteral("the session of %1 is not open").arg(shot.toString());
        return out;
    }
    // STAMPED BEFORE THE READ (the firing read's order): a re-analysis that rewrites the document after this point leaves a
    // stamp that no longer matches, so the next load asks the shot again.
    const SwingStore::DocInfo doc = SwingStore::info(swingDir);
    out.stamp = { doc.exists(), doc.size, doc.mtimeMs };
    // NO DOCUMENT YET, NO READING: a swing folder is made when the swing is allocated, seconds before its document.
    if (!doc.exists()) {
        out.error = QStringLiteral("no swing document yet for %1").arg(shot.toString());
        return out;
    }

    // ONE PARSE FOR BOTH READERS (issue #142), released straight after them (the firing read's comment holds).
    SwingStore::LazyDocument parsed(swingDir);
    if (m_analysisOf) {   // a tool's analysis in memory: the sweep's, or the shot is not read
        std::optional<QJsonObject> swept = m_analysisOf(swingDir);
        if (!swept) {
            out.error = QStringLiteral("%1 is not in the swept run").arg(shot.toString());
            return out;
        }
        parsed.overrideAnalysis(std::move(*swept));
    }
    // Always parsed on a miss or a stale sidecar (3.7-0, the D22 fix), and NEVER written by the read: under ParseAndWrite
    // what it rebuilt is handed back for the shot's Shot to keep (below; the job calls Shot::cacheKeeper's keeper).
    out.readings.grid = PhaseGridStore::readForMeasures(swingDir, pack.measures, SidecarPolicy::ParseNoWrite, {}, &parsed);
    const bool gridParsed = parsed.loaded();   // the grid came from the document, not from a current sidecar
    // The capture instant the document records, not the file's mtime (the firing read's ⚠); the mtime as the fallback.
    const SwingSummary summary = SwingDocReader::readSwingSummary(swingDir, SidecarPolicy::ParseNoWrite, &parsed);
    out.timestampMs = summary.wallclockMs > 0 ? summary.wallclockMs : SwingStore::info(swingDir).mtimeMs;
    out.captureMs   = summary.wallclockMs > 0 ? summary.wallclockMs : 0;   // the cohort's date: never the mtime
    // The shot's wrist readings for its checkpoint profile (refactor 3.8-ii; DEC-123): only when the grid names a wrist DOF.
    out.readings.wrist = PhaseGridStore::readWristInput(swingDir, out.readings.grid, &parsed);
    if (mayWriteSidecar(m_policy))
        out.caches = rebuiltCaches(parsed, gridParsed ? &out.readings.grid : nullptr, &summary);
    parsed.release();

    out.readings.handedness    = summary.handedness;
    out.readings.dataWarning   = summary.dataWarning;
    out.readings.captureBroken = summary.dataWarningDetail.value(QStringLiteral("capture")).toBool();
    out.readings.imuBroken     = summary.dataWarningDetail.value(QStringLiteral("imu")).toBool();

    // The golfer's word on the shot (its review, FILE-SHOT-02): the document's root alone, through the swing door.
    out.review = m_recordings.readReview(shot);
    out.ok = true;
    return out;
}

std::optional<analysis::SwingPhaseGrid> SwingStoreFiringReader::phaseGrid(const ShotRef &shot,
                                                                     const analysis::CharacteristicPack &pack,
                                                                     ShotCaches *rebuilt) const
{
    const QString swingDir = m_sessions.swingFolder(shot);
    if (swingDir.isEmpty() || !SwingStore::info(swingDir).exists())
        return std::nullopt;
    SwingStore::LazyDocument parsed(swingDir);
    if (m_analysisOf) {
        std::optional<QJsonObject> swept = m_analysisOf(swingDir);
        if (!swept) return std::nullopt;
        parsed.overrideAnalysis(std::move(*swept));
    }
    analysis::SwingPhaseGrid grid = PhaseGridStore::readForMeasures(swingDir, pack.measures, SidecarPolicy::ParseNoWrite, {}, &parsed);
    if (rebuilt && mayWriteSidecar(m_policy))
        *rebuilt = rebuiltCaches(parsed, &grid, nullptr);
    parsed.release();
    return grid;
}

analysis::SessionCameras SwingStoreFiringReader::cameras(const ShotRef &shot) const
{
    const QString swingDir = m_sessions.swingFolder(shot);
    if (swingDir.isEmpty() || !SwingStore::hasDocument(swingDir))
        return {};
    return analysis::sessionCamerasOf(SwingStore::loadAnalysis(swingDir));
}

} // namespace pinpoint
