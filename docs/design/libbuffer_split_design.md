# libbuffer: splitting the capture ring buffer into a sibling repository

**Audience**: whoever builds the split. The API in §4 is approved before any code moves
**Code today**: `src/Buffer/` (`pinpoint_buffer`): 4,122 lines, plus 3,734 of tests (at `bb0f4b59`)
**Code after**: `github.com/PinPoint-Golf/libbuffer` (MIT, sibling `../libbuffer`), and a thin golf
layer left in `src/Buffer/` (GPL, unchanged licence)
**Status**: §4, §8 and §9 approved 1 Dec 2026, with the changes below. Steps 1 to 3 done, uncommitted in Studio:
G0 recorded (§8.1), G1 green after the race fix (§8.2), G3 to G5 green and G6 failed on one reading (§8.3).
`PinPoint-Golf/libbuffer` exists only as the local sibling (two commits, no remote, no tag)
**Written**: 2026-11-06; approval changes and G0 2026-12-01

**The approval's conditions (1 Dec 2026)**

- §2 to §4 re-checked against the four commits to `src/Buffer` since 6 Nov, carrying across `8cd040b5` (a window
  pins its rings) and `aa9a361c` (one atomic increment per publish): §4.4.
- `bracket()`'s first-entry tie-break gets a duplicate-timestamp unit test in the library (§7).
- The library starts from a fresh initial commit, not a `git subtree split` (§5, §9).
- G8 uses `studio-build.cmd`'s `release` and `tests` modes only, never `app` (§8).
- G0 and G5 compare `swing.ppsw`, the swing document's name now (§8).
- `architecture_lint_test` passes and the allowlists only shrink (G3).
- G9 moves to the bay visit after the one on 2 Dec. The public repo and tag (§9 step 4) wait for the owner's go
  after G1 to G6.

---

## 1. Decisions

| Decision | Choice |
|---|---|
| Scope | Clean split: no golf, camera or IMU vendor names in the library |
| Licence | MIT for the library. The files that stay in Studio stay GPL |
| Behaviour | No change. Same bytes, same locks, same lifetimes, same `swing.ppsw` |
| Studio call sites | No change outside `src/Buffer/`, apart from build files, `app_info.cpp` and test wiring |
| Format metadata | The library stores none. Studio keeps it, keyed by `SourceId` (§4.3) |
| Names | `libbuffer` everywhere: repo, namespace, include prefix, `LIBBUFFER_` macros and options |

**Deliverables**

1. Repository `PinPoint-Golf/libbuffer`, tagged `v0.1.0`, from a fresh initial commit, with tests and CI.
2. Studio built against it, with `src/Buffer/` reduced to the golf layer.
3. This note, updated with the measured results of §8.

**Done means** every gate in §8 has passed, or has failed and is written up here. No gate is skipped.

---

## 2. What the code does today

The library is already nearly independent. It uses no Qt and no PinPoint code, and it has its own CMake
project. Three things tie it to golf.

**The format types.** `types.h` holds `DeviceKind` (with `IMU_WitMotion`, `IMU_HackMotion`) and
`PixelFormat`. `format_descriptor.h` holds `CameraFormat`, `ImuFormat` and the `swing.json` exposure
strings. `SourceDescriptor` embeds a `FormatDescriptor`.

The core barely reads them. Only `computeSlotBytes()` and `computeSlotCount()` look inside the format,
to size the ring. `EventBuffer` otherwise just stores the descriptor, hands it back from `formatOf()`,
overwrites it in `updateSourceFormat()`, and defaults `device_serial` from `identifier`.

**The window.** `event_buffer.h` includes `swing_window.h`, and `captureSwingWindow()` is on the public
API. `SwingWindow` is generic except for `interpolateImu()`, which needs `ImuSample`, and `formatOf()`.

**The payload interface.** `SwingPayloadSource` mixes byte access (`payloadOf`, `validate`) with format
access (`formatOf`).

What Studio touches, outside `src/Buffer/`:

| Name | Lines | Files |
|---|---:|---:|
| `SwingWindow` | 157 | 62 |
| `formatOf(` | 58 | 19 |
| `FormatDescriptor` | 49 | 19 |
| `nowMicros(` | 45 | 29 |
| `registerSource(` | 25 | 12 |
| `SourceDescriptor` | 15 | 11 |
| `updateSourceFormat(` | 8 | 3 |
| `captureSwingWindow(` | 5 | 3 |
| `makeRingPayloadSource(` | 1 | 1 |

These counts include tests and comments. Almost every line reads a type or a method that §4 keeps exactly
as it is, which is why the split can leave them alone.

---

## 3. Where each file goes

| File | Goes to | Change |
|---|---|---|
| `source_ring.{h,cpp}` | library | `SourceDescriptor` helpers removed |
| `timeline_index.{h,cpp}`, `wait_flag.{h,cpp}`, `thread_policy.{h,cpp}` | library | Namespace only |
| `source_stats.h`, `platform.h`, `event_buffer_config.h` | library | Namespace and macro prefix only |
| `device_clock_mapper.{h,cpp}` | library | Namespace, comments reworded |
| `event_buffer.{h,cpp}` | library | Takes `SourceConfig`, no format storage, window renamed |
| `swing_window.{h,cpp}` | **split** | Generic part becomes library `CaptureWindow` |
| `swing_payload_source.h` | **split** | Byte access becomes library `PayloadSource` |
| `types.h` | **split** | `SourceId`, `IndexEntry`, `IndexEntryFlags` move |
| `format_descriptor.h`, `source_descriptor.h`, `imu_sample.h` | Studio | Slot helpers move here from `source_ring.cpp` |
| `pixel_format_names.h`, `ram_payload_source.h`, `composite_payload_source.h`, `deferred_stitch.h` | Studio | None |

`CompositePayloadSource` is generic in spirit, but it routes `formatOf`, so it stays. Moving it would give
the library a class with no user there.

Library layout, following `libwrist`:

```
libbuffer/
  CMakeLists.txt  CMakePresets.json  LICENSE  README.md  .clang-format
  .github/workflows/ci.yml
  docs/design.md
  include/libbuffer/   version.h types.h platform.h source_config.h source_ring.h source_stats.h
                       timeline_index.h wait_flag.h thread_policy.h payload_source.h
                       capture_window.h event_buffer.h event_buffer_config.h device_clock_mapper.h
  src/                 source_ring.cpp timeline_index.cpp wait_flag.cpp thread_policy.cpp
                       event_buffer.cpp capture_window.cpp device_clock_mapper.cpp
  tests/
```

---

## 4. The API

### 4.1 Library

