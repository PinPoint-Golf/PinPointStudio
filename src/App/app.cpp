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

#include "app.h"
#include "../DomainModel/session.h"
#include "../DomainModel/shot.h"

namespace pinpoint {

App::App(std::function<Athlete *()> currentAthlete, QObject *parent)
    : QObject(parent), m_currentAthlete(std::move(currentAthlete))
{
    connect(&m_state, &AppState::currentAthleteChanged, this, &App::athleteChanged);
    connect(&m_state, &AppState::sessionOnScreenChanged, this, &App::sessionChanged);
}

Session *App::sessionAt(const QString &folder) const
{
    if (folder.isEmpty())
        return nullptr;
    Athlete *athlete = m_currentAthlete ? m_currentAthlete() : nullptr;
    if (athlete)
        if (Session *s = athlete->sessionAt(folder))
            return s;
    // A session belongs to its athlete whoever is current (J-67): a late write after a switch of golfer (a phone clip,
    // a reading, a re-analysis batch) and a session captured with no golfer (the Unassigned owner's: §5.11) are found
    // through the athlete whose folder holds them. Athlete::sessionAt reads nothing for a folder not its own.
    if (m_athletes)
        for (Athlete *a : m_athletes())
            if (a && a != athlete)
                if (Session *s = a->sessionAt(folder))
                    return s;
    return nullptr;
}

Session *App::sessionOf(const SessionId &id) const
{
    if (id.isNull())
        return nullptr;
    Athlete *athlete = m_currentAthlete ? m_currentAthlete() : nullptr;
    if (athlete)
        if (Session *s = athlete->session(id))
            return s;
    // A session belongs to its athlete whoever is current (J-67), as sessionAt.
    if (m_athletes)
        for (Athlete *a : m_athletes())
            if (a && a != athlete)
                if (Session *s = a->session(id))
                    return s;
    return nullptr;
}

Shot *App::shotOf(const ShotRef &ref) const
{
    Session *s = ref.isNull() ? nullptr : sessionOf(ref.session());
    return s ? s->shot(ref) : nullptr;
}

// ── ShotCommandDoor (refactor step 3.4b-i) ──────────────────────────────────────────────────────────────────
//
// The folder translated once, here, through the athlete that holds it (sessionAt; DEC-90); the command run on the
// Session's own Shot (P10). Not reached: no athlete of the library holds it.

Shot *App::shotAt(const QString &sessionFolder, const ShotRef &shot) const
{
    if (shot.isNull())
        return nullptr;
    Session *s = sessionAt(sessionFolder);
    return (s && s->id() == shot.session()) ? s->shot(shot) : nullptr;
}

namespace {
template <typename Command>
ForwardResult forward(Shot *shot, Command &&command)
{
    if (!shot)
        return {};
    return { true, command(*shot) };
}
} // namespace

ForwardResult App::rate(const QString &sessionFolder, const ShotRef &shot, int stars)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.rate(stars); });
}

ForwardResult App::note(const QString &sessionFolder, const ShotRef &shot, const QString &text)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.note(text); });
}

ForwardResult App::setDeclaredClub(const QString &sessionFolder, const ShotRef &shot, const QString &club)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.setDeclaredClub(club); });
}

ForwardResult App::correctClub(const QString &sessionFolder, const ShotRef &shot, const QString &club)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.correctClub(club); });
}

ForwardResult App::excludeReading(const QString &sessionFolder, const ShotRef &shot, bool excluded)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.excludeReading(excluded); });
}

ForwardResult App::completeCapture(const QString &sessionFolder, const ShotRef &shot,
                                   const lm::LaunchMonitorReading &reading, const QJsonObject &followedClub,
                                   bool *clubReplaced, const DeviceOnlyMeta *ifNoDocument)
{
    return forward(shotAt(sessionFolder, shot),
                   [&](Shot &s) { return s.completeCapture(reading, followedClub, clubReplaced, ifNoDocument); });
}

ForwardResult App::completeCapture(const ShotRef &shot, const lm::LaunchMonitorReading &reading,
                                   const QJsonObject &followedClub, bool *clubReplaced,
                                   const DeviceOnlyMeta *ifNoDocument)
{
    return forward(shotOf(shot),
                   [&](Shot &s) { return s.completeCapture(reading, followedClub, clubReplaced, ifNoDocument); });
}

ForwardResult App::completeCapture(const QString &sessionFolder, const ShotRef &shot, const StreamArrival &arrival,
                                   bool firstIfNone)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.completeCapture(arrival, firstIfNone); });
}

ForwardResult App::storeClip(const QString &sessionFolder, const ShotRef &shot, const QString &fileName,
                             const QByteArray &bytes)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.storeClip(fileName, bytes); });
}

