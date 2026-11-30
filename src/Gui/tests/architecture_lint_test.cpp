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

// Architecture lint — docs/implementation/swe-audit/03-target-architecture.md §2 (the rings) and §11
// (enforcement); refactor Step G (04-remediation-plan.md §3).
//
// The refactor moves the code towards the target architecture one step at a time. This test is what
// stops the old shapes coming back while it does: it reads the SOURCE of everything under src/ (C++ and
// QML; tests/, Testing/, third_party/ and build/ are skipped) and fails on:
//
//   A1  an #include "…" from an inner ring into an outer one. The rings, innermost first:
//         0 Platform     logging, profiling, machine queries, the persistence helpers, the one worker pool —
//                        any ring may include these (see below)
//         1 Vocabulary   value types, ids, metric definitions + catalogue, club vocabulary, units, and
//                        the Recording contract's types (§0.1)
//         2 Rules        pure measurement algorithms, detection, diagnostics engine + packs/norms,
//                        coaching rules
//         3 DomainModel  src/DomainModel (created in step 1 for RecordingRepository)
//         4 Application  orchestration: the analysis pipeline, re-analysis, AppState, use cases
//         5 Adapters     devices, the Recording store and other persistence, UI (all of src/Gui)
//       A file may include its own ring or any ring inside it, never one outside. Also (step 2, S1-g;
//       Mark, 15 Nov 2026, DEC-146): an Adapters-ring file outside src/Gui (Stores, Buffer, Video, the
//       connectors, the device back-ends, …) or a src/Vocabulary/Recording file never includes a src/Gui header —
//       an include inside the Adapters ring that the ring check alone does not see.
//   A2  QML creating a C++ type that is session- or athlete-scoped (scopedTypeRe() below — from
//       data/seam_inventory.md). Its owner is the domain/application (03 §9), never a view.
//   A3  folder-name parsing — the shot number after the last '_' (lastIndexOf / section / split), the
//       date in a folder name's first 10 characters or by a \d{4}-\d{2}-\d{2} regex, a "swing_" prefix
//       test or a "swing_*" name glob — outside SwingPaths and (once it exists) SessionIdentity.
//   A4  a session or athlete file name spelled as a literal ("diagnostics.json", "work_ons.json", …)
//       outside the one file that owns it (ownedFiles() below; 03 §7 "one door per file").
//   A5  P11 (Mark, 15 Nov 2026; DEC-161): an object's persistence is its own concern. Widened in step 2
//       (S1-g) from "file I/O in a rules directory" to every C++ file outside the repositories:
//       (a) file or directory access — QFile, QSaveFile, QDir, QFileInfo, QDirIterator, QTemporaryFile,
//           QTemporaryDir, std::fstream, fopen, atomicWrite, FolderLock — one finding per line that names
//           one. Pure path text is not access and is not counted: QDir's path-string statics (cleanPath,
//           separator, the native-separator pair, isAbsolutePath / isRelativePath) and its enum values
//           (QDir::Files, …), a temporary QDir(…) asked only for a path or its name (dirName, path,
//           absolutePath, filePath, absoluteFilePath, relativeFilePath), and a temporary QFileInfo(…) asked
//           only for a path or a name part (fileName, baseName, completeBaseName, suffix, completeSuffix, path,
//           absolutePath, filePath, absoluteFilePath). An #include <QFile> line is not access either (its
//           uses are); before S1-g it counted, so the rules directories' counts fell with the widening.
//       (b) an #include "…" of a repository: the repository interfaces (isRepositoryHeader() below) and
//           the stores and file doors that implement them.
//       Allowed: src/Stores (the stores and file doors), the Platform ring's own helpers (atomic_write,
//       folder_lock, logging), and, for (b) only, src/DomainModel (the interfaces and the owning
//       objects). The tools (tools/) and the tests are not scanned. The rules directories keep their
//       own message; everything else is reported as a P11 finding. A store door (a store's file work in a
//       file of its own: session_index_summary, the session store's; rule_data_reads,
//       RuleDataStore's) is part of its store, named so in the information model (§1.4, A5), and exempt with
//       the rest of src/Stores (R9, the Solution Architect, 24 Nov 2026). From the close of steps 5–7 (J-88)
//       to B1.17 the lint counted the session list's two doors by name; that list is deleted.
//   A6  a Q_INVOKABLE that returns or takes a QVariantMap / QVariantList, or a Q_PROPERTY of that
//       type, or a public slot / signal that carries one, in any header under src/ (the QML boundary,
//       03 §9: values become Q_GADGETs).
//   A7  a C++ function longer than 300 lines in rings 1–2 (Vocabulary, Rules). The function finder is
//       docs/implementation/swe-audit/tools/size_table.py's brace-depth heuristic ported to C++ (a '{'
//       after `…)` [const|noexcept|override|final] that is not a control statement, lambda or
//       initialiser, outside any other function body; length = the lines from its '{' to its '}'). It reads
//       the signature back to the previous statement boundary rather than size_table.py's fixed 240
//       characters, which missed long signatures.
//       Ported, not called: this test must run wherever the tests tree is built, with no Python.
//   A8  src/Analysis reaching past the Recording contract (§0.1) into Acquisition — the ring buffer,
//       camera / IMU / launch-monitor device classes — or into application state (any src/Gui header,
//       the settings file, the studio profile); and any Vocabulary, Rules or Domain-model file including
//       the settings handle, Core/pp_settings, which is Platform, so A1 no longer stops it (R3, the
//       Solution Architect, 24 Nov 2026). The named files are matched by name, whatever their ring.
//   A9  R-CTX-1 (information_model.md §2; platform refactor B1.21): an #include "…" that crosses a context, by
//       IM §4.1's Context column (dirContexts(), fileContexts() below, read like the ring tables), when
//       (1) an earlier context includes a later one (the order is Acquisition → Diagnostics → Coaching);
//       (2) a context includes a Domain + Application header that is not one of the hub's contracts
//           (hubContracts(): R13's five, the Rig's commands and its calibration sink, each with why it meets Q26's test: only interfaces and value types,
//           no owner class or service; a header joins by a ruling, when a context first needs it); or
//       (3) a Shared Vocabulary file (or a Platform file) includes any context's file (Q27).
//       Allowed: the hub including every context (it composes them), any include of Platform or Shared, a
//       later context including an earlier one. A C++ file with no context fails, so a new directory is
//       placed on purpose; a stale table entry fails too. A9 has NO allow-list line, and the list refuses one.
//       The deferrals are in the tables, not in the rule: Gui's capture code stays in the hub until Stage D,
//       and the drill pack stays Diagnostics until no Diagnostics file includes it.
//   A10 an #include "…" of the Rig's header, DomainModel/rig.h, from any file but the three kinds that may hold the
//       Rig (docs/design/rig_design.md §6 rule 8; platform refactor C-4): the composition root (Gui/main, App/),
//       app.rig (Gui/app/rig_presenter) and the Rig's store (Stores/rig_store); rig.cpp is its own. The managers
//       reach the Rig through its contracts, never this header. No allow-list line: the list refuses one.
//   A12 a shot-file writer named by capture, the phone filer or the launch monitor (Gui/shot/shot_processor,
//       capture_context, ppcp_clip_filer, Gui/launchmonitor/launch_monitor_controller; #379 step 15, R-REC-1): the
//       repository (a forward declaration included), the swing store and its writer, the capture writers, the atomic
//       write, in code (comments and strings stripped). They hand their Shot what they captured. No allow-list line.
//   A11 file, folder or store access in the analysis block's pure JSON (Analysis/swing_analysis_detail.{h,cpp},
//       analysis_path_json.h, dtl_overlay_payload.h; #379 step 15): any QFile-family class, stdio or std file stream,
//       std::filesystem, the atomic write, the folder lock, or a SwingStore / SwingDoc name, in code (comments and
//       strings stripped). No allow-list line: the list refuses one.
//   A13 THE OWNERSHIP LINT, LOCKED BY SCOPE (non-negotiable 3; the shot-ownership plan's phase 2b). A shot's files are
//       read and written only through its Shot, so outside their owners (src/DomainModel, src/Stores, the composition
//       root Gui/main.cpp, the tools' one composition root tools/entry/tool_entry.cpp, which constructs the stores and
//       does nothing else (the owner, 29 Nov 2026: Q2), the safe write's own home Core/atomic_write.{h,cpp}, which
//       defines AtomicFile and atomicWrite (the owner, 29 Nov 2026), and for Python tools/pp_swingdoc.py) nothing names
//       the means to reach them. The rest of src/Core, and the rest of tools/entry, are scanned like any folder. Seven
//       checks:
//         writers       the recording repository (RecordingRepository, SwingStoreRecordingRepository), the split
//                       writers (SwingVideoWriter, SensorStreamWriter, BallTrackWriter, CaptureWriters), the atomic
//                       write (AtomicFile, atomicWrite*) or std::filesystem (<filesystem> included), in code
//         SwingStore    the swing store, by name, in code
//         store headers an #include "…" of any header in src/Stores: storeHeaders() lists EVERY one (a header missing
//                       from the list, or an entry with no file, fails), and flags the repositories A5(b) reads
//         QML           a QML/JS file naming a src/Stores class, or the name a Stores object is handed to QML under
//                       (read from Gui/main.cpp: a Stores QObject's variable handed out as `m.<name> = &var` or a
//                       context property)
//         folder()      a C++ file that calls a domain object's folder() (Shot::folder() among them) and also opens
//                       a file: any of A5(a)'s access, AtomicFile, std::filesystem, SwingStore or SwingDoc*
//         file names    a C++ or QML string spelling a shot file's name (shotFileNameRe(), as the Python check reads it)
//         Python        a Python file other than tools/pp_swingdoc.py (and any tests/ folder's: their own fixtures)
//                       spelling a shot file's name in a string: the document (swing.ppsw, swing.json, *.ppsw), its
//                       sidecars (swing_summary.json, swing_phasegrid.json), the truth (truth.json, truth_dtl.json),
//                       thumb.jpg, *.ballbase.f32; importing ppswing (a second reader of the document); or reaching a
//                       shot's MEDIA itself: a media name (*.raw, <Face-On|DTL>.mp4, a bare .mp4 to search with) or a
//                       stream's 'file' key (a subscript or a get). Media is AN EXCEPTION FOR PYTHON TOOLS ONLY (the
//                       owner, 29 Nov 2026: Q7): pp_swingdoc.media(swing, stream, part), the read-only path the Shot
//                       hands out from its own stream entry; never a precedent for the app.
//       THE MEDIA LOCK (the same ruling). Shot::mediaPath hands that path to the Python bridge alone: a call of
//       mediaPath anywhere in src/ or tools/ but tools/swingdoc/pps_swingdoc.cpp (and the owners that define it) fails.
//       THE SCOPES. ownershipScopes() places every folder (src/<dir>/, src/Gui/<dir>/, tools/<dir>/, tools/'s own
//       files as "tools/"): each check is LOCKED there (zero findings, and NO allow-list line, exception or named file:
//       readAllowList() refuses an A13 line) or PENDING, named with the phase of the shot-ownership plan that cleans it.
//       Pending scopes are not checked yet; one that scans clean fails until it is locked, so the locked set only
//       grows. A folder with no row fails (a new folder is placed on purpose), and so does a row with no files.
//       src/ Python is locked everywhere. Since phase 3 every tools/ folder is locked, C++, QML and Python, but the two
//       that phase 7 deletes (tools/migrate, tools/storage). Since phase 5 Gui/settings and Gui/session are locked too;
//       the library's own files and the settings-page converter reach the disk through Stores doors
//       (library_files_store, library_conversion_store) that only the composition root constructs.
//
// THE RING TABLE. A file's ring is its directory's (dirRings(), longest prefix wins) unless it is
// named in fileRings(), which exists because four directories straddled rings (03 §2) — Analysis,
// Core, LaunchMonitor, Export — and three more hold a device half or a Recording-contract half
// (Buffer, IMU, Pose); and 03 §2 puts the capture and session services in src/Gui/shot in
// Application (ShotProcessor, ShotController, ReanalysisController). Files are named by their path under src/ without the extension, so the .h and
// the .cpp share one entry. A NEW file defaults to its directory's ring; a file in a directory that is
// in neither table fails the test, so a new directory (src/Vocabulary/Recording, say) has to be
// placed on purpose. Platform (ring 0) is a decision of this test, not of 03: logging and profiling
// are used by every ring and no step removes them, so they sit inside Vocabulary. src/Core is
// Platform by its directory rule (R4), so a new file in Core is Platform unless it is named.
// LaunchMonitor's inferred reads are in their own folder, LaunchMonitor/inferred/, Rules by its directory
// rule (R5), so src/LaunchMonitor itself holds only the connectors.
//
// THE ALLOW-LIST. Today's violations live in governance/allowlists/architecture_allowlist.txt, generated
// once from the tree at the start of Step G — one line per file and rule, with the number of findings
// allowed, WHY, and the refactor step that removes it (`# step 3`, or a sub-step such as `# step 3.0`;
// `# platform refactor (capture)` or `# platform refactor (settings)` for the refactor after step 8, 05 §1 / §2;
// `# platform refactor (#224)` for one left when steps 5–7 closed, which the platform refactor and its hygiene issue
// take; `# #222` for a long function the old step 8 split, now issue #222;
// `# not domain (§8.3)` for a file the information model classes as not domain, kept allowlisted by Mark's answer;
// `# unplanned` when nothing places it yet — those go to Mark; `# kept` or `# kept (reason)` for a deliberate one). A file that grows past its count fails; one that
// drops below it is reported so the count can be lowered. The list can only shrink: adding a NEW
// entry is an architecture decision — ask Mark first.
//
// Before the scan, every rule runs on fixtures, so a rule that silently stops matching fails here
// rather than passing everything.
//
// KNOWN LIMITS (checked against the tree when they were written down; re-check before relying on one):
//   - A1 reads only `#include "…"`: a project header in <…> is not seen (if added, resolve by exact
//     path only — the basename fallback would map the HackMotion SDK's <wrist/types.h> onto
//     Buffer/types.h). An include whose basename is ambiguous resolves to nothing and is skipped.
//   - A2 misses a module-qualified creation (`X.SessionSeriesModel {`).
//   - A4 misses a file name built by concatenation ("club_baseline" + ".json").
//   - A5 does not look for std::filesystem or QStandardPaths, nor at QML/JS. It cannot tell a library
//     path from any other: a model, log or download file counts like a session's file, so such a line
//     is allowlisted with its reason. A QFileInfo variable used only for its name still counts.
//   - A7 misses trailing-return functions (`auto f() -> T {`), as size_table.py does.
//   - A9 reads direct includes only: a contract's own includes are not followed (recording_reader.h's reach every
//     file that includes the contract), and a type used through a forward declaration is not seen.
//   - A13 matches names, not types: an object reached with `auto` through a header that holds it, or a method called
//     on something handed over, names nothing (phase 3b's compile-time write key is the seal). Its folder() check is
//     per file and cannot tell whose folder() it is (a Shot's, a Session's, an Athlete's: all count), and a folder
//     handed to another file that opens it is not seen there (the path identities, #224). The QML check knows the
//     names main.cpp hands a Stores object out under (`x.name = &var`, a context property); a Stores object handed to
//     QML another way (another object's Q_PROPERTY returning it) is not seen. The Python check reads single-line
//     string literals only: a name built by concatenation or one in a triple-quoted string is not seen. Its media names
//     are the store's (<camera>.raw, and the two cameras' <Face-On|DTL>.mp4): a video named for another camera alias is
//     not seen, nor a stream's file key read another way (a variable key, getattr).
//   A14 THE WRITE KEYS (the shot-ownership plan's phase 3b; src/DomainModel/write_keys.h). The compiler locks every write
//       of the four repositories to its owner's key (write_key_lock_test proves it); this pins what the compiler cannot,
//       over every C++ file under src/ and tools/, tests/ folders included. No allow-list line: the list refuses one.
//         friends       write_keys.h's friend declarations are exactly `friend Owner;`, `friend struct WriteKeysForTests;`
//                       and `friend struct WriteKeysForMigrations;`: one more would make keys unseen
//         tests' key    no product file (outside every tests/ folder) #defines PP_WRITE_KEYS_FOR_TESTS or includes
//                       write_keys_for_tests.h (its #error is no guard against a file defining the macro first)
//         migrations    no product file but the four migration files (Stores/library_conversion_store.cpp,
//                       tools/migrate/backfill_analysis_context.cpp, tools/migrate/migrate_step2.cpp,
//                       tools/storage/pps_convert_library.cpp) includes migration_write_keys.h, and no file at all
//                       #defines PP_MIGRATION_WRITE_KEYS (it comes only from their CMake lines). Step 3.0 deletes them.
//         CMake         both macros are defined only where they are today, each named by its file, its command and
//                       that command's first argument (the target, or the source file): PP_WRITE_KEYS_FOR_TESTS by
//                       pp_add_test, swing_window_parity_test and the lock test's two cases; PP_MIGRATION_WRITE_KEYS on
//                       the four migration files' targets (and migrate_step2_test, which compiles one) and the lock
//                       test's control. One more (a product target, add_compile_definitions, -D in a flags string) fails.
//     It reads #include and #define lines, comments stripped: a key header reached through another header is the
//     compiler's to refuse (its #error), not this check's. The CMake check reads every CMakeLists.txt and .cmake file
//     at the root and under cmake/, src/, tests/ and tools/, # comments stripped.
//
//   cmake --build build/tests --target architecture_lint_test -j 6
//   ctest --test-dir build/tests -R '^architecture_lint_test$' --output-on-failure

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdio>
#include <initializer_list>
#include <utility>

#include "lint_source_text.h"

