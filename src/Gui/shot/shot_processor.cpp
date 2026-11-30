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

#include "shot_processor.h"

#include "app_settings.h"
#include "camera_instance.h"
#include "capture_context.h"   // the live facts → the Recording, and its first document (step 1.5)
#include "../../DomainModel/rig_commands.h"   // RigLearningCommands: the Rig's learnClubLength (C-7)
#include "../../Vocabulary/Rig/rig_state.h"   // rig::RigParts
#include "camera_manager.h"
#include "device_enumerator.h"
#include "composite_payload_source.h"
#include "deferred_stitch.h"
#include "event_buffer.h"
#include "hm_instance.h"
#include "ram_payload_source.h"
#include "imu_instance.h"
#include "imu_manager.h"
#include "shot_list_model.h"
#include "shot_outcome.h"
#include "shot_source_map.h"   // the post-roll per source and the two deadlines (#394, step 81)
#include "../Club/club_length_fusion.h"
#include "../IMU/imu_vision_fuser.h"
#include "../Timeline/phase_segmenter.h"
#include "../../Vocabulary/Analysis/swing_analysis.h"
#include "../Analysis/analysis_job_builder.h"   // the ONE job builder
#include "../Core/pp_debug.h"
#include "../Core/pp_os_metrics.h"
#include "../Core/post_shot_trace.h"     // [PostShot]: the GUI thread's steps after a shot lands (3.7-S)
#include "../DomainModel/athlete.h"            // the current Athlete, whose sessions capture writes into
#include "../DomainModel/session.h"                // the Session capture writes into (step 3.4a-ii)
#include "../DomainModel/shot.h"                   // the Shot writes its own first document and media (#379 step 15)
#include "../DomainModel/session_diagnostics.h"  // D7's carry: the owner's last diagnosis input (refactor 4-d)
#include "../App/session_focus.h"                // the declared focus at a start, and D7's carry (refactor 4-d)
#include "../../Vocabulary/Recording/recording.h"               // recording::ShotKind (Session::addShot)
#include "pp_version.h"

#include <QSysInfo>

#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTime>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>
#include <QThreadPool>
#include <algorithm>
#include <atomic>
#include <memory>
#include <cmath>
#include <variant>

namespace rec = pinpoint::recording;   // the one perspective type (perspective.h, through camera_instance.h)

namespace {

// The post-roll per source (postRollMsFor) and the two deadlines (historyDeadlineUsFor, gatherDeadlineUsFor) are in
// shot_source_map.h, where shot_source_map_test pins them (#394, step 81).

// ── The impact camera's keep band (impact_camera_design.md §10.2) ───────────
//
// The club crosses a 640 mm field in ~18 ms and the ball is gone in ~10 ms, so
// the frames that contain either sit within ~40 ms before and ~30 ms after
// impact. The band is wider than that for the anchor, not the physics: the
// arbiter's impactUs runs a uniform 13–22 ms EARLY against video truth
// (impact_geom.h), and on 3 of 14 truth swings the nearest-frame mapping was
// >230 ms late. 200 ms before / 100 ms after is ~180 frames at 591 fps — a
// 6 s clip in the 30 fps container instead of 79 s. If the band catches no
// frame at all (a gross anchor miss, or the lane simply not covering impact),
// it widens to ±500 ms; if THAT is empty the export keeps the whole lane and
// says so, rather than silently shipping a clip with no impact in it.
constexpr int64_t kImpactKeepBeforeUs   = 200'000;
constexpr int64_t kImpactKeepAfterUs    = 100'000;
constexpr int64_t kImpactKeepFallbackUs = 500'000;
// The clip's own encoder quality (x264 CRF; lower is better, 0 lossless):
// the library's "medium" 23 turned the 2026-09-15 clips, dark at 70 µs, into
// 16-px macroblocks at ~137 kbps. 12 is visually lossless and the clip is
// ~180 frames of 640×240, so it costs a few MB. A lossless library setting
// stays lossless (min).
constexpr int     kImpactClipCrf        = 12;

// The deferred gather's poll (the two deadlines it polls against are in shot_source_map.h).
constexpr int    kGatherPollMs      = 50;

// The subset of a snapshot belonging to one source, ascending — the live half
// of a stitch. Cheap: this runs once per deferred lane per shot.
std::vector<pinpoint::IndexEntry> entriesForIn(
    const std::vector<pinpoint::IndexEntry> &all, pinpoint::SourceId id)
{
    std::vector<pinpoint::IndexEntry> out;
    for (const pinpoint::IndexEntry &e : all)
        if (e.source_id == id) out.push_back(e);
    return out;
}

// The entire trailing ring — every source's window_duration. Trimmed 5 s → 4 s
// (2026-07-19): the window is anchored at the pause instant, so it only reaches
// back from impact — post-impact room (~1.5 s: hold + back-date + post-roll) is
// unaffected and shrinking only trims pre-impact reach. The analyzer never reads
// further back than impact − 1.75 s (onset clamp bsMaxBeforeImpactUs = 1.6 s +
// 150 ms fill pad, shaft_track_assembly.h), so the floor is set by that clamp,
// not by tempo. 4 s leaves ~2.45 s pre-impact — ~0.7 s of margin over the floor —
// while cutting a fifth off the frozen window: ~190 MB of raw frame copy per
// camera at export and 20 % of the x264 encode. The per-source ring retention
// (SourceDescriptor::window_duration, still 5 s) is deliberately left larger so
// the captured window keeps drain/post-roll headroom inside the ring.
constexpr std::chrono::milliseconds kWindowDuration{4000};

// IMU roles come from ImuManager's role resolver (roleForDevice / instanceForRole) and
// are converted with segmentRoleForPlacementRole (segment_role.h). segmentRoleForSlot
// is deliberately NOT used here any more — it survives only for reading old swings.

// The session type's name for the session file and its folder's label: sessionTypeName(), beside
// the session lifecycle below (the label is SessionStore::folderTypeLabel's, step 2.2).

} // namespace

ShotProcessor::ShotProcessor(pinpoint::EventBuffer *buffer,
                             CameraManager         *cameraManager,
                             ImuManager            *imuManager,
                             AppSettings           *appSettings,
                             AthleteController     *athleteController,
                             SessionController     *sessionController,
                             ShotListModel         *shotModel,
                             QObject               *parent)
    : QObject(parent)
    , m_buffer(buffer)
    , m_cameraManager(cameraManager)
    , m_imuManager(imuManager)
    , m_appSettings(appSettings)
    , m_athlete(athleteController)
    , m_session(sessionController)
    , m_shotModel(shotModel)
{
    m_postRollTimer.setSingleShot(true);
    connect(&m_postRollTimer, &QTimer::timeout, this, &ShotProcessor::onPostRollExpired);
    // Repeating, not single-shot: the gather polls until every deferred source
    // has reported or the deadline passes.
    m_gatherTimer.setSingleShot(false);
    connect(&m_gatherTimer, &QTimer::timeout, this, &ShotProcessor::onGatherPoll);

    // Worker completion is delivered on this (UI) thread, strictly after the
    // worker lambda has returned — the join in maybeJoin()/finishShot() relies
    // on that ordering to destroy the SwingWindow safely. (The first write's two halves are the Shot's, and it
    // delivers them on this thread the same way: #379 step 15.)
    connect(&m_analysisWatcher, &QFutureWatcher<ShotAnalysisResult>::finished,
            this, &ShotProcessor::onAnalysisFinished);
    connect(&m_segmentationWatcher,
            &QFutureWatcher<pinpoint::analysis::Segmentation>::finished,
            this, &ShotProcessor::onSegmentationFinished);
    connect(&m_projectionWatcher, &QFutureWatcher<SwingDocWriteResult>::finished,
            this, &ShotProcessor::onProjectionFinished);

    // The UI-thread stall watchdog — see m_uiStallTimer. 50 ms ticks; anything later than 250 ms is a
    // stall the user can see (the video stops), so it is logged with how long the thread was gone.
    // Runs for the whole session, not just around a shot: the point is to catch it wherever it happens.
    m_uiStallClock.start();
    m_uiStallLastTickMs = m_uiStallClock.elapsed();
    m_uiStallTimer.setSingleShot(false);
    m_uiStallTimer.setInterval(50);
    connect(&m_uiStallTimer, &QTimer::timeout, this, [this]() {
        const qint64 now  = m_uiStallClock.elapsed();
        const qint64 gap  = now - m_uiStallLastTickMs;
        m_uiStallLastTickMs = now;
        if (gap >= 250)
            ppWarn() << "[UiStall] the GUI thread was blocked for" << gap
                     << "ms — state" << stateName();
    });
    m_uiStallTimer.start();
}

ShotProcessor::~ShotProcessor()
{
    // main.cpp declares the processor after CameraManager, so this runs first
    // in the stack unwind: join the workers and destroy the window before
    // ~CameraManager deregisters sources and ~EventBuffer frees ring memory.
    finishNowBlocking();
    if (m_cameraManager)
        m_cameraManager->setShotProcessor(nullptr);
    if (m_imuManager)
        m_imuManager->setShotProcessor(nullptr);
}

QString ShotProcessor::stateName() const
{
    switch (m_state) {
    case State::Idle:       return QStringLiteral("idle");
    case State::PostRoll:   return QStringLiteral("postroll");
    case State::Gathering:  return QStringLiteral("gathering");
    case State::Processing: return QStringLiteral("processing");
    case State::Replaying:  return QStringLiteral("replaying");
    }
    return QStringLiteral("unknown");
}

void ShotProcessor::setState(State s)
{
    if (m_state == s)
        return;
    const bool busyBefore   = busy();
    const bool replayBefore = isReplaying();
    const bool heldBefore   = holdsDeviceChanges();
    m_state = s;
    // The window is built (or the shot ended before it was): the device changes held until now run, in order, queued so
    // they never run inside the processor's own transition (#396 step 91).
    if (heldBefore && !holdsDeviceChanges() && !m_heldDeviceChanges.empty())
        QMetaObject::invokeMethod(this, [this] {
            std::vector<std::function<void()>> held;
            held.swap(m_heldDeviceChanges);
            for (std::function<void()> &change : held)
                change();   // one that finds a new shot in its post-roll is held again, behind it
        }, Qt::QueuedConnection);
    emit stateChanged();
    if (busyBefore != busy())
        emit busyChanged();
    if (replayBefore != isReplaying())
        emit isReplayingChanged();
}

void ShotProcessor::setAnalysisProgress(double p)
{
    // Monotonic except for the explicit per-shot reset to 0: queued worker
    // updates can land after the completion 1.0 and must not drag the bar back.
    if (p == m_analysisProgress || (p < m_analysisProgress && p != 0.0))
        return;
    m_analysisProgress = p;
    emit analysisProgressChanged();
}

// ---------------------------------------------------------------------------
// Trigger → post-roll
// ---------------------------------------------------------------------------

void ShotProcessor::onShotDetected(ShotController::Source source,
                                   qint64 timestampUs, int sessionType)
{
    // ShotController's busy gate refuses triggers while we are non-Idle; this
    // guard is the belt-and-braces backstop.
    if (m_state != State::Idle) {
        ppWarn() << "[ShotProcessor] shot ignored — already processing (state"
                 << stateName() << ")";
        return;
    }
    if (!m_buffer || !m_buffer->isCapturing()) {
        ppWarn() << "[ShotProcessor] shot ignored — buffer not capturing";
        return;
    }

    m_shotSource     = source;
    m_impactUs       = timestampUs;
    m_sessionType    = sessionType;
    m_timestampLabel = QTime::currentTime().toString(QStringLiteral("hh:mm:ss"));

    // ⚠ RESERVE AT DETECTION, COLLECT AT THE GATHER (history.h C1). Retrieval
    // cannot begin until the window's last sample exists, and it then costs
    // about as long as the window spans — so telling the deferred sources NOW
    // what range we are going to want lets that cost hide inside the post-roll
    // instead of being added after it. Reserving does not block and issues no
    // radio traffic. A refusal is recorded by the source and changes nothing
    // here: a shot with no deferred data is the ordinary path, not an error.
    m_historyDeadlineUs = pinpoint::historyDeadlineUsFor(timestampUs);   // the gather's deadline is taken from it
    for (pinpoint::DeferredSource *hm : deferredSources())
        hm->reserveHistory(timestampUs, m_historyDeadlineUs);

    setAnalysisProgress(0.0);   // the ANALYSING bar starts empty for each shot
    setState(State::PostRoll);
    m_postRollTimer.start(pinpoint::postRollMsFor(source));
    // The pause as planned, from timestamps: the window is anchored here, however late the timer runs (beginGather).
    m_plannedPauseUs = pinpoint::EventBuffer::nowMicros() + qint64(pinpoint::postRollMsFor(source)) * 1000;
    bindShotSession();
}

// ⚠ THE SHOT'S SESSION AND ITS TRIGGER'S FACTS ARE BOUND AT ITS TRIGGER; ITS ALLOCATION IS MADE AFTER THE PAUSE (#425;
// #396 step 90; #188). Bound now: the session it was hit in — the one open, or the one captureSession() starts for it
// (on demand, or a session whose folder could not be made at Start; that start is a write, here, accepted) — with a use
// held on it, and what the shot carries from its trigger (the declared club, the session's type, the rig). Whatever
// happens to the open session afterwards (End, D7's library change, an on-demand session's key moving on), this shot is
// allocated in, and lands in, this session — with one accepted exception: a session that holds no swing yet and is
// ended in this shot's post-roll is discarded as empty (DEC-93), and the shot with it. The app's End drops a shot in
// its post-roll first (AppState::endSession), so only D7 reaches it: the library re-pointed in the post-roll of a
// session's first shot (accepted by the owner, #425). The allocation itself (Session::addShot: the folder, the
// high-water, under the session's lock; DEC-142) is a write that can take tens of ms on a share and up to the lock's
// 5 s wait, and the post-roll timer that pauses the buffer runs on this thread, so it is made after the pause
// (allocateShot, from beginGather): a slow allocation can no longer make the pause late and lose the start of a
// lane's window.
void ShotProcessor::bindShotSession()
{
    letGoOfShotSession();   // belt and braces: the last shot let go when it settled
    clearAllocation();
    // ⚠ CLEARED AT THE TRIGGER, NOT AT THE ALLOCATION: until the pause this shot has no ShotRef, and the last shot's must
    // not stand in for it (a late document of the last shot would otherwise count as this one's: onShotAnnounced).
    m_shot  = {};
    m_shotSession = nullptr;
    m_allocResult = {};
    m_shotDocumentLanded = false;
    m_shotAnnounced      = false;
    m_shotSessionId = captureSession();
    m_shotSession = m_openSessionObject;
    // ⚠ HELD WHILE THE SHOT IS IN FLIGHT: an End (or D7) may end this session before the shot is saved, and an ended
    // session no one uses may be released (a catch-up sweep's Athlete::releaseSession), which would delete the Session
    // the shot is written into. The use is dropped when the shot settles (finishShot) or is dropped.
    if (m_shotSession) {
        m_shotSession->addUse();
        m_shotSessionHeld = true;
    }
    // What the shot carries from its trigger (#396 step 92), read now and handed to the allocation after the pause: the
    // declared club and the session's type, so a late launch-monitor reading writes them, not whatever the app holds by
    // then — nor whatever it holds at the pause.
    m_triggerFacts = pinpoint::capture::triggerFactsOf(m_session, m_sessionType, rigNow());
}