```cpp
namespace libbuffer {

struct SourceConfig {
    std::string name;
    std::string identifier;   // stable per device; keys the lifetime counters; "" = not tracked
    size_t      slot_count = 0;   // the ring rounds this up to a power of two
    size_t      slot_bytes = 0;
    std::chrono::microseconds expected_interarrival_us{0};   // 0 = no stall watchdog
};

class PayloadSource {
public:
    virtual ~PayloadSource() = default;
    virtual SourceRing::ReadHandle payloadOf(SourceId, uint64_t sequence) const noexcept = 0;
    virtual bool validate(SourceId, const SourceRing::ReadHandle&) const noexcept = 0;
};

class CaptureWindow {
public:
    CaptureWindow(std::unique_ptr<const PayloadSource>, std::vector<IndexEntry>,
                  int64_t start_us, int64_t end_us);
    // move-only; startTimestampUs(), endTimestampUs(), duration(), entries(), entriesFor(id),
    // entryCount(id), payloadOf(entry): all as SwingWindow does today

    bool validate(SourceId, const SourceRing::ReadHandle&) const noexcept;

    struct Bracket { const IndexEntry* before; const IndexEntry* after; };
    std::optional<Bracket> bracket(SourceId, int64_t target_us) const noexcept;
};

class EventBuffer {
public:
    SourceId registerSource(SourceConfig cfg);
    bool     windowLive() const noexcept;
    CaptureWindow captureWindow(int64_t t_start_us, int64_t t_end_us);
    CaptureWindow captureWindow(std::chrono::milliseconds trailing_duration);
    std::unique_ptr<const PayloadSource> makeRingSource();   // pins every ring registered now (§4.4)
    uint64_t publishCount() const noexcept;                   // since aa9a361c (§4.4)
    // Everything else as it is today: deregisterSource (legal under a live window), the producer and
    // consumer APIs, lifecycle (resume() refuses while a window is live), setLogCallback,
    // setThreadRegisterHook, statsFor, stalledSources, diagnostics, nowMicros.
    // No formatOf, no updateSourceFormat.
};

} // namespace libbuffer
```

`bracket()` is the one new method. It lifts the search out of `interpolateImu`, so its tie-break moves
with it unchanged: `after` is the first entry strictly later than the target, and `before` is the **first**
entry among those sharing the largest timestamp at or before the target. Using `after - 1` would pick the
last of them and silently change the interpolation on disk and stitched lanes. A library unit test pins this
with duplicate timestamps (§7), because no recorded lane has any: every corpus lane G0 read is strictly
increasing, so only the test and G0's synthetic `dup` variant (§8.1) would catch a change.

`SourceDescriptor::computeSlotCount()` stays in Studio because the ring only needs a number. The logs and
the sizing comments in `hm_instance.h` and `imu_instance.h` depend on it staying where they can see it.

### 4.2 Studio's golf layer

`src/Buffer/` keeps its flat headers, so **no `#include` line changes outside it**. `pinpoint_buffer`
keeps its name and links the library publicly, so its 24 link lines stay too.

```cpp
namespace pinpoint {

using libbuffer::SourceId;  using libbuffer::IndexEntry;  using libbuffer::SourceRing;
using libbuffer::BufferState;  using libbuffer::LogSeverity;  // ...plus the other moved names

class SwingPayloadSource : public libbuffer::PayloadSource {
public:
    virtual const FormatDescriptor& formatOf(SourceId) const noexcept = 0;
};

class SwingWindow : public libbuffer::CaptureWindow {
public:
    SwingWindow(std::unique_ptr<const SwingPayloadSource>, std::vector<IndexEntry>,
                int64_t start_us, int64_t end_us);
    size_t frameCount(SourceId) const noexcept;        // both forward to entryCount()
    size_t imuSampleCount(SourceId) const noexcept;
    const FormatDescriptor& formatOf(SourceId) const noexcept;
    bool interpolateImu(SourceId, int64_t target_us, std::byte* out, size_t out_bytes) const noexcept;
private:
    const SwingPayloadSource* formats_;   // the object the base owns; survives a move
};

class EventBuffer : public libbuffer::EventBuffer {
public:
    using libbuffer::EventBuffer::EventBuffer;
    SourceId registerSource(SourceDescriptor desc);     // hides the base method
    void     deregisterSource(SourceId id);
    const FormatDescriptor& formatOf(SourceId id) const;
    void     updateSourceFormat(SourceId id, const FormatDescriptor& fmt);
    SwingWindow captureSwingWindow(int64_t t_start_us, int64_t t_end_us);
    SwingWindow captureSwingWindow(std::chrono::milliseconds trailing_duration);
    std::unique_ptr<const SwingPayloadSource> makeRingPayloadSource();
    bool     swingWindowLive() const noexcept;
private:
    std::array<std::optional<FormatDescriptor>, MAX_SOURCES> formats_;
};

} // namespace pinpoint
```

`src/Buffer/source_ring.h` and `device_clock_mapper.h` become one-line forwarding headers, because Studio
includes them (1 and 6 lines). The other moved headers have no includers outside `src/Buffer/`, so they
need no forwarder.

Studio's `event_buffer.cpp` keeps the behaviour the library no longer owns:

- `registerSource` defaults `device_serial` from `identifier`, sizes the slots, calls the base and stores
  the format.
- `updateSourceFormat` preserves a registered serial when the new one is empty, and is a no-op for an
  unknown id.
- `formatOf` throws `std::out_of_range` for an unknown id.
- `deregisterSource` calls the base, then clears the entry. It is legal under a live window, which keeps its
  own copy (below).
- `captureSwingWindow` keeps today's order: snapshot the index, then raise the guard.

The ring backing for a window is a small adapter:

```cpp
class RingSwingSource final : public SwingPayloadSource {
    std::unique_ptr<const libbuffer::PayloadSource> ring_;   // pins the rings, owns the resume guard
    std::array<std::optional<FormatDescriptor>, MAX_SOURCES> formats_;   // copied at construction
};
```

The guard is still raised by the library's ring source constructor and cleared by its destructor, so the
protection `makeRingPayloadSource()` exists for is unchanged. The adapter copies Studio's format table, by
`SourceId`, when it is built, straight after the library's source has pinned the rings, and never reads the
buffer again. An id it did not copy answers an empty `FormatDescriptor`, as today. (This replaced a
`const EventBuffer*` that answered `formatOf` from the live table: since `8cd040b5` that would hand a window the
format of whichever device took a reused id, §4.4.) A window read gains one virtual call per frame fetch, and
the producer path gains nothing.

### 4.3 Why Studio holds the format table

| Option | Verdict |
|---|---|
| **Table in Studio, keyed by `SourceId`** | **Chosen.** The library has no type erasure and nothing to explain. `SourceId` is already the slot index, so a fixed array gives the same stable reference and in-place update as today |
| `EventBuffer<Meta>` template | Rejected. `event_buffer.cpp` moves into a header, and every consumer recompiles the merger |
| `std::any` on the descriptor | Rejected. `SwingWindow` has to wrap `formatOf` anyway for the cast, so this saves only the array and adds a feature the library does not use itself |

### 4.4 Since 6 Nov

Four commits touched `src/Buffer` after this note was written (`git log --since=2026-11-06 -- src/Buffer`).
Two change behaviour and are carried across unchanged; two are comments in a file that stays in Studio.

**`aa9a361c` (24 Nov): every publish counts with one atomic increment.** `publish()` used to do
`store(load() + 1)` on the merger's wake flag from several producer threads, which could lose a wake.
`WaitFlag` gains `increment()` (one `fetch_add`, `seq_cst` on every platform), `publish()` uses it, and
`EventBuffer::publishCount()` exposes the count.

