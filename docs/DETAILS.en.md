# SoundFork details

[한국어](DETAILS.md) | **English** · [User guide](../README.en.md) · [Development guide](DEVELOPMENT.en.md)

This document explains operation, compatibility, latency and verification boundaries.
Use the README for installation and everyday use; use the development guide for
source changes, builds and test commands.
This document describes 1.3.0 raw Int16/Int24/Int32/Float32/Float64 PCM capture and
the optional in-application Discord relay.

## Compatibility and scope

SoundFork is not a DJMAX- or FiiO-specific hooking tool. It opens the selected driver
through the standard ASIO COM interface matching the host's bitness and exposes SoundFork to the game or
DAW. Playback channels, sample rates and buffer sizes are queried from that driver.
The architecture can wrap other vendors' drivers, but compatibility with every
driver has not been tested. Real-use verification has been with DJMAX RESPECT V
and the FiiO K11 R2R.

The loader does not require physical hardware, so virtual ASIO drivers are also
architecturally possible. Compatibility still needs per-driver testing, and a
virtual driver's own buffering latency is not removed.

Broadcast capture has additional constraints:

- Windows 10/11 x64 with x64 or x86 ASIO hosts. The vendor driver must match the host's bitness.
- 32/44.1/48/88.2/96/176.4/192/352.8/384 kHz stereo capture of two selected outputs (default 1/2; choose 1–64, including the same output on both sides); Int16/Int24/Int32/Float32/Float64 in LSB/MSB order,
  including right-aligned 16/18/20/24 valid-bit Int32 containers.
- Capture blocks of 1–8192 frames (Float64: up to 4096); hardware must support the chosen buffer size.
- Only one prepared ASIO stream per process.
- Other formats, rates or channel layouts may play through ASIO without enabling capture.
- The dedicated OBS plugin targets OBS Studio 32.2.2 or later, x64.

64 samples is the tested FiiO setting, not a forced setting for every driver.
Vendor ASIO mode requires a compatible driver installed first; SoundFork neither supplies nor modifies it.

The installer includes x86 ASIO proxy and internal-relay components; Control, the hub,
external relay and OBS plugin remain x64. Vendor selection uses the x64 registration
and finds the matching x86 driver. Without a vendor's x86 driver, that output works only in x64 hosts.
Windows output needs no vendor ASIO driver and works with x86 and x64 hosts on 64-bit Windows.
It exposes 48 kHz stereo Float32 ASIO to the game/DAW and defaults to shared WASAPI playback.
**Set the game/DAW to 48 kHz.** The Windows device may stay at 96, 192 kHz or another
supported mix rate; SoundFork converts to the device format. There is no need to change Windows' sample rate.
Choose the vendor ASIO or Windows speakers/headphones under **Playback → Playback output**,
press **Apply**, and restart the game/DAW. **Broadcast → Forwarding device** selects a separate broadcast output.
32-bit Windows and loading an x64 vendor driver inside an x86 process are not supported.

## Audio paths and running components

```text
Game / DAW → SoundFork ASIO proxy → selected ASIO driver → DAC or other playback output
                         └→ audio copy → capture hub
                                            ├→ dedicated OBS source
                                            ├→ external relay → virtual render device
                                            │                         ├→ Discord entire-screen sharing
                                            │                         └→ OBS device capture
                                            └→ in-game relay → virtual render device
                                                                      └→ Discord application sharing
```

This diagram describes vendor ASIO mode. The game writes directly into the selected driver's output buffers. SoundFork adds
no playback queue, playback worker or one-buffer-period wait. Broadcast data is
copied separately; a slow consumer loses capture blocks rather than delaying DAC output.

Windows output uses `Game / DAW → SoundFork virtual ASIO → WASAPI → selected playback device`.
It has a WASAPI playback worker and buffers, so its latency structure differs from ASIO forwarding.
Shared output can be captured directly by Discord. Exclusive output uses 48 kHz stereo PCM32
and uses a relay with a separate virtual device for Discord sharing.
The dedicated OBS plugin can receive the copied audio with forwarding disabled.