// The allocation, after the pause (beginGather; #425): in the session bound at the trigger, with its facts. A shot
// dropped before anything of it is written gives the allocation back (withdrawDroppedShot); one dropped before this
// has nothing to give back. An allocation that fails is reported where it always was, when the save starts.
void ShotProcessor::allocateShot()
{
    pinpoint::SwingAllocation alloc;
    if (m_shotSession && !m_shotSessionId.isNull())
        m_shotSession->addShot(pinpoint::recording::ShotKind::Captured, &alloc, m_triggerFacts);
    else
        alloc.result = { pinpoint::WriteResult::Status::Failed,
                         m_shotSessionId.isNull() ? QStringLiteral("no session could be started")
                         : m_shotSessionHeld      ? QStringLiteral("the shot's session is gone")
                                                  : QStringLiteral("no session to record it in") };
    if (!alloc.ok())
        ppWarn() << "[ShotProcessor] the shot has no swing folder:" << alloc.result.error;
    m_shot        = alloc.ok() ? alloc.shot : pinpoint::ShotRef();
    m_allocResult = alloc.result;
    if (alloc.ok()) {
        m_allocFolder        = alloc.swingFolder;
        m_allocName          = alloc.swingName;
        m_allocSessionFolder = alloc.sessionFolderName;
    }
}

// A shot dropped before its document (End anyway, Close anyway, a quit, a teardown, a buffer gone at the pause): its
// allocation given back, so the drop leaves nothing of the shot. A shot dropped before its allocation (in its post-roll,
// or at the pause before it) has none to give back.
// The session store removes the folder only while it is empty, so a folder the export already wrote into keeps its
// media (no document: as before). The number stays issued (DEC-91).
void ShotProcessor::letGoOfShotSession()
{
    if (m_shotSessionHeld && m_shotSession)
        m_shotSession->dropUse();
    m_shotSessionHeld = false;
}

void ShotProcessor::withdrawDroppedShot()
{
    if (!m_shotDocumentLanded)
        emit shotDropped();   // the launch monitor lets go of its reading: the shot is never saved (#396 step 92)
    if (!allocated() || m_shotDocumentLanded) {
        clearAllocation();
        return;
    }
    const pinpoint::ShotRef shot = m_shot;
    clearAllocation();
    if (!m_shotSession) {
        ppWarn() << "[ShotProcessor] a dropped shot's session is gone; its folder is left as it is:" << shot.toString();
        return;
    }
    const pinpoint::WriteResult r = m_shotSession->withdrawShot(shot);
    if (r.ok())
        ppInfo() << "[ShotProcessor] the dropped shot's allocation is withdrawn:" << shot.toString();
    else
        ppWarn() << "[ShotProcessor] the dropped shot's folder is kept:" << shot.toString() << "-" << r.error;
}

void ShotProcessor::onPostRollExpired()
{
    if (m_state != State::PostRoll)
        return;   // finishNowBlocking() raced the timer
    beginGather();
}

// ---------------------------------------------------------------------------
// Window capture → concurrent analysis + export
// ---------------------------------------------------------------------------

QVector<pinpoint::DeferredSource *> ShotProcessor::deferredSources() const
{
    return m_deferredSources ? m_deferredSources() : QVector<pinpoint::DeferredSource *>{};
}

void ShotProcessor::beginGather()
{
    // The user may have pressed Stop during the post-roll: the rings froze at
    // the pause instant, truncating the follow-through there — still a valid
    // shot, so proceed from Paused. Only buffer teardown aborts. The capture
    // check then sees a clip ending before the window does (earlyEnd) and the
    // shot carries a warning, but it is still assessed; only a clip with no
    // frame before impact is withheld (capture_integrity_check.h).
    m_cameraManager->pauseBuffer();
    if (!m_buffer || m_buffer->state() != pinpoint::BufferState::Paused) {
        ppWarn() << "[ShotProcessor] shot aborted — buffer unavailable at post-roll expiry";
        abortToIdle();
        return;
    }

    Q_ASSERT(!m_swingWindow);   // state machine forbids a second shot while busy

    // ⚠ THE WINDOW BOUNDS ARE FROZEN HERE, AT THE PLANNED PAUSE (#396 step 90): the trigger + the post-roll, from
    // timestamps (onShotDetected), or the pause itself if the timer fired early (nothing after it was recorded). Not
    // the moment this handler runs: a GUI-thread stall in the post-roll (anything else holding this thread; the shot's
    // own allocation waits until after the pause: #425) would otherwise slide the window later by the stall and cut the
    // swing's start off. And never a post-gather `now`: kWindowDuration is a TRAILING span, so that would slide the
    // window several seconds past the swing and the snapshot would come back empty — with nothing reporting an error.
    m_historyProvenance.clear();   // per shot — never inherited from the last one
    m_stitchCounts.clear();

    const int64_t   pausedUs  = pinpoint::EventBuffer::nowMicros();
    const QDateTime pausedUtc = QDateTime::currentDateTimeUtc();   // the same instant, read back to back
    m_windowEndUs   = m_plannedPauseUs > 0 ? std::min<int64_t>(pausedUs, m_plannedPauseUs) : pausedUs;
    const int64_t lateUs = pausedUs - m_windowEndUs;
    // The window's end on the wall clock, the pause's less the same lateness. This — not the moment the save starts,
    // which is after analysis and the pose pass, 2-37 s later — is when "wallclock ≈ endTimestampUs()" is true, and it
    // is what clock.wallclock is computed from (buildSwingExportJob). Anchoring at save time put every swing's absolute
    // time seconds late (docs/design/foresight_premier_connector.md §2.6.6).
    m_windowEndUtc  = pausedUtc.addMSecs(-(lateUs / 1000));
    m_windowStartUs = m_windowEndUs - kWindowDuration.count() * 1000LL;
    if (lateUs >= 100'000) {
        // ⚠ THE BUFFER MAY NO LONGER REACH THE WINDOW'S START. Each source's ring keeps at least about 5 s
        // (SourceDescriptor::window_duration, rounded up to a power of two of slots), but the shared timeline index
        // (8192 entries for every source) reaches 5 s only below about 1,600 events a second, so on a full rig a pause
        // well under 1 s late can lose the window's head. A lapped slot is never read (it reads as missing). The capture
        // check reports a CAMERA lane's late start with the shot's capture warning (and withholds a clip with no frame
        // before impact); a sensor lane's is in this log line only.
        ppWarn() << "[ShotProcessor] the pause ran" << lateUs / 1000
                 << "ms late (the GUI thread was held in the post-roll); the window is kept at the planned pause."
                 << "If the buffer no longer reaches its start, a camera's late start is in the shot's capture warning;"
                 << "a sensor's is not";
    }

    // ⚠ AND THE RESUME GUARD GOES UP HERE, for the same instant's reason (§3.5):
    // `resume_clear_rings` is true, so a resume arriving between the freeze and
    // the window's construction would clear the very rings we are about to
    // snapshot. CameraManager::resumeBuffer() is the hard backstop and it reads
    // exactly this flag, so raising it now is what makes the backstop cover the
    // whole gather.
    m_ringSource = m_buffer->makeRingPayloadSource();

    // ⚠ THE SHOT'S ALLOCATION, NOW (#425): after the pause and the window's bounds, before anything that needs the shot
    // (the window's construction, the save's job, the Shot's writes). It is a write on this thread that can wait up to
    // the session lock's 5 s; here it can only delay what follows the freeze, never the freeze itself.
    allocateShot();

    int pending = 0;
    for (pinpoint::DeferredSource *hm : deferredSources())
        if (hm->historyPending()) ++pending;

    if (pending == 0) {
        // Nothing deferred — no HackMotion, no reservation, or it refused at the
        // call site. Construct immediately, exactly as this pipeline did before
        // deferred sources existed. ⚠ This is the ORDINARY path, not an error
        // path, and it must stay byte-identical to the undeferred behaviour.
        finishGatherAndLaunch();
        return;
    }

    ppInfo() << "[ShotProcessor] gathering —" << pending << "deferred source(s)";
    setState(State::Gathering);
    // ⚠ FROM THE RESERVATION'S DEADLINE, NOT FROM THE PAUSE (#423): past the library's for every source, on its clock.
    m_gatherDeadlineUs = pinpoint::gatherDeadlineUsFor(m_historyDeadlineUs);
    m_gatherTimer.start(kGatherPollMs);
}

void ShotProcessor::onGatherPoll()
{
    if (m_state != State::Gathering)
        return;   // finishNowBlocking() raced the timer

    int stillPending = 0;
    for (pinpoint::DeferredSource *hm : deferredSources())
        if (hm->historyPending()) ++stillPending;

    const bool timedOut = pinpoint::EventBuffer::nowMicros() >= m_gatherDeadlineUs;
    if (stillPending > 0 && !timedOut)
        return;

    if (timedOut && stillPending > 0) {
        // ⚠ Not an error, and NOT a cancel. The library's own deadline sits
        // inside ours, so a request still outstanding here has already
        // materialised its block with whatever arrived; we simply stop waiting.
        ppWarn() << "[ShotProcessor] gather deadline reached with"
                 << stillPending << "deferred source(s) outstanding";
    }

    m_gatherTimer.stop();
    finishGatherAndLaunch();
}