- `wait_flag.{h,cpp}` still move with only the namespace changing. `increment()` and its comment move with them.
- `publishCount()` joins the library's `EventBuffer` (§4.1). No Studio code calls it, so the golf layer
  adds nothing.
- The library takes its two tests: `wait_flag_test`'s 8 × 100k increments, and `event_buffer_test`'s
  `ConcurrentPublishCountsEveryCall`.
- The commit was not built with MSVC when it landed. G2's Windows leg and G8 build it.

**`8cd040b5` (28 Nov): a window's ring source pins every ring registered at the pause, so a device may go
mid-shot.** Four changes:

- `SourceSlot::ring` became a `shared_ptr`.
- `RingPayloadSource` now takes its own reference to every ring, and a copy of every format, when it is
  built. It reads only those, never the buffer's table.
- `deregisterSource` no longer asserts that no window is live.
- `resume()` refuses, with a warning, while a window is live.

The same commit raised the timeline index from 8,192 to 65,536 entries, and `registerSource` now warns
when the registered rings hold more slots than the index.

What changes here to carry it:

- **§2 and §3.** No change to where any file goes. §2's usage counts have grown since 6 Nov (more tests and
  call sites), but every new use is of a name §4 keeps. The largest are the shot writers' new
  `window.formatOf()` calls from `0df9dc96`, which stay in the golf layer. `swingWindowLive()`, already used
  by the camera code, is kept by §4.2.
- **§4.1, the library.** `makeRingSource()` keeps the pinning:
  - It holds a `shared_ptr` to each ring and reads only those, so payload and validate reads never touch
    the source table.
  - `deregisterSource` stays legal under a live window, and the `resume()` refusal stays, with the guard
    renamed `window_live_`.
  - The capacity warning and the 65,536 default are generic and move unchanged.
  - The refusal's log text says "SwingWindow", so it is reworded ("a capture window") or `no_host_names`
    fails on it.
- **§4.2, the golf layer.** `RingSwingSource` copies the format table at construction and no longer holds the
  buffer (§4.2 now shows this). The original drawing, with `const EventBuffer* buffer_` answering `formatOf`
  live, would undo half of `8cd040b5`. A window would report the format of whichever device took a reused id,
  and `event_buffer_test`'s `DeregisterUnderLiveSwingWindowKeepsItsData` checks exactly that (`200`, not the
  newcomer's `50`). The serial default, `updateSourceFormat`'s rules and `captureSwingWindow`'s order are
  unchanged.
- **§6, traps.** Trap 2's "clear the format entry" is now safe under a live window, because the window holds
  its own copy. Trap 9 gains the commit's new names:
  - `#396 step 91` in seven comments and two tests;
  - `CameraManager::resumeBuffer()` in `resume()`;
  - the rig's devices and rates in `event_buffer_config.h`'s capacity comment and in the
    `TimelineIndexCoversTheFullRigsFiveSeconds` test.

  The rule stays in the library ("never less than the sum of the registered rings' slots"). The rig's
  arithmetic stays in Studio's developer guide.
- **§7, tests.** `DeregisterUnderLiveSwingWindowKeepsItsData` splits:
  - Its payload half (the data survives the deregister, and `resume()` is refused until the window goes)
    moves to the library's `event_buffer_test` with a `CaptureWindow`.
  - Its format half (the reused id still answers the pinned format) moves to `event_buffer_format_test`.
  - `TimelineIndexCoversTheFullRigsFiveSeconds` moves to the library with its rates unnamed.
- **§10.** The second bullet no longer holds. The ring source answers an unknown id with an empty descriptor,
  as the RAM source does, so it no longer terminates (§10 now says so).

**`46a37699` (25 Nov) and `0df9dc96` (29 Nov)** change one comment each in `imu_sample.h`: a document path,
and the writer's file name (`sensor_stream_writer.cpp`). That file stays in Studio, so the library is
untouched. `0df9dc96` also made the shot write its own files, including the rig block frozen at the window
freeze. That code is outside `src/Buffer`, but its writers read every lane's format through
`SwingWindow::formatOf` after the freeze, so they see the copy `RingSwingSource` makes. That is one more reason the
copy must be taken at construction.

---

## 5. Build and release wiring

**Library CMake.** It follows the `libwrist` rule that embedding must change nothing about the host: no
cache `FORCE`, and tests only when top-level. Three things differ from today's `src/Buffer/CMakeLists.txt`:

- `target_compile_features(libbuffer PUBLIC cxx_std_20)` replaces `CMAKE_CXX_STANDARD`, so the requirement
  reaches consumers.
- `find_package(Threads)` and a public `Threads::Threads` link. Today nothing declares it, and the host
  supplies it.
- `LIBBUFFER_SANITIZE` replaces `PINPOINT_ENABLE_{ASAN,UBSAN,TSAN}`.

**Studio CMake.** Resolve `libbuffer` before line 710's `add_subdirectory(src/Buffer)`, using the libwrist
block as the pattern: `PP_LIBBUFFER_LOCAL`, sibling wins, otherwise FetchContent. Differences:

- **Pin a tag (`v0.1.2` since 1 Dec 2026, §8.3), not `main`.** libwrist tracks `main` because bugs were expected during
  integration. This code is stable, it sits on the capture path, and a release should be reproducible.
- Publish `PP_LIBBUFFER_VERSION` to `app_info.cpp` so the About box shows it, as for the other sisters.
- Add a `tests/cmake/PinPointTests.cmake` resolver matching the `PP_LIBWRIST_DIR` one, with the library's
  include directory on the `pp_add_test` path.
- Add the library's include directory wherever `src/Buffer` or `${PP_BUFFER}` is listed directly. That is
  about 24 lines, because `types.h` now includes `<libbuffer/types.h>`. Targets such as `regrade_ledger`
  and `ppcp_conform_host` see `types.h` without linking `pinpoint_buffer`.
- Link `libbuffer` into the four test targets that compile `swing_window.cpp` directly
  (`imu_refusion_check_test`, `imu_fuser_retime_test`, `capture_integrity_check_test`, `frame_store_test`).
- Delete `src/Analysis/tests/imu_test_stubs.cpp`. It defines only `EventBuffer::nowMicros()`, so that
  those targets avoid linking the buffer, and the library is small and free of Qt, so that reason has gone.
  `pipeline_test` and `analysis_profiling_test` reference nothing from it, so they just lose the source
  line. `imu_driver_frame_test` and `trunk_turn_path_test` link `libbuffer` for the one call that needs
  it, `wt9011dcl_base.cpp:229`, which picks up the inherited `nowMicros`. Nothing connects to the signal
  that timestamp feeds in those tests, so the stub's fake 5 ms tick is not lost. Its stale comments in
  `src/Analysis/tests/CMakeLists.txt` go with it.

**CI.** Studio has only `release.yml`, so `libbuffer` gets its own `ci.yml`, adapted from libwrist's: Linux
gcc and clang, ASan with UBSan, TSan, macOS, Windows.

**Licence.** `LICENSE` is MIT, `Copyright (c) 2026 PinPoint Golf` as for libppcp and libppswing, with
`SPDX-License-Identifier: MIT` on every file, replacing the GPL header on the moved files. All 45 commits to
`src/Buffer` have one author.
`LICENSEDEPS.md` gains a row, marked as pinned rather than tracking `main`.