namespace {

int  g_fail = 0;
void check(bool c, const QString &label)
{
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", qPrintable(label));
    if (!c) ++g_fail;
}

struct Finding {
    QString rule;
    int     line = 0;
    QString text;
};

// ── The rings ──────────────────────────────────────────────────────────────────────────────────
enum Ring { Platform = 0, Vocabulary = 1, Rules = 2, DomainModel = 3, Application = 4, Adapters = 5 };

const char *ringName(int r)
{
    static const char *n[] = { "Platform", "Vocabulary", "Rules", "DomainModel", "Application", "Adapters" };
    return r >= 0 && r <= 5 ? n[r] : "no ring";
}

// Directory → ring (03 §2 "Today's directories, mapped"). Longest prefix wins.
const QVector<QPair<QString, int>> &dirRings()
{
    static const QVector<QPair<QString, int>> t{
        // The Vocabulary ring's one root folder, an area per subfolder; Analysis's shared types are its first area
        // (Solution Architect, 23 Nov 2026). The other areas below move under it in the platform refactor.
        { QStringLiteral("Vocabulary/"), Vocabulary },
        { QStringLiteral("Core/"), Platform },            // the base layer; the device enumerator below (R4)
        { QStringLiteral("Pose/"), Rules },
        { QStringLiteral("Club/"), Rules },
        { QStringLiteral("Ball/"), Rules },
        { QStringLiteral("Body/"), Rules },
        { QStringLiteral("IMU/"), Rules },                // device back-ends below
        { QStringLiteral("Kinematics/"), Rules },
        { QStringLiteral("Wrist/"), Rules },
        { QStringLiteral("Skeleton3d/"), Rules },
        { QStringLiteral("Timeline/"), Rules },
        { QStringLiteral("Diagnostics/"), Rules },
        { QStringLiteral("Coaching/"), Rules },         // the Coaching context's folder, empty: its first file has a ring (IM §4, "The Coaching folder")
        { QStringLiteral("DomainModel/"), DomainModel },  // repository interfaces (step 1, IM-6)
        { QStringLiteral("Analysis/"), Application },
        { QStringLiteral("App/"), Application },          // AppState's home in 03 §2 (created in step 3.4a: app)     // the stages' shared types and rules below
        { QStringLiteral("Buffer/"), Adapters },          // the Recording contract's stream types below
        { QStringLiteral("Video/"), Adapters },
        { QStringLiteral("Audio/"), Adapters },
        { QStringLiteral("Stores/"), Adapters },          // the stores and file doors (R6)
        { QStringLiteral("LaunchMonitor/"), Adapters },   // the connectors (the readings are in Vocabulary/LaunchMonitor/)
        { QStringLiteral("LaunchMonitor/inferred/"), Rules },  // the inferred reads, gates, pairing and reductions (R5)
        { QStringLiteral("Ppcp/"), Adapters },
        { QStringLiteral("LLM/"), Adapters },
        { QStringLiteral("STT/"), Adapters },
        { QStringLiteral("TTS/"), Adapters },
        { QStringLiteral("Secrets/"), Adapters },
        { QStringLiteral("Update/"), Adapters },
        { QStringLiteral("Gui/"), Adapters },             // presenters, QML, and today's app services
    };
    return t;
}

// The files whose ring is not their directory's. Path under src/ without the extension.
const QHash<QString, int> &fileRings()
{
    static const QHash<QString, int> t{
        // Core: the directory is Platform (dirRings(), R4); the device enumerator is its one recorded exception,
        // an adapter until Stage D moves it out (the Solution Architect, 24 Nov 2026: R4).
        { QStringLiteral("Core/device_enumerator"), Adapters },
        // Analysis: the per-shot stages' pure rules (their shared vocabulary is Vocabulary/Analysis/); reading a recorded MP4 is the store's (the recorded products' JSON form is Vocabulary/Analysis/, R10).
        { QStringLiteral("Analysis/shot_analysis_job"), Rules },      // the job carries SkeletonCalib (Rules)
        { QStringLiteral("Analysis/effective_context"), Rules },      // the effective-club rule (IM-3)
        { QStringLiteral("Analysis/analysis_job_builder"), Rules },   // the one job builder
        { QStringLiteral("Analysis/recording_integrity"), Rules },    // the one integrity rule (step 1.5)
        { QStringLiteral("Analysis/reuse_gate"), Rules },             // the one reuse gate + input-stamp staleness (step 1.6)
        { QStringLiteral("Analysis/route_substitution"), Rules },
        { QStringLiteral("Analysis/seg_resolve"), Rules },
        { QStringLiteral("Analysis/stream_trim"), Rules },
        { QStringLiteral("Analysis/capture_integrity_check"), Rules },
        { QStringLiteral("Analysis/manifest_gates"), Rules },
        { QStringLiteral("Analysis/camera_pose_sticks"), Rules },
        { QStringLiteral("Analysis/frame_store"), Rules },
        { QStringLiteral("Analysis/mp4_frame_reader"), Adapters },
        // Buffer: the streams a Recording carries are vocabulary; the ring itself is an adapter.
        { QStringLiteral("Buffer/types"), Vocabulary },
        { QStringLiteral("Buffer/format_descriptor"), Vocabulary },
        { QStringLiteral("Buffer/source_descriptor"), Vocabulary },
        { QStringLiteral("Buffer/swing_window"), Vocabulary },
        { QStringLiteral("Buffer/swing_payload_source"), Vocabulary },
        { QStringLiteral("Buffer/imu_sample"), Vocabulary },
        { QStringLiteral("Buffer/pixel_format_names"), Vocabulary },
        // The camera clock → host clock mapping and the facts it records on every stream (DeviceClockStats): Qt-free,
        // std only, carried by the Recording's frozen inputs (Vocabulary/Recording/swing_export_job.h; the owner, 29 Nov
        // 2026, the shot-ownership plan's phase 2b).
        { QStringLiteral("Buffer/device_clock_mapper"), Vocabulary },
        // IMU: the device back-ends (BLE, Witmotion, HackMotion session, the I/O thread) are adapters.
        { QStringLiteral("IMU/ble_adapter_pool"), Adapters },
        { QStringLiteral("IMU/ble_imu_transport"), Adapters },
        { QStringLiteral("IMU/imu_base"), Adapters },
        { QStringLiteral("IMU/imu_capabilities"), Adapters },
        { QStringLiteral("IMU/imu_factory"), Adapters },
        { QStringLiteral("IMU/imu_io_worker"), Adapters },
        { QStringLiteral("IMU/imu_sample_tap"), Adapters },
        { QStringLiteral("IMU/hm_session_worker"), Adapters },
        { QStringLiteral("IMU/wt9011dcl"), Adapters },
        { QStringLiteral("IMU/wt9011dcl_ble"), Adapters },
        { QStringLiteral("IMU/wt9011dcl_base"), Adapters },
        { QStringLiteral("IMU/wt901_config_check"), Adapters },
        // Gui/shot: 03 §2 puts "capture and session services now in src/Gui/shot" in Application —
        // capture + the analysis job, the shot trigger and its source map, re-analysis; the shot arbiter
        // and the shot outcome are pure rules.
        { QStringLiteral("Gui/shot/shot_processor"), Application },
        { QStringLiteral("Gui/shot/shot_controller"), Application },
        { QStringLiteral("Gui/shot/reanalysis_controller"), Application },
        { QStringLiteral("Gui/shot/shot_arbiter"), Rules },
        { QStringLiteral("Gui/shot/shot_outcome"), Rules },               // pure: a shot's composed outcome
        { QStringLiteral("Gui/shot/shot_source_map"), Application },      // the shot trigger's source table
        { QStringLiteral("Gui/shot/deferred_source"), Application },      // what the gather asks of a late sensor (T2)
        // Pose: the hardware probe behind the "Motion capture quality" setting.
        { QStringLiteral("Pose/motion_capture_probe"), Adapters },
    };
    return t;
}

QString stemOf(const QString &rel)
{
    const int slash = rel.lastIndexOf(QLatin1Char('/'));
    const int dot   = rel.lastIndexOf(QLatin1Char('.'));
    return dot > slash ? rel.left(dot) : rel;
}

int ringOf(const QString &rel)
{
    const auto &files = fileRings();
    const auto  f     = files.constFind(stemOf(rel));
    if (f != files.cend()) return f.value();
    int best = -1, bestLen = -1;
    for (const auto &d : dirRings())
        if (rel.startsWith(d.first) && d.first.size() > bestLen) { best = d.second; bestLen = d.first.size(); }
    return best;
}

// ── The contexts (A9) ──────────────────────────────────────────────────────────────────────────
// information_model.md §2 (the four contexts, R-CTX-1) and §4.1's Context column, with R13's placements of the rows
// once marked "to place in Stage B" (docs/implementation/platform_b1_placements.md; the Solution Architect, 24 Nov
// 2026). Platform is the base, not a context; Shared is the Vocabulary areas every context may use (Q27). Contexts are
// tagged, not foldered, so these tables sit beside the ring tables and are read the same way: a file's own entry,
// else its directory's (longest prefix wins); a C++ file in neither has no context and fails the test.
enum Context { NoContext = -1, CtxPlatform = 0, CtxShared, CtxAcquisition, CtxDiagnostics, CtxCoaching, CtxHub };

const char *contextName(int c)
{
    static const char *n[] = { "Platform", "Shared", "Acquisition", "Diagnostics", "Coaching", "Domain + Application" };
    return c >= 0 && c <= 5 ? n[c] : "no context";
}

// R-CTX-1's order: Acquisition → Diagnostics → Coaching. The hub, Platform and Shared are not in it.
int contextOrder(int c)
{
    return c == CtxAcquisition ? 0 : c == CtxDiagnostics ? 1 : c == CtxCoaching ? 2 : -1;
}

// Directory → context (IM §4.1's Context column). Longest prefix wins.
const QVector<QPair<QString, int>> &dirContexts()
{
    static const QVector<QPair<QString, int>> t{
        // The Vocabulary areas, one by one: a new area has no context until it is placed.
        { QStringLiteral("Vocabulary/Analysis/"), CtxDiagnostics },
        { QStringLiteral("Vocabulary/Metrics/"), CtxDiagnostics },
        { QStringLiteral("Vocabulary/Recording/"), CtxAcquisition },     // the Recording contract's types, frame_decode with them
        { QStringLiteral("Vocabulary/Rig/"), CtxAcquisition },           // the rig's value types, part of its contract (RING-VOCABULARY)
        { QStringLiteral("Vocabulary/LaunchMonitor/"), CtxAcquisition }, // the reading types
        { QStringLiteral("Vocabulary/Identity/"), CtxShared },
        { QStringLiteral("Vocabulary/Club/"), CtxShared },
        { QStringLiteral("Vocabulary/Common/"), CtxShared },
        { QStringLiteral("Core/"), CtxPlatform },                       // Platform by its directory (R4); the device enumerator below
        { QStringLiteral("Pose/"), CtxDiagnostics },
        { QStringLiteral("Club/"), CtxDiagnostics },
        { QStringLiteral("Ball/"), CtxDiagnostics },
        { QStringLiteral("Body/"), CtxDiagnostics },                    // R13
        { QStringLiteral("Wrist/"), CtxDiagnostics },                   // R13
        { QStringLiteral("Skeleton3d/"), CtxDiagnostics },              // R13
        { QStringLiteral("Kinematics/"), CtxDiagnostics },              // with the Kalman smoother (R2, R13)
        { QStringLiteral("Timeline/"), CtxDiagnostics },
        { QStringLiteral("IMU/"), CtxDiagnostics },                     // golf fusion; the signal-level files and device back-ends below
        { QStringLiteral("Analysis/"), CtxDiagnostics },                // the pipeline and the stages; the MP4 reader below
        // The whole of Diagnostics, its derived facts and their series/ folder with it: one entry, so a re-cut of its
        // folders (B1.19) re-keys nothing here. The drill pack is named below.
        { QStringLiteral("Diagnostics/"), CtxDiagnostics },
        { QStringLiteral("Coaching/"), CtxCoaching },                   // the Coaching context's folder, empty until its first file
        { QStringLiteral("LaunchMonitor/"), CtxAcquisition },           // the connectors (R5, R13)
        { QStringLiteral("LaunchMonitor/inferred/"), CtxDiagnostics },  // the inferred reads (R5, R13)
        { QStringLiteral("Buffer/"), CtxAcquisition },                  // the ring and the stream types
        { QStringLiteral("Video/"), CtxAcquisition },
        { QStringLiteral("Ppcp/"), CtxAcquisition },
        { QStringLiteral("Audio/"), CtxAcquisition },                   // the input and the acoustic shot detector (R13); the output below
        { QStringLiteral("DomainModel/"), CtxHub },
        { QStringLiteral("App/"), CtxHub },
        { QStringLiteral("Stores/"), CtxHub },                          // the stores (R6)
        // The whole of Gui: presentation, with Gui/cameras, Gui/imu and Gui/shot's capture services, which stay in the
        // hub until Stage D splits capture (the deferral IM §4.1 records); app_info with them (R13).
        { QStringLiteral("Gui/"), CtxHub },
        { QStringLiteral("LLM/"), CtxHub },                             // R13, with STT, TTS, Secrets and Update
        { QStringLiteral("STT/"), CtxHub },
        { QStringLiteral("TTS/"), CtxHub },
        { QStringLiteral("Secrets/"), CtxHub },
        { QStringLiteral("Update/"), CtxHub },
    };
    return t;
}

// The files whose context is not their directory's. Path under src/ without the extension.
const QHash<QString, int> &fileContexts()
{
    static const QHash<QString, int> t{
        { QStringLiteral("Core/device_enumerator"), CtxAcquisition },        // R13
        { QStringLiteral("Analysis/mp4_frame_reader"), CtxHub },             // R13
        { QStringLiteral("Pose/motion_capture_probe"), CtxHub },             // R13: the hardware probe behind a setting
        { QStringLiteral("Audio/audio_output"), CtxHub },                    // R13: Audio's output
        { QStringLiteral("Audio/audio_output_base"), CtxHub },
        { QStringLiteral("Audio/ting_player"), CtxHub },
        // The drill pack stays Diagnostics until no Diagnostics file includes it; then Coaching (IM §2, "The packs").
        // Named, though its directory says the same, so that day is a one-line change.
        { QStringLiteral("Diagnostics/content/drill_pack"), CtxDiagnostics },
        // IMU: the device-level, calibration-procedure and signal-level files (IM §2's Acquisition row, L2; RING-RULES).
        { QStringLiteral("IMU/imu_calibration"), CtxAcquisition },
        { QStringLiteral("IMU/trunk_angles"), CtxAcquisition },
        { QStringLiteral("IMU/trunk_stand_tall"), CtxAcquisition },
        { QStringLiteral("IMU/orientation_filter"), CtxAcquisition },
        { QStringLiteral("IMU/iorientation_filter"), CtxAcquisition },
        { QStringLiteral("IMU/eskf_orientation_filter"), CtxAcquisition },
        { QStringLiteral("IMU/impact_detector"), CtxAcquisition },
        { QStringLiteral("IMU/hm_unit_id"), CtxAcquisition },
        { QStringLiteral("IMU/hm_session_types"), CtxAcquisition },
        { QStringLiteral("IMU/hm_capture_provenance"), CtxAcquisition },
        { QStringLiteral("IMU/hm_sample_convert"), CtxAcquisition },
        { QStringLiteral("IMU/hm_skew_stats"), CtxAcquisition },
        { QStringLiteral("IMU/trunk_ceremony"), CtxAcquisition },
        { QStringLiteral("IMU/trunk_ceremony_file"), CtxAcquisition },
        { QStringLiteral("IMU/imu_role_map"), CtxAcquisition },              // the role rules (rig_design.md §5: Rules, Acquisition)
        // IMU: the device back-ends (R13).
        { QStringLiteral("IMU/ble_adapter_pool"), CtxAcquisition },
        { QStringLiteral("IMU/ble_imu_transport"), CtxAcquisition },
        { QStringLiteral("IMU/imu_base"), CtxAcquisition },
        { QStringLiteral("IMU/imu_capabilities"), CtxAcquisition },
        { QStringLiteral("IMU/imu_factory"), CtxAcquisition },
        { QStringLiteral("IMU/imu_io_worker"), CtxAcquisition },
        { QStringLiteral("IMU/imu_sample_tap"), CtxAcquisition },
        { QStringLiteral("IMU/hm_session_worker"), CtxAcquisition },
        { QStringLiteral("IMU/wt9011dcl"), CtxAcquisition },
        { QStringLiteral("IMU/wt9011dcl_ble"), CtxAcquisition },
        { QStringLiteral("IMU/wt9011dcl_base"), CtxAcquisition },
        { QStringLiteral("IMU/wt901_config_check"), CtxAcquisition },
    };
    return t;
}

int contextOf(const QString &rel)
{
    const auto &files = fileContexts();
    const auto  f     = files.constFind(stemOf(rel));
    if (f != files.cend()) return f.value();
    int best = NoContext, bestLen = -1;
    for (const auto &d : dirContexts())
        if (rel.startsWith(d.first) && d.first.size() > bestLen) { best = d.second; bestLen = d.first.size(); }
    return best;
}

// The hub's contracts: the Domain model headers a context may include (R-CTX-1; Q26, "contracts, not owners"; R13's
// five, ruled by the Solution Architect, 24 Nov 2026; rig_commands.h, by the Rig design addendum's decision 1,
// ruled 25 Nov 2026; and rig_calibration_sink.h, by the Rig design's §6 rule 3, PR-35). Q26's test for each: it
// declares only interfaces and value types, and no owner class or service.
// Any other header joins by a ruling, when a context first needs it.
struct HubContract {
    const char *stem;
    const char *why;
};
const QVector<HubContract> &hubContracts()
{
    static const QVector<HubContract> t{
        { "DomainModel/recording_source", "RecordingSource: an immutable value, a ShotRef and the reader the Shot was given" },
        { "DomainModel/recording_reader", "RecordingReader, an interface, and its value types (LoadedRecording, RecordingLoadOptions)" },
        { "DomainModel/recording_repository", "RecordingRepository, an interface, and the value types its calls carry" },
        { "DomainModel/shot_command_values", "the Shot's commands' value types (LabelCorrectionNote, SessionIntentEdit, …)" },
        { "DomainModel/session_input", "the session's typed input, value types (DeclaredFocus, IntentRun, SessionInput)" },
        // Joined by the Rig design addendum's decision 1 (the Solution Architect, 25 Nov 2026; platform refactor C-5a.1).
        { "DomainModel/rig_commands", "the Rig's commands: interfaces the Rig implements (RigCameraCommands, RigSensorCommands, RigLearningCommands), and a value type (RigDeviceLabel); it includes only Vocabulary/Rig (the sensor commands' SensorFactsTable and RoleClaim among them), Vocabulary/Common/segment_role.h for the role type, Identity and Qt" },
        // Joined by the Rig design's §6 rule 3 (the Solution Architect, 24 Nov 2026, PR-35; platform refactor C-6b.2).
        { "DomainModel/rig_calibration_sink", "the Rig's calibration sink: one interface the Rig implements (RigCalibrationSink: commit a record, clear one), which the sensors' device objects call; it includes only Vocabulary/Rig" },
    };
    return t;
}

bool isHubContract(const QString &target)
{
    const QString s = stemOf(target);
    for (const auto &c : hubContracts())
        if (s == QLatin1String(c.stem)) return true;
    return false;
}

// A9: why an include from context `from` into context `to` breaks R-CTX-1, or empty when it doesn't.
QString contextBreach(int from, int to, const QString &target)
{
    if (from == to || to == CtxPlatform || to == CtxShared) return {};   // the base is everyone's
    if (from == CtxPlatform || from == CtxShared)
        return QStringLiteral("R-CTX-1 (Q27): a %1 file includes %2's %3; Shared and Platform never depend outward")
            .arg(QLatin1String(contextName(from)), QLatin1String(contextName(to)), target);
    if (from == CtxHub) return {};                                        // the hub composes every context (Q26)
    if (to == CtxHub)
        return isHubContract(target)
                   ? QString()
                   : QStringLiteral("R-CTX-1 (Q26): %1 reaches Domain + Application past its contracts: includes %2, "
                                    "which is not in hubContracts()").arg(QLatin1String(contextName(from)), target);
    if (contextOrder(from) < contextOrder(to))
        return QStringLiteral("R-CTX-1: %1 includes the later context %2: %3")
            .arg(QLatin1String(contextName(from)), QLatin1String(contextName(to)), target);
    return {};
}

int g_contextCrossings = 0;   // includes that cross a context (A9 reads each); reset after the fixtures

// ── A2: the session- and athlete-scoped C++ types QML must not create ──────────────────────────
const QRegularExpression &scopedTypeRe()
{
    // data/seam_inventory.md "C++ types QML instantiates": the ones whose data is a session's or an
    // athlete's. View-local helpers (ChartMetrics, TimelineLabels, ShotFilterProxyModel, …) stay.
    static const QRegularExpression re(QStringLiteral(
        R"((?:^|[^\w.])(SessionDiagnosticsModel|SessionSeriesModel|LmSessionModel|Charts\w*Presenter|TrustPresenter|SwingDataSource)\s*\{)"));
    return re;
}

// ── A3: folder-name parsing, allowed only in the identity owners ──────────────────────────────
bool a3Allowed(const QString &rel)
{
    const QString stem = stemOf(rel);
    return stem == QLatin1String("Stores/swing_paths")
        || stem.endsWith(QLatin1String("/session_identity"));     // step 2's SessionIdentity
}

// ── A4: session / athlete file names and their one owner (03 §7) ───────────────────────────────
struct OwnedFile {
    const char *name;    // as printed
    const char *re;      // the file name; a literal that IS it, or a path ending in it, is a finding
    const char *owner;   // the file (stem under src/) allowed to spell it; "" = none yet
};
const QVector<OwnedFile> &ownedFiles()
{
    // EVERY FILE-SESS AND FILE-ATH NAME (information_model.md §8.1), owned by SessionFiles / AthleteFiles
    // (IM-S2-6: DEC-160; complete since step 2.8b). A writer outside the repositories (the report, the trunk
    // ceremony, the diagnostics model) calls the owner's name function; it never spells the name itself.
    static const QVector<OwnedFile> t{
        // the session folder (FILE-SESS-*)
        { "session.json",       R"(session\.json)",                           "Stores/session_files" },   // FILE-SESS-01 (step 2.2)
        { "session_input.json", R"(session_input\.json)",                     "Stores/session_files" },   // FILE-SESS-02 (step 2.5: SessionDiagnosticsFiles' names)
        { "diagnostics.json",   R"(diagnostics\.json)",                       "Stores/session_files" },   // FILE-SESS-03, -12 (step 2.5)
        { "club_baseline.json", R"(club_baseline\.json)",                     "Stores/session_files" },   // FILE-SESS-04 (step 2.5)
        { "work_ons.json",      R"(work_ons\.json)",                          "Stores/session_files" },   // FILE-SESS-05 (step 2.5)
        { "archived.json",      R"(archived\.json)",                          "Stores/session_files" },   // FILE-SESS-06 (step 2.6)
        { "report_meta.json",   R"(report_meta\.json)",                       "Stores/session_files" },   // FILE-SESS-07 (D9: names now; writes through SessionRepository since 5.6a)
        { "report_input.json",  R"(report_input\.json)",                      "Stores/session_files" },   // FILE-SESS-13 (step 5.6a)
        { "*_session-report.pdf", R"((?:[^/]*_)?session-report\.pdf)",        "Stores/session_files" },   // FILE-SESS-08 (D9)
        { "report-stills/",     R"(report-stills/?)",                          "Stores/session_files" },   // FILE-SESS-09 (D9; in the cache)
        { ".pinpoint-last-swing", R"(\.pinpoint-last-swing)",                 "Stores/session_files" },   // FILE-SESS-10 (step 2.2)
        { "trunk_ceremony*.json", R"(trunk_ceremony(?:_[^/]*)?\.json)",       "Stores/session_files" },   // FILE-SESS-11 (names only; Studio/Rig writes it)
        // the athlete folder (FILE-ATH-*)
        { "athlete.json",       R"(athlete\.json)",                           "Stores/athlete_files" },   // FILE-ATH-01 (step 2.3: AthleteRepository's names)
        { "tendencies.json",    R"(tendencies\.json)",                        "Stores/athlete_files" },   // FILE-ATH-02 (step 2.5: names only; written by the work-ons controller until step 3)
        { "swing_themes*.json", R"(swing_themes(?:\.[^/]*)?\.json|swing_themes)","Stores/athlete_files" },   // FILE-ATH-03 (step 2.5: likewise)
        { "outcome_corrections.jsonl", R"(outcome_corrections\.jsonl)",       "Stores/athlete_files" },   // FILE-ATH-04 (the append: AthleteFiles::appendTuningLine)
        // the machine's rig (FILE-APP-07): its one store spells it (rig_design.md §4.4; platform refactor C-4)
        { "rig.json",           R"(rig\.json)",                               "Stores/rig_store" },
    };
    return t;
}

// ── A5 / A8: which files the rule reads, and what it looks for ─────────────────────────────────
bool isRulesIoDir(const QString &rel)
{
    if (rel.startsWith(QLatin1String("Analysis/"))) return ringOf(rel) == Rules;     // 03 §11 "Analysis rules"
    // B1.19 re-keyed the old folders' image: content/'s files from engine/ and norms/ by name (the packs' loaders,
    // from packs/, were never in it).
    static const char *const contentStems[] = {
        "Diagnostics/content/provider_leaf_p.", "Diagnostics/content/condition_reading.", "Diagnostics/content/norm_pack.",
        "Diagnostics/content/norm_provider.", "Diagnostics/content/file_norm_provider.", "Diagnostics/content/memory_norm_provider.",
        "Diagnostics/content/merged_norm_provider.", "Diagnostics/content/resource_norm_provider." };
    for (const char *s : contentStems)
        if (rel.startsWith(QLatin1String(s))) return true;
    return rel.startsWith(QLatin1String("Diagnostics/model/")) || rel.startsWith(QLatin1String("Diagnostics/derived/"))
        || rel.startsWith(QLatin1String("Diagnostics/engine/"));
}

// A5 (P11): the files allowed to touch the disk — the stores and file doors of src/Stores, and the Platform
// ring's own helpers (the atomic write, the folder lock, logging). A store door is part of its store, so it is
// exempt with the rest of src/Stores (R9); the IM names each door with its store.
bool a5Exempt(const QString &rel)
{
    return rel.startsWith(QLatin1String("Stores/")) || ringOf(rel) == Platform;
}

// EVERY HEADER IN src/Stores, the one explicit list (A13's store-header check reads all of it; the shot-ownership plan's
// phase 2b). A header missing from it, or an entry with no file, fails the tree check below. `repository`: a repository
// or a file door that implements one, which A5(b) counts outside the owners (the same set A5(b) counted before the list
// was made whole, so no count moved).
struct StoreHeader {
    const char *stem;
    bool        repository;
};
const QVector<StoreHeader> &storeHeaders()
{
    static const QVector<StoreHeader> t{
        { "Stores/athlete_cache_repository", false }, { "Stores/athlete_files", true },
        { "Stores/athlete_store", true },             { "Stores/ball_track_writer", false },
        { "Stores/capture_stream_json", false },
        { "Stores/capture_writers", false },          { "Stores/export_tone", false },
        { "Stores/ffmpeg_video_encoder", false },     { "Stores/firing_reader_store", false },
        // The library's own files (DomainModel/library_files.h): only the composition root constructs it, for Housekeeping
        // (the shot-ownership plan's phase 5, stage 5.4).
        { "Stores/library_files_store", false },
        // The settings-page converter's count and conversion run (DomainModel/library_conversion.h): constructed only by
        // the composition root (the shot-ownership plan's phase 5, stage 5.6); deleted with the converter at step 3.0.
        { "Stores/library_conversion_store", false },
        // The phase grid's file door (FILE-SHOT-07; platform refactor P-3): the model browser's folder read includes it (B1.14, R11).
        { "Stores/phase_grid_store", true },          { "Stores/ppsw_qt", false },
        { "Stores/recording_header", false },         { "Stores/recording_loader", true },
        { "Stores/rig_store", false },
        // A composition root reaches the packs and norms' owner through rule_data_install.h; the store implements
        // DomainModel/rule_data_repository (refactor step 3.2; D5: DEC-170).
        { "Stores/rule_data_install", false },        { "Stores/rule_data_store", true },
        { "Stores/sensor_stream_writer", false },     { "Stores/series_store", false },
        { "Stores/session_archiver", true },          { "Stores/session_diagnostics_files", true },
        // The diagnostics files' file work, moved out of session_diagnostics_files.h for the store (step 3.4a, J-42).
        { "Stores/session_diagnostics_io", true },    { "Stores/session_files", true },
        { "Stores/session_index_summary", false },
        { "Stores/session_report_io", false },        { "Stores/session_store", true },
        { "Stores/studio_profile_store", false },     { "Stores/swing_doc", true },
        { "Stores/swing_doc_internal", false },       { "Stores/swing_folder_reanalysis", false },
        { "Stores/swing_paths", false },              { "Stores/swing_store", true },
        { "Stores/swing_store_repository", true },    { "Stores/swing_video_writer", false },
        { "Stores/swing_zip_exporter", false },       { "Stores/video_encoder", false },
        // A tool's own inputs and outputs and the --out guard (the shot-ownership plan's phase 3).
        { "Stores/tool_files", false },
    };
    return t;
}

bool isStoreHeader(const QString &target)
{
    if (!target.startsWith(QLatin1String("Stores/"))) return false;
    const QString s = stemOf(target);
    for (const StoreHeader &h : storeHeaders())
        if (s == QLatin1String(h.stem)) return true;
    return false;
}

// A5 (P11): the repositories — the interfaces the domain model defines (P4) and the stores and file doors in
// src/Stores that implement them (storeHeaders()' `repository`). Only src/Stores and src/DomainModel (the owning
// objects) include one.
bool isRepositoryHeader(const QString &target)
{
    static const QSet<QString> domain{
        QStringLiteral("DomainModel/recording_repository"), QStringLiteral("DomainModel/recording_reader"),
        QStringLiteral("DomainModel/session_repository"),   QStringLiteral("DomainModel/athlete_repository"),
        // The packs and norms' door (refactor step 3.2; D5: DEC-170): RuleData includes the interface.
        QStringLiteral("DomainModel/rule_data_repository"),
        // The Rig's repository (FILE-APP-07; platform refactor C-4): only the Rig and its store include it.
        QStringLiteral("DomainModel/rig_repository"),
    };
    const QString s = stemOf(target);
    if (domain.contains(s)) return true;
    for (const StoreHeader &h : storeHeaders())
        if (h.repository && s == QLatin1String(h.stem)) return true;
    return false;
}

// A10 (rig_design.md §6 rule 8): the files that may include the Rig's header, DomainModel/rig.h.
bool mayIncludeRig(const QString &rel)
{
    const QString s = stemOf(rel);
    return s == QLatin1String("DomainModel/rig") || s == QLatin1String("Gui/main") || rel.startsWith(QLatin1String("App/"))
        || s == QLatin1String("Gui/app/rig_presenter") || s == QLatin1String("Stores/rig_store");
}

// A5: the line with its pure path text blanked (not access): QDir's path-string statics and enum values, a
// temporary QDir asked only for a path or its name, and a temporary QFileInfo asked only for a path or a name part.
QString withoutPathText(const QString &line)
{
    static const QRegularExpression dirPure(QStringLiteral(
        R"(\bQDir::(?:cleanPath|separator|toNativeSeparators|fromNativeSeparators|isAbsolutePath|isRelativePath|listSeparator|[A-Z]\w*)\b)"));
    static const QRegularExpression infoName(QStringLiteral(
        R"(\bQFileInfo\s*\((?:[^()]|\([^()]*\))*\)\s*\.\s*(?:fileName|baseName|completeBaseName|suffix|completeSuffix|path|absolutePath|filePath|absoluteFilePath)\s*\(\s*\))"));
    static const QRegularExpression dirName(QStringLiteral(
        R"(\bQDir\s*\((?:[^()]|\([^()]*\))+\)\s*\.\s*(?:dirName|path|absolutePath|filePath|absoluteFilePath|relativeFilePath)\s*\()"));
    QString l = line;
    l.replace(infoName, QStringLiteral(" "));
    l.replace(dirName, QStringLiteral(" ("));
    l.replace(dirPure, QStringLiteral(" "));
    return l;
}

// A8: the settings handle. It is Platform (R3), so the ring test below would pass it; it is matched by name.
bool isSettingsHandle(const QString &target)
{
    return stemOf(target) == QLatin1String("Core/pp_settings");
}

// An include that takes src/Analysis past the Recording contract (A8).
bool isAcquisitionOrAppState(const QString &target)
{
    const QString s = stemOf(target);
    // named application state, matched before the ring test so that a file's ring never hides it
    if (isSettingsHandle(target) || s == QLatin1String("App/studio_profile")
        || s == QLatin1String("Core/device_enumerator"))
        return true;
    const int r = ringOf(target);
    if (target.startsWith(QLatin1String("Gui/"))) return true;            // application state, live controllers
    if (r != Adapters) return false;
    static const QStringList acq{ QStringLiteral("Buffer/"), QStringLiteral("Video/"), QStringLiteral("Audio/"),
                                  QStringLiteral("Ppcp/"), QStringLiteral("IMU/"), QStringLiteral("LaunchMonitor/") };
    for (const QString &d : acq)
        if (target.startsWith(d)) return true;
    return false;
}

// ── Source text: Source, strip(), makeSource(), lineAt() are in lint_source_text.h (shared with namespace_collision_test)
using pp_lint::Source;
using pp_lint::isIdent;
using pp_lint::strip;
using pp_lint::makeSource;
using pp_lint::lineAt;

// ── Include resolution (A1, A8) ────────────────────────────────────────────────────────────────
struct Tree {
    QSet<QString>               files;      // every C++ path under src/
    QHash<QString, QStringList> byName;     // basename → paths
};

QString resolve(const Tree &t, const QString &from, const QString &inc)
{
    const QString dir = from.contains(QLatin1Char('/')) ? from.left(from.lastIndexOf(QLatin1Char('/'))) : QString();
    const QStringList tries{ QDir::cleanPath(dir + QLatin1Char('/') + inc), QDir::cleanPath(inc),
                             QDir::cleanPath(QStringLiteral("Gui/") + inc) };
    for (const QString &c : tries)
        if (t.files.contains(c)) return c;
    // bare includes resolve through the build's include paths: by basename, when it is unique
    const QStringList same = t.byName.value(inc.mid(inc.lastIndexOf(QLatin1Char('/')) + 1));
    return same.size() == 1 ? same.first() : QString();
}

const QRegularExpression &includeRe()
{
    static const QRegularExpression re(QStringLiteral(R"re(^\s*#\s*include\s*"([^"]+)")re"));
    return re;
}

// ── A7: function lengths (size_table.py's heuristic) ──────────────────────────────────────────
struct Function {
    QString name;
    int     line = 0, length = 0;
};

QVector<Function> functions(const QString &code)
{
    static const QRegularExpression sigEnd(QStringLiteral(R"(\)(?:\s|const|noexcept|override|final)*$)"));
    static const QRegularExpression ctrl(QStringLiteral(R"(\b(?:if|for|while|switch|catch|return|else|do)\s*$)"));
    static const QRegularExpression opener(QStringLiteral(R"([=,(]\s*$)"));
    static const QRegularExpression nameRe(QStringLiteral(R"(([~\w:]+)\s*$)"));
    static const QStringList notNames{ QStringLiteral("if"), QStringLiteral("for"), QStringLiteral("while"),
                                       QStringLiteral("switch"), QStringLiteral("catch"), QStringLiteral("return"),
                                       QStringLiteral("sizeof"), QStringLiteral("decltype"), QStringLiteral("Q_ASSERT") };
    QVector<Function>               out;
    QVector<QPair<QString, int>>    stack;      // (function name or "", offset of '{')
    QVector<int>                    lineOf(code.size() + 1);
    int ln = 1;
    for (int k = 0; k < code.size(); ++k) { lineOf[k] = ln; if (code.at(k) == QLatin1Char('\n')) ++ln; }
    lineOf[code.size()] = ln;
    auto inFunction = [&] { for (const auto &s : stack) if (!s.first.isEmpty()) return true; return false; };
    for (int i = 0; i < code.size(); ++i) {
        const QChar ch = code.at(i);
        if (ch == QLatin1Char('{')) {
            QString fn;
            // the signature: back to the previous statement boundary (; { or } outside parentheses), so a
            // long parameter list is never cut off (size_table.py looks back a fixed 240 characters)
            int from = i - 1;
            for (int paren = 0; from >= 0; --from) {
                const QChar c = code.at(from);
                if (c == QLatin1Char(')')) ++paren;
                else if (c == QLatin1Char('(')) --paren;
                else if (paren <= 0 && (c == QLatin1Char(';') || c == QLatin1Char('{') || c == QLatin1Char('}'))) break;
            }
            const QString before = code.mid(from + 1, i - from - 1);
            int e = before.size();
            while (e > 0 && before.at(e - 1).isSpace()) --e;
            const QString stripped = before.left(e);
            const QChar last = stripped.isEmpty() ? QChar() : stripped.back();
            if ((last == QLatin1Char(')') || last == QLatin1Char('t') || last == QLatin1Char('e') || last == QLatin1Char('l'))
                && sigEnd.match(stripped.right(60)).hasMatch() && !inFunction()) {
                const int close = stripped.lastIndexOf(QLatin1Char(')'));
                int d = 0, j = close;
                for (; j >= 0; --j) {
                    if (stripped.at(j) == QLatin1Char(')')) ++d;
                    else if (stripped.at(j) == QLatin1Char('(') && --d == 0) break;
                }
                QString tail = j > 0 ? stripped.left(j) : QString();
                while (!tail.isEmpty() && tail.back().isSpace()) tail.chop(1);
                if (tail.endsWith(QLatin1Char(']'))) tail = QStringLiteral("if");         // a lambda
                if (!ctrl.match(tail).hasMatch() && !opener.match(tail).hasMatch()) {
                    const auto m = nameRe.match(tail);
                    if (m.hasMatch() && !notNames.contains(m.captured(1))) fn = m.captured(1);
                }
            }
            stack.append({ fn, i });
        } else if (ch == QLatin1Char('}')) {
            if (stack.isEmpty()) continue;
            const auto top = stack.takeLast();
            if (!top.first.isEmpty() && !inFunction())
                out.append({ top.first, lineOf[top.second], lineOf[i] - lineOf[top.second] + 1 });
        }
    }
    return out;
}

constexpr int kMaxFunctionLines = 300;

// ── The rules ──────────────────────────────────────────────────────────────────────────────────
QVector<Finding> scan(const Source &s, const Tree &tree)
{
    QVector<Finding> out;
    const QString   &rel = s.rel;

    if (s.qml) {
        // A2 — a scoped C++ type created in QML
        auto it = scopedTypeRe().globalMatch(s.code);
        while (it.hasNext()) {
            const auto m = it.next();
            out.append({ QStringLiteral("A2"), lineAt(s.code, m.capturedStart(1)),
                         m.captured(1) + QStringLiteral(" is session/athlete-scoped: QML reads it from its owner, never creates it") });
        }
    } else {
        const int ring = ringOf(rel);
        // A1 / A5 / A8 / A9 — includes
        for (int li = 0; li < s.litLines.size(); ++li) {
            const auto m = includeRe().match(s.litLines.at(li));
            if (!m.hasMatch()) continue;
            const QString target = resolve(tree, rel, m.captured(1));
            if (target.isEmpty()) continue;                       // a system / third-party / generated header
            const int tr = ringOf(target);
            if (ring >= 0 && tr > ring)
                out.append({ QStringLiteral("A1"), li + 1,
                             QStringLiteral("%1 → %2: includes %3").arg(QLatin1String(ringName(ring)),
                                                                         QLatin1String(ringName(tr)), target) });
            else if ((ring == Adapters || rel.startsWith(QLatin1String("Vocabulary/Recording/")))
                     && !rel.startsWith(QLatin1String("Gui/")) && target.startsWith(QLatin1String("Gui/")))
                out.append({ QStringLiteral("A1"), li + 1,
                             QStringLiteral("an adapter outside Gui reaches the UI (DEC-146): includes %1").arg(target) });
            if (!a5Exempt(rel) && !rel.startsWith(QLatin1String("DomainModel/")) && isRepositoryHeader(target))
                out.append({ QStringLiteral("A5"), li + 1,
                             QStringLiteral("includes %1: a repository outside its owner (P11: reach the object, never its repository)").arg(target) });
            if (rel.startsWith(QLatin1String("Analysis/")) && isAcquisitionOrAppState(target))
                out.append({ QStringLiteral("A8"), li + 1,
                             QStringLiteral("Analysis reaches past the Recording contract: includes %1").arg(target) });
            else if ((ring == Vocabulary || ring == Rules || ring == DomainModel) && isSettingsHandle(target))
                out.append({ QStringLiteral("A8"), li + 1,
                             QStringLiteral("%1 reads application state: includes %2 (the settings handle; R3)")
                                 .arg(QLatin1String(ringName(ring)), target) });
            // A9 — R-CTX-1: the contexts' order, the hub's contracts, and a base that never depends outward
            const int cs = contextOf(rel), ct = contextOf(target);
            if (cs != NoContext && ct != NoContext && cs != ct) {
                ++g_contextCrossings;
                const QString why = contextBreach(cs, ct, target);
                if (!why.isEmpty()) out.append({ QStringLiteral("A9"), li + 1, why });
            }
            // A10 — the Rig's header, only where the Rig is held
            if (stemOf(target) == QLatin1String("DomainModel/rig") && !mayIncludeRig(rel))
                out.append({ QStringLiteral("A10"), li + 1,
                             QStringLiteral("includes %1: only the composition root, app.rig and the Rig's store hold the Rig "
                                            "(rig_design.md §6 rule 8)").arg(target) });
        }
        // A5 — file or directory access outside the repositories (P11); in a rules directory, its old message
        if (!a5Exempt(rel)) {
            static const QRegularExpression io(QStringLiteral(
                R"(\b(?:QFile|QSaveFile|QDir|QFileInfo|QDirIterator|QTemporaryFile|QTemporaryDir|atomicWrite\w*|FolderLock)\b|\bstd::[io]?fstream\b|\bfopen\s*\()"));
            static const QRegularExpression includeLine(QStringLiteral(R"(^\s*#\s*include\b)"));
            const bool rules = isRulesIoDir(rel);
            for (int li = 0; li < s.codeLines.size(); ++li) {
                if (includeLine.match(s.codeLines.at(li)).hasMatch()) continue;     // <QFile> is not access; its uses are
                const auto m = io.match(withoutPathText(s.codeLines.at(li)));
                if (m.hasMatch())
                    out.append({ QStringLiteral("A5"), li + 1,
                                 m.captured(0) + (rules ? QStringLiteral(": file I/O in a rules directory (repositories load, rules compute)")
                                                        : QStringLiteral(": file access outside the repositories (P11: an object's persistence is its own)")) });
            }
        }
        // A6 — QVariantMap / QVariantList on the QML boundary
        if (rel.endsWith(QLatin1String(".h")) || rel.endsWith(QLatin1String(".hpp"))) {
            static const QRegularExpression inv(QStringLiteral(R"(\bQ_INVOKABLE\b)"));
            static const QRegularExpression var(QStringLiteral(R"(\bQVariant(?:Map|List)\b)"));
            static const QRegularExpression prop(QStringLiteral(R"(\bQ_PROPERTY\s*\(\s*(?:const\s+)?[\w:<>]*QVariant(?:Map|List)\b)"));
            auto it = inv.globalMatch(s.code);
            while (it.hasNext()) {
                const auto m   = it.next();
                int        end = m.capturedEnd();
                while (end < s.code.size() && s.code.at(end) != QLatin1Char(';') && s.code.at(end) != QLatin1Char('{')) ++end;
                if (var.match(s.code.mid(m.capturedEnd(), end - m.capturedEnd())).hasMatch())
                    out.append({ QStringLiteral("A6"), lineAt(s.code, m.capturedStart()),
                                 QStringLiteral("Q_INVOKABLE with a QVariantMap/QVariantList: a typed value (Q_GADGET) or a list model") });
            }
            auto pt = prop.globalMatch(s.code);
            while (pt.hasNext()) {
                const auto m = pt.next();
                out.append({ QStringLiteral("A6"), lineAt(s.code, m.capturedStart()),
                             QStringLiteral("Q_PROPERTY of a QVariantMap/QVariantList: a typed value (Q_GADGET) or a list model") });
            }
            // public slots and signals: QML calls and receives them too. A section runs from its label to
            // the next access label or the end of the class; only its declarations (depth 0) count.
            static const QRegularExpression label(QStringLiteral(
                R"(\b(?:(public|protected|private)\s*(slots|Q_SLOTS)?|(signals|Q_SIGNALS))\s*:(?!:))"));
            QVector<QRegularExpressionMatch> labels;
            for (auto lt = label.globalMatch(s.code); lt.hasNext();) labels.append(lt.next());
            for (int k = 0; k < labels.size(); ++k) {
                const auto &m = labels.at(k);
                const bool qmlSeen = !m.captured(3).isEmpty()
                                  || (m.captured(1) == QLatin1String("public") && !m.captured(2).isEmpty());
                if (!qmlSeen) continue;
                const int stop = k + 1 < labels.size() ? labels.at(k + 1).capturedStart() : s.code.size();
                int       depth = 0, segStart = m.capturedEnd();
                auto      judge = [&](int a, int b) {
                    const QString seg = s.code.mid(a, b - a);
                    if (!seg.contains(QLatin1Char('(')) || seg.contains(QLatin1String("Q_INVOKABLE"))
                        || seg.contains(QLatin1String("Q_PROPERTY")) || !var.match(seg).hasMatch())
                        return;
                    int first = a;
                    while (first < b && s.code.at(first).isSpace()) ++first;
                    out.append({ QStringLiteral("A6"), lineAt(s.code, first),
                                 QStringLiteral("%1 with a QVariantMap/QVariantList: a typed value (Q_GADGET) or a list model")
                                     .arg(m.captured(3).isEmpty() ? QStringLiteral("public slot") : QStringLiteral("signal")) });
                };
                for (int c = m.capturedEnd(); c < stop; ++c) {
                    const QChar ch = s.code.at(c);
                    if (ch == QLatin1Char('{')) {
                        if (depth == 0) judge(segStart, c);
                        ++depth;
                    } else if (ch == QLatin1Char('}')) {
                        if (depth == 0) break;                          // the end of the class
                        if (--depth == 0) segStart = c + 1;
                    } else if (ch == QLatin1Char(';') && depth == 0) {
                        judge(segStart, c);
                        segStart = c + 1;
                    }
                }
            }
        }
        // A7 — a function over 300 lines in rings 1–2
        if (ring == Vocabulary || ring == Rules)
            for (const Function &f : functions(s.code))
                if (f.length > kMaxFunctionLines)
                    out.append({ QStringLiteral("A7"), f.line,
                                 QStringLiteral("%1 is %2 lines (over %3)").arg(f.name).arg(f.length).arg(kMaxFunctionLines) });
    }

    // A3 — folder-name parsing (C++ and QML/JS)
    if (!a3Allowed(rel)) {
        static const QString      wrap = QStringLiteral(R"((?:(?:QLatin1Char|QChar|QStringLiteral|QLatin1String|QLatin1StringView)\(\s*)?u?)");
        static const QRegularExpression us(QStringLiteral(R"(\b(lastIndexOf|section|split)\(\s*)") + wrap + QStringLiteral(R"(['"]_['"])"));
        static const QRegularExpression swingPrefix(QStringLiteral(R"(\bstartsWith\(\s*)") + wrap + QStringLiteral(R"("swing_")"));
        static const QRegularExpression left10(QStringLiteral(R"((\w+)(\(\))?\s*\.(?:left|first)\(\s*10\s*\))"));
        static const QRegularExpression nameish(QStringLiteral(R"((?i)name|session|dir)"));
        static const QRegularExpression swingGlob(QStringLiteral(R"re("swing_\*)re"));
        static const QRegularExpression dateRe(QStringLiteral(R"re(\\{1,2}d\{4\}-\\{1,2}d\{2\}-\\{1,2}d\{2\})re"));
        for (int li = 0; li < s.litLines.size(); ++li) {
            const QString &l = s.litLines.at(li);
            auto u = us.globalMatch(l);
            while (u.hasNext()) {
                const auto m = u.next();
                out.append({ QStringLiteral("A3"), li + 1,
                             m.captured(1) + QStringLiteral("('_'): a number parsed out of a folder name — SwingPaths / SessionIdentity") });
            }
            auto p = swingPrefix.globalMatch(l);
            while (p.hasNext()) {
                p.next();
                out.append({ QStringLiteral("A3"), li + 1,
                             QStringLiteral("startsWith(\"swing_\"): a folder name tested by its prefix — SwingPaths") });
            }
            auto g = swingGlob.globalMatch(l);
            while (g.hasNext()) {
                g.next();
                out.append({ QStringLiteral("A3"), li + 1,
                             QStringLiteral("\"swing_*\": swings found by their folder-name pattern — SwingPaths") });
            }
            auto r = dateRe.globalMatch(l);
            while (r.hasNext()) {
                r.next();
                out.append({ QStringLiteral("A3"), li + 1,
                             QStringLiteral("\\d{4}-\\d{2}-\\d{2}: a date parsed out of a folder name by a regex — SessionIdentity") });
            }
            auto d = left10.globalMatch(l);
            while (d.hasNext()) {
                const auto m = d.next();
                const bool dated = l.contains(QLatin1String("fileName()")) || l.contains(QLatin1String("dirName()"))
                                || l.contains(QLatin1String("QDate::fromString")) || nameish.match(m.captured(1)).hasMatch();
                if (dated)
                    out.append({ QStringLiteral("A3"), li + 1,
                                 QStringLiteral("left(10): a date read from a folder name — SessionIdentity") });
            }
        }
    }

    // A4 — a session / athlete file name outside its owner
    {
        const QString stem = stemOf(rel);
        for (const OwnedFile &o : ownedFiles()) {
            if (stem == QLatin1String(o.owner)) continue;
            const QRegularExpression re(QStringLiteral("^(?:.*/)?(?:%1)$").arg(QLatin1String(o.re)));
            for (const auto &str : s.strings)
                if (re.match(str.second).hasMatch())
                    out.append({ QStringLiteral("A4"), str.first,
                                 QStringLiteral("\"%1\" spelled outside its owner (%2)")
                                     .arg(str.second, *o.owner ? QString::fromLatin1(o.owner) : QStringLiteral("its repository, step 2")) });
        }
    }
    return out;
}

int countRule(const QVector<Finding> &fs, const char *rule)
{
    int n = 0;
    for (const auto &f : fs) n += f.rule == QLatin1String(rule) ? 1 : 0;
    return n;
}

// ── A13: the ownership lint, locked by scope (the shot-ownership plan's phase 2b) ───────────────────────────────
enum OwnCheck { OwnWriters, OwnSwingStore, OwnStoreHeaders, OwnQml, OwnFolder, OwnFileNames, OwnCppChecks, OwnPython = OwnCppChecks };

const char *ownCheckName(int c)
{
    static const char *n[] = { "writers", "SwingStore", "store headers", "QML", "folder()", "file names", "Python" };
    return c >= 0 && c <= OwnPython ? n[c] : "?";
}

// A shot file's name, as a string spells it (the file names check in C++ and QML, and the Python check): the document
// (swing.ppsw, swing.json, *.ppsw), its sidecars (swing_summary.json, swing_phasegrid.json), the truth (truth.json,
// truth_dtl.json), thumb.jpg, *.ballbase.f32.
const QRegularExpression &shotFileNameRe()
{
    static const QRegularExpression re(QStringLiteral(
        R"((?:^|[/\\*])(?:swing\.ppsw|swing\.json|swing_summary\.json|swing_phasegrid\.json|truth\.json|truth_dtl\.json|)"
        R"(thumb\.jpg)$|\.ppsw$|\.ballbase\.f32$)"));
    return re;
}

// The phases of the shot-ownership plan a pending scope may wait on (its scope table; phase 7 is step 3.0).
bool isOwnershipPhase(const QString &p)
{
    static const QStringList t{ QStringLiteral("4a"), QStringLiteral("4b"), QStringLiteral("4c"),
                                QStringLiteral("4d"), QStringLiteral("6"),  QStringLiteral("7") };
    return t.contains(p);
}

// THE SCOPES. One row per folder that holds C++ or QML under src/ and under tools/ (phase 3): each of the six C++/QML
// checks LOCKED ("", zero findings and nothing to excuse one) or PENDING, the phase of the shot-ownership plan that
// cleans it. A row is never a file, a count or a reason, and the locked set only grows: a pending check that scans clean
// fails until its row says "". Outside every row, the owners themselves: src/DomainModel, src/Stores, the composition
// root Gui/main.cpp, and the safe write's own home, Core/atomic_write (that file pair only: the rest of Core/ has its row).
struct OwnScope {
    const char *scope;
    const char *phase[OwnCppChecks];   // writers, SwingStore, store headers, QML, folder(), file names
};
#define LOCKED ""
const QVector<OwnScope> &ownershipScopes()
{
    static const QVector<OwnScope> t{
        //  scope                     writers  SwingStore store hdrs  QML     folder() file names
        { "Analysis/",              { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "App/",                   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Audio/",                 { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Ball/",                  { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Body/",                  { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Buffer/",                { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Club/",                  { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Core/",                  { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Diagnostics/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/app/",               { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/athlete/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/calibration/",       { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/cameras/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/charts/",            { LOCKED,  "4b",      "4b",       LOCKED, LOCKED,  LOCKED } },
        { "Gui/components/",        { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/diagnosticmodel/",   { LOCKED,  LOCKED,    "6",        LOCKED, LOCKED,  LOCKED } },
        { "Gui/diagnostics/",       { "4c",    "4c",      "4c",       LOCKED, "4c",    LOCKED } },
        { "Gui/home/",              { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/imu/",               { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/launchmonitor/",     { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/markup/",            { LOCKED,  "4a",      "4a",       LOCKED, LOCKED,  "4a"   } },
        { "Gui/media/",             { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/monitor/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/print/",             { "4b",    LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/report/",            { "4b",    "4b",      "4b",       "4d",   "4b",    LOCKED } },
        { "Gui/review/",            { LOCKED,  LOCKED,    "4c",       LOCKED, LOCKED,  LOCKED } },
        { "Gui/session/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/settings/",          { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/setup/",             { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/shell/",             { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/shot/",              { LOCKED,  "4a",      "4a",       "4d",   LOCKED,  LOCKED } },
        { "Gui/swing3d/",           { LOCKED,  "4a",      "4a",       LOCKED, LOCKED,  LOCKED } },
        { "Gui/theme/",             { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/trust/",             { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/typeset/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/variability/",       { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Gui/viz/",               { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "IMU/",                   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Kinematics/",            { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "LaunchMonitor/",         { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "LLM/",                   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Pose/",                  { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Ppcp/",                  { "6",     LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Secrets/",               { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Skeleton3d/",            { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "STT/",                   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Timeline/",              { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "TTS/",                   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Update/",                { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Video/",                 { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Vocabulary/",            { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "Wrist/",                 { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        // tools/ (phase 3: the tools reach a shot's, session's and athlete's files only through Athlete, Session and
        // Shot; tools/migrate/ and tools/storage/ are deleted by step 3.0, phase 7). Their tests/ folders are not read.
        { "tools/camera/",          { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/diagnostics/",     { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/entry/",           { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/launchmonitor/",   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/lm_flight_fit/",   { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/migrate/",         { "7",     "7",       "7",        LOCKED, LOCKED,  LOCKED } },
        { "tools/probes/",          { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/session-report-mock/", { LOCKED, LOCKED, LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/storage/",         { "7",     "7",       "7",        LOCKED, LOCKED,  LOCKED } },
        { "tools/swingdoc/",        { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/swinglab/",        { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
        { "tools/typeset-harness/", { LOCKED,  LOCKED,    LOCKED,     LOCKED, LOCKED,  LOCKED } },
    };
    return t;
}

// The Python check's scopes under tools/ (tools/'s own files are "tools/"; tools/pp_swingdoc.py is the swing document's
// one Python reader and outside every row). Python under src/ is locked everywhere. Phase 3 put all of tools/ behind
// Athlete, Session and Shot, C++ and Python: every row is locked but tools/storage/, which phase 7 deletes.
struct PyScope {
    const char *scope;
    const char *phase;
};
const QVector<PyScope> &pythonScopes()
{
    static const QVector<PyScope> t{
        { "tools/", LOCKED },               { "tools/analysis/", LOCKED },    { "tools/balllab/", LOCKED },
        { "tools/calsim/", LOCKED },        { "tools/diagnostics/", LOCKED }, { "tools/history/", LOCKED },
        { "tools/impactlab/", LOCKED },     { "tools/kinematics/", LOCKED }, { "tools/launchmonitor/", LOCKED },
        { "tools/lm_flight_fit/", LOCKED }, { "tools/method/", LOCKED },   { "tools/metrics/", LOCKED },
        { "tools/parity/", LOCKED },        { "tools/pose/", LOCKED },        { "tools/refactor/", LOCKED },
        // tools/storage/ holds only pps_convert_library and its verify_conversion.py: step 3.0 deletes both (5a25ec42).
        { "tools/session-report-mock/", LOCKED }, { "tools/shaftlab/", LOCKED }, { "tools/storage/", "7" },
        { "tools/swinglab/", LOCKED },      { "tools/theme/", LOCKED },    { "tools/themes/", LOCKED },
        { "tools/trunk/", LOCKED },         { "tools/typeset-harness/", LOCKED },
    };
    return t;
}
#undef LOCKED

// A file's scope: a path under src/ (src/<dir>/, src/Gui/<dir>/), or under tools/ spelt "tools/…" (tools/<dir>/, and
// tools/ for tools/'s own files); empty for the owners, which no row holds. The owners: src/DomainModel, src/Stores, the
// app's composition root Gui/main.cpp, the tools' ONE composition root tools/entry/tool_entry.cpp (the owner, 29 Nov
// 2026: construction only; its header, tool_entry.h, names no store and is checked in tools/entry/'s row), and the safe
// write's home Core/atomic_write.{h,cpp}.
QString ownScopeOf(const QString &rel)
{
    if (rel.startsWith(QLatin1String("DomainModel/")) || rel.startsWith(QLatin1String("Stores/"))
        || rel == QLatin1String("Gui/main.cpp") || rel == QLatin1String("tools/entry/tool_entry.cpp")
        || rel == QLatin1String("Core/atomic_write.h") || rel == QLatin1String("Core/atomic_write.cpp"))   // the safe write's home
        return QString();
    const QStringList p = rel.split(QLatin1Char('/'));
    if (p.size() < 2) return QString();
    if ((p.at(0) == QLatin1String("Gui") || p.at(0) == QLatin1String("tools")) && p.size() > 2)
        return QStringLiteral("%1/%2/").arg(p.at(0), p.at(1));
    return p.at(0) + QLatin1Char('/');
}

// A Python file's scope (path under tools/); empty for tools/pp_swingdoc.py.
QString pyScopeOf(const QString &rel)
{
    if (rel == QLatin1String("pp_swingdoc.py")) return QString();
    const QStringList p = rel.split(QLatin1Char('/'));
    return p.size() < 2 ? QStringLiteral("tools/") : QStringLiteral("tools/%1/").arg(p.at(0));
}

// The QML check's names: every Q_OBJECT / Q_GADGET class a src/Stores header declares (only such a class can be called
// from QML), and the name main.cpp hands one to QML under: a variable of that class handed out as `x.<name> = &var` or
// as a context property. `stores` is each Stores header's source; `main` the composition root's.
QStringList qmlStoreNames(const QVector<Source> &stores, const Source &main)
{
    static const QRegularExpression qobject(QStringLiteral(
        R"(\b(?:class|struct)\s+(?:\w+\s+)?(\w+)\s*(?:final\s*)?(?::[^{;]*)?\{\s*Q_(?:OBJECT|GADGET)\b)"));
    QStringList classes;
    for (const Source &s : stores)
        for (auto it = qobject.globalMatch(s.code); it.hasNext();) classes << it.next().captured(1);
    QStringList names = classes;
    for (const QString &c : classes) {
        const QRegularExpression var(QStringLiteral(R"(\b(?:\w+::)*%1\s+(\w+)\s*[;({])").arg(c));
        for (auto vt = var.globalMatch(main.code); vt.hasNext();) {
            const QString v = vt.next().captured(1);
            const QRegularExpression member(QStringLiteral(R"(\.\s*(\w+)\s*=\s*&\s*%1\b)").arg(v));
            const QRegularExpression context(QStringLiteral(
                R"re(setContextProperty\s*\(\s*(?:\w+\s*\(\s*)?"(\w+)"\s*\)?\s*,\s*&\s*%1\b)re").arg(v));
            for (auto mt = member.globalMatch(main.lit); mt.hasNext();) names << mt.next().captured(1);
            for (auto ct = context.globalMatch(main.lit); ct.hasNext();) names << ct.next().captured(1);
        }
    }
    names.removeDuplicates();
    return names;
}

// Python's string literals with their line: `#` comments skipped, and triple-quoted strings (docstrings) skipped whole.
QVector<QPair<int, QString>> pythonStrings(const QString &src)
{
    QVector<QPair<int, QString>> out;
    int line = 1;
    const int n = src.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = src.at(i);
        if (c == QLatin1Char('\n')) { ++line; continue; }
        if (c == QLatin1Char('#')) {
            while (i + 1 < n && src.at(i + 1) != QLatin1Char('\n')) ++i;
            continue;
        }
        if (c != QLatin1Char('"') && c != QLatin1Char('\'')) continue;
        if (src.mid(i, 3) == QString(3, c)) {
            const int end = src.indexOf(QString(3, c), i + 3);
            const int stop = end < 0 ? n : end + 3;
            line += src.mid(i, stop - i).count(QLatin1Char('\n'));
            i = stop - 1;
            continue;
        }
        QString body;
        int     j = i + 1;
        for (; j < n && src.at(j) != c && src.at(j) != QLatin1Char('\n'); ++j) {
            if (src.at(j) == QLatin1Char('\\') && j + 1 < n) { body += src.at(j + 1); ++j; continue; }
            body += src.at(j);
        }
        out.append({ line, body });
        i = (j < n && src.at(j) == c) ? j : j - 1;
    }
    return out;
}

// One check's findings in one C++ or QML source (Python: pythonFindings below).
QVector<Finding> ownershipFindings(const Source &s, const Tree &tree, int check, const QStringList &qmlNames)
{
    QVector<Finding> out;
    auto each = [&](const QRegularExpression &re, const QString &text, const QString &why) {
        for (auto it = re.globalMatch(text); it.hasNext();) {
            const auto m = it.next();
            out.append({ QStringLiteral("A13"), lineAt(text, m.capturedStart()), m.captured(0) + why });
        }
    };
    if (check == OwnFileNames) {   // C++ and QML alike: a shot file named in a string is a shot file opened by name
        for (const auto &str : s.strings)
            if (shotFileNameRe().match(str.second).hasMatch())
                out.append({ QStringLiteral("A13"), str.first,
                             QStringLiteral("\"%1\": a shot's file named outside its owners").arg(str.second) });
        return out;
    }
    if (check == OwnQml) {
        if (!s.qml || qmlNames.isEmpty()) return out;
        const QRegularExpression names(QStringLiteral(R"(\b(?:%1)\b)").arg(qmlNames.join(QLatin1Char('|'))));
        each(names, s.code, QStringLiteral(": QML calls a Stores class (or the name one is handed to QML under); "
                                           "it reaches the data through its owner"));
        return out;
    }
    if (s.qml) return out;
    if (check == OwnWriters) {
        static const QRegularExpression writers(QStringLiteral(
            R"(\b(?:RecordingRepository|SwingStoreRecordingRepository|SwingVideoWriter|SensorStreamWriter|BallTrackWriter|)"
            R"(CaptureWriters|AtomicFile|atomicWrite\w*)\b|\bstd\s*::\s*filesystem\b|#\s*include\s*<filesystem>)"));
        each(writers, s.code, QStringLiteral(": a shot's repository, writer or raw file write outside its owners"));
    } else if (check == OwnSwingStore) {
        static const QRegularExpression store(QStringLiteral(R"(\bSwingStore\b)"));
        each(store, s.code, QStringLiteral(": the swing store outside its owners"));
    } else if (check == OwnStoreHeaders) {
        for (int li = 0; li < s.litLines.size(); ++li) {
            const auto m = includeRe().match(s.litLines.at(li));
            if (!m.hasMatch()) continue;
            const QString target = resolve(tree, s.rel, m.captured(1));
            if (isStoreHeader(target))
                out.append({ QStringLiteral("A13"), li + 1, QStringLiteral("includes %1: a store header outside its owners").arg(target) });
        }
    } else if (check == OwnFolder) {
        static const QRegularExpression folder(QStringLiteral(R"((?:->|\.)\s*folder\s*\(\s*\))"));
        if (!folder.match(s.code).hasMatch()) return out;
        static const QRegularExpression access(QStringLiteral(
            R"(\b(?:QFile|QSaveFile|QDir|QFileInfo|QDirIterator|QTemporaryFile|QTemporaryDir|atomicWrite\w*|AtomicFile|)"
            R"(FolderLock|SwingStore\w*|SwingDoc\w*)\b|\bstd::[io]?fstream\b|\bfopen\s*\(|\bstd\s*::\s*filesystem\b)"));
        static const QRegularExpression includeLine(QStringLiteral(R"(^\s*#\s*include\b)"));
        for (int li = 0; li < s.codeLines.size(); ++li) {
            if (includeLine.match(s.codeLines.at(li)).hasMatch()) continue;
            const auto m = access.match(withoutPathText(s.codeLines.at(li)));
            if (m.hasMatch())
                out.append({ QStringLiteral("A13"), li + 1,
                             m.captured(0) + QStringLiteral(": a file opened in a file that takes a domain object's "
                                                            "folder(); a shot's files are opened only through the Shot") });
        }
    }
    return out;
}

// The Python check: a string spelling a shot file's name (the document, its sidecars, the truth, the thumbnail, the ball
// baseline), so the script reaches the shot's files itself rather than through pp_swingdoc.py; or an import of libppswing's
// Python reader (`import ppswing`, `from ppswing …`), a second parser of the document (the owner, 29 Nov 2026).
QVector<Finding> pythonFindings(const QString &text)
{
    QVector<Finding> out;
    for (const auto &str : pythonStrings(text))
        if (shotFileNameRe().match(str.second).hasMatch())
            out.append({ QStringLiteral("A13"), str.first,
                         QStringLiteral("\"%1\": a shot's file reached outside pp_swingdoc.py").arg(str.second) });
    static const QRegularExpression importPpswing(QStringLiteral(R"(^[ \t]*(?:import|from)[ \t]+ppswing\b)"),
                                                  QRegularExpression::MultilineOption);
    for (auto it = importPpswing.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out.append({ QStringLiteral("A13"), lineAt(text, m.capturedStart()),
                     QStringLiteral("imports ppswing: the swing document is read only through pp_swingdoc.py") });
    }
    // Media, an exception for Python tools ONLY (the owner, 29 Nov 2026: Q7): a shot's media file is reached only through
    // pp_swingdoc.media(swing, stream, part), the path its Shot hands out. So a script may neither name one (a raw sidecar
    // *.raw, a camera's <Face-On|DTL>.mp4, or a bare .mp4 suffix to search a shot's folder with) nor read a stream's 'file'
    // key (a subscript or a get; a comment after '#' on the line is not read).
    static const QRegularExpression mediaName(QStringLiteral(R"(\.raw$|^\*?\.mp4$|(?:^|[/\\])(?:Face-On|DTL)\.mp4$)"));
    for (const auto &str : pythonStrings(text))
        if (mediaName.match(str.second).hasMatch())
            out.append({ QStringLiteral("A13"), str.first,
                         QStringLiteral("\"%1\": a shot's media named outside pp_swingdoc.media").arg(str.second) });
    static const QRegularExpression fileKey(QStringLiteral(R"(\[\s*(['"])file\1\s*\]|\.get\(\s*(['"])file\2)"));
    for (auto it = fileKey.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        const qsizetype lineStart = text.lastIndexOf(QLatin1Char('\n'), m.capturedStart()) + 1;
        if (text.mid(lineStart, m.capturedStart() - lineStart).contains(QLatin1Char('#'))) continue;
        out.append({ QStringLiteral("A13"), lineAt(text, m.capturedStart()),
                     QStringLiteral("a stream's 'file' key: a shot's media is reached only through pp_swingdoc.media") });
    }
    return out;
}

// A13's media lock (the owner, 29 Nov 2026: Q7, an exception for Python tools ONLY): Shot::mediaPath hands out a shot's
// media path, for pps_swingdoc alone; a call anywhere else (src/ or tools/, comments and strings stripped) is a finding.
// The owners that define it (src/DomainModel, src/Stores) and tools/swingdoc/pps_swingdoc.cpp are not scanned for it.
bool mayCallMediaPath(const QString &rel)
{
    return rel.startsWith(QLatin1String("DomainModel/")) || rel.startsWith(QLatin1String("Stores/"))
        || rel == QLatin1String("tools/swingdoc/pps_swingdoc.cpp");
}
QVector<Finding> mediaPathFindings(const Source &s)
{
    QVector<Finding> out;
    static const QRegularExpression call(QStringLiteral(R"((?:->|\.)\s*mediaPath\s*\()"));
    for (auto it = call.globalMatch(s.code); it.hasNext();) {
        const auto m = it.next();
        out.append({ QStringLiteral("A13"), lineAt(s.code, m.capturedStart()),
                     QStringLiteral("calls mediaPath: a shot's media path is handed out for Python tools only (pps_swingdoc); "
                                    "the app reaches media through the store") });
    }
    return out;
}

// ── A14: the write keys (the shot-ownership plan's phase 3b; src/DomainModel/write_keys.h) ──────────────────────
// write_keys.h's friend declarations, whitespace folded (comments are not code).
QStringList writeKeyFriends(const Source &s)
{
    QStringList out;
    static const QRegularExpression re(QStringLiteral(R"(\bfriend\b[^;{}]*;)"));
    for (auto it = re.globalMatch(s.code); it.hasNext();) out << it.next().captured(0).simplified();
    return out;
}
bool writeKeyFriendsExact(QStringList friends)
{
    QStringList want{ QStringLiteral("friend Owner;"), QStringLiteral("friend struct WriteKeysForTests;"),
                      QStringLiteral("friend struct WriteKeysForMigrations;") };
    friends.sort();
    want.sort();
    return friends == want;
}
// The four migration files (R-REC-1; step 3.0 deletes them), spelt as the lint names files: under src/ without "src/",
// under tools/ with "tools/".
bool isMigrationKeyFile(const QString &rel)
{
    static const QStringList f{ QStringLiteral("Stores/library_conversion_store.cpp"),
                                QStringLiteral("tools/migrate/backfill_analysis_context.cpp"),
                                QStringLiteral("tools/migrate/migrate_step2.cpp"),
                                QStringLiteral("tools/storage/pps_convert_library.cpp") };
    return f.contains(rel);
}
// One file's key findings. `product`: a file outside every tests/ folder.
QVector<Finding> writeKeyFindings(const Source &s, bool product)
{
    QVector<Finding> out;
    static const QRegularExpression testDefine(QStringLiteral(R"(^\s*#\s*define\s+PP_WRITE_KEYS_FOR_TESTS\b)"));
    static const QRegularExpression testInclude(QStringLiteral(R"(^\s*#\s*include\s*[<"][^">]*\bwrite_keys_for_tests\.h[">])"));
    static const QRegularExpression migDefine(QStringLiteral(R"(^\s*#\s*define\s+PP_MIGRATION_WRITE_KEYS\b)"));
    static const QRegularExpression migInclude(QStringLiteral(R"(^\s*#\s*include\s*[<"][^">]*\bmigration_write_keys\.h[">])"));
    for (int i = 0; i < s.litLines.size(); ++i) {
        const QString &l = s.litLines.at(i);
        if (product && testDefine.match(l).hasMatch())
            out.append({ QStringLiteral("A14"), i + 1, QStringLiteral("defines PP_WRITE_KEYS_FOR_TESTS: only a test target may") });
        if (product && testInclude.match(l).hasMatch())
            out.append({ QStringLiteral("A14"), i + 1, QStringLiteral("includes write_keys_for_tests.h: the tests' keys are for tests only") });
        if (migDefine.match(l).hasMatch())
            out.append({ QStringLiteral("A14"), i + 1,
                         QStringLiteral("defines PP_MIGRATION_WRITE_KEYS: it comes only from the migration files' CMake lines") });
        if (product && !isMigrationKeyFile(s.rel) && migInclude.match(l).hasMatch())
            out.append({ QStringLiteral("A14"), i + 1,
                         QStringLiteral("includes migration_write_keys.h: only the four migration files may") });
    }
    return out;
}
// Where a CMake file defines a key's macro: one "file|command|first argument" per mention, # comments stripped (the
// command lower-cased; "?" for a first argument that is the macro itself, as add_compile_definitions(MACRO) has).
QStringList keyMacroDefinitions(const QString &rel, const QString &text, const QString &macro)
{
    QString code;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        const int hash = line.indexOf(QLatin1Char('#'));
        code += (hash < 0 ? line : line.left(hash)) + QLatin1Char('\n');
    }
    // The macro alone, or after -D or /D in a flags string; not a longer name.
    const QRegularExpression re(QStringLiteral("(?:(?<=[-/]D)|(?<![A-Za-z0-9_]))%1(?![A-Za-z0-9_])").arg(macro));
    QStringList out;
    for (auto it = re.globalMatch(code); it.hasNext();) {
        const int at    = it.next().capturedStart();
        int       depth = 0, open = -1;
        for (int i = at - 1; i >= 0 && open < 0; --i) {
            if (code.at(i) == QLatin1Char(')')) ++depth;
            else if (code.at(i) == QLatin1Char('(')) {
                if (depth == 0) open = i;
                else --depth;
            }
        }
        QString command = QStringLiteral("?"), first = QStringLiteral("?");
        if (open >= 0) {
            int j = open - 1;
            while (j >= 0 && code.at(j).isSpace()) --j;
            const int end = j + 1;
            while (j >= 0 && (code.at(j).isLetterOrNumber() || code.at(j) == QLatin1Char('_'))) --j;
            if (end > j + 1) command = code.mid(j + 1, end - j - 1).toLower();
            const QStringList args = code.mid(open + 1, at - open - 1).simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (!args.isEmpty()) first = args.first();
        }
        out << QStringLiteral("%1|%2|%3").arg(rel, command, first);
    }
    return out;
}
// The CMake lines each key's macro may come from, and no others (step 3.0 deletes the migrations' with them).
QStringList wantedKeyMacroDefinitions(const QString &macro)
{
    if (macro == QLatin1String("PP_WRITE_KEYS_FOR_TESTS"))
        return { QStringLiteral("tests/cmake/PinPointTests.cmake|target_compile_definitions|${name}"),   // pp_add_test
                 QStringLiteral("CMakeLists.txt|target_compile_definitions|swing_window_parity_test"),
                 QStringLiteral("src/Analysis/tests/CMakeLists.txt|target_compile_definitions|wk_case_0"),
                 QStringLiteral("src/Analysis/tests/CMakeLists.txt|target_compile_definitions|wk_case_5") };
    return { QStringLiteral("CMakeLists.txt|target_compile_definitions|pps_convert_library"),
             QStringLiteral("CMakeLists.txt|target_compile_definitions|backfill_analysis_context"),
             QStringLiteral("CMakeLists.txt|target_compile_definitions|pps_migrate_step2"),
             QStringLiteral("cmake/rings/stores/CMakeLists.txt|set_source_files_properties|${_st}/library_conversion_store.cpp"),
             QStringLiteral("src/Analysis/tests/CMakeLists.txt|pp_add_test|migrate_step2_test"),
             QStringLiteral("src/Analysis/tests/CMakeLists.txt|target_compile_definitions|wk_case_0") };
}

// ── Fixtures: every rule must still bite ───────────────────────────────────────────────────────
void selfTest()
{
    std::printf("=== the rules still catch what they are for ===\n");
    Tree t;
    for (const char *f : { "Gui/shot/shot_processor.h", "Gui/athlete/athlete_controller.h", "Diagnostics/derived/shot_factors.h",
                           "Vocabulary/Metrics/metric_catalogue.h", "Buffer/source_ring.h", "Buffer/types.h", "Core/pp_debug.h",
                           "Vocabulary/Analysis/swing_analysis.h", "Analysis/analysis_pipeline.h", "Stores/session_store.h",
                           "Stores/swing_paths.h", "DomainModel/session_repository.h", "DomainModel/athlete.h",
                           "Core/pp_settings.h", "Vocabulary/Recording/recording.h", "Vocabulary/Common/figure_format.h",
                           "Vocabulary/Analysis/phase_grid.h", "DomainModel/session.h", "DomainModel/recording_source.h",
                           "Coaching/plan.h", "IMU/imu_base.h", "DomainModel/rig.h", "DomainModel/rig_repository.h",
                           "DomainModel/rig_commands.h", "DomainModel/rig_calibration_sink.h" }) {
        t.files.insert(QString::fromLatin1(f));
        t.byName[QFileInfo(QString::fromLatin1(f)).fileName()].append(QString::fromLatin1(f));
    }
    auto run = [&](const char *rel, const QString &text) { return scan(makeSource(QString::fromLatin1(rel), text), t); };

    check(countRule(run("Diagnostics/derived/x.cpp", QStringLiteral("#include \"../Gui/shot/shot_processor.h\"\n")), "A1") == 1,
          QStringLiteral("A1 catches a rule including a Gui header"));
    check(countRule(run("Vocabulary/Metrics/x.h", QStringLiteral("#include \"shot_factors.h\"\n")), "A1") == 1,
          QStringLiteral("A1 resolves a bare include by its unique basename (Vocabulary → Rules)"));
    check(countRule(run("Diagnostics/derived/x.cpp", QStringLiteral("#include \"../Vocabulary/Metrics/metric_catalogue.h\"\n#include \"pp_debug.h\"\n"
                                                         "#include \"../Buffer/types.h\"\n#include <QFile>\n")), "A1") == 0,
          QStringLiteral("A1 passes inward includes, Platform logging, the Recording's types and system headers"));
    check(countRule(run("Diagnostics/derived/x.cpp", QStringLiteral("// #include \"../Gui/shot/shot_processor.h\"\n")), "A1") == 0,
          QStringLiteral("A1 ignores a commented-out include"));
    check(countRule(run("Vocabulary/Analysis/swing_analysis.h", QStringLiteral("#include \"../../Analysis/analysis_pipeline.h\"\n")), "A1") == 1,
          QStringLiteral("A1 catches the Vocabulary folder including an Analysis stage (Vocabulary → Application)"));
    const auto exportToGui = run("Stores/x.cpp", QStringLiteral("#include \"../Gui/athlete/athlete_controller.h\"\n#include \"swing_paths.h\"\n"));
    check(countRule(exportToGui, "A1") == 1 && exportToGui.first().text.contains(QLatin1String("Gui/athlete/athlete_controller.h")),
          QStringLiteral("A1 catches Stores including a Gui header inside the Adapters ring (DEC-146); passes Stores → Stores"));
    check(countRule(run("Buffer/source_ring.cpp", QStringLiteral("#include \"athlete_controller.h\"\n")), "A1") == 1
              && countRule(run("Gui/x/y.cpp", QStringLiteral("#include \"../athlete/athlete_controller.h\"\n")), "A1") == 0,
          QStringLiteral("A1 catches any other adapter outside Gui including Gui; passes Gui → Gui"));
    check(countRule(run("Analysis/x.cpp", QStringLiteral("#include \"source_ring.h\"\n#include \"../Gui/athlete/athlete_controller.h\"\n"
                                                         "#include \"types.h\"\n")), "A8") == 2,
          QStringLiteral("A8 catches Analysis including the ring buffer and app state, passes the Recording's types"));
    check(countRule(run("Analysis/x.cpp", QStringLiteral("#include \"../Core/pp_settings.h\"\n")), "A8") == 1
              && countRule(run("Analysis/seg_resolve.cpp", QStringLiteral("#include \"../Core/pp_settings.h\"\n")), "A8") == 1
              && countRule(run("Vocabulary/Metrics/x.h", QStringLiteral("#include \"../../Core/pp_settings.h\"\n")), "A8") == 1
              && countRule(run("Diagnostics/derived/x.cpp", QStringLiteral("#include \"../../Core/pp_settings.h\"\n")), "A8") == 1
              && countRule(run("DomainModel/x.cpp", QStringLiteral("#include \"../Core/pp_settings.h\"\n")), "A8") == 1,
          QStringLiteral("A8 catches the settings handle (Platform, R3) included from Analysis and from the Vocabulary, Rules "
                         "and Domain-model rings"));
    const auto settingsOuter = run("Gui/x/y.cpp", QStringLiteral("#include \"../../Core/pp_settings.h\"\n"));
    check(countRule(settingsOuter, "A8") == 0 && countRule(settingsOuter, "A1") == 0
              && countRule(run("Stores/x.cpp", QStringLiteral("#include \"../Core/pp_settings.h\"\n")), "A8") == 0
              && countRule(run("Core/x.cpp", QStringLiteral("#include \"pp_settings.h\"\n")), "A1") == 0,
          QStringLiteral("A8 and A1 pass the settings handle from the adapters and from Platform"));
    const auto coreNew = run("Core/x.cpp", QStringLiteral("#include \"../Vocabulary/Metrics/metric_catalogue.h\"\n"));
    check(countRule(coreNew, "A1") == 1 && coreNew.first().text.contains(QStringLiteral("Platform → Vocabulary"))
              && countRule(run("Core/device_enumerator.cpp", QStringLiteral("#include \"../Buffer/source_ring.h\"\n")), "A1") == 0,
          QStringLiteral("A1 treats a new Core file as Platform (it may not include Vocabulary); the device enumerator, "
                         "Core's one recorded exception, is an adapter (R4)"));
    check(countRule(run("Gui/x/PpY.qml", QStringLiteral("Item {\n  SessionSeriesModel { id: m }\n  ChartsTracesPresenter {\n  }\n"
                                                        "  property SessionSeriesModel ref: null\n  ChartMetrics { }\n}\n")), "A2") == 2,
          QStringLiteral("A2 catches QML creating scoped types; passes a typed property and a view-local helper"));
    check(countRule(run("Gui/x/PpY.qml", QStringLiteral("Item { // SessionSeriesModel { }\n}\n")), "A2") == 0,
          QStringLiteral("A2 ignores comments"));
    const QString parse = QStringLiteral(
        "int a = name.lastIndexOf(QLatin1Char('_'));\nauto b = n.section(QLatin1Char('_'), -1);\n"
        "if (name.startsWith(QStringLiteral(\"swing_\"))) {}\nQDate d = QDate::fromString(fi.fileName().left(10));\n"
        "auto h = QCryptographicHash::hash(x).toHex().left(10);\n");
    check(countRule(run("Gui/x/y.cpp", parse), "A3") == 4,
          QStringLiteral("A3 catches '_' parsing, a swing_ prefix test and a dated left(10); passes a hash's left(10)"));
    check(countRule(run("Stores/swing_paths.cpp", parse), "A3") == 0, QStringLiteral("A3 allows SwingPaths"));
    check(countRule(run("Gui/x/y.cpp", QStringLiteral(
              "auto e = d.entryList({ QStringLiteral(\"swing_*\") }, QDir::Dirs);\n"
              "static const QRegularExpression re(QStringLiteral(\"^(\\\\d{4}-\\\\d{2}-\\\\d{2})\"));\n"
              "auto parts = name.split(QLatin1Char('_'));\nauto t = QStringLiteral(\"swing_count\");\n")), "A3") == 3,
          QStringLiteral("A3 catches a swing_* glob, a regex date parse and split('_'); passes another swing_ word"));
    check(countRule(run("Gui/x/y.js", QStringLiteral("var n = dir.lastIndexOf(\"_\")\n")), "A3") == 1,
          QStringLiteral("A3 reads QML/JS too"));
    const QString names = QStringLiteral(
        "const QString a = QStringLiteral(\"diagnostics.json\");\nauto b = dir + \"/work_ons.json\";\n"
        "auto c = QStringLiteral(\"swing_themes.%1.json\");\nppWarn() << \"diagnostics.json could not be read\";\n"
        "// \"tendencies.json\" in a comment\n#include \"../../Diagnostics/derived/swing_themes.h\"\n");
    check(countRule(run("Gui/x/y.cpp", names), "A4") == 3,
          QStringLiteral("A4 catches a name or a path ending in it; passes a log sentence, a comment and a header"));
    check(countRule(run("Stores/session_files.h", QStringLiteral("auto b = \"work_ons.json\";\n")), "A4") == 0,
          QStringLiteral("A4 allows the owner"));
    check(countRule(run("Gui/app/x.cpp", QStringLiteral("auto p = folder + QStringLiteral(\"/rig.json\");\n")), "A4") == 1
              && countRule(run("Stores/rig_store.cpp", QStringLiteral("const QString n = QStringLiteral(\"rig.json\");\n")), "A4") == 0,
          QStringLiteral("A4 catches rig.json spelled outside the Rig's store (FILE-APP-07), and allows the store"));
    // A10: the Rig's header only where the Rig is held (rig_design.md §6 rule 8)
    const QString incRig = QStringLiteral("#include \"../../DomainModel/rig.h\"\n");
    check(countRule(run("Gui/cameras/camera_manager.cpp", incRig), "A10") == 1
              && countRule(run("Gui/app/app_settings.cpp", incRig), "A10") == 1
              && countRule(run("DomainModel/session.cpp", QStringLiteral("#include \"rig.h\"\n")), "A10") == 1,
          QStringLiteral("A10 catches rig.h included by a manager, a presenter that is not app.rig, and another domain object"));
    check(countRule(run("Gui/main.cpp", QStringLiteral("#include \"../DomainModel/rig.h\"\n")), "A10") == 0
              && countRule(run("Gui/app/rig_presenter.cpp", incRig), "A10") == 0
              && countRule(run("Stores/rig_store.h", QStringLiteral("#include \"../DomainModel/rig.h\"\n")), "A10") == 0
              && countRule(run("App/app.cpp", QStringLiteral("#include \"../DomainModel/rig.h\"\n")), "A10") == 0
              && countRule(run("DomainModel/rig.cpp", QStringLiteral("#include \"rig.h\"\n")), "A10") == 0
              && countRule(run("Gui/cameras/camera_manager.cpp", QStringLiteral("#include \"../../DomainModel/rig_repository.h\"\n")), "A10") == 0,
          QStringLiteral("A10 passes the composition root, app.rig, the store and rig.cpp, and reads only rig.h"));
    check(countRule(run("Gui/cameras/camera_manager.cpp", QStringLiteral("#include \"../../DomainModel/rig_repository.h\"\n")), "A5") == 1
              && countRule(run("Stores/rig_store.h", QStringLiteral("#include \"../DomainModel/rig_repository.h\"\n")), "A5") == 0,
          QStringLiteral("A5 catches the Rig's repository included outside the Rig and its store"));
    check(countRule(run("Gui/x/y.cpp", QStringLiteral(
              "auto a = QStringLiteral(\"session.json\");\nauto b = QStringLiteral(\"_session-report.pdf\");\n"
              "auto c = dir.filePath(QStringLiteral(\"trunk_ceremony_%1.json\"));\nauto d = QStringLiteral(\"report-stills/\");\n"
              "auto e = QStringLiteral(\"outcome_corrections.jsonl\");\nauto f = QStringLiteral(\"pinpoint.session/1\");\n"
              "auto g = QStringLiteral(\"pinpoint.trunk_ceremony/1\");\n")), "A4") == 5,
          QStringLiteral("A4 covers every session and athlete file (session.json, the report PDF, the ceremony, the stills, "
                         "the tuning log); passes a schema name"));
    check(countRule(run("Stores/athlete_files.h", QStringLiteral("auto e = \"outcome_corrections.jsonl\";\n")), "A4") == 0
              && countRule(run("Gui/diagnostics/session_diagnostics_model.cpp", QStringLiteral("auto p = \"tendencies.json\";\n")), "A4") == 1,
          QStringLiteral("A4: the athlete files' owner is AthleteFiles (the diagnostics model spells no athlete file; FILE-ATH-05 is retired, 3.8-ii)"));
    check(countRule(run("Diagnostics/derived/x.cpp", QStringLiteral("#include <QFile>\nQFile f(p);\nQString s = \"QDir\";\nstd::ifstream in(p);\n")), "A5") == 2,
          QStringLiteral("A5 catches file I/O lines in a rules directory, not a word in a string or the <QFile> include"));
    const auto charts = run("Gui/charts/x.cpp", QStringLiteral(
        "QFile f(p);\nQDir(d).mkpath(\".\");\natomicWrite(p, bytes);\nFolderLock lock(dir);\n#include \"../../Stores/session_store.h\"\n"
        "auto n = QFileInfo(p).fileName();\nauto c = QDir::cleanPath(a + QDir::separator() + b);\nauto e = d.entryList(QDir::Files);\n"
        "auto f = QDir(d).filePath(QFileInfo(p).absolutePath());\nauto g = QDir(QFileInfo(p).path()).dirName();\n"
        "if (QFileInfo::exists(p)) {}\n"));
    check(countRule(charts, "A5") == 6 && charts.first().text.contains(QLatin1String("P11")),
          QStringLiteral("A5 (P11) catches a Charts file opening a QFile, making a folder, writing atomically, taking the lock, "
                         "asking whether a file exists and including a store; passes a name part, path text and a QDir enum"));
    check(countRule(run("Stores/session_store.cpp", QStringLiteral("QFile f(p);\natomicWrite(p, b);\n#include \"../DomainModel/session_repository.h\"\n")), "A5") == 0
              && countRule(run("Core/atomic_write.h", QStringLiteral("QSaveFile f(p);\n")), "A5") == 0,
          QStringLiteral("A5 (P11) allows a store and the Platform ring's own helpers"));
    check(countRule(run("Stores/session_list_reads.cpp", QStringLiteral("auto t = QFileInfo(p).lastModified();\n")), "A5") == 0
              && countRule(run("Stores/session_index_summary.cpp", QStringLiteral("#include \"session_store.h\"\nQFile f(p);\n")), "A5") == 0
              && countRule(run("Stores/rule_data_reads.cpp", QStringLiteral("QFile f(path);\nQDir(d).entryList(QDir::Files);\n")), "A5") == 0
              && countRule(run("Gui/session/session_list_presenter.cpp", QStringLiteral("auto t = QFileInfo(p).lastModified();\n")), "A5") == 1
              && countRule(run("Gui/session/x.cpp", QStringLiteral("#include \"../../Stores/session_store.h\"\n")), "A5") == 1,
          QStringLiteral("A5 (R9): a store door is part of its store, so the session list's two doors and the rule data's reads "
                         "pass a file read and a repository include; the same read or include in a view still fails"));
    check(countRule(run("DomainModel/athlete.cpp", QStringLiteral("#include \"session_repository.h\"\n#include \"athlete.h\"\n")), "A5") == 0
              && countRule(run("DomainModel/athlete.cpp", QStringLiteral("QFile f(p);\n")), "A5") == 1
              && countRule(run("Gui/x/y.cpp", QStringLiteral("#include \"../../DomainModel/session_repository.h\"\n#include \"../../DomainModel/athlete.h\"\n")), "A5") == 1,
          QStringLiteral("A5 (P11): the owning objects include their repository but touch no file; a view reaches the object, "
                         "never its repository"));
    const auto reanalyzer = run("Analysis/swing_reanalyzer.cpp", QStringLiteral("QFile f(p);\n"));
    check(countRule(run("Analysis/seg_resolve.h", QStringLiteral("QFile f(p);\n")), "A5") == 1
              && countRule(reanalyzer, "A5") == 1 && reanalyzer.first().text.contains(QLatin1String("P11")),
          QStringLiteral("A5 reads Analysis's rule files as a rules directory, its orchestration as P11"));
    const QString api = QStringLiteral(
        "class X : public QObject {\n  Q_PROPERTY(QVariantMap shot READ shot NOTIFY changed)\n"
        "  Q_PROPERTY(int n READ n NOTIFY changed)\n  Q_INVOKABLE QVariantList rows() const;\n"
        "  Q_INVOKABLE void set(const QVariantMap &m);\n  Q_INVOKABLE int count() const;\n  QVariantMap notInvokable() const;\n"
        "public slots:\n  void chat(const QVariantList &h);\n  void stop() { QVariantMap inBody; }\n"
        "signals:\n  void prepared(bool ok,\n                const QVariantMap &report);\n  void done();\n"
        "private slots:\n  void privateSlot(const QVariantMap &m);\nprivate:\n  QVariantMap m_cache;\n};\n");
    check(countRule(run("Gui/x/y.h", api), "A6") == 5,
          QStringLiteral("A6 catches QVariant properties, returns, arguments, public slots and signals; passes typed, "
                         "private and non-QML members and slot bodies"));
    check(countRule(run("Gui/x/y.cpp", api), "A6") == 0, QStringLiteral("A6 reads headers only"));
    QString longFn = QStringLiteral("namespace n {\nint big(int a) const\n{\n");
    for (int i = 0; i < 300; ++i) longFn += QStringLiteral("  if (a) { a += 1; }  // }\n");
    longFn += QStringLiteral("  auto f = [&](int x) {\n    return x;\n  };\n  return a;\n}\nint small() { return 1; }\n}\n");
    const auto a7 = run("Diagnostics/derived/x.cpp", longFn);
    check(countRule(a7, "A7") == 1 && a7.first().text.startsWith(QLatin1String("big is 306 lines")),
          QStringLiteral("A7 finds a 306-line function in a rules ring and measures it (got: %1)")
              .arg(a7.isEmpty() ? QStringLiteral("none") : a7.first().text));
    check(countRule(run("Gui/x/y.cpp", longFn), "A7") == 0, QStringLiteral("A7 reads rings 1–2 only"));
    QString longSig = QStringLiteral("struct S { int a; };\ninline int composed(");
    for (int i = 0; i < 12; ++i) longSig += QStringLiteral("const std::vector<SomeLongTypeName> &argumentNumber%1, ").arg(i);
    longSig += QStringLiteral("const Options &o = {})\n{\n");
    for (int i = 0; i < 300; ++i) longSig += QStringLiteral("  ++x;\n");
    longSig += QStringLiteral("  return 0;\n}\n");
    const auto a7s = run("Diagnostics/derived/x.h", longSig);
    check(countRule(a7s, "A7") == 1 && a7s.first().text.startsWith(QLatin1String("composed is")),
          QStringLiteral("A7 finds a long function whose signature is longer than 240 characters and has a {} default (got: %1)")
              .arg(a7s.isEmpty() ? QStringLiteral("none") : a7s.first().text));
    // A9: one passing and one failing case per clause; each failing case must fail for its own clause.
    const auto a9 = [&](const char *rel, const char *text) { return run(rel, QString::fromLatin1(text)); };
    const auto a9Says = [](const QVector<Finding> &fs, const char *words) {
        int n = 0;
        for (const auto &f : fs)
            if (f.rule == QLatin1String("A9")) n += f.text.contains(QLatin1String("R-CTX-1")) && f.text.contains(QLatin1String(words)) ? 1 : 0;
        return n;
    };
    // (1) the order: an earlier context never includes a later one
    const auto acqToDiag  = a9("Video/x.cpp", "#include \"../Diagnostics/derived/shot_factors.h\"\n");
    const auto diagToCoa  = a9("Diagnostics/derived/x.cpp", "#include \"../../Coaching/plan.h\"\n");
    check(countRule(acqToDiag, "A9") == 1 && a9Says(acqToDiag, "includes the later context Diagnostics") == 1
              && countRule(diagToCoa, "A9") == 1 && a9Says(diagToCoa, "includes the later context Coaching") == 1,
          QStringLiteral("A9 catches an earlier context including a later one (Acquisition → Diagnostics, Diagnostics → Coaching)"));
    check(countRule(a9("Diagnostics/derived/x.cpp", "#include \"../../Vocabulary/Recording/recording.h\"\n"
                                                    "#include \"../../IMU/imu_base.h\"\n"), "A9") == 0
              && countRule(a9("Coaching/x.cpp", "#include \"../Diagnostics/derived/shot_factors.h\"\n"
                                                "#include \"../Vocabulary/Recording/recording.h\"\n"), "A9") == 0
              && countRule(a9("Video/x.cpp", "// #include \"../Diagnostics/derived/shot_factors.h\"\n"), "A9") == 0,
          QStringLiteral("A9 passes a later context including an earlier one, and ignores a commented-out include"));
    // (2) the hub: reached only through its contracts; the hub itself composes every context
    const auto pastContract = a9("Diagnostics/derived/x.cpp", "#include \"../../DomainModel/session.h\"\n");
    check(countRule(pastContract, "A9") == 1 && a9Says(pastContract, "past its contracts") == 1,
          QStringLiteral("A9 catches a context including a hub header that is not a contract (DomainModel/session.h)"));
    check(countRule(a9("Video/x.cpp", "#include \"../DomainModel/rig_commands.h\"\n"), "A9") == 0
              && countRule(a9("Video/x.cpp", "#include \"../DomainModel/rig.h\"\n"), "A9") == 1,
          QStringLiteral("A9 passes a context including the Rig's commands (a contract, decision 1), and catches one including rig.h"));
    check(countRule(a9("Video/x.cpp", "#include \"../DomainModel/rig_calibration_sink.h\"\n"), "A9") == 0,
          QStringLiteral("A9 passes a context including the Rig's calibration sink (a contract, the Rig design's §6 rule 3)"));
    check(countRule(a9("Analysis/x.cpp", "#include \"../DomainModel/recording_source.h\"\n"), "A9") == 0
              && countRule(a9("Gui/x/y.cpp", "#include \"../../Diagnostics/derived/shot_factors.h\"\n"
                                             "#include \"../../IMU/imu_base.h\"\n#include \"../../Coaching/plan.h\"\n"), "A9") == 0,
          QStringLiteral("A9 passes a context including a hub contract, and the hub including every context"));
    // (3) the base: Shared and Platform include no context's file; every context may include them
    const auto sharedOut   = a9("Vocabulary/Common/x.h", "#include \"../Analysis/phase_grid.h\"\n");
    const auto platformOut = a9("Core/x.cpp", "#include \"../IMU/imu_base.h\"\n");
    check(countRule(sharedOut, "A9") == 1 && a9Says(sharedOut, "never depend outward") == 1
              && countRule(platformOut, "A9") == 1 && a9Says(platformOut, "never depend outward") == 1,
          QStringLiteral("A9 catches a Shared file including a context's file (Vocabulary/Common → Vocabulary/Analysis), and Platform the same"));
    check(countRule(a9("Vocabulary/Common/x.h", "#include \"figure_format.h\"\n#include \"../../Core/pp_debug.h\"\n"), "A9") == 0
              && countRule(a9("IMU/imu_base.cpp", "#include \"../Vocabulary/Common/figure_format.h\"\n#include \"../Core/pp_debug.h\"\n"), "A9") == 0,
          QStringLiteral("A9 passes Shared including Shared and Platform, and a context including both"));
    // the context table: a file's entry over its directory's; a directory in neither table has no context
    check(contextOf(QStringLiteral("IMU/imu_calibration.h")) == CtxAcquisition && contextOf(QStringLiteral("IMU/hm_frame.h")) == CtxDiagnostics
              && contextOf(QStringLiteral("IMU/wt9011dcl.cpp")) == CtxAcquisition && contextOf(QStringLiteral("Analysis/mp4_frame_reader.cpp")) == CtxHub
              && contextOf(QStringLiteral("Audio/ting_player.h")) == CtxHub && contextOf(QStringLiteral("Audio/audio_input.h")) == CtxAcquisition
              && contextOf(QStringLiteral("Core/device_enumerator.h")) == CtxAcquisition && contextOf(QStringLiteral("Core/pp_settings.h")) == CtxPlatform
              && contextOf(QStringLiteral("LaunchMonitor/inferred/lm_gates.h")) == CtxDiagnostics
              && contextOf(QStringLiteral("LaunchMonitor/gcquad_monitor.cpp")) == CtxAcquisition
              && contextOf(QStringLiteral("Diagnostics/content/drill_pack.h")) == CtxDiagnostics
              && contextOf(QStringLiteral("Diagnostics/derived/series/session_curves.h")) == CtxDiagnostics
              && contextOf(QStringLiteral("Gui/shot/shot_arbiter.h")) == CtxHub && contextOf(QStringLiteral("Vocabulary/Rig/rig_state.h")) == CtxAcquisition
              && contextOf(QStringLiteral("Vocabulary/Identity/identity.h")) == CtxShared
              && contextOf(QStringLiteral("Vocabulary/NewArea/x.h")) == NoContext && contextOf(QStringLiteral("NoSuchDir/x.h")) == NoContext,
          QStringLiteral("the context table: per-file entries over directory defaults; a new directory or Vocabulary area has no context"));
    check(ringOf(QStringLiteral("Analysis/analysis_pipeline.cpp")) == Application && ringOf(QStringLiteral("Vocabulary/Analysis/gate_record.h")) == Vocabulary
              && ringOf(QStringLiteral("Core/pp_debug.cpp")) == Platform && ringOf(QStringLiteral("Gui/diagnostics/x.h")) == Adapters
              && ringOf(QStringLiteral("Core/pp_settings.h")) == Platform && ringOf(QStringLiteral("Core/version.h")) == Platform
              && ringOf(QStringLiteral("Core/zz_new_file.h")) == Platform && ringOf(QStringLiteral("Core/device_enumerator.h")) == Adapters
              && ringOf(QStringLiteral("Kinematics/kf3_smoother.h")) == Rules && ringOf(QStringLiteral("Gui/app/app_info.cpp")) == Adapters
              && ringOf(QStringLiteral("LaunchMonitor/inferred/lm_gates.h")) == Rules && ringOf(QStringLiteral("LaunchMonitor/gcquad_monitor.cpp")) == Adapters
              && ringOf(QStringLiteral("NoSuchDir/x.h")) == -1 && ringOf(QStringLiteral("Gui/shot/shot_processor.cpp")) == Application,
          QStringLiteral("the ring table: per-file entries over directory defaults; unknown directories have no ring"));

    // A13: each of the ownership lint's six checks bites, and passes what it is not for.
    const auto own = [&](const char *rel, const QString &text, int check, const QStringList &qml = {}) {
        return int(ownershipFindings(makeSource(QString::fromLatin1(rel), text), t, check, qml).size());
    };
    check(own("App/x.cpp", QStringLiteral(
              "RecordingRepository *r = nullptr;\nclass SwingStoreRecordingRepository;\natomicWrite(p, b);\nAtomicFile f(p);\n"
              "namespace fs = std::filesystem;\n#include <filesystem>\nSwingVideoWriter::run(w, j);\nSensorStreamWriter s; "
              "BallTrackWriter b; CaptureWriters c;\n"), OwnWriters) == 10
              && own("App/x.cpp", QStringLiteral("// RecordingRepository, AtomicFile\nauto s = \"std::filesystem\";\n"
                                                 "RecordingRepositoryish x; MyAtomicFile y;\n"), OwnWriters) == 0,
          QStringLiteral("A13 writers: catches the repository (a forward declaration too), each split writer, the atomic "
                         "write and std::filesystem; passes a comment, a string and a longer name"));
    check(own("App/x.cpp", QStringLiteral("auto d = SwingStore::load(p);\nSwingStoreRecordingRepository r;\n"), OwnSwingStore) == 1,
          QStringLiteral("A13 SwingStore: catches the swing store by name, not the repository's longer name"));
    check(own("App/x.cpp", QStringLiteral("#include \"../Stores/swing_paths.h\"\n#include \"session_store.h\"\n"
                                          "#include \"../Buffer/types.h\"\n// #include \"../Stores/swing_paths.h\"\n"), OwnStoreHeaders) == 2,
          QStringLiteral("A13 store headers: catches any src/Stores header, by path or bare name; passes another header "
                         "and a commented-out include"));
    check(isStoreHeader(QStringLiteral("Stores/swing_paths.h")) && isStoreHeader(QStringLiteral("Stores/swing_video_writer.h"))
              && !isStoreHeader(QStringLiteral("Vocabulary/Recording/swing_export_job.h")) && !isStoreHeader(QStringLiteral("Stores/x.h"))
              && isRepositoryHeader(QStringLiteral("Stores/swing_doc.h")) && !isRepositoryHeader(QStringLiteral("Stores/swing_paths.h"))
              && isRepositoryHeader(QStringLiteral("DomainModel/session_repository.h")),
          QStringLiteral("A13's store-header list: every store header is a store header, a repository is flagged for A5(b), "
                         "and a header elsewhere (or unlisted) is neither"));
    const Source fakeStore = makeSource(QStringLiteral("Stores/zipper.h"), QStringLiteral(
        "class Zipper : public QObject\n{\n    Q_OBJECT\npublic:\n};\nstruct Plain { int a; };\nclass Later;\n"));
    const Source fakeMain = makeSource(QStringLiteral("Gui/main.cpp"), QStringLiteral(
        "pinpoint::Zipper zipper;\nPlain plain;\nm.zipOut = &zipper;\nm.other = &plain;\n"
        "engine.rootContext()->setContextProperty(QStringLiteral(\"zipCtx\"), &zipper);\n"));
    const QStringList qmlNames = qmlStoreNames({ fakeStore }, fakeMain);
    check(qmlNames.size() == 3 && qmlNames.contains(QStringLiteral("Zipper")) && qmlNames.contains(QStringLiteral("zipOut"))
              && qmlNames.contains(QStringLiteral("zipCtx")),
          QStringLiteral("A13 QML: a Stores QObject's class, and the names main.cpp hands one to QML under, are read from "
                         "the tree (got: %1)").arg(qmlNames.join(QStringLiteral(", "))));
    check(own("Gui/x/PpY.qml", QStringLiteral("Item {\n  property var e: app.zipOut\n  function f() { app.zipOut.go(); }\n"
                                              "  // app.zipOut in a comment\n  property string s: \"zipOut\"\n  Zipper { }\n}\n"),
              OwnQml, qmlNames) == 3
              && own("Gui/x/y.cpp", QStringLiteral("auto z = m.zipOut;\n"), OwnQml, qmlNames) == 0,
          QStringLiteral("A13 QML: catches QML naming a Stores object or class; passes a comment, a string and C++"));
    check(own("App/x.cpp", QStringLiteral("auto d = shot->folder();\nQFile f(d + \"/swing.ppsw\");\nauto s = SwingStore::load(d);\n"), OwnFolder) == 2
              && own("App/x.cpp", QStringLiteral("auto d = QDir::cleanPath(shot->folder());\nauto n = QFileInfo(s.folder()).fileName();\n"), OwnFolder) == 0
              && own("App/x.cpp", QStringLiteral("QFile f(p);\n"), OwnFolder) == 0,
          QStringLiteral("A13 folder(): catches a file opened in a file that takes a folder(); passes path text and a file "
                         "that takes none"));
    check(pythonFindings(QStringLiteral(
              "p = os.path.join(d, \"truth.json\")\nq = d + '/swing.ppsw'\nfor f in glob('*.ppsw'):\n    pass\n"
              "# swing.ppsw in a comment\n\"\"\"A docstring naming swing.ppsw\"\"\"\nr = \"truth.json.bak\"\n"
              "s = \"thumb.jpg\"\n")).size() == 4,
          QStringLiteral("A13 Python: catches a shot file's name in a string (truth.json, swing.ppsw, *.ppsw, thumb.jpg); "
                         "passes a comment, a docstring and a longer name"));
    check(ownScopeOf(QStringLiteral("Gui/shot/shot_processor.cpp")) == QLatin1String("Gui/shot/")
              && ownScopeOf(QStringLiteral("Diagnostics/derived/series/x.h")) == QLatin1String("Diagnostics/")
              && ownScopeOf(QStringLiteral("Gui/main.cpp")).isEmpty() && ownScopeOf(QStringLiteral("Stores/x.cpp")).isEmpty()
              && ownScopeOf(QStringLiteral("DomainModel/shot.cpp")).isEmpty()
              && ownScopeOf(QStringLiteral("Core/atomic_write.h")).isEmpty()
              && ownScopeOf(QStringLiteral("Core/atomic_write_x.h")) == QLatin1String("Core/")
              && ownScopeOf(QStringLiteral("Core/folder_lock.h")) == QLatin1String("Core/")
              && pyScopeOf(QStringLiteral("shaftlab/a/b.py")) == QLatin1String("tools/shaftlab/")
              && pyScopeOf(QStringLiteral("render_icon.py")) == QLatin1String("tools/") && pyScopeOf(QStringLiteral("pp_swingdoc.py")).isEmpty(),
          QStringLiteral("A13's scopes: src/<dir>/ and src/Gui/<dir>/; tools/<dir>/ and tools/; the owners in none (Core/atomic_write.{h,cpp} alone, "
                         "not the rest of Core)"));
    // Phase 3: tools/ C++ and QML are read, by folder; a shot file named in a C++ or QML string; Python importing ppswing.
    check(ownScopeOf(QStringLiteral("tools/swinglab/src/swinglab_run.cpp")) == QLatin1String("tools/swinglab/")
              && ownScopeOf(QStringLiteral("tools/probes/swing3d_panel.qml")) == QLatin1String("tools/probes/")
              && ownScopeOf(QStringLiteral("tools/x.cpp")) == QLatin1String("tools/")
              && ownScopeOf(QStringLiteral("tools/entry/tool_entry.cpp")).isEmpty()
              && ownScopeOf(QStringLiteral("tools/entry/tool_entry.h")) == QLatin1String("tools/entry/")
              && ownScopeOf(QStringLiteral("tools/entry/tool_entry_x.cpp")) == QLatin1String("tools/entry/"),
          QStringLiteral("A13's tools scopes: tools/<dir>/ for a file under tools/ (its C++ and QML), tools/ for tools/'s own; the "
                         "tools' one composition root, tools/entry/tool_entry.cpp alone, in none"));
    check(own("tools/swinglab/src/x.cpp", QStringLiteral("#include \"../../../src/Stores/swing_paths.h\"\n#include \"swing_paths.h\"\n"
                                                         "#include \"../../../src/Buffer/types.h\"\n"), OwnStoreHeaders) == 2,
          QStringLiteral("A13 store headers under tools/: a src/Stores header by its path from tools/, or bare; passes another header"));
    check(own("App/x.cpp", QStringLiteral("QFile f(d + \"/swing.ppsw\");\nauto t = QStringLiteral(\"truth_dtl.json\");\n"
                                          "const char *k[] = { \"swing_phasegrid.json\", \"Face-On.ballbase.f32\" };\n"
                                          "// \"swing.json\" in a comment\nauto r = \"result.json\";\nauto z = \"swing.ppsw.bak\";\n"), OwnFileNames) == 4
              && own("Gui/x/PpY.qml", QStringLiteral("Item { property string p: dir + \"/thumb.jpg\" }\n"), OwnFileNames) == 1,
          QStringLiteral("A13 file names: catches a shot file's name in a C++ or QML string (swing.ppsw, truth_dtl.json, the phase grid, "
                         "a ball baseline, thumb.jpg); passes a comment, a run output and a longer name"));
    check(pythonFindings(QStringLiteral("import ppswing\nfrom ppswing import load_swing\n# import ppswing\nimport ppswingx\n"
                                        "x = 'import ppswing'\n    import ppswing as p\n")).size() == 3,
          QStringLiteral("A13 Python: catches importing ppswing (import, from, indented); passes a comment, a string and a longer name"));
    check(pythonFindings(QStringLiteral(
              "v = os.path.join(d, st[\"file\"])\nw = st.get('file')\nx = st.get( \"file\", \"\")\n"
              "for f in glob('*.raw'):\n    pass\nr = d + '/Face-On.mp4'\nq = 'DTL.raw'\np = '.mp4'\n"
              "# st[\"file\"] in a comment\no = f\"{stem}_annotated.mp4\"\nj = '{sid}.raw.json'\nk = st[\"filename\"]\n"
              "m = media(d, 'Face-On')\nh = [\"file\", \"serial\"]\n")).size() == 7,
          QStringLiteral("A13 Python media (Python tools only, through pp_swingdoc.media): catches a stream's 'file' key "
                         "(subscript, get) and a shot's media name (*.raw, <camera>.mp4, .mp4); passes a comment, a tool's own "
                         "output name, a longer key, a list holding \"file\" and media()"));
    check(mediaPathFindings(makeSource(QStringLiteral("Gui/replay/x.cpp"),
                                       QStringLiteral("auto p = shot->mediaPath(alias, MediaPart::Video);\n"
                                                      "// shot->mediaPath(a) in a comment\nauto s = \"mediaPath(\";\n"
                                                      "auto q = shot.mediaPath (QStringLiteral(\"DTL\"), MediaPart::Raw);\n"
                                                      "auto r = myMediaPath(x);\n"))).size() == 2
              && mayCallMediaPath(QStringLiteral("tools/swingdoc/pps_swingdoc.cpp")) && !mayCallMediaPath(QStringLiteral("tools/swingdoc/pps_truth.cpp"))
              && !mayCallMediaPath(QStringLiteral("Gui/shot/disk_replay_source.cpp")),
          QStringLiteral("A13 media lock: catches a call of mediaPath (Python tools only: pps_swingdoc alone may); passes a "
                         "comment, a string and a longer name"));

    // A14: the write keys' pins bite, and pass what they are not for.
    {
        const QString keys = QStringLiteral("template <class Owner>\nclass WriteKey\n{\n    WriteKey() {}\n    friend Owner;\n"
                                            "    friend  struct WriteKeysForTests;\n    friend struct WriteKeysForMigrations;\n};\n"
                                            "// friend class SessionStore; in a comment is no friend\n");
        const QString more  = keys + QStringLiteral("class Other { friend class SessionStore; };\n");
        QString       fewer = keys;
        fewer.replace(QStringLiteral("    friend struct WriteKeysForMigrations;\n"), QString());
        const auto friendsOf = [](const QString &text) {
            return writeKeyFriends(makeSource(QStringLiteral("DomainModel/write_keys.h"), text));
        };
        check(writeKeyFriendsExact(friendsOf(keys)) && !writeKeyFriendsExact(friendsOf(more)) && !writeKeyFriendsExact(friendsOf(fewer)),
              QStringLiteral("A14 friends: exactly Owner, WriteKeysForTests and WriteKeysForMigrations (a comment is none); one "
                             "more, or one fewer, fails"));
        const QString testKeys = QStringLiteral("#define PP_WRITE_KEYS_FOR_TESTS\n#include \"../DomainModel/tests/write_keys_for_tests.h\"\n"
                                                "#  include <write_keys_for_tests.h>\n// #include \"write_keys_for_tests.h\" in a comment\n"
                                                "auto s = \"write_keys_for_tests.h\";\n#define PP_WRITE_KEYS_FOR_TESTS_TOO 1\n");
        check(writeKeyFindings(makeSource(QStringLiteral("Gui/shot/x.cpp"), testKeys), true).size() == 3
              && writeKeyFindings(makeSource(QStringLiteral("Gui/tests/x_test.cpp"), testKeys), false).isEmpty(),
              QStringLiteral("A14 the tests' key: catches a product file defining PP_WRITE_KEYS_FOR_TESTS or including "
                             "write_keys_for_tests.h; passes a comment, a string, a longer macro and a test file"));
        const QString migInclude = QStringLiteral("#include \"../DomainModel/migration_write_keys.h\"\n");
        const QString migDefine  = QStringLiteral("#define PP_MIGRATION_WRITE_KEYS\n");
        check(writeKeyFindings(makeSource(QStringLiteral("Gui/settings/x.cpp"), migInclude), true).size() == 1
              && writeKeyFindings(makeSource(QStringLiteral("Stores/library_conversion_store.cpp"), migInclude), true).isEmpty()
              && writeKeyFindings(makeSource(QStringLiteral("tools/migrate/migrate_step2.cpp"), migInclude), true).isEmpty()
              && writeKeyFindings(makeSource(QStringLiteral("tools/storage/pps_convert_library.cpp"), migDefine), true).size() == 1
              && writeKeyFindings(makeSource(QStringLiteral("Gui/tests/x_test.cpp"), migDefine), false).size() == 1,
              QStringLiteral("A14 the migration key: catches its header in a product file that is not one of the four, and "
                             "PP_MIGRATION_WRITE_KEYS defined in any source, a migration file's and a test's too"));
        const QString macro    = QStringLiteral("PP_WRITE_KEYS_FOR_TESTS");
        const QString legal    = QStringLiteral("function(pp_add_test name)\n    target_compile_definitions(${name} PRIVATE\n"
                                                "        PP_WRITE_KEYS_FOR_TESTS)\nendfunction()\n"
                                                "# target_compile_definitions(PinPointStudio PRIVATE PP_WRITE_KEYS_FOR_TESTS) in a comment\n"
                                                "set(OTHER PP_WRITE_KEYS_FOR_TESTS_TOO)\n");
        const QString bypasses = QStringLiteral("target_compile_definitions(PinPointStudio PRIVATE PP_WRITE_KEYS_FOR_TESTS)\n"
                                                "add_compile_definitions(PP_WRITE_KEYS_FOR_TESTS)\n"
                                                "set(CMAKE_CXX_FLAGS \"${CMAKE_CXX_FLAGS} -DPP_WRITE_KEYS_FOR_TESTS\")\n");
        const QStringList found = keyMacroDefinitions(QStringLiteral("CMakeLists.txt"), bypasses, macro);
        check(keyMacroDefinitions(QStringLiteral("tests/cmake/PinPointTests.cmake"), legal, macro)
                      == QStringList{ QStringLiteral("tests/cmake/PinPointTests.cmake|target_compile_definitions|${name}") }
                  && found == QStringList{ QStringLiteral("CMakeLists.txt|target_compile_definitions|PinPointStudio"),
                                           QStringLiteral("CMakeLists.txt|add_compile_definitions|?"),
                                           QStringLiteral("CMakeLists.txt|set|CMAKE_CXX_FLAGS") }
                  && !wantedKeyMacroDefinitions(macro).contains(found.first()),
              QStringLiteral("A14 CMake: names pp_add_test's definition (across lines); catches a product target, "
                             "add_compile_definitions and -D in a flags string; passes a comment and a longer macro"));
    }
}

// ── The allow-list ─────────────────────────────────────────────────────────────────────────────
struct Allow {
    int     count = 0;
    QString reason;
    QString step;
    int     line = 0;
};

QMap<QString, Allow> readAllowList(const QString &path, bool *ok, QMap<QString, int> *perStep)
{
    QMap<QString, Allow> out;
    QFile                f(path);
    *ok = f.open(QIODevice::ReadOnly | QIODevice::Text);
    if (!*ok) return out;
    static const QRegularExpression tag(QStringLiteral(
        R"(#\s*(step\s+[1-8](?:\.\d+)?|platform refactor \((?:capture|settings|#224)\)|#222|not domain \(§8\.3\)|unplanned|kept(?: \([^()]+\))?)\s*$)"));
    // A9 and A10 are not in it: each lands with no allow-list line (IM §1.4), so a line for either is refused as malformed.
    static const QRegularExpression ruleRe(QStringLiteral(R"(^A[1-8]$)"));
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        const QString l = lines.at(i).trimmed();
        if (l.isEmpty() || l.startsWith(QLatin1Char('#'))) continue;
        const QStringList parts = l.split(QLatin1Char('|'));
        const auto        t     = tag.match(l);
        // The WHY is everything between the count and the tag; the tag may hold a '#' of its own ("(#224)", "#222").
        const QString     why   = t.hasMatch() ? l.left(t.capturedStart(0)).split(QLatin1Char('|')).mid(3).join(QLatin1Char('|')).trimmed()
                                               : QString();
        const bool        okLine = parts.size() >= 4 && ruleRe.match(parts.at(1).trimmed()).hasMatch()
                            && parts.at(2).trimmed().toInt() > 0 && t.hasMatch() && !why.isEmpty();
        if (!okLine) {
            check(false, QStringLiteral("allow-list line %1 is path | rule | count | WHY # step N (or # step N.n / # platform refactor (capture|settings|#224) / "
                                 "# #222 / # not domain (§8.3) / # unplanned / # kept [(reason)]): %2").arg(i + 1).arg(l));
            continue;
        }
        Allow a;
        a.count  = parts.at(2).trimmed().toInt();
        a.reason = parts.mid(3).join(QLatin1Char('|')).trimmed();
        a.step   = t.captured(1);
        a.line   = i + 1;
        const QString key = parts.at(0).trimmed() + QLatin1Char('|') + parts.at(1).trimmed();
        if (out.contains(key)) {
            check(false, QStringLiteral("allow-list line %1 repeats %2 (line %3): one line per file and rule")
                             .arg(i + 1).arg(key).arg(out.value(key).line));
            continue;
        }
        out.insert(key, a);
        (*perStep)[a.step] += 1;
    }
    return out;
}

} // namespace

int main()
{
    selfTest();
    g_contextCrossings = 0;   // the fixtures' crossings are not the tree's

    const QString root = QStringLiteral(PP_SRC_ROOT);
    if (!QDir(root).exists()) {
        check(false, QStringLiteral("the source tree is where the build says it is (%1)").arg(root));
        return 1;
    }
    bool               allowOk = false;
    QMap<QString, int> perStep;
    const auto         allow = readAllowList(QStringLiteral(PP_ARCH_ALLOWLIST), &allowOk, &perStep);
    std::printf("\n=== the code keeps to the target architecture (03-target-architecture.md §2, §11) ===\n");
    check(allowOk, QStringLiteral("the allow-list was read (%1)").arg(QStringLiteral(PP_ARCH_ALLOWLIST)));

    // Read the tree once.
    static const QStringList skipParts{ QStringLiteral("tests"), QStringLiteral("Testing"),
                                        QStringLiteral("third_party"), QStringLiteral("build") };
    static const QStringList cppExt{ QStringLiteral("cpp"), QStringLiteral("cc"), QStringLiteral("h"),
                                     QStringLiteral("hpp"), QStringLiteral("mm") };
    Tree           tree;
    QVector<QPair<QString, QString>> texts;      // rel, text
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString rel  = QDir(root).relativeFilePath(path);
        bool          skip = false;
        for (const QString &p : rel.split(QLatin1Char('/'))) skip = skip || skipParts.contains(p);
        if (skip) continue;
        const QString ext = QFileInfo(rel).suffix();
        const bool    cpp = cppExt.contains(ext);
        if (!cpp && ext != QLatin1String("qml") && ext != QLatin1String("js")) continue;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        texts.append({ rel, QString::fromUtf8(f.readAll()) });
        if (cpp) {
            tree.files.insert(rel);
            tree.byName[QFileInfo(rel).fileName()].append(rel);
        }
    }
    check(tree.files.size() > 500, QStringLiteral("the C++ sources were found and read (%1 files)").arg(tree.files.size()));
    check(texts.size() - tree.files.size() > 100,
          QStringLiteral("the QML/JS sources were found and read (%1 files)").arg(texts.size() - tree.files.size()));

    QStringList unplaced;
    QMap<QString, QVector<Finding>> byKey;     // "path|rule" → findings
    for (const auto &t : texts) {
        if (!t.first.endsWith(QLatin1String(".qml")) && !t.first.endsWith(QLatin1String(".js")) && ringOf(t.first) < 0)
            unplaced << t.first;
        for (const Finding &fd : scan(makeSource(t.first, t.second), tree))
            byKey[t.first + QLatin1Char('|') + fd.rule].append(fd);
    }
    for (const QString &u : unplaced) std::printf("      %s\n", qPrintable(u));
    check(unplaced.isEmpty(), QStringLiteral("every C++ file's directory has a ring in the table (a new directory is placed on purpose)"));

    // A9's tables: every C++ file has a context or is Platform, and no entry is stale (a stale key checks nothing).
    QStringList noContext, stale;
    for (const QString &f : tree.files)
        if (contextOf(f) == NoContext) noContext << f;
    noContext.sort();
    for (const QString &u : noContext) std::printf("      %s\n", qPrintable(u));
    check(noContext.isEmpty(), QStringLiteral("every C++ file has a context, or is Platform, in A9's tables (IM §4.1's Context "
                                              "column, as R13 placed it): a new directory is placed on purpose, by a ruling"));
    for (const auto &d : dirContexts()) {
        if (d.first == QLatin1String("Coaching/")) continue;   // the Coaching context's folder: empty until its first file
        bool any = false;
        for (const QString &f : tree.files) any = any || f.startsWith(d.first);
        if (!any) stale << d.first;
    }
    QStringList keys = fileContexts().keys();
    for (const auto &c : hubContracts()) keys << QString::fromLatin1(c.stem);
    for (const QString &k : keys) {
        bool any = false;
        for (const QString &f : tree.files) any = any || stemOf(f) == k;
        if (!any) stale << k;
    }
    for (const QString &k : stale) std::printf("      %s\n", qPrintable(k));
    check(stale.isEmpty(), QStringLiteral("every entry of A9's tables and of the hub's contracts names a directory or file in the tree"));

    static const char *ruleNames[] = { "A1 includes from an inner ring into an outer one, or from an adapter outside Gui into Gui",
                                       "A2 QML creating a session/athlete-scoped type",
                                       "A3 folder-name parsing outside SwingPaths / SessionIdentity",
                                       "A4 session/athlete file names outside their owner",
                                       "A5 file access or a repository include outside the repositories (P11)",
                                       "A6 QVariantMap/QVariantList on the QML boundary",
                                       "A7 functions over 300 lines in rings 1-2",
                                       "A8 Analysis past the Recording contract",
                                       "A9 a context including a later one, the hub past its contracts, or Shared including a context (R-CTX-1)",
                                       "A10 the Rig's header included outside the composition root, app.rig and the Rig's store" };
    int totalEntries = 0, totalAllowed = 0;
    std::printf("\n");
    for (int r = 0; r < 10; ++r) {    // A9 and A10 have no allow-list line: readAllowList() refuses one
        const QString rule = QStringLiteral("A%1").arg(r + 1);
        QStringList   over, slack;
        int           allowed = 0, entries = 0;
        for (auto k = byKey.cbegin(); k != byKey.cend(); ++k) {
            if (!k.key().endsWith(QLatin1Char('|') + rule)) continue;
            const int n = k.value().size();
            const int a = allow.value(k.key()).count;
            allowed += qMin(n, a);
            if (n > a) {
                const QString file = k.key().section(QLatin1Char('|'), 0, 0);
                over << QStringLiteral("%1: %2 finding%3, %4 allowed").arg(file).arg(n).arg(n == 1 ? "" : "s").arg(a);
                for (const Finding &fd : k.value())
                    over << QStringLiteral("    %1:%2  %3").arg(file).arg(fd.line).arg(fd.text);
            }
        }
        for (auto a = allow.cbegin(); a != allow.cend(); ++a) {
            if (!a.key().endsWith(QLatin1Char('|') + rule)) continue;
            ++entries;
            const int n = byKey.value(a.key()).size();
            if (n < a.value().count)
                slack << QStringLiteral("%1 allows %2, finds %3 — lower the count (allow-list line %4)")
                             .arg(a.key().section(QLatin1Char('|'), 0, 0)).arg(a.value().count).arg(n).arg(a.value().line);
        }
        totalEntries += entries;
        totalAllowed += allowed;
        for (const QString &o : over) std::printf("      %s\n", qPrintable(o));
        check(over.isEmpty(), QStringLiteral("%1: none outside the allow-list (%2 allowed in %3 file%4)")
                                  .arg(QLatin1String(ruleNames[r])).arg(allowed).arg(entries).arg(entries == 1 ? "" : "s"));
        for (const QString &s : slack) std::printf("      note: %s\n", qPrintable(s));
    }
    // A11 (#379 step 15; the owner, 29 Nov 2026): the analysis block's composition and its one projection, the integrity
    // blocks and the card's data warning are pure JSON — capture reaches them with no store, so they open nothing. Their
    // code (comments and string text stripped) names no file, folder or store access at all: wider than A5's list, and
    // with no allow-list line possible.
    {
        static const QRegularExpression fileAccess(QStringLiteral(
            R"(\b(QFile|QSaveFile|QDir|QFileInfo|QDirIterator|QTemporaryFile|QTemporaryDir|QStandardPaths|QLockFile|)"
            R"(fopen|fstream|ofstream|ifstream|filesystem|AtomicFile|atomicWrite\w*|FolderLock|SwingStore\w*|SwingDoc\w*)\b)"));
        for (const char *rel : { "Analysis/swing_analysis_detail.h", "Analysis/swing_analysis_detail.cpp",
                                 "Vocabulary/Analysis/analysis_path_json.h", "Analysis/dtl_overlay_payload.h" }) {
            QFile f(root + QLatin1Char('/') + QLatin1String(rel));
            const bool read = f.open(QIODevice::ReadOnly);
            const Source src = makeSource(QLatin1String(rel), read ? QString::fromUtf8(f.readAll()) : QString());
            const QRegularExpressionMatch m = fileAccess.match(src.code);
            check(read && !m.hasMatch(),
                  QStringLiteral("A11 %1 opens no file and names no store%2").arg(QLatin1String(rel),
                      m.hasMatch() ? QStringLiteral(" (it names %1)").arg(m.captured(1)) : QString()));
        }
    }

    // A12 (#379 step 15; R-REC-1): ONE WRITER of a shot's files, its Shot. Capture, the phone filer and the launch monitor
    // hand their Shot what they captured, and their code (comments and strings stripped) names no repository, no shot
    // writer and no file write: no RecordingRepository (not even a forward declaration), no SwingStore / SwingDocWriter,
    // none of the capture writers, no atomic write. No allow-list line: the list refuses one.
    {
        static const QRegularExpression writerName(QStringLiteral(
            R"(\b(RecordingRepository|SwingStoreRecordingRepository|SwingStore|SwingDocWriter|SwingVideoWriter|)"
            R"(SensorStreamWriter|BallTrackWriter|CaptureWriters|AtomicFile|atomicWrite\w*|writeClipFile|createFromCapture|)"
            R"(writeMedia|writeDocument|writeDeviceOnlySwing|writeHeaderOnlySwing)\b)"));
        for (const char *rel : { "Gui/shot/shot_processor.h", "Gui/shot/shot_processor.cpp", "Gui/shot/capture_context.h",
                                 "Gui/shot/capture_context.cpp", "Gui/shot/ppcp_clip_filer.h", "Gui/shot/ppcp_clip_filer.cpp",
                                 "Gui/launchmonitor/launch_monitor_controller.h",
                                 "Gui/launchmonitor/launch_monitor_controller.cpp" }) {
            QFile f(root + QLatin1Char('/') + QLatin1String(rel));
            const bool read = f.open(QIODevice::ReadOnly);
            const Source src = makeSource(QLatin1String(rel), read ? QString::fromUtf8(f.readAll()) : QString());
            const QRegularExpressionMatch m = writerName.match(src.code);
            check(read && !m.hasMatch(),
                  QStringLiteral("A12 %1 writes no shot file: it hands its Shot what it captured%2").arg(QLatin1String(rel),
                      m.hasMatch() ? QStringLiteral(" (it names %1)").arg(m.captured(1)) : QString()));
        }
    }

    // A13 (the shot-ownership plan's phase 2b): the ownership lint, locked by scope. No allow-list line: the list refuses
    // one. Each check is locked or pending per scope (ownershipScopes(), pythonScopes()); a locked check finds nothing.
    {
        std::printf("\n=== A13 a shot's files are reached only through their owners, scope by scope ===\n");
        // The store-header list is EVERY header in src/Stores, and every entry is a file.
        QStringList missing, staleHeaders;
        for (const QString &f : tree.files)
            if (f.startsWith(QLatin1String("Stores/")) && f.count(QLatin1Char('/')) == 1
                && (f.endsWith(QLatin1String(".h")) || f.endsWith(QLatin1String(".hpp"))) && !isStoreHeader(f))
                missing << f;
        for (const StoreHeader &h : storeHeaders())
            if (!tree.files.contains(QLatin1String(h.stem) + QStringLiteral(".h"))) staleHeaders << QLatin1String(h.stem);
        for (const QString &m : missing) std::printf("      not listed: %s\n", qPrintable(m));
        for (const QString &m : staleHeaders) std::printf("      no such header: %s.h\n", qPrintable(m));
        check(missing.isEmpty() && staleHeaders.isEmpty(),
              QStringLiteral("A13 storeHeaders() lists every header in src/Stores (%1), and nothing else").arg(storeHeaders().size()));

        // The QML check's names, read from the tree: the Stores QObjects, and the names main.cpp hands them to QML under.
        QVector<Source> storeSources;
        Source          mainSource;
        for (const auto &t : texts) {
            if (isStoreHeader(t.first)) storeSources.append(makeSource(t.first, t.second));
            if (t.first == QLatin1String("Gui/main.cpp")) mainSource = makeSource(t.first, t.second);
        }
        const QStringList qmlNames = qmlStoreNames(storeSources, mainSource);
        std::printf("  the QML check's names (Stores QObjects, and what main.cpp hands them to QML as): %s\n",
                    qPrintable(qmlNames.join(QStringLiteral(", "))));

        // Every scanned file's scope has a row; every row holds a file; every phase is one of the plan's.
        QHash<QString, int> rowOf;
        for (int r = 0; r < ownershipScopes().size(); ++r) rowOf.insert(QLatin1String(ownershipScopes().at(r).scope), r);
        QMap<QString, QVector<QPair<QString, Finding>>> found;   // "scope|check" → (file, finding)
        QSet<QString> seen;
        QStringList   unplacedScopes;
        // src/'s C++ and QML, then tools/'s (phase 3), spelt "tools/…"; tools/'s tests/, Testing/, third_party/ and build/
        // folders are skipped as src/'s are.
        QVector<QPair<QString, QString>> ownTexts = texts;
        {
            const QString toolsRoot = QStringLiteral(PP_TOOLS_ROOT);
            QDirIterator  tit(toolsRoot, QDir::Files, QDirIterator::Subdirectories);
            int           toolFiles = 0;
            while (tit.hasNext()) {
                const QString path = tit.next();
                const QString rel  = QDir(toolsRoot).relativeFilePath(path);
                bool          skip = false;
                for (const QString &p : rel.split(QLatin1Char('/'))) skip = skip || skipParts.contains(p);
                const QString ext = QFileInfo(rel).suffix();
                if (skip || (!cppExt.contains(ext) && ext != QLatin1String("qml") && ext != QLatin1String("js"))) continue;
                QFile f(path);
                if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
                ownTexts.append({ QStringLiteral("tools/") + rel, QString::fromUtf8(f.readAll()) });
                ++toolFiles;
            }
            check(toolFiles > 20, QStringLiteral("A13 the C++ and QML sources under tools/ were found and read (%1 files)").arg(toolFiles));
        }
        for (const auto &t : ownTexts) {
            const QString scope = ownScopeOf(t.first);
            if (scope.isEmpty()) continue;
            seen.insert(scope);
            if (!rowOf.contains(scope)) {
                if (!unplacedScopes.contains(scope)) unplacedScopes << scope;
                continue;
            }
            const Source src = makeSource(t.first, t.second);
            for (int c = 0; c < OwnCppChecks; ++c)
                for (const Finding &fd : ownershipFindings(src, tree, c, qmlNames))
                    found[scope + QLatin1Char('|') + QString::number(c)].append({ t.first, fd });
        }
        for (const QString &u : unplacedScopes) std::printf("      %s\n", qPrintable(u));
        check(unplacedScopes.isEmpty(), QStringLiteral("A13 every folder under src/ and tools/ holding C++ or QML has a row in ownershipScopes() (a new folder is placed on purpose)"));
        // THE MEDIA LOCK (Python tools only): nothing but pps_swingdoc calls Shot::mediaPath, in src/ or tools/. No row:
        // locked everywhere.
        QStringList mediaCalls;
        for (const auto &t : ownTexts) {
            if (mayCallMediaPath(t.first) || t.first.endsWith(QLatin1String(".qml")) || t.first.endsWith(QLatin1String(".js"))) continue;
            for (const Finding &fd : mediaPathFindings(makeSource(t.first, t.second)))
                mediaCalls << QStringLiteral("%1:%2  %3").arg(t.first).arg(fd.line).arg(fd.text);
        }
        for (const QString &m : mediaCalls) std::printf("      %s\n", qPrintable(m));
        check(mediaCalls.isEmpty(), QStringLiteral("A13 media lock: only tools/swingdoc/pps_swingdoc.cpp calls mediaPath (Python tools only)"));
        QStringList emptyRows, badPhases;
        for (const OwnScope &o : ownershipScopes()) {
            if (!seen.contains(QLatin1String(o.scope))) emptyRows << QLatin1String(o.scope);
            for (int c = 0; c < OwnCppChecks; ++c)
                if (*o.phase[c] && !isOwnershipPhase(QLatin1String(o.phase[c])))
                    badPhases << QStringLiteral("%1 %2: \"%3\"").arg(QLatin1String(o.scope), QLatin1String(ownCheckName(c)), QLatin1String(o.phase[c]));
        }

        // Python: under src/ (locked everywhere) and tools/ (pythonScopes()).
        QMap<QString, QVector<QPair<QString, Finding>>> pyFound;   // scope → (file, finding)
        QSet<QString> pySeen;
        QStringList   pyUnplaced;
        int           pyFiles = 0;
        const QString toolsRoot = QStringLiteral(PP_TOOLS_ROOT);
        static const QStringList pySkip{ QStringLiteral("tests"), QStringLiteral("Testing"), QStringLiteral("third_party"),
                                         QStringLiteral("build"), QStringLiteral("__pycache__") };
        for (const auto &base : { std::make_pair(root, true), std::make_pair(toolsRoot, false) }) {
            QDirIterator pit(base.first, { QStringLiteral("*.py") }, QDir::Files, QDirIterator::Subdirectories);
            while (pit.hasNext()) {
                const QString path = pit.next();
                const QString rel  = QDir(base.first).relativeFilePath(path);
                bool          skip = false;
                for (const QString &p : rel.split(QLatin1Char('/'))) skip = skip || pySkip.contains(p);
                if (skip) continue;
                const QString scope = base.second ? QStringLiteral("src/") : pyScopeOf(rel);
                if (scope.isEmpty()) continue;
                QFile f(path);
                if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
                ++pyFiles;
                pySeen.insert(scope);
                bool placed = scope == QLatin1String("src/");
                for (const PyScope &p : pythonScopes()) placed = placed || scope == QLatin1String(p.scope);
                if (!placed) {
                    if (!pyUnplaced.contains(scope)) pyUnplaced << scope;
                    continue;
                }
                const QString shown = (base.second ? QStringLiteral("src/") : QStringLiteral("tools/")) + rel;
                for (const Finding &fd : pythonFindings(QString::fromUtf8(f.readAll()))) pyFound[scope].append({ shown, fd });
            }
        }
        check(pyFiles > 100, QStringLiteral("A13 the Python sources under src/ and tools/ were found and read (%1 files)").arg(pyFiles));
        for (const QString &u : pyUnplaced) std::printf("      %s\n", qPrintable(u));
        check(pyUnplaced.isEmpty(), QStringLiteral("A13 every tools/ folder holding Python has a row in pythonScopes()"));
        for (const PyScope &p : pythonScopes()) {
            if (!pySeen.contains(QLatin1String(p.scope))) emptyRows << QLatin1String(p.scope);
            if (*p.phase && !isOwnershipPhase(QLatin1String(p.phase)))
                badPhases << QStringLiteral("%1 Python: \"%2\"").arg(QLatin1String(p.scope), QLatin1String(p.phase));
        }
        for (const QString &e : emptyRows) std::printf("      %s\n", qPrintable(e));
        check(emptyRows.isEmpty(), QStringLiteral("A13 every scope row names a folder that holds a file it checks"));
        for (const QString &b : badPhases) std::printf("      %s\n", qPrintable(b));
        check(badPhases.isEmpty(), QStringLiteral("A13 every pending scope names a phase of the plan (4a-4d, 6, 7)"));

        // Locked: nothing found. Pending: still something to clean (else it is locked now, and the row must say so).
        auto judge = [&](int chk, const QString &scope, const char *phase,
                         const QVector<QPair<QString, Finding>> &hits, QStringList *locked, QStringList *pending,
                         QStringList *nowClean) {
            if (!*phase) {
                for (const auto &h : hits)
                    *locked << QStringLiteral("%1:%2  %3  (%4, locked)").arg(h.first).arg(h.second.line).arg(h.second.text,
                                                                                                         QLatin1String(ownCheckName(chk)));
            } else if (hits.isEmpty()) {
                *nowClean << QStringLiteral("%1 %2 (pending phase %3) is clean: lock it").arg(scope, QLatin1String(ownCheckName(chk)),
                                                                                                 QLatin1String(phase));
            } else {
                *pending << QStringLiteral("%1 (phase %2)").arg(scope, QLatin1String(phase));
            }
        };
        for (int c = 0; c <= OwnPython; ++c) {
            QStringList locked, pending, nowClean;
            int         lockedScopes = 0;
            if (c < OwnCppChecks) {
                for (const OwnScope &o : ownershipScopes()) {
                    lockedScopes += *o.phase[c] ? 0 : 1;
                    judge(c, QLatin1String(o.scope), o.phase[c], found.value(QLatin1String(o.scope) + QLatin1Char('|') + QString::number(c)),
                          &locked, &pending, &nowClean);
                }
            } else {
                ++lockedScopes;
                judge(c, QStringLiteral("src/"), "", pyFound.value(QStringLiteral("src/")), &locked, &pending, &nowClean);
                for (const PyScope &p : pythonScopes()) {
                    lockedScopes += *p.phase ? 0 : 1;
                    judge(c, QLatin1String(p.scope), p.phase, pyFound.value(QLatin1String(p.scope)), &locked, &pending, &nowClean);
                }
            }
            for (const QString &l : locked) std::printf("      %s\n", qPrintable(l));
            for (const QString &n : nowClean) std::printf("      %s\n", qPrintable(n));
            check(locked.isEmpty() && nowClean.isEmpty(),
                  QStringLiteral("A13 %1: none in the %2 locked scopes, and no pending scope already clean")
                      .arg(QLatin1String(ownCheckName(c))).arg(lockedScopes));
            if (!pending.isEmpty())
                std::printf("      pending: %s\n", qPrintable(pending.join(QStringLiteral(", "))));
        }
    }

    // A14 (the shot-ownership plan's phase 3b): the write keys. No allow-list line: the list refuses one. Every C++ file
    // under src/ and tools/, tests/ folders included (a test may use the tests' keys, never define the migrations').
    {
        std::printf("\n=== A14 the write keys: the friend list pinned, the tests' and the migrations' keys kept to their files ===\n");
        static const QStringList keySkip{ QStringLiteral("Testing"), QStringLiteral("third_party"), QStringLiteral("build") };
        int         read = 0;
        bool        haveKeys = false;
        QStringList friends, where;
        for (int r = 0; r < 2; ++r) {
            const QString base   = r == 0 ? QStringLiteral(PP_SRC_ROOT) : QStringLiteral(PP_TOOLS_ROOT);
            const QString prefix = r == 0 ? QString() : QStringLiteral("tools/");
            QDirIterator  kit(base, QDir::Files, QDirIterator::Subdirectories);
            while (kit.hasNext()) {
                const QString     path  = kit.next();
                const QString     rel   = prefix + QDir(base).relativeFilePath(path);
                const QStringList parts = rel.split(QLatin1Char('/'));
                bool              skip  = false;
                for (const QString &p : parts) skip = skip || keySkip.contains(p);
                if (skip || !cppExt.contains(QFileInfo(rel).suffix())) continue;
                QFile f(path);
                if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
                const Source s = makeSource(rel, QString::fromUtf8(f.readAll()));
                ++read;
                if (rel == QLatin1String("DomainModel/write_keys.h")) {
                    friends  = writeKeyFriends(s);
                    haveKeys = true;
                }
                for (const Finding &fd : writeKeyFindings(s, !parts.contains(QStringLiteral("tests"))))
                    where << QStringLiteral("%1:%2 %3").arg(rel).arg(fd.line).arg(fd.text);
            }
        }
        check(read > 1000, QStringLiteral("A14 the C++ sources under src/ and tools/, tests/ folders included, were read (%1 files)").arg(read));
        check(haveKeys && writeKeyFriendsExact(friends),
              QStringLiteral("A14 write_keys.h's friends are exactly Owner, WriteKeysForTests and WriteKeysForMigrations (found: %1)")
                  .arg(friends.join(QLatin1Char(' '))));
        for (const QString &w : where) std::printf("      %s\n", qPrintable(w));
        check(where.isEmpty(),
              QStringLiteral("A14 no product file defines PP_WRITE_KEYS_FOR_TESTS or includes write_keys_for_tests.h; only the "
                             "four migration files include migration_write_keys.h; no file defines PP_MIGRATION_WRITE_KEYS"));

        // The CMake side: each macro defined only where it is today (keyMacroDefinitions, wantedKeyMacroDefinitions).
        const QString     repo = QDir::cleanPath(QStringLiteral(PP_SRC_ROOT) + QStringLiteral("/.."));
        QStringList       cmakeFiles{ QStringLiteral("CMakeLists.txt") };
        for (const char *dir : { "cmake", "src", "tests", "tools" }) {
            QDirIterator cit(repo + QLatin1Char('/') + QLatin1String(dir), QDir::Files, QDirIterator::Subdirectories);
            while (cit.hasNext()) {
                const QString rel   = QDir(repo).relativeFilePath(cit.next());
                bool          skip  = false;
                for (const QString &p : rel.split(QLatin1Char('/'))) skip = skip || keySkip.contains(p);
                const QString name  = QFileInfo(rel).fileName();
                if (!skip && (name == QLatin1String("CMakeLists.txt") || name.endsWith(QLatin1String(".cmake")))) cmakeFiles << rel;
            }
        }
        QStringList forTests, forMigrations;
        for (const QString &rel : std::as_const(cmakeFiles)) {
            QFile f(repo + QLatin1Char('/') + rel);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
            const QString text = QString::fromUtf8(f.readAll());
            forTests << keyMacroDefinitions(rel, text, QStringLiteral("PP_WRITE_KEYS_FOR_TESTS"));
            forMigrations << keyMacroDefinitions(rel, text, QStringLiteral("PP_MIGRATION_WRITE_KEYS"));
        }
        const auto pinned = [](QStringList found, const QString &macro) {
            QStringList want = wantedKeyMacroDefinitions(macro);
            found.sort();
            want.sort();
            if (found != want) std::printf("      %s found: %s\n", qPrintable(macro), qPrintable(found.join(QStringLiteral(", "))));
            return found == want;
        };
        check(cmakeFiles.size() > 30,
              QStringLiteral("A14 the CMake files at the root and under cmake/, src/, tests/ and tools/ were read (%1 files)").arg(cmakeFiles.size()));
        check(pinned(forTests, QStringLiteral("PP_WRITE_KEYS_FOR_TESTS")),
              QStringLiteral("A14 CMake defines PP_WRITE_KEYS_FOR_TESTS only in pp_add_test, swing_window_parity_test and the "
                             "lock test's cases 0 and 5"));
        check(pinned(forMigrations, QStringLiteral("PP_MIGRATION_WRITE_KEYS")),
              QStringLiteral("A14 CMake defines PP_MIGRATION_WRITE_KEYS only on the four migration files (their three tools, "
                             "migrate_step2_test, library_conversion_store.cpp) and the lock test's control"));
    }

    std::printf("\n  A9 read %d includes that cross a context (tools/refactor/context_check.py counts the same on the ruled tags).\n",
                g_contextCrossings);
    QStringList steps;
    for (auto s = perStep.cbegin(); s != perStep.cend(); ++s) steps << QStringLiteral("%1: %2").arg(s.key()).arg(s.value());
    std::printf("\n  Today's debt: %d findings allowed in %d allow-list lines (%s).\n", totalAllowed, totalEntries,
                qPrintable(steps.join(QStringLiteral(", "))));
    if (g_fail)
        std::printf("\n  Follow the target architecture (docs/implementation/swe-audit/03-target-architecture.md).\n"
                    "  A new entry in governance/allowlists/architecture_allowlist.txt is an architecture decision: ask Mark first.\n");

    std::printf("\n%s (%d failure%s)\n", g_fail == 0 ? "PASS" : "FAIL", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