void ShotProcessor::finishGatherAndLaunch()
{
    m_gatherTimer.stop();

    // Compose the window's backing: the frozen ring for everything, overridden
    // by an in-RAM stitched lane for any source whose high-rate samples only
    // arrived after the freeze (design §3.2). With nothing deferred the
    // composite is a single catch-all route and the window is what it always was.
    auto entries   = m_buffer->snapshot(m_windowStartUs, m_windowEndUs);
    auto composite = std::make_unique<pinpoint::CompositePayloadSource>();
    auto ram       = std::make_unique<pinpoint::RamPayloadSource>();
    std::vector<pinpoint::SourceId> deferredIds;

    for (pinpoint::DeferredSource *hm : deferredSources()) {
        HmInstance::HistoryResult hist = hm->takeHistoryResult();
        if (!hist.valid)
            continue;      // no block, or nothing usable in it — live lane stands

        for (int u = 0; u < 2; ++u) {   // lane 0 the lower arm, 1 the palm
            const pinpoint::SourceId sid = hm->deferredLane(u);
            if (sid == pinpoint::kInvalidSourceId)
                continue;

            pinpoint::DeferredStitchInput in;
            in.liveEntries     = entriesForIn(entries, sid);
            in.liveSample      = [this, sid](const pinpoint::IndexEntry &e)
                                     -> const pinpoint::ImuSample * {
                const auto h = m_ringSource->payloadOf(sid, e.source_sequence);
                if (!h.data || h.bytes != sizeof(pinpoint::ImuSample))
                    return nullptr;
                return reinterpret_cast<const pinpoint::ImuSample *>(h.data);
            };
            // ⚠ ELEMENT-WISE, NOT ASSIGNMENT, AND THE PLAIN `=` COMPILES ON TWO
            // OF THE THREE PLATFORMS. The Buffer layer is deliberately Qt-free
            // and spells these int64_t; HistoryResult is Qt-side and spells them
            // qint64. Identical width and representation everywhere, but on LP64
            // Linux int64_t is `long` and qint64 is `long long` — distinct types,
            // so the vectors do not convert. macOS and MSVC make both `long long`
            // and never see it. Do not "simplify" this back to `=`.
            in.deferredTUs.assign(hist.tUs.begin(), hist.tUs.end());
            in.deferredSamples = (u == 0) ? hist.lowerArm : hist.palm;
            in.delivered.assign(hist.delivered.begin(), hist.delivered.end());

            const pinpoint::DeferredStitchResult st =
                pinpoint::stitchDeferredLane(in);
            if (st.samples.empty())
                continue;

            // The stitched lane is served WHOLLY from RAM: one id cannot split
            // its sequence space across two backings, so its ring entries are
            // replaced rather than added to.
            entries.erase(std::remove_if(entries.begin(), entries.end(),
                              [sid](const pinpoint::IndexEntry &e) {
                                  return e.source_id == sid;
                              }),
                          entries.end());
            for (size_t i = 0; i < st.tUs.size(); ++i)
                entries.push_back(pinpoint::IndexEntry{
                    st.tUs[i], sid, uint64_t(i), 0, 0 });

            ram->addImu(sid, m_ringSource->formatOf(sid), st.samples);
            deferredIds.push_back(sid);

            m_stitchCounts.insert(sid, { st.usedLive, st.usedDeferred });

            ppInfo() << "[ShotProcessor] stitched lane" << sid
                     << "— live" << st.usedLive
                     << "deferred" << st.usedDeferred
                     << "dropped" << st.droppedNonMonotonic;
        }
        m_historyProvenance.insert(hm->deviceId(), hist);
    }

    std::stable_sort(entries.begin(), entries.end(),
                     [](const pinpoint::IndexEntry &a, const pinpoint::IndexEntry &b) {
                         return a.timestamp_us < b.timestamp_us;
                     });

    if (!deferredIds.empty())
        composite->add(std::move(ram), deferredIds);   // claimed first
    composite->add(std::move(m_ringSource), {});       // catch-all: the ring

    m_swingWindow.emplace(std::move(composite), std::move(entries),
                          m_windowStartUs, m_windowEndUs);

    // One replay track per live camera with captured frames.
    m_replayTracks.clear();
    const std::vector<CameraInstance *> instances = m_cameraManager->liveCameraInstances();
    for (CameraInstance *ctrl : instances) {
        const pinpoint::SourceId sid = ctrl->sourceId();
        if (sid == pinpoint::kInvalidSourceId) continue;
        auto entries = m_swingWindow->entriesFor(sid);
        if (entries.empty()) continue;
        ReplayTrack track;
        track.ctrl     = ctrl;
        track.sourceId = sid;
        track.entries  = std::move(entries);
        track.loop     = (ctrl->perspective() == int(rec::Perspective::Impact));
        // Freeze the ball-detector accumulator NOW (design §9): both job builders
        // run 12–37 s later (from onAnalysisFinished), by when the live deque has
        // scrolled to post-shot junk and a phantom re-launch may have overwritten
        // the launch. At this instant the 6 s accumulator still fully covers the
        // 4 s window. Absolute buffer-clock tUs kept (the analyzer consumes the
        // window's native domain; the exporter rebases).
        const auto &ballAccum = ctrl->ballSamples();
        track.ball.samples.reserve(ballAccum.size());
        for (const auto &s : ballAccum)
            track.ball.samples.push_back({s.tUs, s.found, s.x, s.y, s.r, s.conf});
        // CameraInstance's stored launch is never reset between shots, so when
        // the detector misses THIS shot's launch the stored one belongs to a
        // previous swing (observed: Wrist_02 sw4/5 exported sw3's launch).
        // Accept it only when it falls inside this window.
        qint64 lTUs = -1; double lx = 0.0, ly = 0.0;
        if (ctrl->ballLaunchInfo(lTUs, lx, ly)
            && lTUs >= m_swingWindow->startTimestampUs()
            && lTUs <= m_swingWindow->endTimestampUs()) {
            track.ball.hasLaunch = true;
            track.ball.launchTUs = lTUs;
            track.ball.launchX   = lx;
            track.ball.launchY   = ly;
        }
        m_replayTracks.push_back(std::move(track));
    }

    m_exportOutcome   = Outcome::Pending;
    m_media           = {};
    m_analysisOutcome = Outcome::Pending;
    m_analysisResult  = {};
    m_integrity.reset();
    m_segmentation    = {};
    m_swingDir.clear();   // the shot's allocation (m_shot, m_allocFolder), made at the pause in m_shotSession: kept
    m_thumbnailPath.clear();
    setState(State::Processing);

    ppInfo() << "[ShotProcessor] window captured —"
             << static_cast<qint64>(m_swingWindow->entries().size()) << "entries,"
             << m_replayTracks.size() << "camera track(s)";

    // ── THE RECORDING, AT THE FREEZE (capture_context.h; refactor step 1.5) ──────────────────────
    // The athlete, the session and the settings are read ONCE, here, into the shot's Recording: the
    // analysis job, the export's athlete and club (12–37 s later), the seeded review club and the
    // integrity verdicts all come from this one value, so what is on disk is what was analysed.
    {
        std::vector<pinpoint::capture::CaptureCamera> cams;
        cams.reserve(m_replayTracks.size());
        for (const ReplayTrack &track : m_replayTracks) {
            pinpoint::capture::CaptureCamera c;
            c.ctrl   = track.ctrl.data();   // alive: device changes are held until the window is built
            c.source = track.sourceId;
            // The accumulator snapshot frozen above (ReplayTrack::ball), on the ring clock.
            for (const BallSnapshot::Sample &b : track.ball.samples)
                c.ball.frames.push_back({ b.tUs, b.found, QPointF(b.x, b.y), b.r, b.conf });
            if (track.ball.hasLaunch) {
                c.ball.launchTUs    = track.ball.launchTUs;
                c.ball.launchCenter = QPointF(track.ball.launchX, track.ball.launchY);
            }
            cams.push_back(std::move(c));
        }
        m_capture = std::make_unique<pinpoint::capture::CaptureSnapshot>(pinpoint::capture::snapshotAtFreeze(
            *m_swingWindow, cams, m_imuManager, m_appSettings, m_rigParts ? &m_rigParts->other : nullptr,
            pinpoint::capture::readCaptureAthlete(m_athlete, m_session),
            m_sessionType, static_cast<int>(m_shotSource), m_impactUs));
        // Per-shot club-length prior stash: null/cold when this shot has no club or no fixed-in-place
        // face-on camera, which onAnalysisFinished() reads as "nothing to persist".
        m_lengthPriorKey   = m_capture->lengthPriorKey;
        m_lengthPriorState = m_capture->lengthPriorState;
    }

    // ⚠ THE SAVE'S JOB, AT THE FREEZE TOO (#396 step 91): every camera's and sensor's facts it records (names, clock
    // provenance, gain, the face-on thumbnail camera, the sensors' aliases, roles and calibration) are read from the
    // devices NOW, while they are the ones that recorded the window. After this nothing in the shot reads a device: a
    // camera or sensor deselected, reconnected or re-roled during the analysis or the save changes nothing in it.
    m_exportJob = buildSwingExportJob();

    // Corpus capture: when saving raw frames with "skip analysis" on, export the
    // frames only — bypass segmentation + analysis and suppress replay (see
    // maybeJoin) — so each shot captures instantly and is re-analysed later. The
    // raw-only swing.json (analysis-skipped) still carries capture.impactUs, so
    // offline re-analysis has its impact reference.
    {
        AppSettings  fallback;
        AppSettings *s = m_appSettings ? m_appSettings : &fallback;
        m_skipAnalysisCapture = s->saveRawFrames() && s->skipAnalysisForRawCapture();
    }
    if (m_skipAnalysisCapture) {
        ppInfo() << "[ShotProcessor] skip-analysis corpus capture — export only";
        m_analysisOutcome = Outcome::Skipped;   // maybeJoin → raw-only swing.json
        startSwingSave();
        // ⚠ AND JOIN IT OURSELVES IF NOTHING ELSE WILL — shot_outcome.h,
        // JoinArrival::LaunchPathDirectly. startSwingSave() returns without
        // starting a worker when there is no swing folder (an unwritable
        // library) or no camera to encode (an IMU-only corpus shot), and
        // maybeJoin() otherwise only ever runs from a worker's completion. This
        // path used to return here and the shot never joined at all: Processing
        // for ever, the trigger never re-armed, the buffer never resumed, and
        // nothing on screen said so. The ordinary path is already covered —
        // onAnalysisFinished() calls maybeJoin() whatever the export did.
        if (!m_swingSaveInFlight)
            maybeJoin();
        return;
    }

    // Segmentation pre-stage (v3 G2): a milliseconds-cheap fuse + inertial
    // ladder over the frozen window, gating both heavy workers — its swing
    // bounds bound the heavy-stage scan windows and the in-window replay. The
    // job is resolved on the UI thread NOW (value types only); failure or
    // no-IMU yields a conf-0 result and everything below degrades to
    // full-window behaviour.
    //
    // ⚠ IT DOES NOT TRIM THE EXPORT, whatever this comment used to claim.
    // SwingExportJob carries no span and SwingVideoWriter reads no bounds: the
    // encode is the whole frozen window, always. Playback trims instead —
    // DiskReplaySource on the persisted Finish event, startReplay() below on
    // the analysed one — which is why a swing.json can hold a 4 s clip and
    // still replay 2.7 s of swing.
    // THE ONE JOB BUILDER, on the Recording and its effective context: the recorded context, whose captured club is the
    // session's (no correction, popover club or device club exists yet, and capture seeds none: refactor 6.2) — exactly
    // what re-analysis reads back, so an uncorrected shot gets the same job either way.
    {
        const pinpoint::analysis::ClubReview review{};
        pinpoint::analysis::RunOptions run;
        run.origin = QStringLiteral("live");
        // Worker → UI progress marshalling: queued invoke with `this` as context (auto-cancelled if
        // the processor dies first), throttled to whole-percent steps. ATOMIC since the analysis can
        // run as a graph (analysis.parallel; analysis_dag.h): two stages may report at once, and a
        // compare-exchange keeps the bar monotonic.
        auto lastPct = std::make_shared<std::atomic<int>>(-1);
        run.progress = [this, lastPct](float p) {
            const int pct = static_cast<int>(p * 100.0f);
            int seen = lastPct->load(std::memory_order_relaxed);
            do {
                if (pct <= seen)
                    return;
            } while (!lastPct->compare_exchange_weak(seen, pct, std::memory_order_relaxed));
            QMetaObject::invokeMethod(this, [this, p] { setAnalysisProgress(p); }, Qt::QueuedConnection);
        };
        m_analysisJob = pinpoint::analysis::buildAnalysisJob(
            m_capture->recording,
            pinpoint::analysis::effectiveContext(m_capture->recording.context, review), run);
    }
    const pinpoint::SwingWindow *win = &*m_swingWindow;
    m_segmentationInFlight = true;
    m_segmentationWatcher.setFuture(QtConcurrent::run(
        [bindings = m_analysisJob.imuBindings, impactUs = m_impactUs, win] {
            try {
                const pinpoint::analysis::FusedStreams streams =
                    pinpoint::analysis::ImuVisionFuser::fuse(
                        *win, bindings,
                        pinpoint::analysis::ImuVisionFuser::gridHzForWindow(*win, bindings));
                return pinpoint::analysis::PhaseSegmenter::segment(streams, impactUs);
            } catch (...) {
                return pinpoint::analysis::Segmentation{};   // conf 0 → full window
            }
        }));
}

void ShotProcessor::onSegmentationFinished()
{
    if (!m_segmentationInFlight)
        return;   // already joined blockingly in finishNowBlocking()
    m_segmentationInFlight = false;
    if (m_state != State::Processing)
        return;   // aborted while the pre-stage ran
    m_segmentation = m_segmentationWatcher.result();

    // Sequence the two heavy workers rather than overlapping them. The ViTPose
    // pose pass dominates wall time and runs far faster with the cores to itself
    // (multi-threaded intra-op); the export's x264 encode threads otherwise
    // starved the pose pass, inflating per-frame inference roughly 5×. The
    // export is launched once analysis completes (onAnalysisFinished). Analysis
    // always launches a worker, so there is no synchronous-skip path to cover
    // with maybeJoin() here. Both workers read the same frozen window — const,
    // zero-copy reads over stable memory (producers stopped while Paused).
    startAnalysis();
}

void ShotProcessor::startAnalysis()
{
    // The analysis service runs the job the one builder made (finishGatherAndLaunch) on this shot's
    // Recording, and reaches its integrity verdicts with the one rule (integrityFor) — the same code
    // re-analysis and SwingLab run. The Recording reads the frozen window (stable optional storage).
    m_analysisInFlight = true;
    m_analysisWatcher.setFuture(QtConcurrent::run(
        [job = m_analysisJob, recording = m_capture->recording, service = m_analysisService] {
            // Name this pooled thread so it shows in the profiler's per-thread
            // CPU table for the duration of the analysis (RAII across all the
            // return paths below).
            pinpoint::osmetrics::ThreadScope _tscope("Analysis.Worker");
            // Exception barrier: anything escaping the worker would be rethrown by QtConcurrent on
            // the GUI thread at result()/waitForFinished() with no handler — std::terminate. The
            // service already degrades a throwing stage to a failed analysis; this covers the rest.
            // The join still adds the shot and resumes the buffer.
            try {
                return service.analyseJob(recording, job);
            } catch (const std::exception &e) {
                pinpoint::analysis::AnalysedRecording r;
                r.analysis.error = QString::fromUtf8(e.what());
                return r;
            } catch (...) {
                pinpoint::analysis::AnalysedRecording r;
                r.analysis.error = QStringLiteral("unknown exception in shot analysis");
                return r;
            }
        }));
}

void ShotProcessor::startSwingSave()
{
    // The allocation never moves a session's folder (step 2.2: SessionRepository fixes it at Start). It was made at
    // the pause (allocateShot, #425) in the session bound at the trigger (bindShotSession): a session that STARTED for
    // it — the first swing of one whose folder could not be made at Start, or a swing outside a session — was announced
    // by captureSession() then, as any Start is, so every panel bound to activeSessionDir is already on it (audit E-01).
    // The job built at the freeze (finishGatherAndLaunch). Even when there is nothing to encode (no cameras, or an
    // encode failure), an analysis-only swing.json is written from it at the join so the shot still survives a restart.
    pinpoint::SwingExportJob job = m_exportJob;
    // A session gone since the freeze (its object deleted) has no folder to write into: not saved, as a failed
    // allocation is not.
    if (!job.swingDir.isEmpty() && !m_shotSession) {
        m_allocResult = { pinpoint::WriteResult::Status::Failed, QStringLiteral("the shot's session is gone") };
        m_shot        = pinpoint::ShotRef();
        clearAllocation();
        job.swingDir.clear();
        ppWarn() << "[SwingExport] no swing folder:" << m_allocResult.error;
    }
    m_swingDir  = job.swingDir;
    m_exportJob = job;

    if (job.swingDir.isEmpty()) {
        ppWarn() << "[SwingExport] could not allocate a swing directory — not saving";
        m_exportOutcome = Outcome::Skipped;
        // A folder another writer holds (a tool, the other machine) says so in the lock's own words
        // (J-22); anything else is the library path, as before.
        if (m_allocResult.status == pinpoint::WriteResult::Status::Locked)
            emit swingSaveBlocked(m_allocResult.error);
        else
            emit swingSaveBlocked(tr("The swing folder could not be created — check the "
                                     "athlete library path in Settings"));
        return;
    }
    if (job.cameras.empty()) {
        ppWarn() << "[SwingExport] no exportable cameras — analysis-only swing";
        m_exportOutcome = Outcome::Skipped;
        return;
    }

    // THE SHOT WRITES ITS MEDIA (#379 step 15; R-REC-1): capture hands it the window and the job built at the freeze,
    // and its video writer writes into the shot's own folder, on the global pool as the export always ran. The
    // optional's storage is stable; the window is destroyed only in finishShot()/finishNowBlocking(), strictly after
    // the Shot's worker has returned (delivered, or waited for).
    pinpoint::Shot *shot = shotInFlight();
    if (!shot) {
        ppWarn() << "[SwingExport] the shot's Shot is gone — not saving";
        m_exportOutcome = Outcome::Failed;
        return;
    }
    pinpoint::CapturedMedia media;
    media.window        = &*m_swingWindow;
    media.job           = std::make_shared<const pinpoint::SwingExportJob>(std::move(job));
    media.windowStartUs = m_swingWindow->startTimestampUs();
    media.windowEndUs   = m_swingWindow->endTimestampUs();
    m_swingSaveInFlight = true;
    ppInfo() << "[SwingExport] saving swing to" << m_swingDir;
    pinpoint::WriteLater<pinpoint::MediaWritten> later;
    later.pool = QThreadPool::globalInstance();
    const QPointer<ShotProcessor> self(this);
    const pinpoint::ShotRef ref = m_shot;
    later.done = [self, ref](const pinpoint::MediaWritten &written) {
        if (self && self->m_shot == ref)
            self->onSwingSaveFinished(written);
    };
    shot->recordMedia(media, later);
    m_captureWait = shot->captureWait();   // waited for by a teardown, whether or not the Shot is still there
}

pinpoint::Shot *ShotProcessor::shotInFlight() const
{
    return (m_shotSession && !m_shot.isNull()) ? m_shotSession->shot(m_shot) : nullptr;
}

pinpoint::rig::RigReference ShotProcessor::rigNow() const
{
    // The whole state as it stands, and its ref: the RigStateId is the state's digest (ID-RIG).
    if (!m_rigParts || m_rigId.isNull())
        return {};
    return pinpoint::rig::RigReference::known(pinpoint::RigRef(m_rigId, pinpoint::rig::rigStateIdOf(m_rigParts->state)),
                                             m_rigParts->state);
}