- `soundfork_driver.dll`: ASIO proxy loaded inside the game process, not a separate EXE.
- `soundfork_control.exe`: playback output selection, status, audio forwarding and plugin management.
- `soundfork_capture_hub.exe`: distributes copied audio independently to OBS and the relay.
- `soundfork_discord_relay.exe`: renders broadcast audio to a virtual playback device.
- `soundfork_app_relay.dll`: loaded in the game only when application-sharing mode is selected;
  it runs the same relay engine.
- `soundfork-obs.dll`: audio source plugin loaded inside OBS.

The plugin or relay starts the hub automatically. It exits roughly two seconds
after both consumers close and consumers reconnect after game/hub restarts. The
hub waits for `soundfork_capture_monitor.exe` to release the raw stream if the
monitor already holds it. Control shows **Forwarding output connected** once the
relay starts a WASAPI session. Connection diagnostics report failed relay exit codes.

Control is optional for playback. Closing its window while the relay runs hides
it in the tray; exiting Control alone need not stop the relay or ASIO playback.
Setup initializes the language preference and later user choices persist. Without
a saved preference, Korean Windows UI selects Korean; other languages fall back to English.

### Saved relay settings and sign-in startup

Selecting a VB-CABLE or Voicemeeter virtual playback device immediately saves it
for the current user. Stop the relay before changing devices; selection is locked
while it runs. The main-window **Start audio forwarding at Windows sign-in** checkbox is
off for a new installation and requires explicit opt-in. Updates preserve the saved
choice, so an existing registration appears checked. Toggling it affects the next sign-in, not
the currently running relay.

Startup opens Control in the tray and launches the relay with only the saved
device ID. It waits for a late game or virtual device, without falling back to
default speakers or another same-name device. If reinstalling a device changes
its ID, stop the relay and select it again. Startup failures appear in status and
a tray notification, without endless relaunches. A manual stop lasts for the
session; the next sign-in starts again if the option remains enabled. Launching
Control again opens the existing window instead of another instance.

Registration requires no administrator rights and does not override a SoundFork
entry disabled in Windows Task Manager's **Startup apps**. Control shows whether
registration exists, not whether Windows separately blocked it; re-enable it in
Task Manager if needed. Updates preserve registration. Uninstall removes only
the removing account's entry for that exact installation. When uninstalling under
a different administrator account, disable startup in the original account first;
its registration may otherwise remain. Other user profiles are not modified.

### Basic status and diagnostics

The main window shows ASIO configuration, virtual-device forwarding state and
actionable errors/waiting messages. Registry/file checks are not confirmation of
DAC playback. A running process and copy connection do not prove nonzero PCM or
remote reception. Unsupported copy formats may show a waiting connection while
the game still plays. **Connection → Detailed diagnostics** shows and copies PIDs, DLL paths,
format/block counters, startup registration and OBS plugin status. Closing that
window does not stop playback or forwarding.

## Latency and broadcast stability

### Game playback

In vendor ASIO forwarding mode, the theoretical lower bound of SoundFork-added **buffering latency is 0 ms**.
That does not mean zero actual input-to-output latency or zero proxy CPU time.
The ASIO driver, USB, DAC and game contribute latency; copying also takes execution time.

At 48 kHz / 64 samples, a buffer period is about 1.33 ms by calculation. SoundFork
does not add a wait for that period, and the calculation is not a measurement.
Both direct and proxy paths reported 168 samples of output latency in the tested
environment. This is **driver-reported**, not a physical loopback measurement.

On 2026-10-19, a Release accelerated fake-backend test sampled every 4,096th callback
across 10,800,000 callbacks and recorded 0.121 us average and 7.7 us maximum callback
time. These are synthetic wall-clock results on that PC, not measured FiiO latency.

### Broadcast delay and isolation

Hardware ASIO and virtual WASAPI devices have independent clocks. Only the relay
path uses adaptive resampling, the selected reserve (four blocks in Auto), and ±2,000 ppm correction.
The reserve is source audio remaining after the pending WASAPI output batch is consumed.
Startup, starvation recovery and resynchronization retain both the batch and this reserve.
At 48 kHz / 64 samples, Auto represents about 5.33 ms of reserve by calculation;
the pending batch, WASAPI and capture-app buffering also contribute to actual latency.
This queue and resampling do not affect game playback. Relay logs report `rebuffers`
and cumulative startup/recovery silence as `prebuffer_frames`. `correction_ppm` is the
current value; `max_correction_ppm` is a cumulative maximum.
The hub and internal/external broadcast workers register with Windows MMCSS `Audio`.
When queued device audio allows it, the relay uses a source-wait budget of up to 2ms
before acquiring the render buffer; persistent shortages still trigger rebuffering.
This wait never runs on the ASIO callback. Registration failure logs an error and
keeps normal scheduling. `max_poll_gap_us`, `max_wake_gap_us`, `max_render_us` and
`max_source_wait_us` expose actual scheduling/work intervals, including overshoot.
Wake gaps include the normal audio period and are not measured DAC latency.

