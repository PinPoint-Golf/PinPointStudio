# Third-Party Dependency Licences

This document records the third-party components distributed with or linked into
PinPoint Studio, their licences, and the basis on which each is compatible with
the project licence. It is maintained alongside the source and updated whenever a
dependency, version, or bundled model changes.

## Project licence

PinPoint Studio is licensed under the **GNU General Public License, version 2 or
(at your option) any later version** (GPL-2.0-or-later), as stated in the header
of every source file.

Because PinPoint Studio links espeak-ng (GPL-3.0-or-later), Qt Quick 3D
(GPL-3.0-only for open-source use), the rest of Qt 6 (LGPL-3.0), and FFmpeg with
libx264 (GPL-2.0-or-later, GPL by virtue of x264), **the distributed binary is a
combined work conveyed under the GNU General Public License, version 3**. The "or any later version" grant in the source headers permits this. A
GPL-2.0-only project could not lawfully combine with these components, nor with
the Apache-licensed dependencies and model assets listed below.

## Compatibility

All third-party components are compatible with the project licence, with one
exception to note: the optional Teledyne FLIR Spinnaker SDK, which is proprietary.
It is never redistributed — it is delay-loaded and discovered at runtime from a
user-installed SDK — but the build still links its import library, leaving a residual
GPL note. See **Known conflict — Teledyne FLIR Spinnaker SDK** below.

### Linked and bundled libraries