pinpoint::SwingExportJob ShotProcessor::buildSwingExportJob()
{
    AppSettings  fallback;
    AppSettings *s = m_appSettings ? m_appSettings : &fallback;

    pinpoint::SwingExportJob job;

    // CRF from videoQuality (storage/videoQuality).
    const QString quality = s->videoQuality();
    job.crf = quality == QLatin1String("low")      ? 28
            : quality == QLatin1String("high")     ? 18
            : quality == QLatin1String("lossless") ? 0
                                                   : 23;   // "medium"
    job.codec   = s->videoCodec();
    job.resolutionMode = s->videoResolutionMode();
    job.saveRaw        = s->saveRawFrames();
    // job.poseStreams intentionally left empty: pose production (analyzer / pose
    // buffering) is a separate scope. The exporter serialises whatever is here,
    // so this is forward-compatible — populate it upstream once a producer lands.

    // ⚠ EVERY RECORDING INPUT THIS JOB WRITES COMES FROM THE SNAPSHOT TAKEN AT THE FREEZE — the
    // athlete, the club and its prior, the analysis context, each camera's placement / search box /
    // empty-mat baseline, the pose-quality tier, the host IMU filter, each lane's rate and calibration
    // (capture_context.h, fillExportFromSnapshot below). This runs after the analysis, 12–37 s later:
    // by then the ball detector has re-learned its baseline over the empty mat and a setting may have
    // changed, and the header must record what the analysis consumed (H-02, audit E-01).
    const pinpoint::capture::CaptureSnapshot *snap = m_capture.get();

    // Wallclock anchor: the UTC instant taken when the window end was frozen (beginGather), so
    // wallclock == monotonic endTimestampUs() by construction. NOT currentDateTimeUtc() here:
    // this runs from startSwingSave(), after analysis, and "now" is seconds past the window.
    job.wallclockAnchorUtc = m_windowEndUtc.isValid() ? m_windowEndUtc
                                                      : QDateTime::currentDateTimeUtc();

    // Session context + host provenance for the manifest's "capture" block.
    job.sessionType = m_sessionType;
    job.shotSource  = static_cast<int>(m_shotSource);
    job.swingDetectionSensitivity = s->swingDetectionSensitivity();
    job.motionCaptureQuality      = snap ? snap->recording.capture.motionCaptureQuality : s->motionCaptureQuality();
    job.imuBleLatencyUs      = ImuInstance::kImuBleLatencyUs;
    job.audioDeviceLatencyUs = s->audioDeviceLatencyUs();
    job.micTravelUs          = s->micTravelUs();
    job.host.appVersion = QStringLiteral(PP_APP_VERSION);
    job.host.gitSha     = QStringLiteral(PP_GIT_SHA);
    job.host.hostname   = QSysInfo::machineHostName();
    job.host.platform   = QSysInfo::prettyProductName();
    for (const ReplayTrack &track : m_replayTracks) {
        if (!track.ctrl->poseBackendLabel().isEmpty()) {
            job.host.poseBackend = track.ctrl->poseBackendLabel();
            break;
        }
    }

    // Cameras: every replay track, with its alias resolved and sanitised.
    // Filename = alias (live-updated on the instance), falling back to the
    // device description, then serial.
    QSet<QString> usedNames;
    for (const ReplayTrack &track : m_replayTracks) {
        QString alias = track.ctrl->deviceAlias().trimmed();
        if (alias.isEmpty()) alias = track.ctrl->deviceDescription();
        if (alias.isEmpty()) alias = QStringLiteral("camera-%1")
                                         .arg(track.ctrl->deviceSerialNumber());

        QString base = pinpoint::sanitisedName(alias);
        QString name = base;
        for (int n = 2; usedNames.contains(name); ++n)
            name = base + QStringLiteral("-%1").arg(n);
        usedNames.insert(name);

        pinpoint::SwingExportCamera cam;
        cam.sourceId = track.sourceId;
        cam.alias    = name;
        cam.rigKey   = track.ctrl->deviceKey();   // which rig camera it is, for the rig block (#379 step 15)
        cam.fileName = name + QStringLiteral(".mp4");   // the extension picks FFmpeg's muxer
        // Placement, mirroring, fixed-in-place, search box, baseline: the frozen facts.
        const pinpoint::CaptureCameraFacts *facts =
            snap ? pinpoint::captureCameraFactsFor(snap->cameraFacts, track.sourceId) : nullptr;
        if (facts) {
            pinpoint::applyCaptureCameraFacts(cam, *facts);
        } else {   // no snapshot (cannot happen once a window exists): today's reads
            cam.perspective   = track.ctrl->perspective();
            cam.mirrored      = track.ctrl->isMirrored();
            cam.fixedInPlace  = track.ctrl->isFixedInPlace();   // the Rig's, as the camera manager told the instance
            cam.ballSearchRoi = track.ctrl->roi();
        }
        // Timestamp provenance, for EVERY camera (event_buffer_design.md §9): which clock stamped these
        // frames and how the mapping onto ours was doing. A backend with no mapping leaves both out, and
        // the stream reads as arrival-stamped.
        {
            pinpoint::DeviceClockStats cs;
            if (track.ctrl->clockStats(&cs) && cs.method != pinpoint::ClockMapMethod::None) {
                cam.hasClock = true;
                cam.clock    = cs;
                switch (cs.method) {
                case pinpoint::ClockMapMethod::DevicePts:
                    cam.timestampSource = QStringLiteral("devicePts"); break;
                case pinpoint::ClockMapMethod::HostArrival:
                    cam.timestampSource = QStringLiteral("hostArrival"); break;
                default:
                    cam.timestampSource = QStringLiteral("device"); break;
                }
            }
            // No mapping at all (a PPCP peer's camera maps its own clock elsewhere): the field is left
            // out rather than asserted, and an absent field reads as arrival-stamped.
        }
        // The impact camera's keep band — see kImpactKeepBeforeUs. Absolute
        // buffer-clock, the domain of both m_impactUs and the entries.
        if (cam.perspective == int(rec::Perspective::Impact) && m_impactUs >= 0) {
            auto countIn = [&](int64_t lo, int64_t hi) {
                size_t n = 0;
                for (const auto &e : track.entries)
                    if (e.timestamp_us >= lo && e.timestamp_us <= hi) ++n;
                return n;
            };
            int64_t lo = m_impactUs - kImpactKeepBeforeUs;
            int64_t hi = m_impactUs + kImpactKeepAfterUs;
            if (countIn(lo, hi) == 0) {
                lo = m_impactUs - kImpactKeepFallbackUs;
                hi = m_impactUs + kImpactKeepFallbackUs;
                if (countIn(lo, hi) == 0) {
                    ppWarn() << "[ShotProcessor] impact camera" << name
                             << "has no frame within ±" << kImpactKeepFallbackUs / 1000
                             << "ms of impact — exporting its whole lane";
                    lo = hi = -1;
                } else {
                    ppWarn() << "[ShotProcessor] impact camera" << name
                             << "has no frame in the impact band — widened to ±"
                             << kImpactKeepFallbackUs / 1000 << "ms";
                }
            }
            cam.keepStartUs = lo;
            cam.keepEndUs   = hi;
        }
        // Gain provenance (impact_camera_design.md §10.3): what the camera
        // held if it told us, else what it was asked for. Every camera whose
        // gain was locked — the impact camera always, any other when its role
        // has a lock (flir_image_clarity.md §6.4); auto gain writes nothing.
        if (cam.perspective == int(rec::Perspective::Impact) || track.ctrl->requestedGainDb() >= 0.0) {
            const double heldGain  = track.ctrl->appliedGainDb();
            cam.gainDb     = heldGain >= 0.0 ? heldGain : track.ctrl->requestedGainDb();
            cam.gainSource = (heldGain >= 0.0) ? QStringLiteral("applied")
                                               : QStringLiteral("requested");
        }
        if (cam.perspective == int(rec::Perspective::Impact)) {
            cam.blackLevelLift = CameraInstance::kImpactBlackLevelLiftPct;
            const QVariantMap tuning = s->cameraTuning().value(track.ctrl->cameraKey()).toMap();
            cam.strobe   = tuning.value(QStringLiteral("strobe"), false).toBool();
            cam.viewGain = tuning.value(QStringLiteral("viewGain"),
                                        CameraInstance::kImpactDefaultViewGain).toDouble();
            cam.note     = tuning.value(QStringLiteral("note")).toString().trimmed();
            // Near-lossless for the clip: the library's quality is for a 4 s
            // full-frame swing, and it turned a dark 640×240 strip into 16-px
            // blocks (2026-09-15). ~180 frames — a few MB at most. Lossless
            // (0) stays lossless.
            cam.crf = std::min(job.crf, kImpactClipCrf);
        }
        // The v2 temporal detector carries no calibration profile, so the
        // CamRecord ball-calibration fields keep their defaults (uncalibrated).
        // Recording the v2 auto-detected ball position (locked centre + satFrac)
        // into swing.json is the additive "Provenance v2" follow-up.
        // The hitting area (the re-analysis ball search box) and the learned empty-mat baseline are
        // the FROZEN ones (applyCaptureCameraFacts above): the detector re-learns its baseline over the
        // empty mat after impact, during the analysis, so the camera's cache now is the post-shot one,
        // not the one the live analysis ran on.
        job.cameras.push_back(std::move(cam));

        // v3.4 (design §9.7): this camera's ball stream, window-relative —
        // additive, empty when ball detection never ran on this camera. Read
        // from the snapshot frozen at window capture (ReplayTrack::ball), NOT
        // live controller state: buildSwingExportJob runs 12–37 s after impact,
        // by when the live accumulator had scrolled to post-shot junk and any
        // re-launch had overwritten the launch — the archived stream must cover
        // the swing, not the post-shot accumulation.
        const auto &ballSamples = track.ball.samples;
        if (!ballSamples.empty() && m_swingWindow) {
            const int64_t t0 = m_swingWindow->startTimestampUs();
            pinpoint::SwingBallStream bs;
            bs.alias  = name;
            bs.serial = track.ctrl->deviceSerialNumber();
            bs.tUs.reserve(ballSamples.size());
            bs.data.reserve(ballSamples.size() * 5);
            for (const auto &s : ballSamples) {
                bs.tUs.push_back(s.tUs - t0);
                bs.data.push_back(s.found ? 1.f : 0.f);
                bs.data.push_back(s.x);
                bs.data.push_back(s.y);
                bs.data.push_back(s.r);
                bs.data.push_back(s.conf);
            }
            if (track.ball.hasLaunch) {
                bs.launchTUs = track.ball.launchTUs - t0;
                bs.launchX   = float(track.ball.launchX);
                bs.launchY   = float(track.ball.launchY);
            }
            job.ballStreams.push_back(std::move(bs));
        }
    }

    // Impact thumbnail from the face-on camera, else the exporter falls back
    // to the first exported stream.
    job.thumbnailTimestampUs = m_impactUs;
    // Window-relative impact for swing.json's capture.impactUs — the re-analysis
    // impact reference (survives analysis-skipped corpus captures).
    job.impactUs = (m_impactUs >= 0 && m_swingWindow)
                       ? m_impactUs - m_swingWindow->startTimestampUs()
                       : -1;
    for (const ReplayTrack &track : m_replayTracks) {
        if (track.ctrl->perspective() == int(rec::Perspective::FaceOn)) {
            job.thumbnailSourceId = track.sourceId;
            break;
        }
    }

    // IMU aliases keyed by the same identifier the sources registered with
    // (serial when present, else device id — mirrors ImuInstance). A sensor's alias is the
    // Rig's (C-6b.1), read through the sensor manager, which holds its state.
    const QVariantMap imuFusion    = s->imuFusionMode();
    const QVariantMap imuRates     = s->imuOutputRateHz();
    const QList<Device> imus = DeviceEnumerator::instance()->devices(DeviceType::Imu);
    for (const Device &dev : imus) {
        const QString serial = dev.imuCapabilities.serialNumber.isEmpty()
                                   ? dev.id
                                   : dev.imuCapabilities.serialNumber;
        const QString alias  = m_imuManager ? m_imuManager->aliasOf(dev.description, dev.id).trimmed() : QString();
        if (!alias.isEmpty())
            job.imuAliasBySerial.insert(serial, alias);
        // Its rig placement (#379 step 15): a Witmotion's is its device id (PlacementKey), by the serial its lane
        // registered with; a HackMotion's lanes are each their own (below).
        job.imuPlacementBySerial.insert(
            serial, pinpoint::rig::PlacementKey(pinpoint::rig::DeviceKey::sensor(dev.description, dev.id)).persisted());

        // Per-device config for the stream "device" object. The live
        // instance's rate is authoritative; settings are the fallback when
        // the device disconnected between capture and export.
        pinpoint::SwingImuDeviceInfo info;
        info.outputRateHz      = imuRates.value(dev.id, 200).toInt();
        info.fusionMode        = imuFusion.value(dev.id, s->imuDefaultFusionMode()).toString();
        // The host filter at the freeze (the integrity rule judges the lanes against it).
        info.orientationFilter = snap ? snap->imuOrientationFilter : s->imuOrientationFilter();
        // ⚠ placementSlot IS NO LONGER WRITTEN (design §4.13): placement is role-keyed,
        // and the letter carried nothing the role does not. The field and every reader
        // stay — old swings have it — and the exporter omits the key when it is empty.
        //
        // The anatomical role comes from the same resolver as analysis.bindings, with no
        // sessionType gate, so it is baked into the stream itself — needed by the data
        // viewer, SwingLab and future post-hoc analysis. ⚠ Witmotion only, as before: a
        // wG3's `info` is keyed by the bare device id, which no lane carries (see below),
        // and its unit lanes deliberately get no role here.
        const pinpoint::analysis::SegmentRole role =
            (m_imuManager && dev.imuVendor != ImuVendor::HackMotion)
                ? pinpoint::analysis::segmentRoleForPlacementRole(m_imuManager->roleForDevice(dev.id))
                : pinpoint::analysis::SegmentRole::Unknown;
        info.role     = int(role);
        info.roleName = pinpoint::analysis::segmentRoleName(role);
        if (m_imuManager) {
            const QVariantList insts = m_imuManager->instances();
            for (const QVariant &v : insts) {
                auto *imu = qobject_cast<ImuInstance *>(v.value<QObject *>());
                if (imu && imu->deviceId() == dev.id) {
                    info.outputRateHz = imu->outputRateHz();
                    // A/M calibration snapshot baked into the stream — lets an
                    // analysis-skipped corpus swing be re-analysed (no
                    // analysis.bindings). The frozen binding replaces these below.
                    info.hasCalibration = true;
                    info.alignA         = imu->alignA();
                    info.mountM         = imu->mountM();
                    info.anatCalibrated = imu->anatCalibrated();
                    info.calibrated     = imu->fullyCalibrated();
                    info.mountDeviationDeg    = imu->mountDeviationDeg();
                    info.mountGravityErrorDeg = imu->mountGravityErrorDeg();
                    if (imu->calibratedAtUtc().isValid()) {
                        info.calibratedAtUtc = imu->calibratedAtUtc().toString(Qt::ISODateWithMs);
                        info.calibAgeSec     = imu->calibratedAtUtc()
                                                   .msecsTo(QDateTime::currentDateTimeUtc()) / 1000.0;
                    }
                    info.trunkCalib = imu->trunkCalibProvenance();   // trunk design §6.8
                    // A lane in the window: its rate, calibration and role AS THEY STOOD AT THE
                    // FREEZE (the Recording's binding) — the reads above are only for a device the
                    // window holds no lane of, which no stream carries.
                    if (snap) {
                        for (const pinpoint::analysis::ImuSegmentBinding &bnd : snap->recording.imuBindings)
                            if (bnd.source == imu->sourceId() && !bnd.hackMotion) {
                                pinpoint::applyCaptureImuFacts(info, snap->imuOutputRateHz.value(imu->sourceId(), 0), bnd);
                                break;
                            }
                    }
                    break;
                }
            }

            // A HackMotion wG3 is ONE peripheral that registers TWO EventBuffer
            // sources, "<deviceId>#lowerArm" / "<deviceId>#palm" (hm_instance.h) —
            // neither equals `serial` above (the bare device id), so the alias
            // and `info` this loop iteration built reach no stream at all: a
            // captured wG3's two lanes would export with the raw unit id as
            // their only label and no device object. Insert under each real
            // unit id instead; additive, and unreachable for a Witmotion
            // (qobject_cast below returns null).
            for (const QVariant &v : insts) {
                auto *hm = qobject_cast<HmInstance *>(v.value<QObject *>());
                if (!hm || hm->deviceId() != dev.id)
                    continue;
                const QString baseAlias = alias.isEmpty() ? serial : alias;
                HmUnit *const units[2] = { hm->unitLowerArm(), hm->unitPalm() };
                for (HmUnit *unit : units) {
                    // sourceId() is kInvalidSourceId if this unit's own
                    // registerSource() call failed — BLE registration is
                    // allowed to fail per unit, and a lane with no source
                    // never appears in the export window, so an alias/device
                    // entry for it would just be dead.
                    if (!unit || unit->sourceId() == pinpoint::kInvalidSourceId)
                        continue;
                    const QString unitId = unit->unitId();
                    // The lane's placement is its unit id: "<deviceId>#lowerArm" / "#palm" (PlacementKey's spelling).
                    job.imuPlacementBySerial.insert(unitId, unitId);
                    job.imuAliasBySerial.insert(
                        unitId, baseAlias + QStringLiteral(" · ") + unit->unitLabel());

                    // ⚠ Deliberately NOT a copy of `info` above: hasCalibration/
                    // alignA/mountM must stay unset (SwingImuDeviceInfo's
                    // defaults) — the re-analyzer treats a device object
                    // carrying a 4-element alignA + mountM pair as a fallback
                    // IMU->segment binding (swing_reanalyzer.cpp:471), so
                    // writing them here would silently bind a HackMotion lane
                    // into the Witmotion wrist maths in a frame nobody has
                    // reconciled — that reconciliation is Phase D.
                    // fusionMode/orientationFilter stay empty too, rather than
                    // inheriting the app's Witmotion defaults: this device
                    // fuses on-device, and a persisted "madgwick" against a
                    // HackMotion lane would be a fabricated provenance record.
                    // role/roleName stay unset (and placementSlot is no longer
                    // written for any device) — unchanged by role-keyed placement;
                    // the binding in buildAnalysisJob carries the unit's role.
                    pinpoint::SwingImuDeviceInfo hmInfo;
                    // Measured average of an ADAPTIVE rate (25 Hz at rest, 100 Hz
                    // in motion, dense bursts to ~799 Hz) — not a configured
                    // output rate like Witmotion's outputRateHz, so a reader must
                    // not treat this single number as a period. Rounded to the
                    // nearest Hz; the settings default of 200 never applies here.
                    hmInfo.outputRateHz = int(std::lround(hm->dataRateHz()));
                    // Palm-minus-lower-arm skew: the two blocks are NOT paired as
                    // simultaneous (see SwingImuDeviceInfo::skewUs). NaN until a
                    // sample has been seen — leave 0.0 (the "absent" value the
                    // exporter checks) rather than writing a fake measurement.
                    // ⚠ The MEDIAN: a single record's difference is mostly ±½-sample
                    // pairing jitter, so a mean would bake those outliers in.
                    const double skew = hm->skewUsMedian();
                    if (std::isfinite(skew))
                        hmInfo.skewUs = skew;

                    // ── Capture provenance, scoped to THIS window (Phase B′) ──
                    // ⚠ Queried per unit, not per device: pinning is a property of
                    // one board — the palm sits at the larger radius and saturates
                    // first — so folding both units into one count would report a
                    // clipped palm as a fault of the lower arm as well.
                    //
                    // ⚠ Left entirely at its "not measured" defaults when there is no
                    // window. A swing exported without one cannot say what happened
                    // inside it, and inventing a clean answer is the failure this
                    // whole block exists to prevent.
                    if (m_swingWindow) {
                        const HmInstance::CaptureProvenance prov =
                            hm->captureProvenance(m_swingWindow->startTimestampUs(),
                                                  m_swingWindow->endTimestampUs());
                        hmInfo.hmCalibrationStateAtStart = prov.calibration.stateAtStart;
                        hmInfo.hmCalibrationStateAtEnd   = prov.calibration.stateAtEnd;
                        hmInfo.hmCalibrationSpansTransition =
                            prov.calibration.spansTransition;
                        hmInfo.hmConfigBits           = prov.configBits;
                        hmInfo.hmProvenanceDropped    = int(prov.exceptionsDropped);
                        hmInfo.hmNoFitSkippedSession  = int(prov.noFitSkipped);

                        const quint8 thisUnit =
                            quint8(unit == hm->unitPalm() ? WR_UNIT_PALM
                                                          : WR_UNIT_LOWER_ARM);
                        for (const HmInstance::SampleException &e : prov.exceptions) {
                            switch (e.reason) {
                            case HmInstance::SampleException::Pinned:
                                if (e.unit == thisUnit)
                                    ++hmInfo.hmPinnedSamples;
                                break;
                            case HmInstance::SampleException::QuatNormSuspect:
                                // ⚠ Record-level, so it counts for BOTH units rather
                                // than being assigned to one. A misaligned decode is
                                // not something one board did.
                                ++hmInfo.hmQuatNormSuspect;
                                break;
                            default:
                                break;
                            }
                        }
                    }
                    // ── Deferred history provenance (Phase E) ───────────
                    // ⚠ Keyed by DEVICE, applied to BOTH units: one wG3 is one
                    // peripheral with one stream and one pull, so the coverage,
                    // the gaps and the fit describe both lanes equally. The
                    // stitch COUNTS differ per lane and are set below.
                    const auto hIt = m_historyProvenance.constFind(hm->deviceId());
                    if (hIt != m_historyProvenance.constEnd() && hIt->valid) {
                        const HmInstance::HistoryResult &h = *hIt;
                        hmInfo.hmHistoryStatus      = h.status;
                        hmInfo.hmHistoryAttempts    = h.attempts;
                        hmInfo.hmCoverageOverflowed = h.coverageOverflowed;
                        hmInfo.hmCoverageFraction   = h.coverageFraction;
                        hmInfo.hmDensity            = h.density;
                        hmInfo.hmAchievedHz         = h.achievedHz;
                        hmInfo.hmLargestGapUs       = qint64(h.largestGapUs);
                        hmInfo.hmLiveOverlapSamples    = int(h.liveOverlapSamples);
                        hmInfo.hmLiveOverlapMismatches = int(h.liveOverlapMismatches);
                        hmInfo.hmSelfRecordingGapStartUs = h.selfRecordingGapStartUs;
                        hmInfo.hmSelfRecordingGapEndUs   = h.selfRecordingGapEndUs;
                        hmInfo.hmDelivered = h.delivered;
                        for (const auto &g : h.gaps)
                            hmInfo.hmGaps.emplace_back(g.startUs, g.endUs, g.kind);

                        hmInfo.hmFitValid            = true;
                        hmInfo.hmFitFlags            = h.fit.flags;
                        hmInfo.hmFitObservations     = h.fit.observations;
                        hmInfo.hmFitRateHz           = h.fit.fitted_rate_hz;
                        hmInfo.hmFitAnchorHostUs     = qint64(h.fit.anchor_host_us);
                        hmInfo.hmFitAnchorIndex      = h.fit.anchor_index;
                        hmInfo.hmFitSlopeUsPerIndex  = h.fit.slope_us_per_index;
                        hmInfo.hmFitOffsetUs         = qint64(h.fit.offset_us);
                        hmInfo.hmFitSpanUs           = qint64(h.fit.span_us);
                        hmInfo.hmFitResidualMedianUs = h.fit.residual_median_us;
                        hmInfo.hmFitResidualP90Us    = h.fit.residual_p90_us;
                        hmInfo.hmFitResidualMaxUs    = h.fit.residual_max_us;
                        hmInfo.hmFitDriftUsPerS      = h.fit.accuracy_drift_us_per_s;

                        const auto sIt = m_stitchCounts.constFind(unit->sourceId());
                        if (sIt != m_stitchCounts.constEnd()) {
                            hmInfo.hmStitchedFromLive     = sIt->first;
                            hmInfo.hmStitchedFromDeferred = sIt->second;
                        }
                    }

                    job.imuDeviceBySerial.insert(unitId, hmInfo);
                }
                break;
            }
        }
        job.imuDeviceBySerial.insert(serial, info);
    }

    // The athlete, the club (its geometry and the length prior the live fuse used), the analysis context
    // and the capture-wide inputs — from the snapshot, over everything listed above (the cameras' and
    // devices' facts are re-applied from it, which is idempotent).
    if (snap)
        pinpoint::capture::fillExportFromSnapshot(job, *snap);

    // THE RIG AT THE FREEZE (#379 step 15; rig_design.md §4.5): read once, here, with the devices' facts above (step 91),
    // never again for this shot. The header writer lists from it every rig camera and sensor whose data the shot holds.
    job.rig = rigNow();

    // One allocator (D10: DEC-157), used once, AT THE PAUSE (allocateShot; #425), in the session bound at the trigger
    // (bindShotSession; #396 step 90): the swing number and folder of the session the shot was hit in, whatever the
    // open session is now. Every session capture writes into is a Session (the Unassigned owner's with no golfer:
    // §5.11). A session gone since (its object deleted) has no folder to write into: the shot is not saved, as a failed
    // allocation is not.
    if (allocated() && !m_shotSession) {
        m_allocResult = { pinpoint::WriteResult::Status::Failed, QStringLiteral("the shot's session is gone") };
        m_shot        = pinpoint::ShotRef();
        clearAllocation();
    }
    if (!allocated())
        ppWarn() << "[SwingExport] no swing folder:" << m_allocResult.error;
    job.swingDir   = allocated() ? m_allocFolder : QString();
    job.swingId    = m_allocName;
    job.swingIndex = m_shot.swingNumber();
    job.sessionId  = m_allocSessionFolder;
    return job;
}