The OBS plugin delivers 10 ms packets at the source sample rate (480 frames at 48 kHz) and uses a residual queue and
clock correction. OBS buffering and video sync remain, so bypassing a virtual
device does not establish a measured recording-latency improvement. Compare recordings
and measure the result.

A full OBS queue does not hold up the relay or DAC. The relay is implemented to
reopen its WASAPI session after endpoint removal or an audio-service restart
without stopping ASIO. This does not promise uninterrupted playback if the actual
hardware ASIO driver or DAC itself disconnects.

## Discord and OBS behavior

ASIO bypasses the Windows shared audio engine. Direct FiiO ASIO output does not
appear in ordinary WASAPI loopback. The external stream belongs to
`soundfork_discord_relay.exe`; the optional internal stream belongs to the game process.

| Playback and forwarding | Discord sharing method | Separate virtual device |
| --- | --- | --- |
| Vendor ASIO + internal relay | Application window or entire screen | Required |
| Vendor ASIO + external relay | Entire screen | Required |
| Shared Windows output | Direct capture of the game process's Windows audio | Not required |
| Exclusive Windows output | Internal relay for window sharing or external relay for entire-screen sharing | Required |

The external relay belongs to another process, so sharing the game's window does not
automatically include it. Previous tests using the public Windows 11 stream/window
association API did not remove this limitation. Windows output's direct capture is
different from forwarding a copy of vendor ASIO audio.

Explicitly selecting application-sharing mode loads
`soundfork_app_relay.dll` through the normal ASIO lifecycle. Its worker reads the existing
hub output and creates the WASAPI stream inside the application process. This is neither injection
nor hooking. When disabled, the DLL, worker, WASAPI session and hub lease do not exist.
Internal and external relays share one singleton and cannot render simultaneously.
Remote listening through DJMAX application-window sharing was confirmed during 1.2.0 release preparation.

The `Start audio forwarding at Windows sign-in` choice remains checked but disabled in
application-sharing mode. Its effective Windows Run entry is suspended and restored when
the user returns to entire-screen sharing.

The dedicated OBS source receives audio directly from the hub, without a virtual
device or relay. For simultaneous Discord use with vendor ASIO, run the relay and keep the dedicated
source in OBS. For device capture, select the same virtual playback device in
SoundFork and OBS: VB-CABLE's `CABLE Input` is playback; `CABLE Output` is recording.
Capturing the same audio through both OBS methods duplicates it.

Create one SoundFork source and reuse it across scenes. Multiple independent OBS
processes capturing directly are unsupported. Use plugin and relay components
from the same SoundFork build.

OBS-ASIO's `ASIO Input Capture` is a separate plugin, not SoundFork's output-copy
path. Reopening SoundFork or the game's hardware ASIO driver there to capture
game audio can cause device-ownership or sample-rate conflicts. Use the dedicated
`SoundFork Audio` source in OBS instead.

## Installation and plugin management behavior

Setup registers SoundFork using a selected registered x64 ASIO backend. It retains
a valid existing selection. New installations require user selection without
vendor preference, even if only one driver exists. Fresh unattended setup requires
an explicit `/BACKENDCLSID`.
Without a vendor driver, Windows playback can be selected explicitly. It
does not remove hardware drivers or virtual devices, or change Windows default devices.

The OBS plugin is optional at installation and can be installed, updated or removed
later in Control. Reading status and versions needs no elevation. An explicit file
operation requests administrator approval and refuses replacement/removal while
OBS is running. Volume and mute belong in OBS; Control has no separate delivery toggle.