| Component | Version | Licence | Basis of compatibility |
|---|---|---|---|
| Qt 6 — Quick, QuickControls2, SerialPort, Bluetooth, Multimedia, Network, WebSockets, Concurrent, ShaderTools, Gui/CorePrivate | 6.x | LGPL-3.0 (GPLv2/GPLv3/commercial options) | LGPL-3.0 combines with GPL-3.0. Qt is dynamically linked; users may relink against their own Qt build. |
| Qt Quick 3D (with its runtime renderer) | 6.x | GPL-3.0-only (or commercial) | Not offered under the LGPL: Qt's own licence records (the SBOMs shipped with Qt) give it as "Commercial OR GPL-3.0-only". It is one of the reasons the binary must be conveyed under GPL-3.0, and it would rule out GPL-2.0 conveyance on its own. |
| OpenCV | 4.14.0, static | Apache-2.0 | Apache-2.0 is compatible with GPL-3.0. (OpenCV 4.4 and earlier are BSD-3-Clause.) The macOS build also statically links OpenCV's bundled zlib, libpng and libjpeg-turbo, and KleidiCV on Apple Silicon. The Windows build statically links the same zlib, libpng and libjpeg-turbo and Intel's IPP-ICV binary, as the prebuilt OpenCV DLL did. |
| whisper.cpp (bundles ggml) | v1.7.2 | MIT | Permissive; GPL-compatible. |
| libsamplerate | 0.2.2 | BSD-2-Clause | Permissive; GPL-compatible. |
| Eigen | 3.4.0 | MPL-2.0 | MPL-2.0 carries an explicit GPL-2.0-or-later compatibility clause. |
| IMU_EKF (hobbeshunter/IMU_EKF, © Martin Wudenka; vendored in `third_party/imu_ekf`) | vendored | MIT | Permissive; GPL-compatible. The error-state Kalman filter behind the ESKF orientation fusion, compiled into the app with its `LICENSE` kept beside the sources. |
| libbuffer (the lock-free capture ring buffer) | pinned to tag `v0.1.2` | MIT | Permissive. Statically linked, with the copyright notice retained. Sister project, taken out of this repository's `src/Buffer`; Studio's golf layer over it stays GPL. Pinned to a tag rather than tracking `main`, because it is on the capture path. The exact commit built is recorded in the About box. |
| libwrist (HackMotion wG3 wrist sensor driver) | tracks `main` (0.2.0) | MIT | Permissive. Statically linked, with the copyright notice retained. Combines with the GPL in either version, so unlike the LGPL terms it replaced this row does not rest on an argument about which GPL version this project conveys. Sister project (same author); the exact commit built is recorded in the About box. |
| libppcp (PinPoint Capture Protocol reference implementation) | tracks `main` (0.1.0) | MIT | Permissive. Statically linked, with the copyright notice retained. Sister project (same author), consumed as a dependency and never copied — it is the only artefact shared between this repository, `libppcp` and PinPointCapture, and its MIT terms are what let a GPL host and a non-GPL capture device share one protocol implementation. The exact commit built is recorded in the About box. |
| libgspro (GSPro Open Connect v1 protocol server) | tracks `main` (0.1.0) | MIT | Permissive. Statically linked, with the copyright notice retained. Sister project (same author). It implements the SERVER side of a published, open, unauthenticated third-party protocol and never connects to, contains or reproduces any part of the GSPro application — see the library's own README for the scope statement. The exact commit built is recorded in the About box. |
| libppswing (the PinPoint swing file format, `.ppsw`) | tracks `main` (1.0 draft) | MIT | Permissive. Statically linked, with the copyright notice retained. Sister project (same author). It vendors zstd, used under its BSD-3-Clause option. |
| OpenSSL (PPCP transport, `HAVE_PPCP_TRANSPORT`) | ≥ 1.1.1 (system) | Apache-2.0 | Apache-2.0 is compatible with GPL-3.0. Needed for a TLS **external** pre-shared key: `PPCP-RV` §8 records that the PSK interfaces of common toolkits, Qt's included, do not reach a TLS 1.3 external PSK, so the transport drives OpenSSL's external-PSK session callbacks directly. Dynamically linked against the system or Homebrew build; not redistributed by any of the three packaging paths. Optional at build time — an absent OpenSSL yields an app with no PPCP transport, never an unencrypted one. |
| ONNX Runtime | 1.26.0 (Windows/Linux), 1.20.1 (macOS x86-64) | MIT | Permissive; GPL-compatible. |
| onnxruntime-genai | 0.13.1 | MIT | Permissive; GPL-compatible. |
| espeak-ng | 1.52.0 | GPL-3.0-or-later | Same copyleft family; conveyed under GPL-3.0. The library linked is GPL-3.0 (the repository's Android APK glue is separately Apache-2.0). |
| FFmpeg + libx264 (export encoder) | system | GPL-2.0-or-later | libx264 promotes FFmpeg from LGPL to GPL; conveyed under GPL-3.0. Qt Multimedia's own FFmpeg is LGPL and unaffected. H.264 additionally carries MPEG-LA patent terms (see Patents). |
| WinSparkle (Windows updater) | pinned | MIT | Permissive; GPL-compatible. |
| Sparkle (macOS updater) | pinned | MIT | Permissive; GPL-compatible. |
| Vulkan loader / headers (optional) | system | Apache-2.0 | Compatible with GPL-3.0; ordinarily a System Library. |
| CUDA Toolkit / cuDNN / TensorRT (optional GPU execution providers) | user-installed | Proprietary (NVIDIA) | User-installed platform runtime, not shipped in the binary — used under the GPL System Library exception. |
| GenICam runtime (shipped with Spinnaker) | user-installed | GenICam Licence (permissive) | Permissive; part of the user-installed Spinnaker SDK — discovered at runtime, never redistributed. See Known conflict. |
| Teledyne FLIR Spinnaker SDK (optional, `HAVE_SPINNAKER`) | user-installed | Proprietary | Delay-loaded and discovered at runtime; **never redistributed** in a PinPoint installer. See Known conflict. |

### Bundled programs

Separate executables shipped in the installer and run as their own processes. They
are not linked into PinPoint Studio, so they are aggregated with it rather than
combined.

| Program | Version | Licence | Notes |
|---|---|---|---|
| yt-dlp (the Film tab's video download) | the latest release when the build is configured | Unlicense (public domain) | The single-file release binary, fetched at configure time. The macOS and Windows binaries are PyInstaller bundles, so they also carry the CPython runtime (PSF-2.0) and yt-dlp's own Python dependencies, each under its own permissive licence. |

### Model and data assets

Model weights are data, not linked object code, and each is used under its own
terms. Some are built into the installer; others the app downloads only when the
user turns the feature on, so they are never distributed by this project but are
recorded here because the app fetches them.

| Asset | Licence | How it reaches the user | Notes |
|---|---|---|---|
| MoveNet Lightning and Thunder (pose) | Apache-2.0 (Google) | In the installer | The ONNX conversions published by Xenova on Hugging Face, fetched at configure time. |
| ViTPose-B whole-body (pose, `WITH_VITPOSE`, on by default) | Apache-2.0 (code) | In the installer | The ONNX export from easy_ViTPose, fetched at configure time. The weights were trained on COCO-WholeBody, whose annotation terms may also apply. |
| ViTPose++-L (pose, "High" quality) | Apache-2.0 (code) | Downloaded by the app on demand | The same source and the same training-data caveat as ViTPose-B. |
| u2netp (person segmentation) | Apache-2.0 | In the installer | U²-Net's small model, from the rembg project's release, fetched at configure time. |
| Whisper `ggml-base.en` (speech to text) | MIT | In the installer | From the whisper.cpp model repository, fetched at configure time. |
| Kokoro-82M (text to speech) | Apache-2.0 | Downloaded by the app on demand | The ONNX conversion from onnx-community. |
| Phi-4-mini-instruct (local language model) | MIT | Downloaded by the app on demand | Microsoft's ONNX release. |
| MediaPipe BlazePose detector and landmarks (`WITH_MEDIAPIPE`) | Apache-2.0 | Not in released builds | Off by default; a developer build exports them through Qualcomm's qai-hub-models, and only then are they copied into the app. |
| espeak-ng voice data | GPL-3.0-or-later | In the installer | Travels with espeak-ng, above. |

### Bundled typefaces

Font files compiled into the application's resources (`cmake/PinPointFonts.cmake`),
all from `src/Resources/fonts`. Every one is under the SIL Open Font License 1.1,
as each font's own copyright and licence fields state. The copyright holders below
are taken from those fields.

| Typeface | Copyright | Licence | Notes |
|---|---|---|---|
| Gelasio 1.008 — `Gelasio-*.ttf` | 2022 The Gelasio Project Authors | OFL-1.1 | The Instrument theme's serif where the system has no Georgia (Linux). Georgia itself is used from macOS and Windows and is not bundled: it once was, without a licence to redistribute it. The four style-linked faces, with their vertical line metrics set to Georgia's by `tools/theme/make_gelasio_fonts.py`; `Gelasio-OFL.txt`, kept beside them in the source, records the change. Gelasio's licence reserves no font name. |
| Inter 4.1 — `Inter-*.ttf`, `InterDisplay-*.ttf` | 2016 The Inter Project Authors | OFL-1.1 | The Folio theme's face. Static instances, subset by `tools/theme/make_inter_fonts.py`; `Inter-OFL.txt` is kept beside them in the source. |
| Inter Tabular — `InterTabular-*.ttf` | 2016 The Inter Project Authors | OFL-1.1 | A modified Inter made for this project: the tabular figures set as the default digits, subset and renamed. Inter's licence reserves no font name, so the renamed derivative is permitted under the same licence. |
| Fraunces — `Fraunces-*.ttf` | 2020 The Fraunces Project Authors | OFL-1.1 | Unmodified. `Fraunces-OFL.txt` is kept beside it in the source. |
| Hanken Grotesk — `HankenGrotesk-*.ttf` | 2021 The Hanken Grotesk Project Authors | OFL-1.1 | Unmodified. `HankenGrotesk-OFL.txt` is kept beside it in the source. |
| Literata — `Literata-*.ttf` | 2017 The Literata Project Authors | OFL-1.1 | Unmodified. `Literata-OFL.txt` is kept beside it in the source. |
| Source Serif 4 — `SourceSerif4-*.ttf` | 2014–2021 Adobe | OFL-1.1, Reserved Font Name "Source" | Unmodified, so it may keep its name. `SourceSerif4-OFL.txt` is kept beside it in the source. |
| DM Serif Display — `DMSerifDisplay-*.ttf` | 2014–2017 Adobe, Reserved Font Name "Source"; 2019 Google LLC | OFL-1.1 | Unmodified, so the reserved name is not engaged. |
| Playfair Display — `PlayfairDisplay-*.ttf` | 2017 The Playfair Display Project Authors, Reserved Font Name "Playfair Display" | OFL-1.1 | Unmodified, so it may keep its name. |
| DM Sans — `DMSans-*.ttf` | 2014 The DM Sans Project Authors | OFL-1.1 | Unmodified. |
| DM Mono — `DMMono-*.ttf` | 2020 The DM Mono Project Authors | OFL-1.1 | Unmodified. |
| Instrument Sans — `InstrumentSans-*.ttf` | 2022 The Instrument Sans Project Authors | OFL-1.1 | Unmodified. |
| JetBrains Mono — `JetBrainsMono-*.ttf` | 2020 The JetBrains Mono Project Authors | OFL-1.1 | Unmodified. |
| Geist — `Geist-*.ttf` | 2024 The Geist Project Authors | OFL-1.1 | Unmodified. |
| Geist Mono — `GeistMono-*.ttf` | 2024 The Geist Project Authors | OFL-1.1 | Unmodified. |
| Space Grotesk — `SpaceGrotesk-*.ttf` | 2020 The Space Grotesk Project Authors | OFL-1.1 | Unmodified. |
| Space Mono — `SpaceMono-*.ttf` | 2016 The Space Mono Project Authors | OFL-1.1 | Unmodified. |

The OFL requires its text to travel with each copy of the fonts. The source keeps
it for six of the families above and not yet for the other eleven, and no copy is
compiled into the app; see **Attribution and licence texts** below.

### Development-only tools (not distributed)

The Python lab scripts under `tools/` (SwingLab, impactlab, the launch-monitor
fakes) and their packages from `tools/swinglab/requirements.txt` are run by
developers against a checkout. They are never built into, linked with or packaged
alongside PinPoint Studio, so they place no obligation on the distributed binary.
They are recorded here only so that nobody later mistakes them for runtime
dependencies.

| Component | Licence | Used by |
|---|---|---|
| NumPy | BSD-3-Clause | SwingLab, impactlab |
| SciPy | BSD-3-Clause | SwingLab (`span_turn_offline.py`, fitting) |
| opencv-python | Apache-2.0 (the wheel also bundles LGPL FFmpeg, plus Qt in the non-headless build) | SwingLab label tool, impactlab |
| Matplotlib | Matplotlib License (PSF-based, BSD-style) | SwingLab plots |

The standalone Spinnaker probes under `tools/probes/` are covered under **Known
conflict** below.

### Cloud services

The Azure (TTS/STT) backends are REST clients. They link no third-party code;
their use is governed by the provider's service terms, not by a copyright
licence.

## Known conflict — Teledyne FLIR Spinnaker SDK

The optional high-speed camera backend (`src/Video/VideoInputSpinnaker.cpp`,
guarded by `HAVE_SPINNAKER`) uses Teledyne FLIR's **proprietary** Spinnaker SDK.
Two distinct concerns arise, one now resolved and one a residual note:

**Redistribution (resolved).** Spinnaker's EULA forbids bundling the SDK in an
installer. PinPoint therefore ships **none** of the SDK's DLLs. The imports are
**delay-loaded** (`/DELAYLOAD:Spinnaker_v140.dll` — see `CMakeLists.txt`): the build
links only the import library for symbols, and the DLL is touched only on first use.
At runtime `src/Video/spinnaker_runtime.cpp` discovers a **user-installed** SDK
(default `C:\Program Files\Teledyne\Spinnaker`), preloads its core DLL so the
GenICam/runtime siblings resolve from the SDK folder, and gates every Spinnaker
entry point on that probe. A machine without the SDK simply runs without the
high-speed camera backend. The SDK (and its bundled GenICam runtime) is thus a
user-installed platform component, analogous to the CUDA/cuDNN runtime above — never
part of a distributed PinPoint binary.

**GPL linking (residual).** Because the build still links Spinnaker's import library,
distributed binaries carry Spinnaker references in their delay-import table. Strictly,
combining GPL code with a proprietary library can raise a GPL "combined work"
question even when the proprietary library is not itself redistributed. As sole
copyright holder, the author may add a GPL linking exception permitting this
combination; that is a licensing decision recorded separately and is **not** drafted
here. A fully separate `dlopen`/plugin or out-of-process boundary remains an option
if a cleaner separation is ever required.

**Standalone probes (no concern).** `tools/probes/camera_clock_probe.cpp` and
`tools/probes/chameleon3_roi_probe.cpp` link Spinnaker's import library directly,
and not delay-loaded. They are measurement tools a developer builds by hand
against their own SDK install. They are in no CMake target and no installer, and
are never conveyed, so they raise neither the redistribution question nor the
combined-work one.

## Mobile distribution

Android builds are distributed under the GPL as normal.

Distribution of PinPoint Studio through the **Apple App Store is not supported
under the current licence**. iOS statically links Qt, and the GPL is incompatible
with the App Store's distribution and usage restrictions; GPL-3.0's provisions on
installation of modified versions sharpen this conflict. Shipping to the App Store
would require a commercial Qt licence and a separate licensing decision for that
target.

## Patents

Distribution of H.264 encoding via FFmpeg/libx264 is subject to MPEG-LA patent
licensing terms. This is a patent obligation, separate from and additional to the
copyright licences recorded here.

## Attribution and licence texts

Most of the licences above require their text, and the component's copyright
notice, to travel with each copy: MIT, BSD, Apache-2.0 (with any NOTICE file),
MPL-2.0, the LGPL, the GPL and the OFL. **The installers do not yet do this.**
The Windows installer shows only the project's own `LICENSE` (CPack's licence
page), nothing in the repository places a licence file in the macOS or Linux
packages, and the About box lists versions but no licences. Until a third-party notices
folder ships in every installer, this file is the record of what those notices
must contain. For LGPL Qt, distributed builds link Qt dynamically, so a user can
relink against a modified Qt.

---

*This file is an engineering record of dependency licensing, maintained with the
source. It is informational and not legal advice.*