// ── Session folder lifecycle (QML) ──────────────────────────────────────────
// Through SessionRepository (step 2.2), with the same library / athlete / naming-pattern settings for
// Start, the extend prompt and every swing, so the session chosen at Start is the one swings save into.

namespace {

// The session type by name (DEC-88), as the session file records it; "" for none.
QString sessionTypeName(int sessionType)
{
    switch (sessionType) {
    case 0:  return QStringLiteral("swing");
    case 1:  return QStringLiteral("wrist");
    case 2:  return QStringLiteral("grf");
    case 3:  return QStringLiteral("coach");
    default: return QString();
    }
}

// The library as D7 compares it: cleaned, so "lib/" and "lib" are one library.
QString libraryKey(const QString &root)
{
    const QString r = root.trimmed();
    return r.isEmpty() ? QString() : QDir::cleanPath(r);
}

pinpoint::SessionOwner ownerOf(const AthleteController *athlete, const AppSettings *settings)
{
    const pinpoint::capture::AthleteIdentity who = pinpoint::capture::athleteIdentity(athlete);
    return { pinpoint::AthleteId::fromString(who.uuid), who.name,
             settings ? settings->athleteLibraryPath() : QString() };
}

} // namespace

void ShotProcessor::setUnassignedAthlete(UnassignedAthlete unassigned)
{
    m_unassigned = std::move(unassigned);
    // D7 (DEC-154): a library re-pointed mid-session ends the session and starts a new one there.
    if (m_appSettings)
        connect(m_appSettings, &AppSettings::athleteLibraryPathChanged, this, &ShotProcessor::onLibraryChanged,
                Qt::UniqueConnection);
}

pinpoint::Session *ShotProcessor::openSession() const { return m_openSessionObject.data(); }

void ShotProcessor::setOpenSession(pinpoint::Session *session)
{
    m_openSessionObject = session;
    // Every first document its shots get (EVT-01), whoever wrote it: the join, or a reading through the Shot (#396 step
    // 92). The shot in flight is always in a session that was open here (bindShotSession), so this hears it too.
    if (session)
        connect(session, &pinpoint::Session::shotAdded, this, &ShotProcessor::onShotAnnounced, Qt::UniqueConnection);
    const auto entry = session ? session->entry() : std::nullopt;
    m_openSession    = session ? session->id() : pinpoint::SessionId();
    m_openSessionDir = entry ? entry->folder : QString();
    if (!session)
        m_openedOnDemand = false;
}

pinpoint::Athlete *ShotProcessor::captureAthlete(bool create, pinpoint::WriteResult *result) const
{
    if (result)
        *result = { pinpoint::WriteResult::Status::Failed, QStringLiteral("No golfer is chosen and no session can be started.") };
    if (!m_appSettings)
        return nullptr;
    pinpoint::Athlete *a = pinpoint::capture::currentAthlete(m_athlete);
    // Its sessions live where capture writes (today's composition: the athlete's token under SET-03).
    if (a && libraryKey(a->sessionOwner().libraryRoot) == libraryKey(m_appSettings->athleteLibraryPath())) {
        if (result)
            *result = { pinpoint::WriteResult::Status::Written, {} };
        return a;
    }
    // NO GOLFER CHOSEN — or a golfer kept current while the library was re-pointed under a session (D7), whom the new
    // library does not list (J-67; closes #200): the library's Unassigned owner, a full Session like any other (§5.11).
    if (a)
        ppWarn() << "[SwingExport] this library does not list" << a->record().name
                 << "- the session is recorded as Unassigned; move it to the golfer there";
    return m_unassigned ? m_unassigned(create, result) : nullptr;
}

bool ShotProcessor::startOpenSession(const QString &type, bool onDemand, pinpoint::WriteResult *result)
{
    pinpoint::WriteResult r;
    pinpoint::Athlete *a = captureAthlete(/*create=*/true, &r);
    pinpoint::Session *s = nullptr;
    // DEC-78: the Athlete ends the session running here first (never the empty discard), then starts.
    if (a)
        s = a->startSession(type, m_appSettings->sessionNamingPattern(), &r,
                            onDemand ? pinpoint::SessionStart::OnDemand : pinpoint::SessionStart::Deliberate);
    if (result)
        *result = r;
    setOpenSession(s);
    return s != nullptr;
}

pinpoint::WriteResult ShotProcessor::endOpenSession(bool golferEnd)
{
    pinpoint::WriteResult r{ pinpoint::WriteResult::Status::Unchanged, {} };
    if (m_openSessionObject) {
        // The Session's End: Ended, then — an empty session the golfer started here — trashed by its Athlete
        // (EVT-20), else EVT-09 (DEC-143). A session started on demand never is, whatever ends it. Only End
        // itself, or the end of one started on demand, is asked for here: a start or a resume of the same
        // Athlete ends its running session itself, never discarding (beginSessionFolder).
        // ⚠ `golferEnd` is not read on this path: a non-End end (golferEnd false) of an Athlete's Session is
        // safe only because it can only be an on-demand one (never discarded) — a deliberate session is ended
        // by its own Athlete's start/resume, and an athlete switch is refused while it runs (Stage 0.8g).
        r = m_openSessionObject->end();
    }
    Q_UNUSED(golferEnd);
    setOpenSession(nullptr);
    return r;
}

pinpoint::SessionId ShotProcessor::captureSession()
{
    if (!m_appSettings)
        return {};
    const pinpoint::SessionOwner owner = ownerOf(m_athlete, m_appSettings);
    const QString type = sessionTypeName(m_sessionType);

    if (m_sessionBegun) {
        // A session whose folder could not be made at Start: its first swing makes it (as before).
        if (m_openSession.isNull()) {
            if (startOpenSession(type, /*onDemand=*/false)) {
                m_openLibraryKey     = libraryKey(owner.libraryRoot);
                m_sessionFolderReady = true;
                emit activeSessionDirChanged();
            }
        }
        // ⚠ WITHIN A SESSION THE FOLDER IS FIXED (E-01): the athlete's name, the date, the naming
        // pattern and the type may move on; the session keeps its folder.
        return m_openSession;
    }

    // Outside a session (no beginSessionFolder()): a session is started on demand and kept while the
    // athlete, the library, the day and the type stay the same — as the folder was before step 2.2.
    const QString key = owner.athlete.toString() + QLatin1Char('|') + libraryKey(owner.libraryRoot)
                        + QLatin1Char('|') + QDate::currentDate().toString(Qt::ISODate) + QLatin1Char('|') + type;
    if (!m_openSession.isNull() && key != m_onDemandKey) {
        endOpenSession(/*golferEnd=*/false);   // started on demand: never discarded
        emit activeSessionDirChanged();
    }
    if (m_openSession.isNull()) {
        if (startOpenSession(type, /*onDemand=*/true)) {
            m_openedOnDemand = true;
            m_onDemandKey    = key;
            m_openLibraryKey = libraryKey(owner.libraryRoot);
            emit activeSessionDirChanged();
        }
    }
    return m_openSession;
}