The standard plugin location is `%ProgramData%\obs-studio\plugins\soundfork-obs`.
Setup keeps a private payload inside the SoundFork installation even when the OBS
task is unchecked. Portable OBS does not search ProgramData: manually place the
DLL and hub EXE in `obs-plugins\64bit`, and plugin `data` contents in
`data\obs-plugins\soundfork-obs`. Control manages the standard installation location.

### Updates, language and removal

Control checks asynchronously for new stable versions when first shown. Alpha, beta,
rc and dev releases are excluded. Disable notifications under **Settings → Notify me about new versions**;
**About → Check for updates** remains available regardless of that preference.
New versions appear in Control. **Show changes** opens the GitHub release description and a link to the release page.
**Update** shows download progress in the same notice.
A complete `<!-- soundfork-notes:start -->` / `<!-- soundfork-notes:end -->` pair selects the displayed notes; otherwise the full description is shown. Empty descriptions are hidden. Headings, bullets, bold and inline code are formatted.
must match its published size and SHA-256 before it can run. Releases without a digest
link to the release page instead. This integrity check does not replace code signing.
After verification, SoundFork requests elevation and opens Setup. Setup identifies apps using files selected for replacement.
If using the OBS plugin, select its installation option too.

Choose Korean or English under **Settings → Language**. Before uninstalling,
close games/DAWs and OBS and stop forwarding. Remove SoundFork through **Windows Settings → Apps**
or **Uninstall SoundFork** in the Start menu. The vendor ASIO driver and virtual audio devices are kept.

## Diagnostic logs