**History.** The library starts from one fresh, clean initial commit under MIT: the finished layout,
namespace, API, tests and CI. It is not a `git subtree split`, so no GPL header, golf or vendor name, or Studio
commit message enters the public repository's history. Studio's own history keeps the provenance: the
`src/Buffer` history stays in Studio, and Studio's commit that moves to the library names the library's tag.
The ⚠ comments carry their own reasoning (trap 9), so they do not need the blame.

**Docs.** The library gets a short `README.md` and a `docs/design.md` taken from the generic parts of
`docs/developer/event_buffer_developer_guide.md`. In Studio, update that guide's location and path map,
`BUILDING.md` (lines 585 and 596), and `docs/developer/testing_developer_guide.md` (line 187). The locked
`docs/design/event_buffer_design.md` stays as the record. The `/growth` skill lists its repos, so it gains
the seventh, or the moved lines show as a fall.

---

## 6. Traps

1. **`registerSource` can return `kInvalidSourceId`.** In the wrong state with asserts off it returns
   rather than throws. The subclass must check before indexing `formats_`.
2. **Ids are reused.** `registerSource` fills the lowest free slot, so `deregisterSource` must clear the
   format entry, or a new source inherits the old one's format until its first update. Clear it only for a
   valid id, because an invalid one is a no-op today. Since `8cd040b5` this may happen while a window is live,
   and clearing is still safe: the window answers from its own copy (§4.2, §4.4).
3. **`capture_window.cpp` must not reference `EventBuffer`.** The four direct-compile test targets rely on
   a window existing without a buffer.
4. **`SwingWindow::formats_` is a raw pointer to a base-owned object.** It survives a move because the
   object is on the heap, and the move operations must carry it.
5. **TSan suppressions name the namespace.** `tests/tsan_suppressions.txt` says
   `race:pinpoint::SourceRing::...`, so every line must change with it. Otherwise the deliberate seqlock
   races are reported.
6. **`PINPOINT_ENABLE_*` disappears.** `PP_SANITIZE` instruments only `pp_add_test` targets, and it does
   not instrument `pinpoint_buffer`. The umbrella must therefore pass `PP_SANITIZE` through to
   `LIBBUFFER_SANITIZE` and to `pinpoint_buffer`, or the IMU worker's TSan run looks at uninstrumented
   ring code. That is a small improvement on today, where the library needs the second spelling.
7. **Publish order.** A failed clone is a failed configure for everyone, which is why `PP_LIBPPCP_FETCH`
   defaults off. `libbuffer` and its tag must be on GitHub before the Studio commit lands. Until then the
   work runs against the sibling.
8. **The cabin WIP patch route carries Studio only.** A library change has to be pushed and the pin moved
   before the cabin PC can see it.
9. **Stray names in comments.** `event_buffer.h` names `ShotProcessor`, `CameraManager`, `main.cpp` and
   Studio's design docs, and `device_clock_mapper.h` is written about cameras and dated incidents. Reword
   them so the reasoning survives without the names. Keep the ⚠ warnings themselves. Since `8cd040b5`, add:
   - `#396 step 91` (seven comments, two tests);
   - `CameraManager::resumeBuffer()` in `resume()`;
   - the "SwingWindow" in `resume()`'s refusal message;
   - the rig's devices and rates in `event_buffer_config.h` (§4.4).

---

## 7. Tests

| Suite | Lines | Domain or window references | Action |
|---|---:|---:|---|
| `adversarial_fuzz_test` | 219 | 0 | Move as is |
| `device_clock_mapper_test` | 224 | 0 | Move as is |
| `timeline_index_test` | 178 | 0 | Move as is |
| `wait_flag_test` | 171 | 0 | Move as is |
| `watchdog_test` | 311 | 3 | Move, use `SourceConfig` |
| `thread_policy_test` | 164 | 6 | Move, use `SourceConfig` |
| `event_buffer_test` | 551 | 6 | Move, use `SourceConfig` and `CaptureWindow` |
| `source_ring_test` | 486 | 12 | Move; the slot-size cases stay in Studio |
| `latency_benchmark` | 380 | 6 | Move, use `SourceConfig` |
| `swing_window_test` | 906 | 75 | **Split**: lanes, ordering, bracket and move go to the library; IMU interpolation and formats stay |

New in Studio, because these behaviours leave the library: **`event_buffer_format_test`** covers the serial
default, serial preservation, `out_of_range` on an unknown id, the invalid-id path of trap 1, id reuse from
trap 2, and the guard held across `makeRingPayloadSource()` through a moved window. It also covers a window
that keeps the format pinned at its pause when the id is reused under it, the format half of
`DeregisterUnderLiveSwingWindowKeepsItsData` (§4.4).

New in the library: **`bracket()`** tests. One of them is a lane with duplicate timestamps, a pair and a
triple. It asserts that `before` is the **first** entry of the group at or before the target, and that
`after` is the first entry strictly later. A target equal to the group's timestamp, and one just past it, must
both take the first entry as `before`, never `after - 1`. A **`no_host_names`** check in
CI fails on `pinpoint`, `swing`, `golf`, `Witmotion`, `HackMotion`, `ShotProcessor` or `CameraManager`
anywhere in `include/` and `src/`, so the split stays clean.

---

## 8. Gates

Results are written into this note. No test run touches `qml_ui`, and Studio tests run through `ctest`.

| Gate | Check | Pass |
|---|---|---|
| G0 | Before changing anything: record `latency_benchmark` on the Mac (three runs), the `interpolateImu` sweep, and one swing's re-analysed `swing.ppsw` | Baselines saved under the run tree, `build/libbuffer/G0/` (§8.1) |
| G1 | Library: `ctest` on the Mac under `dev`, ASan+UBSan and TSan | All green |
| G2 | Library CI on all platforms, with `no_host_names` | All green |
| G3 | Studio: Debug build, then `ctest -R` for `Buffer` residual suites, `event_buffer_format_test`, `swing_window_parity_test`, `imu_refusion_check_test`, `imu_fuser_retime_test`, `capture_integrity_check_test`, `frame_store_test`, `imu_io_worker_test`, `shot_controller_decline_test`, `ppcp_live_session_test`, and the four former stub targets: `pipeline_test`, `analysis_profiling_test`, `imu_driver_frame_test`, `trunk_turn_path_test`; then `architecture_lint_test`, and `python3 tools/method/guardrails.py allowlist-check --working` | All green; the allowlists in `governance/allowlists/` only shrink or stay unchanged |
| G4 | The same `interpolateImu` sweep as G0 (§8.1) | Byte-identical: `SHA256SUMS` equal to G0's |
| G5 | Re-analyse the G0 swing on a fresh copy of G0's frozen input, reusing its recorded pose (§8.1) | `swing.ppsw`'s text view byte-identical apart from timings: `doc.notimings.json` equal to G0's |
| G6 | `latency_benchmark` as in G0: three runs, the same standalone Release build | Each reading's median inside the G0 range widened by that range's own width on each side, and the merger p50 within ±1 µs of G0's. A failure is re-run once before it is called a regression |
| G7 | After `libbuffer` is public: a clean configure with `-DPP_LIBBUFFER_LOCAL=OFF` | Fetches the tag, and the About box shows it |
| G8 | Cabin PC: `tools/studio/studio-build.cmd` in its `release` and `tests` modes only (never `app`), the Windows route through FetchContent and MSVC | Builds, and the Windows tests pass. Nothing is installed |
| G9 | At the bay visit after the one on 2 Dec: one real session, one shot | Cameras register, the swing saves and analyses, the session ledger looks normal |