pinpoint::ShotRef ShotProcessor::addDeviceOnlyShot(pinpoint::SwingAllocation *allocation)
{
    pinpoint::SwingAllocation none;
    pinpoint::SwingAllocation &out = allocation ? *allocation : none;
    out = {};
    const pinpoint::SessionId session = captureSession();
    if (m_openSessionObject && !session.isNull())
        // DEC-142. The reading is its trigger: the club and the session's type now.
        m_openSessionObject->addShot(pinpoint::recording::ShotKind::DeviceOnly, &out,
                                     pinpoint::capture::triggerFactsOf(m_session, -1, rigNow()));
    else
        out.result = { pinpoint::WriteResult::Status::Failed, QStringLiteral("no session to record it in") };
    return out.ok() ? out.shot : pinpoint::ShotRef();
}

void ShotProcessor::onShotAnnounced(const pinpoint::ShotRef &shot)
{
    // This shot's first document landed — its Shot wrote it, from what capture handed it (#379 step 15), or from a
    // launch monitor's reading (the rescue: a shot capture saved nothing for) or a phone clip: saved, so the terminal
    // statement says saved, and a later drop never withdraws it. Announced once: the Session reports each shot once.
    if (!shot.isNull() && shot == m_shot) {
        if (m_shotAnnounced)
            return;
        m_shotAnnounced      = true;
        m_shotDocumentLanded = true;
    }
    pinpoint::PostShotTrace::Scope t("gpumem");   // [GpuMem] at EVT-01 (3.7-I; main.cpp logs it): timed
    emit shotDocumentAnnounced(shot);
}

void ShotProcessor::onLibraryChanged()
{
    if (!m_appSettings || m_openSession.isNull())
        return;
    const pinpoint::SessionOwner owner = ownerOf(m_athlete, m_appSettings);
    if (libraryKey(owner.libraryRoot) == m_openLibraryKey)
        return;   // the same library, spelled differently

    if (!m_sessionBegun) {
        // A session started on demand for a swing outside a session: ended; the next swing starts one
        // in the new library.
        endOpenSession(/*golferEnd=*/false);
        emit activeSessionDirChanged();
        return;
    }
    // ⚠ D7 (DEC-154): the session ENDS — the Session's End, its empty discard included (as the store's
    // restart made it before step 3.4a-ii), written if the old library is still reachable; if not it stays
    // in progress until the athlete's next Start there, DEC-73 — and a NEW one of the same type starts in
    // the new library. The club is SessionController's and carries over untouched. THE DECLARED FOCUS IS
    // THE SESSION'S (refactor 4-d; FOCUS-TRACE.md L3): read from the ending session before its End — its
    // file, else (a library that has gone) what its owner last diagnosed against — and declared on the new
    // one from its first shot, before any view is pointed at it. The views bound to activeSessionDir follow
    // it as they follow any Start. (This replaces step 0.3's stopgap.)
    const QPointer<pinpoint::Session> oldSession = m_openSessionObject;
    QString carriedFocus;
    std::optional<QString> f;
    if (m_openSessionObject)
        f = pinpoint::declaredFocusOf(m_openSessionObject.data());
    if (f) {
        carriedFocus = *f;
    } else if (m_openSessionObject && m_openSessionObject->diagnostics()
               && m_openSessionObject->diagnostics()->diagnosisInput()) {
        carriedFocus = m_openSessionObject->diagnostics()->diagnosisInput()->focusConditionId;
    }
    // else: no file (none declared) or a gone library with nothing diagnosed yet: nothing to carry (review m1)
    const auto oldEntry = m_openSessionObject ? m_openSessionObject->entry() : std::nullopt;
    const QString type  = oldEntry ? oldEntry->identity.type() : QString();
    const QString was   = oldEntry ? oldEntry->folder : QString();
    const pinpoint::WriteResult ended = endOpenSession(/*golferEnd=*/true);
    if (!ended.ok()) {
        ppWarn() << "[SessionStore] the session in the old library could not be ended (it stays in progress"
                    " until the athlete's next session there):" << was << "-" << ended.error;
        // A folder still there (a held lock, a read-only file) is a failure to report; a library that has
        // gone (a dropped share) is the expected case, and the "not being saved" notices cover it. Still
        // there: the folder, whatever its session file's state (the repository's read; nothing here touches the
        // disk) — so an unreadable session file in a present folder is still shown (DEC-140).
        if (oldSession && oldSession->folderPresent())
            emit sessionFileFailed(ended.error);   // the old library is still there, but its end was not saved
    }
    // The carried focus waits as the pending pick (SessionController's) until a Session takes it: the new one, on the
    // activeSessionDirChanged below (AppState::handOverFocus), or — the restart failing — the one the next swing makes
    // (captureSession). Set only now, after the old session's End, so it can go to no other session.
    if (!carriedFocus.isEmpty())
        emit focusCarried(carriedFocus);   // main.cpp: SessionController's pending pick (DirectConnection)
    const bool started = startOpenSession(type, /*onDemand=*/false);
    ppWarn() << "[SwingExport] the library changed during a session: the session" << was
             << "ended, and a new one started in" << m_openSessionDir;
    m_openedOnDemand     = false;
    m_openLibraryKey     = libraryKey(owner.libraryRoot);
    m_sessionFolderReady = started;   // if not, the next swing tries again (captureSession)
    emit activeSessionDirChanged();
}

QString ShotProcessor::todaySessionDir(int sessionType)
{
    if (!m_appSettings)
        return {};
    const QString type = sessionTypeName(sessionType);
    if (pinpoint::Athlete *a = captureAthlete(/*create=*/false)) {
        const pinpoint::Session *s = a->session(a->todaysSession(type));
        const auto entry = s ? s->entry() : std::nullopt;
        return entry ? entry->folder : QString();
    }
    return {};
}

bool ShotProcessor::declareStartFocus(const QString &conditionId)
{
    if (conditionId.isEmpty())
        return false;
    pinpoint::WriteResult w;
    if (m_openSessionObject) {
        w = pinpoint::declareStartFocus(m_openSessionObject.data(), conditionId);
    } else {
        return false;   // no session open yet: the focus stays pending (review B1)
    }
    if (!w.ok())
        ppWarn() << "[SwingExport] the session's declared focus was not saved (kept pending):" << conditionId << "-" << w.error;
    return w.ok();
}

void ShotProcessor::beginSessionFolder(int sessionType, bool extend)
{
    m_sessionType = sessionType;   // so a shot's session and its folder name use the right type
    // ⚠ THE OUTCOME IS THE POINT.  A session that could not create its folder used to start happily on
    // an unwritable library, and the first thing the golfer learned was a toast after a swing had
    // already been lost — precisely what happened on 1 September 2026 with /mnt/swingdata unmounted.
    // The session-start preflight reads it through sessionFolderReady().
    m_sessionFolderReady = false;
    pinpoint::Athlete *athlete = captureAthlete(/*create=*/false);
    // One still open (on demand): ended, never discarded. The current Athlete's own running session is
    // ended by its startSession / resumeSession below (DEC-78, DEC-134), never discarded either, as before;
    // any other — another athlete's on-demand session, or one no Athlete holds — is ended here.
    if (!m_openSession.isNull() && !(m_openSessionObject && m_openSessionObject->athlete() == athlete))
        endOpenSession(/*golferEnd=*/false);
    setOpenSession(nullptr);
    m_sessionBegun = true;
    if (m_appSettings) {
        const pinpoint::SessionOwner owner = ownerOf(m_athlete, m_appSettings);
        const QString type = sessionTypeName(sessionType);
        bool started = false;
        // Extend: today's latest session of this type, resumed with its own SessionId (MD-05: DEC-134).
        // A resume that is refused or cannot be written starts a new session instead.
        if (extend) {
            if (athlete) {
                const pinpoint::SessionId id = athlete->todaysSession(type);
                if (!id.isNull()) {
                    pinpoint::WriteResult r;
                    if (pinpoint::Session *s = athlete->resumeSession(id, type, &r)) {
                        setOpenSession(s);
                        started = true;
                    } else {
                        ppWarn() << "[SwingExport] today's session could not be continued - a new one starts:" << r.error;
                        emit sessionResumeFailed(r.error);   // the golfer asked to continue: say why they did not
                    }
                }
            }
        }
        if (!started) {
            pinpoint::WriteResult r;
            started = startOpenSession(type, /*onDemand=*/false, &r);
            if (!started)
                ppError() << "[SwingExport] no session started:" << r.error;
        }
        m_openLibraryKey     = libraryKey(owner.libraryRoot);
        m_sessionFolderReady = started;
    }
    emit activeSessionDirChanged();
}

void ShotProcessor::endSessionFolder()
{
    if (!m_openSession.isNull()) {
        // THE END (DEC-143): the Session's own, with its empty discard (DEC-93) — a session the golfer
        // started here that captured nothing goes to the trash; one started on demand never does.
        const pinpoint::WriteResult r = endOpenSession(/*golferEnd=*/true);
        if (!r.ok())
            emit sessionFileFailed(r.error);
    }
    setOpenSession(nullptr);
    m_sessionBegun = false;
    emit activeSessionDirChanged();
}

// ---------------------------------------------------------------------------
// Worker completion → join
// ---------------------------------------------------------------------------

void ShotProcessor::onAnalysisFinished()
{
    if (!m_analysisInFlight)
        return;   // already joined blockingly in finishNowBlocking()
    m_analysisInFlight = false;
    {
        pinpoint::analysis::AnalysedRecording run = m_analysisWatcher.result();
        m_analysisResult = std::move(run.analysis);
        m_integrity      = std::move(run.integrity);
    }
    m_analysisOutcome  = m_analysisResult.ok ? Outcome::Succeeded : Outcome::Failed;
    setAnalysisProgress(1.0);   // beat any still-queued worker updates to full
    if (m_analysisResult.ok)
        ppInfo() << "[ShotProcessor] analysis done — score" << m_analysisResult.score;
    else
        emit analysisFailed(m_analysisResult.error);   // toast, not a log line

    // Persistent club-length prior update (club_length_fusion.h / plan: robust
    // club length — starry-shimmying-wind) — LIVE path only. m_lengthPriorKey was
    // stashed from the capture snapshot (null ⇒ no club or no fixed-in-place
    // face-on camera this shot, nothing to persist). Folds ONLY the PRIOR-FREE
    // fusedInstant* value into the prior — never the WITH-prior fusedPx, which
    // would self-reinforce (club_length_fusion.h updateLengthPrior comment).
    if (m_analysisResult.ok && m_analysisResult.detail && !m_lengthPriorKey.isNull()) {
        const pinpoint::analysis::ClubLengthEstimate &lengths = m_analysisResult.detail->shaft.lengths;
        const pinpoint::analysis::LengthFusionConfig cfg;   // defaults — live path doesn't sweep fusion.*
        if (lengths.fusedInstantPx > 0.0 && lengths.fusedInstantConf >= cfg.updateConfMin) {
            pinpoint::analysis::updateLengthPrior(m_lengthPriorState, lengths.fusedInstantPx,
                                                  lengths.fusedInstantConf, cfg);
            // The Rig keeps it (SET-05, since C-7): saved to rig.json under the key's spelling, today's
            // "<athlete>|<club>|<camera>", the members below written over the entry; no event.
            if (m_rigLearning)
                m_rigLearning->learnClubLength(
                    m_lengthPriorKey,
                    pinpoint::capture::learnedLengthPrior(m_lengthPriorState, m_analysisJob.clubLengthM,
                                                          m_analysisResult.detail->shaft.frameWidth,
                                                          m_analysisResult.detail->shaft.frameHeight,
                                                          QDateTime::currentDateTimeUtc()));
        }
    }

    // Pose pass is done — only now launch the x264 export, so it has the cores
    // to itself and never contends with the (just-finished) inference. maybeJoin()
    // still covers the export-skipped path completing synchronously.
    startSwingSave();
    maybeJoin();
}

void ShotProcessor::onSwingSaveFinished(const pinpoint::MediaWritten &result)
{
    if (!m_swingSaveInFlight)
        return;   // already waited for in finishNowBlocking()
    m_swingSaveInFlight = false;
    m_media         = result;
    m_thumbnailPath = result.thumbnailPath;
    if (result.ok) {
        ppInfo() << "[SwingExport] media saved:" << m_swingDir;
        m_exportOutcome = Outcome::Succeeded;
        emit swingSaved(m_swingDir);
    } else {
        // A camera that failed is that camera's: the others' video, and every other part of the shot, are still saved.
        ppError() << "[SwingExport] swing save failed:" << result.error;
        m_exportOutcome = Outcome::Failed;
        emit swingSaveFailed(result.error);
    }
    maybeJoin();   // failure joins identically — the buffer must resume
}

void ShotProcessor::maybeJoin()
{
    if (m_state != State::Processing)
        return;   // aborted via finishNowBlocking()
    // The decision logic lives in shot_outcome.h so it can be tested without the
    // camera stack behind it (shot_outcome_test). Filled in twice: once now, for
    // the persist path, and again below once the write has been attempted.
    pinpoint::ShotJoinInputs join;
    join.analysis            = m_analysisOutcome;
    join.mediaExport         = m_exportOutcome;
    join.hasAnalysisDetail   = static_cast<bool>(m_analysisResult.detail);
    join.swingDirAllocated   = !m_swingDir.isEmpty();
    join.skipAnalysisCapture = m_skipAnalysisCapture;
    join.hasReplayTracks     = !m_replayTracks.empty();

    const pinpoint::ShotJoinDecision gate = pinpoint::decideJoin(join);
    if (!gate.ready)
        return;   // wait for BOTH workers

    // ── Everything below runs OFF the GUI thread ───────────────────────────────────────────────────
    //
    // The document write used to run right here, on the UI thread, and the user watched the app stop:
    // the document is ~28 MB on a wrist swing (analysis.pose2d alone is ~13 MB), it is serialised
    // INDENTED, and the library is a network share. None of it needs the GUI thread, and the freeze
    // landed with the replay on screen, which is the worst moment to stop moving.
    //
    // Nothing is announced until it returns (onSwingDocWritten): the carousel row, the terminal
    // statement and the replay promotion are all claims about what survives a restart. In flight the UI
    // says nothing; a failed write is surfaced when it lands, as the shot's terminal statement.
    //
    // The worker borrows the Recording (and through it the window) and m_analysisResult.detail (the
    // write). Both stay alive because the processor remains in State::Processing until the handler
    // runs — a new shot clears them and cannot start from here — and finishNowBlocking() joins this
    // watcher on teardown.
    // ANYTHING TO KEEP IS KEPT (#379 step 15; the owner, 29 Nov 2026): the video the writer wrote, every sensor lane with
    // samples, a ball track, or the analysis. Each part is written by its own writer, so none waits on another.
    join.streamsToKeep = !m_media.videoStreams.isEmpty() || windowHasSensorData() || !m_exportJob.ballStreams.empty();
    startFirstDocument(pinpoint::persistPathFor(join));
}

bool ShotProcessor::windowHasSensorData() const
{
    if (!m_swingWindow)
        return false;
    for (const pinpoint::IndexEntry &e : m_swingWindow->entries())
        if (std::holds_alternative<pinpoint::ImuFormat>(m_swingWindow->formatOf(e.source_id).format))
            return true;
    return false;
}