Starting with v1.0.1, log-folder access is available, now under **Connection > Open log folder**.
`%LOCALAPPDATA%\SoundFork\Logs` holds control/relay/hub lifecycle, errors,
connection changes and metrics, with a 1 MiB current file and two backups each.
No recorded audio or endpoint IDs are saved. Audio never waits for file writes;
congestion, disk errors or forced exits can lose records, so missing logs do not
prove an absence of faults. Existing installations are not updated automatically.
See [development guidance](DEVELOPMENT.en.md#diagnostic-logs)
for coverage, timing, tests and the implemented raw PCM transport.

## Verification records and outstanding checks

These are dated records, not guarantees for every driver, PC or future release.
See the [development guide](DEVELOPMENT.en.md#testing-and-diagnostics) for commands and reproduction steps.

### v1.3.0 release preparation (2026-11-11)

- OBS-enabled x64 Release CTest passed 36/36; x86 passed 9/9, including the relay-stop test.
- All 72 cross-bitness combinations passed: 18 PCM types × 64/256 frames × both x86↔x64 directions.
- Both complete MSVC `/analyze /WX` builds and CFG/NX/ASLR/static-runtime checks passed.
- Local Setup, ZIP and checksums were created; package version, Control self-test and x64/x86 DLL hashes were checked.
- The user reported basic real-use testing after the latest relay fixes. This is not an instrumented long soak or a physical latency measurement.
- This local check did not run installation/removal, remote GitHub Actions, CodeQL or ClamAV.

<details>
<summary>Earlier verification records by version</summary>

Results and outstanding checks below describe the state at each test date.

- Hardware: FiiO ASIO Driver 6.16.0.0, FiiO K11 R2R, 48 kHz / 64 samples, stereo
  `ASIOSTInt32LSB`. The user confirmed stereo playback, no perceptible latency
  difference, no clicks/pops/dropouts and game restart. This is distinct from
  verification of full songs or extended uninterrupted playback.
- 2026-10-19: the registered COM path delivered 2,244 blocks / 143,616 frames with
  zero producer drops during a three-second consumption interval. Release Setup
  installation/removal and OBS Desktop Audio capture of `CABLE Input` were verified in real use.
- 2026-10-19 accelerated test: 10,800,000 callbacks represented four hours at the
  test rate, with ±1,500 ppm simulated relay drift. It recorded zero producer drops,
  zero consumer underflows, a one-block maximum queue and identical start/end
  private bytes. **This was not four hours of real-time hardware playback.**
- 2026-10-20 local regression: OBS-enabled Debug/Release CTest each passed 10/10;
  30 security-tool tests passed and one real-ClamAV test was skipped. Previous
  MSVC AddressSanitizer proxy/ring/relay and `/analyze /WX` passing records also exist.
- 2026-10-21 OBS fix: the user reported game-audio crackling/dropouts through the
  rc.2 dedicated source, while VB-CABLE output capture, microphone and browser
  audio were clean. An eight-second libobs waveform test reproduced ten sample
  discontinuities and five silence runs in the original code. Catching up missed
  delivery deadlines made the waveform test pass. OBS-only changes add at least
  20 ms residual headroom, underrun refill, MMCSS and reason-specific metrics.
  Virtual four-hour jitter/drift tests at ±1,500 ppm also passed. ASIO playback
  and WASAPI relay code remain unchanged; actual DJMAX recordings of the updated
  plugin and physical latency measurements are still pending.
  Debug/Release CTest each passed 12/12, timing/waveform/recovery checks each passed
  five repetitions, and `/analyze /WX` plus CFG/NX/ASLR/static-runtime checks passed.
  The normal waveform run had zero discontinuities, silence runs, underruns,
  discarded blocks, resyncs or OBS output drops. The intentional producer-pause
  test recovered after an underrun. A separate accelerated four-hour ASIO test
  also had zero producer drops or consumer underflows; it was not a hardware soak.
  Additional repetitions exposed occasional underruns, prompting bounded input
  retries of up to 20 ms on the OBS worker instead of immediately inserting zeros.
  This edge case reinforces that short passing runs do not guarantee long-duration
  audio quality on every PC.
  After this refinement, waveform/recovery tests including an intentional 30 ms
  delivery delay each passed five repetitions.
- 2026-10-21 relay persistence/startup changes: OBS-enabled Debug/Release CTest
  each passed 13/13, along with `/analyze /WX` and CFG/NX/ASLR/static-runtime checks.
  Security-tool tests passed 30 with one real-ClamAV skip. A separate accelerated
  four-hour-equivalent fake-ASIO run had zero producer drops or consumer underflows.
  The user's Run entry, installed copy and audio settings were not changed. Real
  sign-in/tray/late-device behavior and the full update/uninstall lifecycle still
  require manual or CI verification.
- 2026-10-25 real use: the user reported roughly four hours of simultaneous OBS
  recording and Discord sharing without perceived accumulating sync delay. The OBS
  log shows a 4:27:54 recording, with 36 cumulative plugin underruns, 12 queue
  resyncs, 387 discarded blocks and nine hub output drops. In inspected sections,
  game video/audio reportedly stuttered together while microphone audio remained
  continuous. This does not identify whether the game, system, capture or plugin
  caused it, nor measure physical latency or verify sync at a Discord receiver.
- 2026-10-26 rc.4 UI cleanup: Debug/Release CTest each passed 15/15, along with
  `/analyze /WX` and CFG/NX/ASLR/static-runtime checks. The read-only preview was
  used to inspect Korean/English main-window labels and diagnostics, without
  changing the installed copy, devices, startup preferences or running forwarding.
  Clipboard success/contention, other DPI settings and the new installer's real
  update/uninstall/sign-in lifecycle still require manual or CI verification.
- 2026-10-26 rc.5 installation/settings cleanup removed vendor preference and
  moved sign-in startup to a main-window checkbox. Off-by-default startup and
  preservation of existing registration remain unchanged. Debug/Release CTest
  each passed 16/16, along with `/analyze /WX`, CFG/NX/ASLR/static-runtime checks
  and PowerShell parsing. Real wizard selection/sign-in/update/uninstall remain
  manual or CI checks; the installed copy, startup entry and running forwarding
  processes on this PC were not modified.
- 2026-10-26 rc.6 installer automation fix: an ordinary `MsgBox` in rc.5's
  unattended rejection path waited for user input on CI. Notices are now
  suppressible, and test phases have deadlines and retained logs. A non-elevated
  compiled probe of the production initialization rejected missing/invalid
  selections and no-driver discovery in under one second each. The process-tree
  timeout test also passed. Debug/Release CTest each passed 17/17, along with
  CFG/NX/ASLR/static-runtime checks. Full install/upgrade/uninstall still needs
  isolated CI verification. ASIO/OBS/relay processing code and the current PC's
  installation/startup settings were not changed.
- Hub and real-libobs automation covers stereo PCM, increasing timestamps, slow
  consumer isolation, game/hub restart and simultaneous relay reception. It does
  not establish a real OBS UI recording result.
- 2026-10-26 v1.0.0 preparation: the user confirmed forwarding after Windows
  sign-in and repeated forwarding stop/start operations. Read-only inspection
  found one control, relay and hub process each, preserved endpoint/startup
  settings, and no matching SoundFork crash/hang events in the preceding two
  hours of the Windows Application log. Start/stop history is not automatically
  saved to a file; no ASIO stream was present, so drops/underruns during those
  operations could not be verified retrospectively. The
  [rc.6 release workflow](https://github.com/kjh2623jh/SoundFork/actions/runs/40224232055)
  passed isolated install/upgrade/uninstall tests using synthetic backend
  registration, real ClamAV scanning and publication. This does not replace
  checks of the final v1.0.0 files or testing with a physical FiiO device.
  Local explicitly versioned v1.0.0 Debug/Release builds each passed 17/17 CTest
  tests, including selection-policy and timeout coverage; all three compiled
  unattended rejection paths also passed. CFG/NX/ASLR/static-runtime checks
  passed. Security-tool tests had 30 passes and one real-ClamAV skip. Final
  full install/upgrade/uninstall and real ClamAV checks must run separately in
  the v1.0.0 release workflow. Audio processing code and the installed copy's
  startup/settings were not changed.
- 2026-10-26 diagnostic-log development build: added bounded asynchronous logs
  and Korean/English log-folder menus. Debug/Release CTest each passed 18/18,
  plus `/analyze /WX` and CFG/NX/ASLR/static-runtime checks. Coverage includes
  rotation, restart, congestion, recovery after file contention and hardlink
  rejection. Existing ASIO playback code, shared-memory protocol and OBS source
  algorithm were unchanged, as were the installed copy, running audio processes
  and startup settings. Real GUI folder opening, start/stop/reconnection log
  correlation, physical latency and long-duration trials remain manual checks.

- 2026-10-26 v1.0.1 preparation: includes diagnostic logs and the log-folder menu,
  separation of CodeQL compilation from execution tests, startup-test phase logs,
  bounded child-process waits/cleanup, and CI/release failure-log retention.
  Explicitly versioned v1.0.1 Debug/Release builds each passed 20/20 CTest cases;
  security-tool tests passed 32 with one real-ClamAV test skipped. All three compiled
  unattended setup rejection paths, CFG/NX/ASLR/static-runtime checks, and 1.0.1
  version resources in Control and the OBS plugin were verified.
  The ASIO playback path, shared-memory format and OBS audio processing are unchanged.
  Existing installations/startup settings were not replaced. Actual GitHub CodeQL,
  ClamAV scans of the final distribution files and the full install/update/uninstall
  lifecycle still need separate verification.

- 2026-10-29 1.1.0-dev format expansion: implemented raw planar Int16/24/32 and
  Float32 transport with consumer conversion. Debug/Release each passed 26/26 CTest
  cases, plus `/analyze /WX`, CFG/NX/ASLR/static-runtime and three compiled unattended
  setup rejection checks. Security-tool tests passed 32 with one real-ClamAV test skipped.
  Real libobs verified all four waveforms/stereo/timestamps/jitter and Int32/Float32
  pause recovery. The accelerated four-hour Int32 simulation (10,800,000 callbacks)
  had zero producer drops/consumer underflows, at most one queued block, and private
  bytes 561,152→561,152. Sampling every 4,096 callbacks gave average/max wall time
  0.12537/0.6 us. The separate 10,000-callback harness gave baseline/final means
  0.118982/0.128433 us and maxima 5.9/5.7 us; most calls in that harness encounter a
  full capture ring, so this does not compare the entire normal-copy cost or physical
  latency. None of these are physical FiiO latency or real four-hour broadcast results.
  Installed files/device settings/startup remain unchanged. Physical FiiO 48k/64,
  simultaneous multi-hour Discord/OBS and real alternate-format drivers remain manual gates.

- 2026-10-29 test-effectiveness cleanup: separated 10,000 normal-copy callbacks
  from 10,000 full-ring drops, checking PCM and publication/consumption/drop counts.
  Default CTest now includes 30 simulated seconds per format; Debug/Release each
  passed 27/27. Reusing one hub across format changes reduced that case from roughly
  9.4 to 2.9 seconds, retaining all original 26 cases. Four simulated hours per format
  and an additional original Int32-reader soak had zero drops/underflows, at most one
  queued block and no observed private-byte growth. Fake-ASIO 1/8192-frame boundaries
  were checked. `/analyze /WX`, CFG/NX/ASLR/static-runtime and 33 security-tool tests
  passed; one real-ClamAV case was skipped. Compile-only mode left the CTest log
  timestamp unchanged. Product ASIO/relay/OBS sources and installed files were not
  changed. These are not results from remote Actions, final-artifact antivirus scans,
  physical hardware or real-time multi-hour broadcasting.

- 2026-11-01 1.2.0-dev in-game relay: added the optional DLL loader, sharing-mode
  setting and DLL-export/disabled-lifecycle test. The OBS-enabled Release build and
  CTest passed 28/28. This is not an installed-game or remote Discord application-share result.
- 2026-11-03 1.2.0 real use: the user confirmed that DJMAX application-window sharing
  delivered game audio to a remote listener through the internal relay and a virtual
  audio device. This result applies to that PC, Discord version and device configuration;
  Discord does not publish it as a compatibility contract.
- 2026-11-03 1.2.0 release build: the explicitly versioned OBS-enabled Release build
  passed CTest 28/28. Final install/upgrade/uninstall and ClamAV scans of distribution
  files run in the tag-triggered release workflow.

- 2026-11-03 1.3.0-dev automated verification: OBS-enabled x64 Debug/Release each
  passed CTest 28/28; x86 Debug/Release each passed 8/8. Each configuration passed
  16 cross-bitness combinations (two directions, four formats, 64/256-frame buffers),
  checking fake-host DAC buffer identity and both x64 hub output payloads. Both
  architectures passed `/analyze /WX`; release files passed CFG/NX/ASLR/static-runtime
  checks. Combined CMake staging succeeded. Inno Setup is absent locally, so Setup.exe
  compilation and full installation were not run. These results do not verify remote
  GitHub CI, real x86 games/vendor drivers, Discord reception or physical latency.

- 2026-11-04 1.2.1 update notices: checks once asynchronously on the first visible
  Control opening and notifies only for a new version. The dialog opt-out and Settings
  menu persist per user. OBS-enabled Release CTest passed 29/29; two focused tests
  passed again after the final pending-notice adjustment. Changed Control/test targets
  passed `/analyze /WX`. Fake checks and private registry keys verify one-shot execution,
  silent failure and preferences; live requests and dialog clicks were not tested.

- 2026-11-05 1.3.0-dev Windows playback: Release CTest passed 30/30 (x64, including OBS)
  and 9/9 (x86). Final settings tests passed on both architectures; deployment policy
  tests passed again after wording changes. Both MSVC `/analyze /WX` builds and
  CFG/NX/ASLR/static-runtime checks passed. Cross-bitness tests passed in both directions
  for all four PCM formats at 64/256 frames. Registry-free two-second silent WASAPI
  probes passed on x64 and x86 at 48 kHz and 64-frame ASIO blocks. Reported output latency
  was 1186 frames: device/buffer metadata, **not measured physical latency**. Mock devices
  verify partial-period continuity, stereo, restart, device failure and slow-consumer
  isolation. No system registration or default-device change was performed. Inno Setup
  was unavailable locally; the new Windows-mode install/upgrade/removal smoke test
  remains for isolated release CI. Listening, games, Discord and long sessions remain
  manual tests. Local results do not establish remote CI success.

- 2026-11-05 low-latency shared-mode update: x64 Release CTest passed 30/30 and x86
  9/9; both `/analyze /WX` builds passed. Ten-second silent default-endpoint probes
  passed on both architectures. Negotiated period: 480 frames (10 ms), capacity:
  1056 frames, queue target: 960 frames. Reported ASIO output latency at a 64-frame
  block: 1024 frames (21.33 ms). These are settings/reported metadata, not measured
  physical latency or proof of glitch-free audible output. The selected endpoint's
  minimum period limits this result. Inno Setup 6.7.3 was subsequently found in the
  repository's local tools and used to compile local installers; installation itself
  was not run. Physical latency, real listening and long-duration tests remain manual.

- Native mix-format adaptation (2026-11-05): Release CTest passed 30/30 x64 and
  9/9 x86; changed targets passed `/analyze /WX` on both architectures. Converter
  tests cover 32/44.1/48/96/192/384 kHz, chunk continuity, stereo, reset, DC and a
  downsampling alias-rejection case. A two-second silent FiiO probe succeeded with
  its existing 192 kHz Windows mix and 48 kHz ASIO input. Low-latency initialization
  succeeded; negotiated period was 1920 device frames (10 ms), queue target 3840
  device frames and converter allowance 32 source frames. Reported ASIO output
  latency was 1056 source frames (22 ms), not a physical measurement. Actual
  listening, longer sessions and live format-change recovery remain unverified.

- Windows stream recovery (2026-11-05): Release CTest passed x64 30/30 and x86 9/9.
  Final recovery tests and changed-target `/analyze /WX` builds passed on both.
  Injected-error silent tests reopened the real FiiO WASAPI stream once on each
  architecture at the observed 48 kHz mix. No physical unplug or Windows format
  change was performed. Real notification delivery, game responsiveness, audible
  recovery and long-session stability remain manual verification items.

- Extended PCM capture (2026-11-05): x64 Release CTest passed 33/33 and x86 9/9,
  including new Float64, Float64MSB and valid-bit MSB libobs integration. All 18
  types passed registration-free fake-host raw-copy tests; 72 cross-bitness
  combinations passed (18 types, two directions, 64/256 frames). Both full MSVC
  `/analyze /WX` builds passed. Float64 is bounded to 4096 frames to preserve the
  existing mapping/slot allocation. Boundary, NaN/Inf, unaligned/endian, padding,
  saturation and full-slot wrap tests are covered. These results do not verify
  new formats on actual vendor hardware or establish measured physical latency.

- 2026-11-10 1.2.2 update selection: automatic and manual checks now accept only stable releases.
  Self-tests cover prerelease/invalid-tag rejection and version comparisons. OBS-enabled Release
  CTest passed 29/29, as did `/analyze /WX`, CFG/NX/ASLR/static-runtime checks and a live API request.
  Local installer compilation and self-test passed; installation/removal and remote release CI were not run.

</details>

### Additional hardware and real-use checks

Control update verification (2026-11-15): OBS-enabled x64 Release CTest passed 41/41;
the final updater/control rerun passed 5/5 and the new updater Debug tests passed 2/2.
Changed control/test targets passed `/analyze /WX`; release binaries retained CFG,
NX, ASLR and a static CRT. A verified real PE was image-mapped without executing it.
Real GitHub CDN transfer, SmartScreen/UAC, completed installation and setting
preservation were not exercised in this work.

Automated results and individual user reports do not establish complete coverage of:

- Other vendors, x86 games, additional PCM types and non-48 kHz hardware.
- A multi-hour ASIO/Discord/OBS soak of the latest fixes with callback, queue, drop and memory metrics.
- Physical virtual-device removal/reconnection and game/consumer restart recovery.
- Game/microphone/video sync at the Discord receiver and in OBS recordings/streams.
- Physical-loopback latency relative to direct ASIO and actual Windows-output latency.
- Final-release installation, upgrade, removal, sign-in, UAC approval/cancellation and symlink/junction rejection.

## Security coverage and trust boundaries

Shared-memory sizes, offsets and format are validated; callbacks use internally
cached sizes, and buffer pages are touched before streaming. This defends against
corrupt headers, not malicious processes with the same user privileges.

CodeQL analyzes C/C++ and Dependabot checks Actions dependency updates. Releases
containing the security workflow scan final Setup, ZIP and extracted files with
ClamAV and block publication on detection or scan failure. Existing published
releases are not automatically rescanned or replaced. See
[security operations](DEVELOPMENT.en.md#security-check-operations) for implementation and maintenance.

README badges report workflow execution, not a file safety certification or zero
vulnerabilities. One antivirus engine cannot guarantee malware absence; scanning
does not replace signing, SmartScreen reputation or hardware tests. Consult the
individual release's Actions history to establish which checks actually ran.

## References

- [Discord screen sharing](https://support.discord.com/hc/en-us/articles/360040816151-Go-Live-and-Screen-Share)
- [Windows process-loopback example](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)
- [Windows stream/window association API](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudioviewmanagerservice)
- [License](../LICENSE) · [Third-party notices](../THIRD_PARTY_NOTICES.en.md)