ForwardResult App::setMarkupTruth(const QString &sessionFolder, const ShotRef &shot, TruthView view,
                                  const QJsonObject &truth)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.setMarkupTruth(view, truth); });
}

std::optional<QJsonObject> App::markupTruth(const QString &sessionFolder, const ShotRef &shot, TruthView view)
{
    const Shot *s = shotAt(sessionFolder, shot);
    if (!s)
        return std::nullopt;
    return s->markupTruth(view);
}

bool App::setShotIntent(const QString &sessionFolder, const ShotRef &shot, const QString &intent, bool keepEmpty,
                        const SaveLater &later)
{
    Shot *s = shotAt(sessionFolder, shot);
    if (!s)
        return false;
    s->setShotIntent(intent, keepEmpty, later);
    return true;
}

bool App::correctLabel(const QString &sessionFolder, const ShotRef &shot, const QVector<LabelCorrection> &corrections,
                       const LabelCorrectionNote &note, bool keepEmpty, const SaveLater &later)
{
    Shot *s = shotAt(sessionFolder, shot);
    if (!s)
        return false;
    s->correctLabel(corrections, note, keepEmpty, later);
    return true;
}

ForwardResult App::flagForTuning(const QString &sessionFolder, const ShotRef &shot, const TuningFlagNote &note)
{
    Session *s = sessionAt(sessionFolder);
    if (!s || !s->athlete() || !shotAt(sessionFolder, shot))
        return {};
    return { true, s->athlete()->flagForTuning(shot, note) };
}

ForwardResult App::setSessionIntent(const QString &sessionFolder, const SessionIntentEdit &edit,
                                    const SessionInput &held)
{
    Session *s = sessionAt(sessionFolder);
    if (!s)
        return {};
    return { true, s->setSessionIntent(edit, held) };
}

ForwardResult App::setIntentRun(const QString &sessionFolder, const QVector<IntentRun> &runs, const SessionInput &held)
{
    Session *s = sessionAt(sessionFolder);
    if (!s)
        return {};
    return { true, s->setIntentRun(runs, held) };
}

// ── The rows and the readers (refactor step 3.4b-ii) ─────────────────────────────────────────────────────────

std::optional<ShotSummary> App::shotSummary(const QString &sessionFolder, const ShotRef &shot, SummaryRead how)
{
    Shot *s = shotAt(sessionFolder, shot);
    if (!s)
        return std::nullopt;
    switch (how) {
    case SummaryRead::KeptOnly:   return s->summaryKept() ? s->summary() : ShotSummary{};
    case SummaryRead::Kept:       return s->summary();
    case SummaryRead::Again:      return s->rereadSummary(/*parseIfUnindexed=*/true);
    case SummaryRead::AgainCheap: return s->rereadSummary(/*parseIfUnindexed=*/false);
    }
    return std::nullopt;
}

std::optional<QVector<HeldShot>> App::sessionShots(const QString &sessionFolder)
{
    Session *session = sessionAt(sessionFolder);
    if (!session)
        return std::nullopt;
    QVector<HeldShot> out;
    for (Shot *s : session->shots()) {   // by swing number
        const ShotSummary &sum = s->rereadSummary();
        if (sum.ok)
            out.append(HeldShot{ s->ref(), s->folder(), sum });
    }
    return out;
}

ForwardResult App::trashShot(const QString &sessionFolder, const ShotRef &shot, QString *where)
{
    Session *s = sessionAt(sessionFolder);
    if (!s || !shotAt(sessionFolder, shot))
        return {};
    return { true, s->trashShot(shot, where) };
}

std::optional<RecordingSource> App::recordingSourceOf(const QString &sessionFolder, const ShotRef &shot)
{
    Shot *s = shotAt(sessionFolder, shot);
    if (!s)
        return std::nullopt;
    return s->recordingSource();
}

ShotRef App::shotOfFolder(const QString &swingFolder)
{
    Session *s = sessionAt(sessionFolderOf(swingFolder));
    Shot    *shot = s ? s->shotAtFolder(swingFolder) : nullptr;
    return shot ? shot->ref() : ShotRef();
}

std::optional<bool> App::isDeviceOnly(const QString &sessionFolder, const ShotRef &shot)
{
    Shot *s = shotAt(sessionFolder, shot);
    if (!s)
        return std::nullopt;
    return s->documentIsDeviceOnly();
}

ForwardResult App::applyAnalysis(const QString &sessionFolder, const ShotRef &shot, const AnalysisOutcome &outcome,
                                 const PersistOptions &options)
{
    return forward(shotAt(sessionFolder, shot), [&](Shot &s) { return s.applyAnalysis(outcome, options); });
}

} // namespace pinpoint