void ShotProcessor::startFirstDocument(pinpoint::PersistPath persist)
{
    pinpoint::Shot *shot = (persist != pinpoint::PersistPath::None) ? shotInFlight() : nullptr;

    if (!shot) {
        // NO DOCUMENT (nothing to keep, or no Shot to keep it: an allocation that failed, a session gone). The card still
        // gets the replay's detail and its data warning, off the GUI thread, from the analysis-only header.
        m_projectionInFlight = true;
        const int64_t t0 = m_swingWindow ? m_swingWindow->startTimestampUs() : 0;
        const int64_t t1 = m_swingWindow ? m_swingWindow->endTimestampUs() : 0;
        m_projectionWatcher.setFuture(QtConcurrent::run([this, t0, t1]() -> SwingDocWriteResult {
            pinpoint::analysis::IntegrityVerdicts verdicts;
            if (m_integrity)
                verdicts = *m_integrity;
            else if (m_capture)
                verdicts = m_analysisService.integrity(m_capture->recording);
            const pinpoint::capture::CardDetail card = pinpoint::capture::cardDetailWithoutDocument(
                m_exportJob, t0, t1 - t0, verdicts, m_analysisResult.detail ? m_analysisResult.detail.get() : nullptr);
            SwingDocWriteResult out;
            out.manifest          = card.manifest;
            out.dataWarningDetail = card.dataWarningDetail;
            out.analysisDetail    = card.analysisDetail;
            out.club              = m_capture ? m_capture->athlete.sessionClub : QString();
            return out;
        }));
        return;
    }

    // THE SHOT WRITES ITS FIRST DOCUMENT (#379 step 15; R-REC-1): the sensor streams, the ball tracks and the video's
    // entries, each from its own writer, then the header with its rig block, the integrity blocks and the analysis —
    // on the global pool (the document is ~28 MB on a wrist swing: never on the GUI thread). Nothing is announced until
    // it lands: EVT-01 from the Shot, then this processor's own join (onSwingDocWritten).
    pinpoint::FirstDocument doc;
    doc.capture.window        = m_swingWindow ? &*m_swingWindow : nullptr;
    doc.capture.job           = std::make_shared<const pinpoint::SwingExportJob>(m_exportJob);
    doc.capture.windowStartUs = m_swingWindow ? m_swingWindow->startTimestampUs() : 0;
    doc.capture.windowEndUs   = m_swingWindow ? m_swingWindow->endTimestampUs() : 0;
    doc.media                 = m_media;
    doc.analysis              = m_analysisResult.detail;
    // The Recording's integrity verdicts — the IMU re-fusion parity and the frame-timestamp holes / coverage of each
    // camera lane — by the ONE rule (integrityFor, the analysis service): reached with the analysis, or on the worker,
    // alone, for a capture that ran none. It borrows the Recording, alive while the processor is Processing.
    if (m_integrity) {
        const pinpoint::analysis::IntegrityVerdicts v = *m_integrity;
        doc.verdicts = [v]() { return v; };
    } else if (m_capture) {
        const pinpoint::analysis::AnalysisService *service = &m_analysisService;
        const pinpoint::recording::Recording *recording = &m_capture->recording;
        doc.verdicts = [service, recording]() { return service->integrity(*recording); };
    }
    pinpoint::PersistOptions opts;
    const QString club = m_capture ? m_capture->athlete.sessionClub : QString();

    pinpoint::WriteLater<pinpoint::DocumentWritten> later;
    later.pool = QThreadPool::globalInstance();
    const QPointer<ShotProcessor> self(this);
    const pinpoint::ShotRef ref = m_shot;
    // ⏱ [PostShot] (refactor 3.7-S): the trace begins as the document lands, before EVT-01, so its listeners are timed.
    later.beforeLanding = [ref]() {
        pinpoint::PostShotTrace::begin(QStringLiteral("[PostShot] ") + ref.toString(),
                                       [](const QString &line, const pinpoint::PostShotTrace::Window &) {
                                           ppInfo() << qPrintable(line);
                                       });
    };
    later.done = [self, ref, club](const pinpoint::DocumentWritten &written) {
        if (!self || self->m_shot != ref || !self->m_docWriteInFlight)
            return;   // a teardown waited for it and let it go (finishNowBlocking)
        SwingDocWriteResult res;
        res.wrote             = written.result.ok();
        res.error             = written.result.ok() ? QString() : written.result.error;
        res.manifest          = written.manifest;
        res.dataWarningDetail = written.dataWarningDetail;
        res.analysisDetail    = written.analysisDetail;
        res.club              = club;
        res.documentPath      = self->m_swingDir;
        self->m_docWriteInFlight = false;
        self->onSwingDocWritten(res);
    };
    m_docWriteInFlight = true;
    shot->recordFirstDocument(doc, opts, later);
    m_captureWait = shot->captureWait();
}

void ShotProcessor::onProjectionFinished()
{
    if (!m_projectionInFlight)
        return;   // a queued delivery after finishNowBlocking() — no-op
    m_projectionInFlight = false;
    onSwingDocWritten(m_projectionWatcher.result());
}

// The document is written (or it is not). Everything the shot is ANNOUNCED as happens here — see
// SwingDocWriteResult. Runs on the GUI thread, strictly after the worker lambda returned.
void ShotProcessor::onSwingDocWritten(const SwingDocWriteResult &res)
{
    if (m_state != State::Processing)
        return;                     // aborted underneath us

    // ⏱ [PostShot] (refactor 3.7-S): every timed step the GUI thread runs for this shot — EVT-01's listeners (the trace
    // begun as the document landed, before them), this handler, the launch monitor's writes, each row refresh, the
    // diagnostics model's settles — goes on ONE log line, written when the next shot lands or after 4 s with no timed
    // step (post_shot_trace.h). A shot with no document begins it here. It times, it changes nothing.
    if (!res.wrote)
        pinpoint::PostShotTrace::begin(QStringLiteral("[PostShot] ") + m_shot.toString(),
                                       [](const QString &line, const pinpoint::PostShotTrace::Window &) {
                                           ppInfo() << qPrintable(line);
                                       });
    pinpoint::PostShotTrace::Scope traceJoin("join");

    // The manifest now carries the integrity blocks the checks added; later readers (the degraded
    // persist path, re-analysis write-back) must see them.
    m_exportManifest = res.manifest;

    pinpoint::ShotJoinInputs join;
    join.analysis            = m_analysisOutcome;
    join.mediaExport         = m_exportOutcome;
    join.hasAnalysisDetail   = static_cast<bool>(m_analysisResult.detail);
    join.swingDirAllocated   = !m_swingDir.isEmpty();
    join.skipAnalysisCapture = m_skipAnalysisCapture;
    join.hasReplayTracks     = !m_replayTracks.empty();

    const bool analysisOk = m_analysisOutcome == Outcome::Succeeded;
    const bool exportOk   = m_exportOutcome   == Outcome::Succeeded;
    const QVariantMap dataWarningDetail = res.dataWarningDetail;
    const bool        dataWarning       = !dataWarningDetail.isEmpty();

    // savedSwingDir is set only when a swing.json was actually written, so the carousel row links to a
    // real file (rating/note write-through, reload) and an unwritten shot stays in-memory only.
    QString savedSwingDir;
    if (res.wrote) {
        m_shotDocumentLanded = true;   // saved: never withdrawn (withdrawDroppedShot)
        savedSwingDir = m_swingDir;
        ppInfo() << "[SwingDoc] wrote" << res.documentPath
                 << (analysisOk ? "(with analysis)" : "(raw only)");
        // EVT-01's moment (D19: DEC-168) has passed: the Shot's first document landed, and its Session announced it
        // before this ran (Shot::recordFirstDocument), which onShotAnnounced heard. Nothing is announced twice.
    } else if (!res.error.isEmpty()) {
        ppError() << "[SwingDoc]" << res.error;
    }

    // The club the document records (its captured club, settled at the freeze; no review.club is seeded since 6.2), not
    // re-resolved: the row and the file must name the same club.
    const QString shotClub = res.club;

    // ⏱ What this handler costs, per phase, one line per shot. `notify` is the emit below and everything
    // QML does synchronously inside it: the bindings re-evaluate and, on the first read, the detail is
    // converted to JavaScript ONCE (qml_payload.h). Before that type existed the conversion ran on every
    // read — ~18 of them — and this line read `notify 7773 ms` on the studio (16 Sept 2026). If it ever
    // climbs back into the seconds, a new QVariantMap-sized reader has appeared; find it, don't retune.
    QElapsedTimer phase;
    phase.start();
    const qint64 tStart = phase.elapsed();

    // The shot happened — it always lands on the carousel, with whatever the pipeline
    // produced, carrying the same shotClub the document above records. The user can still
    // change it per-shot via the swing-edit popover (persisted to review.club).
    //
    // Publish the analyzed detail of the shot about to replay (the ScreenWrist in-replay
    // graph binds to it) before addShot, so it's ready when REPLAYING begins.
    // The map is the one projection of the analysis block the document got (liveAnalysisDetail),
    // built by the worker beside the write: window time, the reloaded shot's keys.
    m_replayAnalysisDetail.set(analysisOk ? res.analysisDetail : QVariantMap{});
    const qint64 tDetail = phase.elapsed();
    {
        pinpoint::PostShotTrace::Scope t("notify");
        emit replayAnalysisDetailChanged();
    }
    const qint64 tEmit = phase.elapsed();

    int newShotId = -1;
    if (m_shotModel) {
        pinpoint::PostShotTrace::Scope t("addShot");
        const QUrl thumbUrl = m_thumbnailPath.isEmpty()
                                  ? QUrl()
                                  : QUrl::fromLocalFile(m_thumbnailPath);
        // THE CAROUSEL IS A VIEW (refactor step 5.2; R-QML-5): a shot whose document landed already has its row — made
        // on the Session's EVT-01 above — and this gives it what capture drew (its thumbnail and trace). A shot that saved
        // nothing still lands a card, with what the pipeline produced (ShotListModel::landShot).
        ShotListModel::CapturedShot captured;
        captured.shot              = m_shot;
        captured.timestampLabel    = m_timestampLabel;
        captured.club              = shotClub;
        captured.hasVideo          = exportOk;
        captured.thumbnailSource   = thumbUrl;
        captured.tracePoints       = analysisOk ? m_analysisResult.tracePoints : QVariantList{};
        captured.score             = analysisOk ? m_analysisResult.score : 0;
        captured.metrics           = analysisOk ? m_analysisResult.metrics : QVariantMap{};
        captured.dataWarning       = dataWarning;
        captured.dataWarningDetail = dataWarningDetail;
        newShotId = m_shotModel->landShot(captured, !savedSwingDir.isEmpty());
    }

    const qint64 tRow = phase.elapsed();
    ppInfo() << "[ShotProcessor] join tail on the GUI thread:"
             << "analysisDetail" << (tDetail - tStart) << "ms,"
             << "notify" << (tEmit - tDetail) << "ms,"
             << "addShot" << (tRow - tEmit) << "ms,"
             << "total" << tRow << "ms";

    // "Reviewable on disk": analysis + export both succeeded AND a swing.json was
    // actually written — that is the swing the UI promotes straight into Review for
    // instant playback (the disk replay reads the just-written MP4(s), not the ring).
    join.documentWritten = !savedSwingDir.isEmpty();
    const pinpoint::ShotJoinDecision decision = pinpoint::decideJoin(join);
    const bool reviewableOnDisk = decision.reviewableOnDisk;

    pinpoint::PostShotTrace::Scope traceAnnounce("announce");   // shotProcessed and its slots, the outcome, the replay or finish
    if (decision.terminal == pinpoint::Terminal::Processed)
        emit shotProcessed(newShotId, savedSwingDir);
    else
        emit shotFailed(decision.analysisFaulted ? m_analysisResult.error
                      : decision.exportFaulted   ? tr("The video could not be saved")
                                                 : tr("Nothing was saved for this shot"));

    // ⭐ §7.5 R4 — ONE TERMINAL STATEMENT PER SHOT, NOT ONE PER STAGE.
    // The stages above each announced themselves and the user had to assemble
    // the verdict; worse, the one that means "this shot produced nothing at
    // all" — shotFailed — reached a controller that discarded its message and
    // raised nothing on screen, so it has never once been said out loud.  The
    // fold is already computed here; this is only saying what it came to.
    // Stage detail keeps going to the app log, which is where it belongs.
    // The carousel's number, not the model's id — they diverge once a shot is
    // trashed, and "Shot 7" has to mean the row the user can point at.
    const int ordinal = (m_shotModel && newShotId >= 0) ? m_shotModel->ordinalForId(newShotId) : 0;
    // ⚠ FAULTED, NOT "DID NOT SUCCEED". A stage skipped on request went wrong
    // with nothing, and this signal is the ONE thing the golfer is told about
    // the shot: a corpus capture with analysis deliberately off announced
    // "analysis incomplete" on every ball, and an IMU-only shot whose
    // analysis-only swing.json was written exactly as designed announced "not
    // saved". Both were the pipeline doing as it was asked.
    // SAVED, OR NOT (#396 step 91): the document this join wrote, or one a launch monitor wrote into the same folder as
    // it heard shotFailed above (a device-only document: the shot is saved after all). Anything else is not saved, and
    // the golfer is told so, however well the stages ran.
    emit shotOutcome(ordinal, !decision.exportFaulted, !decision.analysisFaulted,
                     join.documentWritten || m_shotDocumentLanded);

    // Post-shot playback now lives on the Review stage: a reviewable shot is auto-
    // promoted into Review (disk replay) by the UI from shotProcessed(), so skip the
    // on-screen ¼× window transient and resume capture immediately. Only when there
    // is no reviewable disk shot do we fall back to the in-window transient (reading
    // the frozen window's frames directly) so the user still sees the swing they
    // just made.
    // Auto-replay after capture is a user setting (View menu). Off → the shot
    // still lands on the carousel, but neither the disk-replay auto-promotion (gated
    // in Main.qml.onShotProcessed) nor this in-window fallback transient plays. Handy
    // for corpus capture, where uninterrupted back-to-back hitting matters.
    const bool autoReplay = !m_appSettings || m_appSettings->autoReplayAfterCapture();
    join.autoReplay = autoReplay;

    if (pinpoint::decideJoin(join).after == pinpoint::AfterJoin::Replay && !m_settling) {
        startReplay();
    } else if (reviewableOnDisk) {
        finishShot();
    } else {
        if (!autoReplay)
            ppInfo() << "[ShotProcessor] replay skipped — auto-replay disabled (View menu)";
        else if (m_skipAnalysisCapture)
            ppInfo() << "[ShotProcessor] replay skipped — skip-analysis corpus capture";
        else
            ppInfo() << "[ShotProcessor] replay skipped — no captured camera tracks"
                     << "(analysisOk" << analysisOk << "exportOk" << exportOk << ")";
        finishShot();
    }
}

// ---------------------------------------------------------------------------
// ¼× replay (migrated from CameraManager)
// ---------------------------------------------------------------------------

// Breathing room after the located Finish, so the club is seen to arrive rather than the
// picture cutting on the frame the detector settled on. Matches the segmenter's own
// boundPadUs in spirit; kept local because this is a viewing choice, not a measurement.
static constexpr int64_t kReplayFinishPadUs = 250000;   // 250 ms