G4 and G5 are the gates that matter most: re-analysis determinism depends on this code. Because no output
changes, no `k*StageVersion` is bumped and no sweep is needed. If G5 shows a difference, that is a bug in
the split and not a reason to bump one.

### 8.1 G0: the baselines

G0 was recorded on 1 Dec 2026 at `bb0f4b59`, with the tree unchanged. Everything sits on the Mac under
`build/libbuffer/G0/` (gitignored). Each part has a script there that G4, G5 or G6 reruns. Swings are named
by their index in `tools/parity/parity_set.json`.

**Latency, for G6 (`latency/`).** This is the existing `latency_benchmark` target, built from `src/Buffer`
as a standalone project in Release (`-O3 -DNDEBUG`, Xcode's clang, Ninja). The tests tree was not used: it
builds the benchmark unoptimised, because its `CMAKE_BUILD_TYPE` is empty.

- **Build:** `latency/configure.cmd`.
- **Runs:** `latency/run_bench.sh <binary> <result dir>` makes three runs of both modes, each through
  `one_at_a_time.sh`.
- **Load:** the Mac was not idle (load average 2.6, from browser renderers and the agent's own session).
  Each run's file records its load first.

All readings are in µs, and every run passed the benchmark's own targets.

| Run | Merger p50 | Merger p99 | End-to-end IMU p50 | IMU p99 | Camera p50 | Camera p99 |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 2 | 27 | 13,102 | 22,799 | 16,667 | 20,389 |
| 2 | 2 | 33 | 13,446 | 23,470 | 16,625 | 20,560 |
| 3 | 2 | 30 | 13,594 | 23,227 | 16,626 | 20,592 |
| Spread | 2 | 27–33 | 13,102–13,594 | 22,799–23,470 | 16,625–16,667 | 20,389–20,592 |

G6's rule was changed on 1 Dec 2026. The old rule, "within the spread of three baseline runs", would fail on
noise alone: a fresh reading falls outside the range of three earlier ones half the time by chance alone, and
the merger p50's range is the single value 2. The windows it now allows, in µs:

| Reading | Merger p50 | Merger p99 | IMU p50 | IMU p99 | Camera p50 | Camera p99 |
|---|---:|---:|---:|---:|---:|---:|
| G6 median must lie in | 1–3 | 21–39 | 12,610–14,086 | 22,128–24,141 | 16,583–16,709 | 20,186–20,795 |

**The `interpolateImu` sweep, for G4 (`imu_sweep/`).** No existing tool writes `interpolateImu`'s output for
a recorded lane, so G0 adds a small driver outside the repository, `imu_sweep.cpp`. It includes only the flat
headers §4.2 keeps, so the split does not change its source.

- **Lanes.** Every IMU stream of `swings[0]` to `swings[8]`: 18 host-fused lanes, and the only parity
  swings with IMU data. Then every stream of every shot of `sessions[0]` (`cam_imu_lm`, the corpus's copy):
  12 wrist-sensor lanes. That is 30 lanes, all strictly increasing.
- **Frozen inputs.** `extract_lanes.py` read the lanes once through `pp_swingdoc` and froze them as
  `inputs/L00.lane` to `L29.lane` (`INPUTS.SHA256SUMS`, `lanes.json`). G4 reads these files, never the share.
- **Window.** Built as the offline loader builds it: one `RamPayloadSource` lane, `makeImuSample`,
  `IndexEntry{t, id, i}`.
- **Variants.** `real`, and `dup`. In `dup`, every block of six samples has a pair
  (`t[6k+1] = t[6k]`) and a triple (`t[6k+4] = t[6k+5] = t[6k+3]`), because no recorded lane has a
  duplicate timestamp.
- **Targets.** A grid from the first sample minus 5 ms to the last plus 5 ms, every 250 µs. Then, for every
  sample, `t-1`, `t`, `t+1` and the midpoint to the next sample.
- **Output.** A 52-byte record per call: target, ok, and the 40 output bytes, pre-filled so that a refusal
  is deterministic. That makes 60 files, 1,318,924 calls and 66 MB, with `SHA256SUMS` beside them.
- **Rerun.** `imu_sweep/run_sweep.sh <result dir>` builds the driver (Release, Ninja, `-j6`, through
  `one_at_a_time.sh`; G4 adds `-DLIBBUFFER_DIR=<sibling>` if the split's `src/Buffer` needs it) and runs it.
  Then `diff` the two `SHA256SUMS` files.
- **Checked.**
  - A second run on the unchanged tree gave identical sums.
  - In two lanes' `dup` variant, all 264 checked pairs interpolate from the first entry and none from the
    last, so the sweep does see a tie-break change.

**The swing document, for G5 (`ppsw/`).** The swing is `sessions[0]` (`cam_imu_lm`: face-on camera, wrist
sensor, launch monitor), shot `swing_0001`. A wrist lane reaches `interpolateImu` through `ImuVisionFuser`.
A host-fused lane is re-timed and bypasses it, which is why no `swings[]` entry was used.

- **Frozen input.** `pristine/` was copied once from the library through `pp_swingdoc`'s `copy_sessions`, and
  the sources were checked unchanged afterwards (`PRISTINE.SHA256SUMS`).
- **Each run.** `reanalyse.py run <result dir>` copies `pristine/` again with `copy_sessions`, then runs
  `swinglab_run <copy>/swing_0001 --write-back`. That is the `build/tools-parity-ninja` binary
  (RelWithDebInfo), rebuilt at `bb0f4b59`, run through `one_at_a_time.sh` with `PINPOINT_LOG_STDERR=1`.
- **Pose reuse.** The run log shows it: "reuse: pose recorded ball recorded shaft recorded (synth refreshed)
  ladder recorded".
- **What is compared.** The `swing.ppsw` bytes are not: the file is compressed and holds the stages' wall
  times, and two runs of unchanged code wrote different bytes. The meaningful comparison is the document's
  text view. `pp_swingdoc.load_swing`, written canonically, gives `doc.json`. Dropping the wall-clock fields
  `parity_baseline.py` drops (`analysis.timings`, `skeleton3d.diagnostics.ms` and `.plane.branchMs`) gives
  `doc.notimings.json`.
- **Two G0 runs.** `runA` and `runB`, each from a fresh copy, gave identical `doc.notimings.json`
  (sha256 `75b1ff4e…`). Their `doc.json` differ in 154 values, all under `analysis.timings`.
- **G5's check.** `reanalyse.py compare ppsw/runA <G5 run>`.
- **No build stamp.** The document's only commit and version fields are the capture's (`capture.host`),
  which re-analysis leaves alone. A different HEAD cannot fail G5 by itself.
- **The pristine document is not the baseline.** The library's document was last written on 13 Nov, by older
  code, and today's first write-back changed it in many places, each by a little:
  - the series of 34 of its 74 metrics, almost all by under 0.1 %;
  - the club track's synthesised samples;
  - `pose2d.smoothed` and `.synth` in their last digits.

  Its raw pose `frames` did not change, the metric count stayed at 74 (not a degraded run), and
  `analysis.versions.inputs` and `timeBase` were added (lesson L-37: re-analysis is not idempotent). G5
  compares against `runA`, never against `pristine/`.

### 8.2 G1: the library on the Mac

The library is at `../libbuffer`, local commit `2b8b23e`: one fresh initial commit, with no remote and no tag.
Every run went through `one_at_a_time.sh`, and the logs are under `build/libbuffer/G1/`.

| Preset | Result |
|---|---|
| `dev` (Debug, `-Werror`) | **Green**: 10 of 10, including `no_host_names` |
| `asan` (ASan + UBSan) | **Green**: 10 of 10 |
| `tsan` | **Red**: `event_buffer_test` reports three TSan warnings. The other nine pass |

⚠ **The TSan failures predate the split.** The unchanged `src/Buffer` at `bb0f4b59` was built standalone with
`PINPOINT_ENABLE_TSAN` (`build/libbuffer/pre-split/`), and its `event_buffer_test` gives the same three warnings
with the same 16 tests passing. Studio's TSan runs never saw them, because they never instrumented the ring code
(trap 6). There are two findings:

1. **A real race between `start()` and the first registration.** `start()` with no sources puts the buffer in
   Paused, and the merger's first drain reads the source table (`slot_hwm_`, `sources_`). A `registerSource()`
   made at that moment writes the table with no happens-before. `RegisterWhilePaused` shows it.
   - **In the app:** `main.cpp` starts the buffer with no sources, and devices register later, so the window
     is the merger's first drain, microseconds long.
   - **The other path:** `pause()` also gives up waiting for the drain after `pause_drain_timeout_ms`
     (20 ms). A registration after such a pause races the same way.
2. **`SourceRing::peekTimestamp` is a seqlock read that the suppression list does not name.** It is the same
   validated-by-generation pattern as the four functions already listed, and it gives the two reports in
   `ConcurrentPublishCountsEveryCall`. A trial suppressions file outside the repository, with that one line
   added, silenced both. Only the race in finding 1 remained
   (`build/libbuffer/G1/tsan_trial_peekTimestamp_suppressed.log`).

The initial commit carries neither fix. The owner's ruling (1 Dec 2026) was "split exact, then fix race". The
split was finished first with today's behaviour, and §8.3's first round measured that. The fix then went in as the
library's second local commit, `089157c`:

- **The test, red first.** Two new `event_buffer_test` cases cover both paths, each run 50 times on a fresh
  buffer. One registers straight after a `start()` with no sources. The other sets `pause_drain_timeout_ms = 0`,
  then registers, deregisters and resumes after the pause. On `2b8b23e` TSan reported four races in them: the
  drain against the registration, and `resume()`'s ring reset against the drain
  (`build/libbuffer/G1/round2/race_test_RED_before_fix.log`).
- **The fix.** `EventBuffer::awaitMergerParked()` is one ordering change. `registerSource()`,
  `deregisterSource()` and `resume()` call it before they write the table or clear the rings, and it waits
  until a Paused buffer's merger has stored `drained_`. The merger stores that with release once its drain is
  done; the wait loads it with acquire. That orders every read of the drain before the control thread's
  writes, with no lock and no new state. After parking, the merger reads nothing until `resume()` wakes it,
  which publishes the table through `draining_`, as before.
- **The cost.** Nothing on the producer path: `acquireWriteSlot()` and `publish()` never call it. The control
  thread waits for the rest of one drain: microseconds after `start()`, and at most the rest of a drain that
  `pause()` gave up on.
- **Green.** The same two tests are clean under TSan (`race_test_GREEN_after_fix.log`).
- **The suppression.** `tsan_suppressions.txt` gains `race:libbuffer::SourceRing::peekTimestamp`, with a
  one-line reason.

G1 was then run in full again, all logs in `build/libbuffer/G1/round2/`:

| Preset | Result |
|---|---|
| `dev` | **Green**: 10 of 10 |
| `asan` | **Green**: 10 of 10 |
| `tsan` | **Green**: 10 of 10, no warnings |

What the library does differently from the note, all small:

- `no_host_names` exempts the two-line licence header, because the copyright line names PinPoint Golf.
- `CaptureWindow` has a virtual destructor, because `SwingWindow` derives from it.
- The merger's priority log line now starts `[libbuffer]` instead of `[pinpoint]`. The resume refusal now says
  "a capture window", not "a SwingWindow". Nothing in Studio matches on either text.
- Three test variables that were never read are marked `[[maybe_unused]]`. The library builds its tests with
  `-Werror`, which these tests had never been built with.
- `tests/CMakeLists.txt` sets `TSAN_OPTIONS` to the suppressions file for every test.

### 8.3 G3 to G6: Studio against the sibling

Studio was built against `../libbuffer` through `PP_LIBBUFFER_LOCAL`, in two rounds:

- **Round 1** used `2b8b23e`, the exact split with today's behaviour and the race untouched.
- **Round 2** used `089157c`, with the race fix.

Every build and run went through `one_at_a_time.sh` at `-j6`, with targets named. The logs are under
`build/libbuffer/G3/`, `G4/`, `G5/` and `G6/`, and the round-2 G3 logs under `G3/round2/`.

**What changed in Studio:**

- **`src/Buffer/` is now the golf layer of §4.2 and §4.4.**
  - `types.h` keeps `DeviceKind` and `PixelFormat`, and takes the ids from the library.
  - `source_ring.h` and `device_clock_mapper.h` are forwarding headers.
  - `swing_payload_source.h` derives from `libbuffer::PayloadSource`.
  - `SwingWindow` derives from `libbuffer::CaptureWindow`, and its `interpolateImu()` uses `bracket()`.
  - `EventBuffer` derives from `libbuffer::EventBuffer` and holds the format table. `RingSwingSource` copies the
    formats at construction.
  - `source_descriptor.cpp` holds the slot helpers.
- **Removed:** the eleven moved files, and nine of the test suites with the benchmark and the suppressions.
- **Tests now in Studio:** `source_descriptor_test`, `event_buffer_format_test` (new), and `swing_window_test`,
  unchanged. That last one is kept whole, not split: it tests the golf layer's `SwingWindow`, whose API did not
  change.
- **CMake:**
  - libbuffer is resolved as the other sister libraries are: inline in the root `CMakeLists.txt` (as libwrist's
    block), and by `pp_require_libbuffer()` in `tests/cmake/PinPointTests.cmake` (as `pp_require_wrist()`), which
    `tests/CMakeLists.txt` calls before it adds `src/Buffer`. The order is `PP_LIBBUFFER_DIR`, then the sibling
    (while `PP_LIBBUFFER_LOCAL` is on, in the app), then GitHub at the pinned tag (`v0.1.2` since G2's third
    round). The test umbrella turns `PP_SANITIZE`'s entries into the library's `LIBBUFFER_ENABLE_ASAN`, `_UBSAN` and `_TSAN`. Both set `PP_LIBBUFFER_VERSION`
    and `PP_LIBBUFFER_INCLUDE_DIR`.
  - `pinpoint_buffer`'s build file is `cmake/buffer/CMakeLists.txt`, beside the other in-tree libraries
    (`cmake/swingstore`, `cmake/rings/<name>`); its sources stay in `src/Buffer`. It never resolves a dependency and is
    not a standalone project. (The first Studio commit, `1e32af16`, had `src/Buffer/CMakeLists.txt` resolve libbuffer
    itself through a `cmake/PinPointLibbuffer.cmake` module; the owner ruled that an anomaly, and the follow-ups made it
    like the other sisters and moved the file out of `src/`.) A driver that builds the golf layer on its own, such as
    G0's sweep, must add the library first.
  - `pinpoint_buffer` links `libbuffer` PUBLIC.
  - `pp_add_test` links `libbuffer` for every test. That covers the targets that compile `swing_window.cpp`
    directly, and the four that used the stub.
  - `src/Analysis/tests/imu_test_stubs.cpp` is deleted.
  - The library's include directory is added where `src/Buffer` is listed for a target that does not link it:
    7 lines in the root `CMakeLists.txt` and 12 in the test files.
  - The vocabulary ring exports the include directory through a generator expression on the `libbuffer` target.
  - `lm_repair`, `pps_swingdoc` and `pps_truth` link `libbuffer`.
- **The About box:** `pp_deps.h` and `app_info.cpp` now list libbuffer.
- **Docs:** `BUILDING.md`, the testing guide, the event buffer developer guide's location, file map and commands,
  and a pinned row in `LICENSEDEPS.md`.
- **The one change outside `src/Buffer` and the build and test files:** in `src/Video/video_input_base.h`, the
  forward declaration `namespace pinpoint { struct DeviceClockStats; }` became a declaration in `libbuffer` plus a
  `using`. A forward declaration of a class in `pinpoint` would clash with the `using libbuffer::DeviceClockStats`
  the forwarding header needs. The owner approved it.

| Gate | Round 1 (`2b8b23e`) | Round 2 (`089157c`) |
|---|---|---|
| G3: the §8 list | Green, 15 of 15: the three Buffer suites, `imu_refusion_check_test`, `imu_fuser_retime_test`, `capture_integrity_check_test`, `frame_store_test`, `imu_io_worker_test`, `shot_controller_decline_test`, `ppcp_live_session_test`, `pipeline_test`, `analysis_profiling_test`, `imu_driver_frame_test`, `trunk_turn_path_test`, `architecture_lint_test` | Green, 18 of 18 (the same, plus the three lints below) |
| G3: `swing_window_parity` | Green, in the tools tree | Green |
| G3: also run | `library_membership_lint_test`, `store_isolation_lint_test`, `artefact_paths_check` green | Green |
| G3: allowlists | `allowlist-check --working`: no change (-0, +0) | No change |
| G3: the app | Debug build of `PinPointStudio` green; `headless_probe_test` green | Both green |
| G4 | `SHA256SUMS` identical to G0's (60 files) | Identical |
| G5 | `doc.notimings.json` identical to G0's `runA` (`75b1ff4e…`); pose reused | Identical |
| G6 | **Pass**. Medians 2, 32, 13,653, 23,232, 16,623, 20,612 | **Fail**: IMU p99 median 24,599, and 24,650 on the one re-run, against a window of 22,128–24,141. The other five pass |

⚠ **G6's failure looks like noise and like the baseline, not like the fix.** The changed code never runs while the
benchmark measures: it registers its sources while Idle, and `awaitMergerParked()` returns at once there.

An interleaved A/B was run in `G6/ab/`: six runs of `2b8b23e` against six of `089157c`, alternating, with the same
Release flags. The end-to-end IMU p99 is bimodal in both builds, either about 22,900 to 23,600 µs or about
24,600 µs:

| Build | Runs near 24,600 µs | IMU p99 median |
|---|---:|---:|
| `2b8b23e` (before the fix) | 2 of 6 | 23,155 |
| `089157c` (after the fix) | 3 of 6 | 24,117 |

All three G0 runs fell in the lower mode, at a load of 2.6; these ran at about 4. So G6's window does not cover
the upper mode, which the unfixed code produces too. Under the owner's rule G6 has failed (one re-run made). **The owner accepted it as noise, 1 Dec 2026**: the A/B shows
the same bimodal IMU p99 in the unfixed code, and the changed code is not exercised by the benchmark.

**G7 (1 Dec 2026), after `PinPoint-Golf/libbuffer` was made public with tag `v0.1.0` on `089157c`: green.** Two
fresh trees were configured under `build/libbuffer/G7/` with `-DPP_LIBBUFFER_LOCAL=OFF` and no `PP_LIBBUFFER_DIR`,
so the sibling could not be used. The other dependencies came from the Debug tree's copies, so that only libbuffer
was fetched.

- **The app tree (`G7/app`).**
  - The configure says "libbuffer: 0.1.0 (089157c) — github v0.1.0", and `FETCHCONTENT_SOURCE_DIR_LIBBUFFER`
    is empty.
  - `_deps/libbuffer-src` is a clone of `https://github.com/PinPoint-Golf/libbuffer.git`, at `089157cec712…`,
    exactly tag `v0.1.0`, with a clean worktree.
  - The generated `generated/pp_deps.h`, which the About box reads through `app_info.cpp`, has
    `#define PP_LIBBUFFER_VERSION "0.1.0 (089157c)"`.
  - `pinpoint_buffer` built against the fetched library, all seven of its sources compiled from
    `_deps/libbuffer-build`. No full app build was made.
- **The tests tree (`G7/tests`).** The same resolver gave the same line, commit and tag. `source_descriptor_test`,
  `swing_window_test` and `event_buffer_format_test` were built against the fetched library and passed, 3 of 3.
- **One thing seen.** Embedded in the app tree, the library's target picks up Studio's global `CMAKE_AUTOMOC`
  (an empty `libbuffer_autogen` object). It is harmless.

**G2, round 1: red on two jobs.** This was CI run 46615009238 on `089157c`, the published `v0.1.0`. Linux
gcc, Linux clang, ASan, TSan and the latency job passed. Two failed:

- **Windows (`/WX`).** MSVC warned C4324 ("structure was padded due to alignment specifier") on the
  cache-line-aligned types in `source_ring.h`, `source_stats.h` and `timeline_index.h`, and C4244
  (`int64_t` to `long double`) at `device_clock_mapper.cpp:169`.
- **macOS.** `Watchdog.StallClearsAfterRecovery` slept a fixed 30 ms after writing five events. The runner
  overslept, the source stalled a second time, and the test saw two markers instead of one.

Both are strictness and test timing. Neither is a behaviour change.

**The fixes, `v0.1.1` (`0a1f06c`).** `v0.1.0` stays as published.

- **MSVC.** C4324 is silenced with `#pragma warning(push)`, `disable: 4324` and `pop`, inside each header that
  has `alignas` members: `source_ring.h`, `source_stats.h`, `timeline_index.h`, `wait_flag.h` and
  `event_buffer.h`. A consumer building with `/WX` is therefore unaffected. The conversion at :169 is an
  explicit `static_cast<long double>`, with the same value.
- **The watchdog tests no longer depend on a fixed sleep.**
  - `StallClearsAfterRecovery` keeps writing at the source's rate while it polls for the flag to clear
    (1 s deadline), then pauses at once and still expects exactly one marker.
  - `MultipleSourcesOnlyOneStalls` had a fixed-length loop with an immediate check, so it was open to the same
    overrun. It now polls while the live source keeps writing.
  - `NoMarkerDuringPause` had a 20 ms sleep before its pause, which could outlast the events' 70 ms of
    look-ahead. It now waits for the ten events instead.
  - `NonStalledSourceNoMarker`'s 5 ms sleeps last about 25 ms on the macOS runner, the threshold itself. The
    writer is now paced by the clock. An attempt is judged only if its longest gap between writes stayed under
    24 ms, and at least one of five must be judged.
  - The stall waits allow 1 s.
  - `MinThresholdFloorSuppressesShortGaps` is unchanged: its 100 ms sleep is 120 ms inside its 220 ms window.
- **Versions.** `version.h` and the project version are now 0.1.1.
- **Commits.** Three: `009269c` (the MSVC fixes and the first watchdog changes), and `19f3990` and `0a1f06c`
  (the no-stall test). The two later commits each answer a CI run that still failed: runs 46619043886 and
  46620609983, both on that one test.
- **G1 on the Mac.** It was re-run green after each commit (`build/libbuffer/G1/round3` to `round5`).

**G2, round 2: green.** CI run 46621496611 on `0a1f06c` passed every job: Linux gcc, Linux clang, ASan, TSan,
macOS, Windows and the latency job. `v0.1.1` was then tagged on `0a1f06c` and pushed.

**The re-checks at `v0.1.1`.** Studio's resolver, `LICENSEDEPS.md` and this note now pin `v0.1.1`.

- **G7, in fresh trees (`build/libbuffer/G7/v0.1.1/`).**
  - Both the app tree and the tests tree print "libbuffer: 0.1.1 (0a1f06c) — github v0.1.1".
  - The fetched copy is `0a1f06ca39db…`, exactly tag `v0.1.1`, with a clean worktree.
  - `pp_deps.h` has `PP_LIBBUFFER_VERSION "0.1.1 (0a1f06c)"`.
  - `pinpoint_buffer` built against it.
  - The three Buffer suites passed against the fetched library.
- **Against the sibling at `v0.1.1` (`build/libbuffer/G3/v0.1.1/`).** `source_descriptor_test`,
  `swing_window_test`, `event_buffer_format_test` and `architecture_lint_test` passed, 4 of 4.
- **G4 and G5 were not re-run.** Between `089157c`, where both were identical, and `0a1f06c`, nothing in their
  code paths changed. The only code changes are compiler pragmas, which compile to nothing outside MSVC, and one
  explicit cast with the same value; the rest is tests and the version string.

**G8 (cabin PC, MSVC, the fetched `v0.1.1`), 1 Dec 2026.** Run before the Studio commit, through the patch route.
- `release` mode passed: `cabin-PinPointStudio-20261201-101052`.
- `tests` mode first failed to link seven plain test-tree tools. They compile `swing_window.cpp` directly but did
  not link libbuffer; each now links it, in `src/Analysis/tests/CMakeLists.txt`.
- Two later runs each failed one suite, `diag_stage_panel_test` ARCHIVEh2. That is #261, a double write of
  `diagnostics.json` that predates the split; it is fixed in its own commit ("write when complete").
- A third run failed `shot_commands_test` C24e, a timing check. It has been rewritten as a logic check in its own
  commit.
- With all three changes together, `tests` mode passed: `cabin-PinPointStudio-20261201-140916`, pass 1 370 of 370,
  QML 44 of 44, stores unchanged.

**`v0.1.2` (`e2facf8`), 1 Dec 2026: the library's CMake follows its siblings' pattern.** `v0.1.0` and `v0.1.1` stay
as published.

- **What changed.**
  - CMake 3.16, with the `CMAKE_SOURCE_DIR` top-level test.
  - One option per sanitizer, `LIBBUFFER_ENABLE_ASAN`, `_UBSAN` and `_TSAN`, plus `LIBBUFFER_ENABLE_COVERAGE`, in
    place of the `LIBBUFFER_SANITIZE` list. All the instrumentation sits behind `libbuffer_build_flags`, which the
    library and its tests link.
  - The presets are named as libwrist's and libppcp's (`dev`, `san`, `cov`, `rel`, `release`), plus `tsan`. The
    README and CI use the new options.
  - The version is 0.1.2. No code in `src/` or `include/` changed except `version.h`.
- **Checked on the Mac.** `dev`, `san` and `tsan` each passed 10 of 10.
- **G2 for it.** CI run 46672934821 passed every job. Its macOS job was first cancelled unrun after 15 minutes in
  GitHub's queue ("capacity constraints" on macOS arm64 runners); re-run, it passed. The tag was pushed after that.
- **Studio.** It pins `v0.1.2` in the root `CMakeLists.txt`, `tests/cmake/PinPointTests.cmake` and
  `LICENSEDEPS.md`. `pp_require_libbuffer()` turns `PP_SANITIZE`'s entries into the three options. The app tree
  and the tests tree configure ("libbuffer: 0.1.2 (e2facf8, local)") and build `pinpoint_buffer`; no Studio test
  was run.

**G9** is at the owner's next bay visit, which waits for this split.

---

## 9. Build order

1. **G0 baselines** on the unchanged tree (done, §8.1).
2. **Library** in `../libbuffer`: one fresh initial commit under MIT, not a subtree split. It holds the
   layout, namespace, API, tests and CI, and reaches G1. Then the race fix as a second commit (§8.2).
3. **Studio** against the sibling: golf layer, CMake, new test, reaching G3 to G6.
4. **Push `libbuffer` and tag `v0.1.0`**, only on the owner's explicit go once G1 to G6 have been judged,
   reaching G2 and G7.
5. **G8 on the cabin before the Studio commit** (through the patch route), then commit and push Studio. G9 is
   at the owner's next bay visit.

Steps 2 and 3 can run in parallel once §4 is approved, because they are separate repos and §4 is the
contract between them. Estimated effort is 1 to 2 days.

---

## 10. Left alone

These behave oddly today, and the split preserves them exactly.

- **`updateSourceFormat` has no lock.** It assigns the descriptor in place, and it can run on the frame
  path through `refreshExposure()`, while other threads read the buffer's `formatOf()`. Whether the two can
  overlap has not been checked. Since `8cd040b5` a window reads its own copy, so a shot's analysis is no
  longer one of those readers.
- **Unknown ids.** The buffer's `formatOf` throws `std::out_of_range` for an unknown id. A window's does
  not: since `8cd040b5` the ring source answers an empty descriptor, as the RAM source always did. (This
  bullet used to say an unknown id through the ring terminated the process. That stopped being true with
  that commit.)
- **A small gap in `captureSwingWindow`.** It snapshots the index before raising the guard, the reverse of
  what `makeRingPayloadSource()`'s comment argues for.