void ShotProcessor::startReplay()
{
    // Anchor to the actual first/last captured entry so replay starts
    // immediately rather than waiting for the (potentially empty) leading
    // portion of the window.
    // The view boundary: the detail is window time (liveAnalysisDetail against this same start),
    // so the published playhead, span and impact are offset by it (shot_processor.h).
    m_replayT0Us          = m_swingWindow->startTimestampUs();
    m_replayWindowStartUs = m_swingWindow->endTimestampUs();
    m_replayWindowEndUs   = m_swingWindow->startTimestampUs();
    for (const ReplayTrack &track : m_replayTracks) {
        if (!track.entries.empty()) {
            m_replayWindowStartUs = std::min(m_replayWindowStartUs,
                                             track.entries.front().timestamp_us);
            m_replayWindowEndUs   = std::max(m_replayWindowEndUs,
                                             track.entries.back().timestamp_us);
        }
    }

    // Clamp to the detected swing (v3 G2): replay starts at address, not
    // mid-fidget. conf 0 (no IMU / failed pre-stage) keeps the full span.
    if (m_segmentation.conf > 0.f) {
        const int64_t lo = std::max(m_replayWindowStartUs, m_segmentation.swingStartUs);
        // END ON THE ANALYSED FINISH WHERE THERE IS ONE. m_segmentation is the PRE-STAGE
        // ladder — fused from the IMU before the club track exists — so its swingEndUs
        // carries the segmenter's window-edge fallback whenever the quiet-run detector
        // never fired, which on this corpus was every swing: the replay then ran ~1.3 s
        // past a finish the camera had already located. The analysed ladder has been
        // arbitrated against the club track by then (timeline_fusion.h), so its Finish is
        // the real one. Bounds are deliberately NOT rewritten by fusion — it moves labels,
        // never spans — so the correction belongs here, at the point of use.
        int64_t endUs = m_segmentation.swingEndUs;
        if (m_analysisResult.ok && m_analysisResult.detail) {
            using pinpoint::analysis::Phase;
            const auto &seg = m_analysisResult.detail->segmentation;
            // The analysis leaves the pipeline in WINDOW time (its one rebase, step 1.5); the replay
            // runs on the ring clock, so the window's start is added back here, at the view boundary.
            const int64_t toRing = m_analysisResult.detail->timeBase == pinpoint::analysis::TimeBase::Window
                                       ? m_replayT0Us : 0;
            if (const auto *fin = seg.eventFor(Phase::Finish))
                endUs = fin->t_us + toRing + kReplayFinishPadUs;
        }
        const int64_t hi = std::min(m_replayWindowEndUs, endUs);
        if (hi > lo) {
            m_replayWindowStartUs = lo;
            m_replayWindowEndUs   = hi;
        }
    }

    for (ReplayTrack &track : m_replayTracks) {
        track.idx = 0;
        if (track.ctrl)   // a camera deselected since the freeze has nothing to show its frames on
            track.ctrl->setReplaying(true);
    }

    m_replayPositionUs = m_replayWindowStartUs;   // playhead at the window start
    emit replaySpanChanged();
    emit replayPositionChanged();

    setState(State::Replaying);

    m_replayElapsed.start();
    m_replayTimer = new QTimer(this);
    m_replayTimer->setInterval(16);   // ~60 Hz drive
    connect(m_replayTimer, &QTimer::timeout, this, &ShotProcessor::onReplayTick);
    m_replayTimer->start();
}

void ShotProcessor::onReplayTick()
{
    // Quarter speed: divide real elapsed time by 4 to get virtual footage time.
    const int64_t realElapsedUs   = m_replayElapsed.elapsed() * 1000LL;
    const int64_t virtualTimeUs   = realElapsedUs / 4;
    const int64_t footageDuration = m_replayWindowEndUs - m_replayWindowStartUs;

    // Publish the playhead (window µs) — the graph and video both follow this one clock.
    const int64_t pos = m_replayWindowStartUs + virtualTimeUs;
    if (pos != m_replayPositionUs) {
        m_replayPositionUs = pos;
        emit replayPositionChanged();
    }

    if (virtualTimeUs >= footageDuration) {
        stopReplay(true);
        return;
    }

    for (ReplayTrack &track : m_replayTracks) {
        if (track.loop && track.entries.size() > 1) {
            // The impact camera loops its keep band on its own clock, in phase
            // with the playhead: the loop's local time is the playhead's
            // distance from the band's first frame, wrapped at the band's
            // length, so the band's impact frame is on screen exactly when the
            // playhead crosses impact and the loop runs around it otherwise.
            const int64_t first  = track.entries.front().timestamp_us;
            const int64_t last   = track.entries.back().timestamp_us;
            const int64_t period = std::max<int64_t>(1, (last - first) / int64_t(track.entries.size() - 1));
            const int64_t dur    = std::max<int64_t>(1, last - first + period);
            const int64_t local  = ((pos - first) % dur + dur) % dur;
            const int64_t want   = first + local;
            auto it = std::upper_bound(track.entries.begin(), track.entries.end(), want,
                                       [](int64_t t, const pinpoint::IndexEntry &e) {
                                           return t < e.timestamp_us;
                                       });
            track.idx = (it == track.entries.begin()) ? 0 : size_t(it - track.entries.begin()) - 1;
        } else {
        // Advance to the newest frame whose offset from the first entry <= virtual time.
        while (track.idx + 1 < track.entries.size()) {
            const int64_t nextOffset =
                track.entries[track.idx + 1].timestamp_us - m_replayWindowStartUs;
            if (nextOffset <= virtualTimeUs)
                ++track.idx;
            else
                break;
        }
        }

        const auto &entry  = track.entries[track.idx];
        const auto  handle = m_swingWindow->payloadOf(entry);
        if (!handle.data) continue;

        const auto &fd = m_swingWindow->formatOf(track.sourceId);
        if (!track.ctrl) continue;
        if (const auto *cfmt = std::get_if<pinpoint::CameraFormat>(&fd.format)) {
            track.ctrl->displayReplayFrame(
                handle.data,
                handle.bytes,
                static_cast<int>(cfmt->width),
                static_cast<int>(cfmt->height),
                cfmt->pixel_format,
                cfmt->plane_strides);
        }
    }
}

void ShotProcessor::cancelReplay()
{
    if (m_state != State::Replaying)
        return;
    ppInfo() << "[ShotProcessor] replay cancelled by user";
    stopReplay(true);   // normal end-of-replay path, taken early
}

void ShotProcessor::stopReplay(bool thenFinish)
{
    if (m_replayTimer) {
        m_replayTimer->stop();
        m_replayTimer->deleteLater();
        m_replayTimer = nullptr;
    }

    for (ReplayTrack &track : m_replayTracks)
        if (track.ctrl)
            track.ctrl->setReplaying(false);

    if (thenFinish)
        finishShot();
}

// ---------------------------------------------------------------------------
// Finish / teardown
// ---------------------------------------------------------------------------

void ShotProcessor::finishShot()
{
    clearAllocation();       // the shot is settled: saved, or as its join left it; nothing to give back
    letGoOfShotSession();
    m_capture.reset();       // its Recording points into the window
    m_swingWindow.reset();   // both workers returned, replay stopped
    m_replayTracks.clear();

    // The window held the buffer Paused; now that it is gone, return the
    // buffer to whatever the user last chose (Capture/Stop). The unconditional
    // bufferStateChanged it emits re-arms ShotController.
    m_cameraManager->applyCaptureIntent();

    setState(State::Idle);
}

void ShotProcessor::abortToIdle()
{
    m_postRollTimer.stop();
    m_gatherTimer.stop();
    // ⚠ RELEASING THIS IS NOT OPTIONAL. It holds the resume guard from the pause
    // instant, and CameraManager::resumeBuffer() refuses while the guard is up —
    // so an abandoned gather that kept it would leave the buffer unable to
    // resume for the rest of the session, with capture silently dead.
    m_ringSource.reset();
    withdrawDroppedShot();   // dropped at the pause, before anything of it was written
    letGoOfShotSession();
    setState(State::Idle);
}

void ShotProcessor::finishSaveForTeardown()
{
    pinpoint::Shot *shot = shotInFlight();
    if (!shot) {
        // ⚠ THE SHOT GONE WITH ITS SESSION (trashed or moved under the shot), ITS WORKER STILL RUNNING: it borrows the
        // window the caller is about to free, so it is waited for on the write's own record, which outlives the Shot.
        // Nothing more is written: the session is gone, and its queued `done` finds nothing to do.
        if (m_swingSaveInFlight || m_docWriteInFlight) {
            m_captureWait.wait();
            m_swingSaveInFlight = false;
            m_docWriteInFlight  = false;
            ppWarn() << "[ShotProcessor] the shot's session went while its save ran: waited for it, nothing more saved:"
                     << m_shot.toString();
        }
        m_captureWait.reset();
        return;
    }
    if (m_swingSaveInFlight) {
        pinpoint::MediaWritten media;
        m_captureWait.wait(&media);
        m_swingSaveInFlight = false;   // its queued delivery is let go
        m_media = media;
        m_exportOutcome = media.ok ? Outcome::Succeeded : Outcome::Failed;
        // On to the document, as the join would (the analysis is done: the media half starts only after it).
        pinpoint::ShotJoinInputs join;
        join.analysis          = m_analysisOutcome == Outcome::Pending ? Outcome::Skipped : m_analysisOutcome;
        join.mediaExport       = m_exportOutcome;
        join.hasAnalysisDetail = static_cast<bool>(m_analysisResult.detail);
        join.swingDirAllocated = !m_swingDir.isEmpty();
        join.streamsToKeep     = !m_media.videoStreams.isEmpty() || windowHasSensorData() || !m_exportJob.ballStreams.empty();
        startFirstDocument(pinpoint::persistPathFor(join));
    }
    if (m_docWriteInFlight) {
        pinpoint::DocumentWritten written;
        m_captureWait.wait(nullptr, &written);
        m_docWriteInFlight = false;   // its queued `done` is let go; the Shot's own EVT-01 is not
        if (written.result.ok()) {
            m_shotDocumentLanded = true;   // saved: never withdrawn, never told as dropped
            ppInfo() << "[ShotProcessor] the shot's save was finished before the teardown:" << m_shot.toString();
        }
    }
}

void ShotProcessor::finishNowBlocking()
{
    // A shot dropped here (in its post-roll, gather or processing, before its document) gives its allocation back
    // below, once the workers are joined; a replaying shot is saved, and one already idle has nothing to give back.
    const bool dropping = m_state == State::PostRoll || m_state == State::Gathering || m_state == State::Processing;
    discardHeldDeviceChanges();   // the shot they waited for is gone, and the caller tears down (a quit, End anyway)
    m_postRollTimer.stop();   // a pending shot is forfeited — acceptable on teardown
    m_gatherTimer.stop();

    if (m_state == State::Replaying)
        stopReplay(false);

    // Block until the pre-stage and both workers have returned: they read ring
    // memory through the window, which the caller is about to invalidate
    // (deregister/teardown).
    if (m_segmentationInFlight)
        m_segmentationWatcher.waitForFinished();
    if (m_analysisInFlight)
        m_analysisWatcher.waitForFinished();
    // ⚠ AND THE SHOT'S FIRST WRITE (#379 step 15). Its halves borrow the window and the analysis detail, which the
    // caller is about to invalidate, so they are waited for. And THE SAVE IS FINISHED, never left half-done: media with
    // no document would be a shot recorded, encoded and analysed that nothing announces. A media half that lands here
    // goes on to its document at once; the document is waited for, and counts as saved. Nothing is delivered from a
    // teardown: the Shot's own delivery (EVT-01) runs if the event loop does, and otherwise the session lists the shot
    // from its document at its next load. A shot whose analysis had not finished started no write at all (a drop).
    finishSaveForTeardown();
    if (m_projectionInFlight)
        m_projectionWatcher.waitForFinished();
    // The queued deliveries will still arrive later; flag-off makes them no-ops.
    m_segmentationInFlight = false;
    m_analysisInFlight   = false;
    m_swingSaveInFlight  = false;
    m_docWriteInFlight   = false;
    m_projectionInFlight = false;

    m_capture.reset();
    m_swingWindow.reset();
    m_replayTracks.clear();
    // A gather abandoned on teardown: release the guard the window never adopted
    // (a no-op once the window exists, which took ownership of it).
    m_ringSource.reset();
    if (dropping)
        withdrawDroppedShot();
    letGoOfShotSession();

    // Deliberately no applyCaptureIntent(): callers (setSelected, destructors)
    // own the buffer-state sequence around source registration.
    setState(State::Idle);
}

// ---------------------------------------------------------------------------
// Device changes during a shot, and the golfer's "End anyway" (#396 step 91)
// ---------------------------------------------------------------------------

void ShotProcessor::afterFreeze(std::function<void()> change)
{
    if (!holdsDeviceChanges()) {   // nothing to wait for (the caller asked anyway): now
        change();
        return;
    }
    ppInfo() << "[ShotProcessor] a device change is held until the shot's window is built (state" << stateName() << ")";
    m_heldDeviceChanges.push_back(std::move(change));
}

void ShotProcessor::discardHeldDeviceChanges()
{
    // Cleared here; a flush already queued (setState) reads the list when it runs, and finds it empty.
    if (!m_heldDeviceChanges.empty())
        ppInfo() << "[ShotProcessor]" << int(m_heldDeviceChanges.size())
                 << "held device change(s) discarded with the shot (End anyway, or a teardown)";
    m_heldDeviceChanges.clear();
}

void ShotProcessor::releaseForDeviceChange()
{
    // The post-roll and the gather hold the change (holdsDeviceChanges), so the managers never get here then. While the
    // shot is analysed and saved the window keeps its own rings and the job its own facts: nothing to stop. A replay
    // shows a saved shot through the camera objects: stopped, as before.
    if (m_state == State::Replaying)
        finishNowBlocking();
}

void ShotProcessor::settleSavingShot()
{
    // A device change held for this shot goes with it: End follows, and releases every device (AppState::endSession's
    // releaseDevices), which a held select would otherwise undo once it ran, queued, after the release.
    discardHeldDeviceChanges();
    // ⚠ THE ANALYSIS DONE MEANS IT IS SAVED (the owner, 28 Nov 2026). Before it (the post-roll, the gather, the
    // segmentation, the analysis still running) "End anyway" drops the shot, as the golfer chose: finishNowBlocking.
    // The analysis cannot be cancelled, so a drop in it waits for it either way; what the drop saves is the export.
    const bool analysisDone = m_state == State::Processing && !m_segmentationInFlight
                              && (!m_analysisInFlight || m_analysisWatcher.isFinished());
    if (!analysisDone) {
        finishNowBlocking();
        return;
    }
    ppInfo() << "[ShotProcessor] End anyway with the shot's analysis done: its save is finished first";
    m_settling = true;   // the join finishes the shot (no replay)
    // Each stage's own handler, called here instead of from its queued completion: each clears its in-flight flag, so
    // the queued delivery that follows finds nothing to do (as after finishNowBlocking).
    if (m_analysisInFlight) {
        m_analysisWatcher.waitForFinished();
        onAnalysisFinished();            // → startSwingSave(), maybeJoin()
    }
    // The Shot's two halves, each delivered now (Shot::settleCapture: it waits, then delivers, once; the queued delivery
    // that follows finds nothing to do): the media → maybeJoin() → the document starts; the document → EVT-01, the
    // card, finishShot().
    if (m_swingSaveInFlight)
        if (pinpoint::Shot *shot = shotInFlight())
            shot->settleCapture();
    if (m_docWriteInFlight)
        if (pinpoint::Shot *shot = shotInFlight())
            shot->settleCapture();
    if (m_projectionInFlight) {
        m_projectionWatcher.waitForFinished();
        onProjectionFinished();          // → the card, finishShot()
    }
    m_settling = false;
    // Anything the stages did not settle (a join that never became ready) is dropped as before.
    if (m_state != State::Idle)
        finishNowBlocking();
}
