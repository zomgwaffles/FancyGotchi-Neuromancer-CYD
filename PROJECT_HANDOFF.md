# GRID RUNNER / SENSE/NET — authoritative project handoff

**Updated: 2026-12-02. Branch: `dev/v0.28`.** Repository: `zomgwaffles/FancyGotchi-Neuromancer-CYD`.
Read this section and the authoritative roadmap in [DEVELOPMENT_QUEUE.md](DEVELOPMENT_QUEUE.md) before changing code. Historical notes remain below for traceability; they are NOT current deployment instructions. Do not restart completed milestones merely because an older entry says pending.

## 1. Resume point and source of truth

- Last accepted hardware firmware: P5.1C, code through `2f370c2`, deployment checkpoint `d8fc03d`; acceptance docs `ff95276`. User supplied working CYD diagnostics and repeated successful bridge batches on December 2. Exact local HEAD and flashed binary hash have not been independently read.
- Current development: P5.2A scheduler foundation at `2bf4b43` (model), `b61aa7c` (fixture), docs `e7df150`. Model exists but is not wired into deployed firmware. Host fixture executed and PASS 2026-12-02 (extended with three-worker profile/transition/loss/rejoin cases). P5.2B protocol v2 designed with pure model and host fixture PASS: [nodes/PROTOCOL_V2.md](nodes/PROTOCOL_V2.md), `include/grid_protocol_v2.h`, `include/grid_lease.h`, `tools/grid_lease_test.cpp`; no firmware uses it. P5.2C per-worker survey store model + host fixture PASS: `include/grid_survey_store.h`, `tools/grid_survey_test.cpp`; no firmware uses it. P5.2D CYD profile selection/window model + host fixture PASS: `include/grid_profile.h`, `tools/grid_profile_test.cpp`; no firmware uses it. Next action is P5.2E multi-worker ingestion model. No board needs reflashing for docs or model-only work.
- Accepted scope: **one CYD host + one manager/bridge + three XIAO collectors** (five boards total). Six-worker planner capacity is only an implementation/test ceiling, NOT the project inventory or a requirement to expand hardware.
- Use a single normalized RF engine and distinct acquisition, logical windows, counting and recording layers. Preserve working P5.1C and accepted UI. Keep all new work incremental and testable.

## 2. Actual hardware and deployed software

| Device | Quantity | Firmware / responsibility |
|---|---:|---|
| AITRIP ESP32-2432S028R CYD, ILI9341_2, 320x240 landscape, original ESP32 without PSRAM | 1 | PlatformIO `cyd_ili9341`; UI, local 2.4 GHz, GPS, SD, RF union, coordinator client |
| Waveshare ESP32-C5 WiFi6 Kit N32R8-U | 1 | `nodes/grid_bridge/grid_bridge.ino`; communications-only manager, signed job leases, survey receive/cache and host delivery |
| Seeed XIAO ESP32-C5 | 3 | Identical `nodes/grid_node/grid_node.ino`; passive 2.4 GHz, 5 GHz or BLE job assigned by manager |
| GPS and microSD | host peripherals | GPS UART RX GPIO35, 9600 baud; SD FAT32 CS5, shared storage bus coordination |

CYD <-> bridge via BLE; bridge <-> collectors via authenticated BLE job/survey exchanges. No direct CYD-to-each-node requirement, no GPS/SD on collectors, no manager-as-fourth-collector assumption. Current v1 registry holds one owner per role, lease 15 s, bridge hold 25 s, latest survey per role. All external boards restored and tested December 1. CYD updated through P5.1C December 2. Do not use obsolete sketches `nodes/node_manager`, `nodes/node_collector`, `nodes/node_ble_collector`, or `nodes/dual_core_c5`. Their history is not a deployment recipe.

## 3. Accepted UI and behavior to preserve

- GRID RUNNER: cyan monochrome Case with goggles down, genuine left/right faces, grit at run start, cigarette continuity (absent asleep), breathing/smoke/mood animation; accepted V0.26 mood tests. Cyan frames, magenta dividers, green values, operator // deck identity and GPS/array status. UPLINK // ONLINE portrait heading; GRID // RUNNER boot. Preserve RUN/END RUN/HOLD, current touch and popup controls.
- Main HUD: eight data pages RUN DATA, OVERALL, HANDSHAKES, SAT LINK, SCANNER, STORAGE, SPECTRAL, ARRAY CONTROL; RADIO/SYSTEM/DECK config. Gear/arrows, automatic array connection, editable channel grid and scan modes BREACH 750, DAEMON 500, NOMINAL 250, SURGE 150, OVERCLOCK 100 ms. No resurrected AP INTEL HUD page or duplicate launcher tiles.
- Header hold switches GRID RUNNER <-> SENSE/NET; stop active run first. Four launcher programs only: BLACK ICE // OVERWATCH, RF INTEL, NET INTEL, GHOST SIGNAL. Keep current grouped tabs, close/back/freeze behavior where implemented, contextual Dixie portrait and dialogue footer across relevant screens. Use original ROM-inspired dialogue and configured operator name, not Case as the operator's name.
- GHOST SIGNAL P4C.5B2: LIVE/WATCHLIST/EVENTS; explicit enrollment of owned/authorized stable identities, remove enrollment, 16-entry owned list with safe SD temp/backup, temporary events. No persistent catalog of unrelated devices. Do not remove classification or existing enroll/remove behavior.
- Preserve character incursions, ICEBREAKER, GPS loss/recovery, existing alerts, DATA VAULT and web tools, blue GPIO17 and green GPIO16 LED behaviors. Red GPIO4 hardware unconfirmed. Existing save/discard is for current CSV; no lifetime reset. Do not change these while implementing scheduler. Live-run validation remains distinct from prior UI acceptance.

## 4. Current data path and validated behavior

| Code | Current responsibility / caveat |
|---|---|
| `src/fg_core.cpp` | Local passive acquisition/cache; packet/frame/station/dwell metrics local only |
| `src/fg_dualcore.cpp`, `include/fg_array_records.h` | Authenticated host status and complete record caches, currently indexed by role 1/2/3; older compatibility survey APIs empty |
| `src/fg_rfintel.cpp`, `include/fg_rfintel_model.h` | Shared live Wi-Fi exact BSSID union, strongest sample/list, 30 s freshness, source availability/partial flags; BLE metadata only, not full BLE union |
| `src/main.cpp`, web | HUD AP count, strongest AP and live AP inventory consume shared model; other screens still need migration |
| `src/fg_apdb.cpp` | Existing SD inventory/dedup; currently writes even outside runs (known bug) |
| `src/fg_runintel.cpp` | Session registry, owned BLE accounting; remote consumption currently gated by GPS logging, needs correction |
| `src/fg_wardrive.cpp` | GPS-local CSV path; no remote CSV yet |
| `include/grid_scheduler.h` | P5.2A pure capability-aware planner; not production-integrated |
| `include/grid_protocol_v2.h`, `include/grid_lease.h` | P5.2B v2 wire format and lease/generation model; not production-integrated |
| `include/grid_survey_store.h` | P5.2C bridge per-worker done/staging survey store, host fill and record pages; not production-integrated |
| `include/grid_profile.h` | P5.2D CYD desired-profile selector, poll timing and epoch-bound observation window; not production-integrated |

P5.1C bench evidence: CYD 22 + 2G 4 + 5G 5 = raw 31, duplicate 4, unique/HUD 27, LIVE; BLE 3 fresh. Internal free 51,748 B, largest 36,852 B. Subsequent operator log showed repeated complete three-role batches with internal heap around 43 KB, SD operation 52,012 -> 21,916 -> 12,608 -> 52,012 B with transfer_busy=0. Earlier ~4 KB transfer dip absent in submitted samples. P5.1 accepted at tested small survey volumes; not a guarantee of continuous freshness or full capacity. Detailed prior evidence below.

Transport: 10–12 s poll interval, up to three changed complete roles per authenticated connection, missing then oldest cache priority, rotating ties, 4 s per-role/5 s batch application budget (bridge 6 s auth). One staging allocation at a time, atomic validated replacement, retain previous on failure. Cache retention 60 s; live model 30 s. Background SD writes/listing defer during host transfer. Never weaken memory guards to force a transfer. Empty fresh survey is valid, not unavailable. Stale/unassigned/truncated records must be represented explicitly.

## 5. Accepted target architecture and policy

- GRID RUN and SENSE/NET share physical acquisition. CYD requests a profile, bridge schedules eligible collectors; no user power-cycle or reflash just to change mode. Scheduler may allocate multiple nodes to one role and later split non-overlapping channels where supported; role is not permanent physical identity. Actual three-worker examples (not fixed policy): idle/GRID RUN with BLE = 1/1/1; GRID RUN BLE off or RF/NET = 1/2/0 (surplus collector to 5 GHz, decided 2026-12-02); GHOST SIGNAL = 0/0/3. CYD local 2.4 GHz remains a separate source. Bridge remains communications-only. Planner defaults are provisional until hardware/profile tests.
- Versioned authenticated profile and capability negotiation, per-worker survey ownership, assignment generation and lease fencing are required before enabling multi-owner roles. Existing three-role v1 status and cache cannot represent this safely. Old survey/job messages must not survive reassignment as new observations. Bound inventory, paging, staging and heap; avoid rebuilding per-screen buffers.
- GRID RUN: exact deduplicated session TOTAL, NEW committed inventory additions, CAP and BLE with clear semantics. Persist eligible in-run inventory; coordinate-dependent CSV pauses immediately when GPS invalid, never use stale/fabricated coordinates. Non-location counts continue through GPS loss. Existing start GPS requirement stays until explicitly changed. Remote CSV requires actual observation timing and valid GPS association, not survey completion timestamp alone. Keep existing SD data and CSV save/discard semantics.
- SENSE/NET: fresh logical window on RF/NET/GHOST tool opening, ACQUIRING until relevant new observation then LIVE/partial/stale as appropriate. Subpages keep same window; FREEZE holds coherent sample; CLOSE releases view and requested profile as appropriate, not the whole array. BLACK ICE ongoing monitoring; RECON explicit start/stop if reachable. GPS not required. Temporary by default, optional explicit recording/export only with defined retention and authorization. No silent lifetime AP growth or later wardrive backfill from idle/tool observations.
- All statistics from shared normalized data or explicitly labeled local-only measurements. Wi-Fi BSSID and BLE address+type dedup, source/freshness/truncation preserved. No synthetic counts. Avoid treating AP survey counts as packet metrics.
- PURE-WARDRIVER reference was supplied for comparison only; no imported implementation or roadmap replacement.

## 6. Outstanding issues and exact next action

- P5.2A fixture: executed PASS (see log entry below). Re-run after any `grid_scheduler.h` change: `g++ -std=c++11 -Wall -Wextra -Werror tools/grid_scheduler_test.cpp -o <scratch>/grid_scheduler_test.exe`, then run it; asserts are live (no `-DNDEBUG`). Do not report PASS without execution.
- Decided 2026-12-02 (operator): during GRID RUN, Wi-Fi coverage takes priority over BLE. If collectors are short, a Wi-Fi-capable BLE worker moves to the missing Wi-Fi band and BLE is reported unmet; BLE-only hardware stays on BLE. Implemented in the model as `Demand::primary` (GRID RUN = 2G|5G); IDLE, RF/NET and GHOST unchanged.
- Decided 2026-12-02 (operator): Wi-Fi-only profiles (GRID RUN BLE-off, RF INTEL, NET INTEL) put a surplus collector on 5 GHz, giving 1/2/0 with three collectors, because the CYD already scans 2.4 GHz locally and 5 GHz has more channels. Implemented as Wi-Fi weights 5 (2.4) / 6 (5 GHz); six-worker surplus still splits 3/3. A running 2/1/0 layout converges to 1/2/0 in one move.
- P5.2B: v2 wire format, generation/epoch fencing, ack/settled, boot guard, 45 s stale-controller IDLE fallback, worker expiry/replan and v1 isolation defined in [nodes/PROTOCOL_V2.md](nodes/PROTOCOL_V2.md). Fixture `tools/grid_lease_test.cpp` PASS; re-run with the same g++ command as the scheduler fixture. Host model only.
- P5.2C: per-worker survey store model done (see log entry). Fixture `tools/grid_survey_test.cpp` PASS; re-run with the same g++ command. Recommended bridge store `BridgeStore` = 60,456 B static; confirm bridge heap on hardware in P5.2F.
- P5.2D: CYD selector/poller/window model done (see log entry). Fixture `tools/grid_profile_test.cpp` PASS; re-run with the same g++ command. No GRID RUN BLE setting exists on the CYD yet (model input; pass on).
- Next action: P5.2E multi-worker ingestion: extend the CYD live model (`include/fg_rfintel_model.h`) from fixed role slots to bounded per-worker v2 snapshots admitted by `GridProfile::Window::accepts`, exact BSSID and BLE address+type union, source/generation/age/truncation preserved, profile-disabled vs missing roles distinguished; pure model + host fixture first. Still no sketch changes until the P5.2F coordinated migration plan.
- P5.2B/C/D/E/F detailed gates in DEVELOPMENT_QUEUE. No piecemeal incompatible deployment; prepare versioned coordinated migration and recovery instructions before touching external boards. Do not inadvertently flash legacy nodes.
- P5.3 known persistence bug: lifetime Wi-Fi grew outside GRID RUN; local AP queue and remote snapshots currently persisted unconditionally. Do not erase existing data. Remote session GPS gating differs from intended policy; correct centrally with run/window identity and no backlog leakage.
- Residual P5.1 risks: intermittent host poll failures and lease loss with recovery, occasional cache age >30 s, high-density/paging throughput untested, local packet drops (not APDB persistence drops), active-run storage latency and explicit/manual SD operation overlap unverified. Preserve guard diagnostics.
- Remaining screen migration, channel distribution, BLE union, exact run/record lifecycle, active-run GPS/SD and field validation tracked in queue. Do not claim complete project or all-screen parity.

## 7. Development and deployment workflow

Windows checkout: `$env:USERPROFILE\Documents\GitHub\FancyGotchi-Neuromancer-CYD`. CYD current COM37 (verify before upload; historical COM38 obsolete). PlatformIO full path, environment cyd_ili9341, ESP32 Arduino, NimBLE-Arduino 2.6.0. External boards Arduino ESP32 core 3.3.12, NimBLE-Arduino 2.6.0, manager ESP32C5 Dev Module, node XIAO ESP32C5, USB CDC on boot, serial 115200. Preserve existing ignored matching local key files; never publish/regenerate keys or erase SD/NVS as ordinary deployment.

Before editing run `git status --short`, `git branch --show-current`, `git log -5 --oneline`; compare with remote. Local historical sketch edits and generated/untracked files were reported previously; inspect current status, leave unrelated changes untouched. No blanket git add, stash, reset, clean or branch rollback. Keep code commits scoped and update both handoff and queue each milestone. User prefers compact progress and build+upload only on successful build.

Close monitor before upload. For a CYD firmware milestone only:
```powershell
Set-Location "$env:USERPROFILE\Documents\GitHub\FancyGotchi-Neuromancer-CYD"
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe"
git pull --ff-only origin dev/v0.28
if ($LASTEXITCODE -eq 0) {
    & $pio run
    if ($LASTEXITCODE -eq 0) {
        & $pio run -t upload --upload-port COM37
    }
}
```
Run from verified dev/v0.28 checkout; stop on conflicts or build errors. In debugger shell, open independent interactive monitor:
```powershell
Start-Process powershell.exe -ArgumentList '-NoExit', '-Command', '& "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe" device monitor --port COM37 --baud 115200'
```
Serial diagnostics: `rf stats` (old `c5 survey` alias), `test help`, ARRAY HOST, ARRAY RECORD BEGIN/COMPLETE/BATCH, ARRAY APDB HEAP, CORE, GPS TEST. Check raw = unique + duplicates, HUD = unique, source freshness, full/empty/partial status, actual memory/queue behavior. Report build/upload and real hardware acceptance separately. Docs-only change requires no upload.

## Historical milestone log — superseded by sections above

## P5.2D CYD profile selection and observation window model — 2026-12-02
- Reviewed CYD state: `toolPage` with `windowPage()` grouping in `src/main.cpp` (0 GRID RUNNER, 2 launcher, 3/5/11 RF INTEL incl. RECON, 9/8/13 NET INTEL, 15/4 BLACK ICE // OVERWATCH incl. ICE WATCH, 16 GHOST SIGNAL, 10 DATA VAULT). No GRID RUN BLE on/off setting exists on the CYD yet; the model takes it as an input (integration passes on).
- Added `include/grid_profile.h` (`GridProfile`, pure): `select()` maps run/program to the desired profile (active run -> GRID RUN; RF/NET/GHOST groups -> their profiles; launcher, BLACK ICE, DATA VAULT and other pages -> IDLE; gridBle normalized outside GRID RUN); subpages never change it. `Poller`: poll 500 ms after a selection change, never < 2 s after the previous poll, a change never postpones an earlier poll, otherwise 10 s + 0..2 s jitter. `Window`: opened on every selection change; Switching until the bridge reports the requested profile (and GRID RUN BLE flag) effective outside guard; then binds to that session + epoch and accepts a worker survey only if complete, of a required role, scanned in that epoch, and received after the window opened (receipt bound = request write time - ageMs, never later than the truth). States Offline (no reply > 30 s; link state survives reopening), Switching, Acquiring, Partial (some roles, unmet or truncated), Live (all required roles fresh <= 30 s, none truncated/unmet), Stale; rebinding after stale-controller fallback or bridge reboot restarts acquisition. `Controller` ties them together and fills the v2 HostRequest profile/flags.
- Limitation: a scan that started shortly before the window opened but reached the bridge after it is accepted when the epoch did not change (tool closed and reopened between two polls). WorkerSlot carries no scan start time.
- `tools/grid_profile_test.cpp`: selector over all 18 tool pages with main.cpp's windowPage(), run precedence, BLE flag, required roles; subpage navigation keeps the window; poller timing incl. millis() wrap; end to end over the real P5.2B Bridge + P5.2C BridgeStore (guard -> idle -> open RF INTEL: Switching, Acquiring with old 2G survey rejected, 1/2/0 ack/settled, Partial, Live, subpages keep epoch, exact 30 s freshness boundary, Stale; close/reopen between polls rejects pre-reopen survey; 45 s stale-controller fallback -> Offline -> rebind Acquiring; close tool -> Switching -> idle); synthetic edges (GRID RUN BLE mismatch, conservative receipt bound, two 5 GHz collectors newest wins, unmet, truncated, wrong epoch/incomplete/unneeded role, bridge reboot same epoch number, guard, Offline boundary). PASS with g++ 16.2.0 (C++11 -O0/-O2, gnu++17 -O2, -Wall -Wextra -Werror); scheduler, lease and survey fixtures still PASS.
- Mutation check: 29 single faults, 27 caught. Two survivors are equivalent under validated replies and current minima: the complete-slot check (incomplete slots must carry epoch 0) and the unmet check for Live (an unmet role has no worker, so it is never fresh). Kept as defense in depth.
- Host model only. No firmware, sketch, key or flash change; production remains v1.

## P5.2C per-worker survey store model — 2026-12-02
- Reviewed v1 bridge storage: `surveys[3]` indexed by role, one 6656 B buffer each; a new upload at offset 0 resets `complete`, so the host loses that role's last snapshot for the whole upload, and two collectors on one role would overwrite each other. Nodes send <=4 pages per connection and resume after the next job renewal, so a 128-record survey spans ~11 connections interleaved with other collectors: staging must persist per worker.
- Added `include/grid_survey_store.h` (`GridSurvey::Store<Workers,Buffers>`, pure, fixed pool, no heap): per-worker `done` (host-readable) + `staging`, keyed worker + generation + survey id; atomic publish by buffer-ownership swap (no copy); exact-offset append, duplicate/gap pages ack the bridge's next offset, unknown survey mid-stream -> Restart (next=0), header change (role/total/filtered/scanMs/truncated/epoch) -> Rejected, re-sent final page -> Duplicate without resetting age; empty survey publishes as complete with 0 records. `sync()` releases data for removed/reassigned generations, guard and >RETAIN_MS; `fill()` attaches done snapshots to v2 `WorkerSlot`s only for the current generation+role within retention; `page()` serves v2 record pages only for the worker's current generation and exact survey. Pool < 2*Workers evicts the least recently active other staging (never a done snapshot); evicted worker gets Restart. Stats counters for published/restarts/rejected/evicted/dropped/full.
- Measured (host sizeof): buffer 6656 B; `Store<3,6>` 40,224 B; recommended `BridgeStore` = `Store<6,9>` 60,456 B (one slot per registry worker; three collectors never evict); `Store<6,12>` 80,424 B; v1 ~20,088 B. Bridge free-heap check on hardware pending P5.2F (board name N32R8 suggests PSRAM is available; unverified in firmware).
- `tools/grid_survey_test.cpp` drives the real P5.2B `Bridge` and every v2 validator (uploadValid, ackValid, hostReplyValid, recordRequestValid, recordReplyValid): three full 128-record surveys interleaved 4 pages/connection (11 rounds, byte-exact read-back), truncated flag, done readable while next stages, superseded survey refused, empty survey; duplicate/gap/restart/header-change/re-send/out-of-bounds; reassignment during upload (BLE->5G: done + staging released, old generation fenced), two collectors on 5 GHz without overwrite, epoch-only change keeps snapshots with older epoch, worker loss; same-role rejoin with new generation (fenced before and after sync); retention across `millis()` wrap, stale staging, bridge reboot; constrained pool eviction, Full with fewer slots than workers. PASS with g++ 16.2.0 (C++11 -O0/-O2, gnu++17 -O2, -Wall -Wextra -Werror); scheduler and lease fixtures still PASS.
- Mutation check: 21 single faults, 19 caught. Two survivors are equivalent with the current registry: sync's guard clause (guard entries are all Standby, stored data never is) and `fill()`'s role match (role changes always advance generation). Kept as defense in depth.
- Host model only. No firmware, sketch, key or flash change; production remains v1.

## P5.2A 5 GHz surplus weighting — 2026-12-02
- Re-ran fixtures at `04a5532` (g++ 16.2.0, C++11 -O0/-O2, gnu++17 -O2, -Wall -Wextra -Werror): PASS. Probe showed Wi-Fi-only profiles resolving to 2/1/0 only through an equal-weight tie, not policy.
- Operator approved 1/2/0. `include/grid_scheduler.h` `demand()`: GRID RUN weights {5,6,BLE 3} (was {2,2,1}), RF/NET INTEL {5,6,0} (was {1,1,0}); minima, primary rule, Idle and GHOST unchanged. Integer marginal utility stays exact (60 divisible by 1..6).
- `tools/grid_scheduler_test.cpp` now requires 1/2/0 for three workers, BLE worker moves to 5 GHz from 1/1/1, a 2/1/0 layout converges with one move then holds, six-worker NET INTEL stays 3/3/0. `tools/grid_lease_test.cpp` RF INTEL / BLE-off transitions tightened to 1/2/0. Both fixtures PASS on all three flag sets; restoring the old weights makes the scheduler fixture fail (line 37).
- Host model only. No firmware, sketch or flash change.

## P5.2B protocol v2 design and lease model — 2026-12-02
- Reviewed deployed v1: job request has no capabilities/profile/state; registry, bridge surveys and host reply are fixed one-per-role; uploads fenced only per connection; no CYD profile request. Confirmed bridge/node protocol header copies identical and CYD host headers identical to bridge copies.
- Added `include/grid_protocol_v2.h`: new magics, version 2, new characteristic UUIDs 7a3c2a11–18, advert kind 21; structural validators (MAC verified separately by caller, same key and scheme). Added `include/grid_lease.h`: bridge registry over the P5.2A scheduler with per-worker generation, profile epoch, ack/settled, 25 s boot guard, 15 s lease expiry with replan, 45 s stale-controller IDLE fallback, 6-worker Full, Incompatible capabilities; node lease tracker; single-use challenge. Design in `nodes/PROTOCOL_V2.md`.
- `tools/grid_lease_test.cpp` PASS with g++ 16.2.0 (C++11 -O0/-O2, gnu++17 -O2, -Wall -Wextra -Werror); scheduler fixture still PASS. 16 deliberate mutations of the model/validators all caught (capacity-limit removal manifests as out-of-bounds hang).
- Host model only. No firmware, sketch, key or flash change; production remains v1. v1 and v2 boards are deliberately mutually invisible; migrate all five boards together in P5.2F.

## P5.2A host fixture validation — 2026-12-02
- Checkout verified dev/v0.28 = origin at `18765ae` before work. Toolchain: WinLibs MinGW-w64 g++ 16.2.0 (UCRT). `tools/grid_scheduler_test.cpp` compiled warning-free under `-std=c++11 -O0`, `-std=c++11 -O2` and `-std=gnu++17 -O2` with `-Wall -Wextra -Werror`; all runs printed `grid_scheduler: PASS`, exit 0.
- Fixture extended for the actual three-collector inventory: IDLE/GRID RUN 1/1/1; GRID RUN BLE-off, RF INTEL and NET INTEL 1/2/0 or 2/1/0; GHOST 0/0/3; transitions from running 1/1/1 move only the BLE worker; GHOST -> GRID RUN retains exactly one worker; BLE or Wi-Fi collector loss keeps survivors and flags the single unmet role; rejoin restores 1/1/1 without churn; replanning a settled set is a fixed point. `include/grid_scheduler.h` unchanged.
- Host model test only: no firmware build, no upload, no hardware evidence. No integration into production firmware. Committed `7649045`.
- Follow-up: operator decided GRID RUN Wi-Fi coverage outranks BLE. `include/grid_scheduler.h` gains `Demand::primary` (scored ahead of total coverage, validated against role mask). Fixture: Wi-Fi loss now moves the BLE worker to the missing band; BLE-only survivor stays BLE; single survivor goes Wi-Fi; BLE rejoin restores 1/1/1; IDLE stays balanced; invalid primary mask rejected. Re-run PASS on the same three flag sets. No firmware references the header yet.

## P5.2A capability-aware scheduler foundation — 2026-12-02
- Added include/grid_scheduler.h and tools/grid_scheduler_test.cpp. Pure bounded planning model, up to six eligible workers, explicit capability masks, multiple workers per role, no dynamic allocation. Exhaustive 4^6 maximum combinations; prioritizes requested minimum coverage, eligible worker utilization, weighted diminishing-return balance, then assignment retention. Stable ID-based tie break; duplicate/invalid identities rejected; unmet minima explicitly reported.
- Initial proposed defaults: IDLE balanced 2G/5G/BLE monitoring; GRID RUN 2G/5G plus optional BLE (default on), Wi-Fi weighted for surplus capacity; RF INTEL and NET INTEL balanced Wi-Fi; GHOST SIGNAL all BLE-capable workers, other workers standby. These are policy defaults, not hardware requirements; channel partitioning and per-worker dwell/cadence remain future work.
- Reviewed deployed job_registry.h, job_protocol.h, bridge and node sketches. Current signed v1 job request has no capabilities or profile, registry has exactly one owner per role, bridge stores one survey per role, and host reply has three fixed slots. Cannot safely enable multiple owners by changing registry alone: would overwrite surveys and break host identity validation.
- Model fixtures cover three/six workers, BLE focus, Wi-Fi focus, optional BLE, constrained capabilities, loss/coverage deficit, stable assignment and deterministic discovery-order handling, invalid/duplicate input. Host fixture compile/run pending unless separately recorded. No integration into production firmware yet; no flash required.
- Next P5.2B: design authenticated versioned profile/capability negotiation, assignment generation and lease fencing, per-worker survey identity and bounded paged host inventory; preserve last-known baseline until coordinated bridge/node/CYD migration. Explicitly reject incompatible messages; do not claim v1 supports multiple owners. Profile transitions and expiry/rejoin tests required before activation. P5.3 recording correction remains pending.

## P5.1C hardware acceptance — 2026-12-02
- Operator rf stats: CYD 22 + external 2G 4 + external 5G 5 = raw 31, duplicates 4, unique/HUD 27, LIVE; BLE 3 fresh. Internal free 51748, largest 36852, GPS fix YES.
- Subsequent 778-line operator log: 48 completed batches, 35 three-role batches; all 129 attempted role pulls completed, zero incomplete/low-heap deferrals; batch 399–1454 ms, median 1052 ms. Observed post-role internal free 43312–43920. 51 APDB heap measurements all transfer_busy=0; before 50352–52012, mounted 21480–22072, files_open 12176–12764, released 51588–52176. First sample 52012 -> 21916 -> 12608 -> 52012 strongly supports SD contention explanation; previous ~4 KB transfer dip not observed. No APDB I/O errors or persistence queue drops reported.
- Residual: 9 host poll failures with recovery; 11 pre-pull cache ages >30000 ms; temporary unassigned 5G role recovered with MISSING priority. Sustained freshness is not guaranteed. Local packet drops 695 reported; distinct from APDB queue drops. Lifetime Wi-Fi 7079 -> 7081; existing recording policy issue remains P5.3.
- Accept P5.1/P5.1A/B/C functional hardware milestone at tested survey sizes; next P5.2 dynamic collector scheduling design/implementation. High-density surveys, active-run storage latency, user-triggered SD coordination and reconnect/lease resilience remain validation items. No firmware change in this acceptance commit.

## P5.1C transport / storage coordination — 2026-12-02
- P5.1B operator test: multi-role retrieval verified, repeated role 2/3 completions in ~200–255 ms each, batches ~865 ms. Internal heap repeatedly dropped from 43856 to ~4440 during transfer, then recovered to 52096 (largest 36852); role 1 deferred, later succeeded. No persistent leak established. APDB processes remote Wi-Fi records immediately after cache publication and mounts SD on the main loop while worker may still be active; overlap is a plausible cause, not yet measured.
- CYD now defers background PCAP, APDB, run registry, file listing and periodic CSV writes while host transferBusy is true; GPS checks, live scan ingestion, UI and run bookkeeping continue. Existing freshness, authentication, memory guards and batch timing unchanged. Missing cached roles first, then oldest cached role, rotating ties; changed roles attempted once per connection. Added per-role BEGIN memory/priority diagnostics and ARRAY APDB HEAP before/mounted/files_open/released measurements. Explicit user-triggered SD actions and other allocation paths are not fully serialized by this change; follow-up if needed.
- Operator observed lifetime Wi-Fi growth 7069 -> 7076 outside GRID RUN; existing persistence bug remains assigned to P5.3; no retention policy change or data deletion in this patch. Periodic CSV timing may shift while transfer is busy; test active run for queue drops, logging latency and GPS behavior. No remote coordinate association added.
- Deploy CYD only on COM37 after successful build. Check repeated BATCH completions, rf stats all fresh, heap before/after roles and APDB mount/release; no sustained starvation or 4 KB dips; verify UI and storage during run. Compile/runtime validation pending. Bridge/node firmware and protocol unchanged.
 
## P5.1B bounded batch refresh — 2026-12-01
- P5.1A hardware passed: operator logs show CYD 18 + array 5G 3 = unique 21 = HUD 21; later CYD 14 + array 2G 2 = raw 16, duplicates 2, unique 14 = HUD 14. BLE cache 3; heap free 55056, internal 51964, largest 36852. Rotating stale sources observed (5G age 47750 ms, earlier 2G unavailable). Basic live Wi-Fi union and overlap verified; simultaneous source freshness not yet verified.
- CYD transport now attempts up to three changed complete role snapshots on one authenticated connection, sequential staging only, round-robin across polls (not strict oldest-first). Existing per-role 4 s budget, shared 5 s application budget after reply, bridge authentication expires at 6 s; blocking BLE operations can exceed the application budget. Keep prior valid snapshot on incomplete transfer, retain all authentication/identity and memory checks. Poll interval changed from 15–17 s to 10–12 s, host status age anchored at reply receipt. New BATCH attempted/completed/elapsed and detailed low-heap diagnostics.
- Compile and upload CYD only (COM37 currently); no bridge/node protocol or firmware changes. Verify repeated BATCH completions, all three sources fresh simultaneously via rf stats, raw=unique+duplicates, HUD=unique, heap and responsiveness. High-density performance, scan/upload contention, dynamic job profiles, recording and other screen migrations remain pending. No claim of guaranteed freshness.

## P5.1A hardware evidence and diagnostics — 2026-12-01
- Operator compiled and flashed CYD on COM37 at P5.1 checkpoint 6659869. Verified authenticated bridge; boot guard cleared, all three roles assigned, 2G and 5G surveys reported. Operator observed channel 132 in LIVE APs (external 5 GHz import confirmed) and devices in GHOST SIGNAL.
- One transient record-transfer low-heap deferral; displayed free heap 41120 then 48044 bytes, operator reported no further deferrals. No threshold changes or memory optimization; sustained high-density operation still untested.
- Added read-only serial command `rf stats` (also replaces obsolete `c5 survey` diagnostic): same published live Wi-Fi sample as HUD, per-source imported cache counts and eligibility, raw/unique/duplicate counts, strongest channel/RSSI, HUD AP count, existing run/lifetime counters and total/internal/largest free heap. BLE row describes the current single-slot cache only; no new BLE aggregation. No identifiers printed or records written.
- P5.1 basic hardware import passed by operator report; exact overlap and cross-screen count verification pending. P5.1A diagnostic build/upload and runtime check pending. Next: validate raw = unique + duplicates, HUD = unique, source freshness, heap; then dynamic scheduler design. No external board reflash.

## P5.1 implementation checkpoint — 2026-12-01
- Baseline 170a32e includes accepted P4C.5B2 (b5ac461). Initial shared live Wi-Fi engine now implemented: local cache plus current authenticated 2G/5G snapshots, exact BSSID union, strongest 24 inventory, 30-second snapshot freshness, per-source availability/truncation and rollback on changed survey identity. BLE source metadata exposed only; Ghost Signal and BLE session counts unchanged.
- HUD AP range, signal, live inventory and web AP list use shared model; packet/station and GPS/CSV paths stay local. Current fixed-role transport remains. Partial indicator denotes missing/stale/truncated source, not a complete inventory. Remote ages denote survey age rather than exact observation time.
- Revised accepted architecture: same acquisition pipeline for GRID RUN and SENSE/NET; grid runs record GPS-associated observations for export, live tools omit coordinates and default to temporary storage. Future bridge scheduler allocates multiple nodes to the same job, or divides channels by demand. Profile commands, multi-owner aggregation, session/lifetime integration, channel distributions, tool acquisition boundaries and recording policy remain pending. PURE-WARDRIVER is a reference only; no code imported.
- P5.1 initial live Wi-Fi subset implemented, not validated; host fixture supplied, firmware compile, heap and hardware tests pending. Do not flash external boards for this step. Previous stage definitions below retained for traceability; revised architecture takes precedence.

## Historical baseline — 2026-12-01 (superseded)
- Active branch: dev/v0.28. Last accepted UI checkpoint: P4C series; exact locally flashed CYD commit not independently verified. Preserve current CYD UI, Case/Dixie behavior and all accepted features.
- Hardware: Waveshare ESP32-C5 manager runs nodes/grid_bridge/grid_bridge.ino; all three XIAO ESP32-C5 collectors run identical nodes/grid_node/grid_node.ino. No per-node band edits. Manager assigns WIFI_2G, WIFI_5G, BLE_SCAN with 15000 ms leases. CYD is host.
- Restoration verified by operator on 2026-12-01: all four external boards reflashed with unified sketches, CYD untouched, bridge registry guard=0, all three roles delivering surveys (2G 1 record/1826 ms, 5G 3 records/4236 ms, BLE 3 records/3001 ms, filtered=1, no truncation), HOST STATUS received, operator confirmed live data visible on CYD. This is a bench result, not high-density or failover validation.
- DO NOT deploy historical nodes/node_manager, nodes/node_collector, nodes/node_ble_collector, nodes/dual_core_c5 for the current array. They are archived development references. Do not repeat their bench tests, roll back the branch, erase NVS/SD, or regenerate keys. Prior detour used these obsolete sketches; hardware restored without repository rollback.
- Before every deployment: verify branch, git log, local source paths and matching protocol versions; read this handoff and DEVELOPMENT_QUEUE.md. If local source differs from remote, inspect the local revision before modifying it. Documentation-only changes require no flashing.
- Next milestone P5: unified RF data engine on CYD. One authoritative read interface for every screen, not parallel per-screen aggregation. Existing GRID_BRIDGE/GRID_NODE firmware unchanged initially. See DEVELOPMENT_QUEUE.md P5 plan. All new implementation and validation pending.
- Source audit: src/fg_dualcore.cpp FGArrayRecords is current role-based record path (1=2G, 2=5G, 3=BLE); obsolete surveyStatus/copySurvey/surveyRecord compatibility methods return empty. src/fg_core.cpp AP IN RANGE still uses obsolete path. src/fg_runintel.cpp consumes new role snapshots for run accumulation; src/main.cpp GHOST SIGNAL uses role 3. SCANNER/SPECTRAL/RF INTEL and AP inventory still expose local measurements; persistent NEW/WIFI and CSV ingestion need verification. Do not claim all screens unified yet.

## Historical P5 collection lifecycle and retention — revised above
- One RF data engine for all screens and all capable sources. Separate physical acquisition, logical observation windows, accumulation and persistence. GPS must never disable live RF discovery.
- GRID RUNNER is wardriving: continuous collection across CYD and assigned array nodes during a run, deduplicated session statistics, persistent inventory and eligible GPS-tagged exports. Loss of GPS pauses coordinate-dependent output only; local and remote session counts follow the same run boundary policy. Preserve existing start eligibility and save/discard behavior until deliberately revised. No fabricated coordinates or timestamps; remote survey completion age alone does not establish individual observation location.
- SENSE/NET is live intelligence: opening a tool creates a fresh logical observation window, waits for relevant post-open observations, then updates from the shared model. A switch between detail views of the same tool does not restart it. Physical collectors continue their normal jobs; do not reboot or reflash them to open tools. Use explicit acquisition/partial/unavailable indicators, and freeze where appropriate. Closing releases the temporary view, not the entire array.
- RF INTEL / NET INTEL use current Wi-Fi data; GHOST SIGNAL uses current BLE data; BLACK ICE / OVERWATCH retains ongoing system monitoring and ICE WATCH actual frame telemetry; RECON supports explicit start/stop window if reachable. No GPS prerequisite for these tools.
- SENSE/NET observations are temporary by default. No silent AP database growth or CSV writing from a tool session. Explicit recording/export can be added for appropriate authorized observations, including consent-based or owned-device BLE monitoring; retention and location eligibility must be defined separately. Keep existing owned BLE lifetime accounting, not a persistent catalog of unrelated devices. Preserve existing stored data.
- Implementation caution: existing FGAPDB consumes local queue and role 1/2 snapshots outside a run; FGRunIntel remote consumption requires GPS logging permission. Review pending queues, snapshot identity, boundary timing, save/discard semantics and backlog handling before introducing mode gates. Never backfill tool observations into a later wardrive run. A run/recording policy controls writes centrally, not screen code.
- No hardware or code changes in this policy checkpoint. Exact remote acquisition timing, bounded freshness and retention mechanics still require implementation and testing.

## Historical baseline and development workflow (V0.27; superseded)

- Repository: zomgwaffles/FancyGotchi-Neuromancer-CYD. Active development branch: dev/v0.27 (memory and C5 transfer validated; collector merge and CSV management pending hardware validation). Preserve the accepted V0.26 visual baseline.
- Windows project: C:\Users\zomgw\Documents\GitHub\FancyGotchi-Neuromancer-CYD. CYD: AITRIP ESP32-2432S028R, ILI9341_2, landscape 320x240. PlatformIO default environment cyd_ili9341; CYD COM38. C5 serial port varies.
- Use compact status bullets. Review current code and queue before changing features. Preserve accepted UI and behaviors; no gratuitous redesigns, duplicate tools, or lost queue items. Commit scoped changes and report branch, commit, files, validation limits.
- Use full PlatformIO path, never bare pio. Pull fast-forward only; build must succeed before upload. No erase of SD/NVS or regeneration of matching C5 keys during ordinary updates. Distinguish static review, compilation, upload, and hardware validation. Group changes when useful; no deployment for documentation only.

```powershell
Set-Location "$env:USERPROFILE\Documents\GitHub\FancyGotchi-Neuromancer-CYD"
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe"
if (Test-Path $pio) {
    git switch dev/v0.28
    if ($LASTEXITCODE -eq 0) {
        git pull --ff-only origin dev/v0.28
        if ($LASTEXITCODE -eq 0) {
            & $pio run
            if ($LASTEXITCODE -eq 0) {
                & $pio run -t upload --upload-port COM38
            }
        }
    }
}
```
For future versions substitute the verified target branch in both commands. Close serial monitor before uploading. Reconnect with:
```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\platformio.exe"
& $pio device monitor --port COM38 --baud 115200
```

## Historical interface inventory
- GRID RUNNER: cyan monochrome Case on left, boxed cyan/magenta HUD, neon-green values, dynamic operator // deck identity, GPS and C5 icons before right-aligned uptime. Main portrait title UPLINK // ONLINE; boot title GRID // RUNNER. RUN/END RUN/HOLD control and elapsed time.
- Tall right data/config panel. Gear toggles SYS // CONFIG; arrows cycle pages. Data pages in order: RUN DATA, OVERALL, HANDSHAKES, SAT LINK, SCANNER, STORAGE, SPECTRAL, DUAL CORE. Tap data body to advance. DUAL CORE here is a status page, not a SENSE/NET launcher tool.
- Config pages: RADIO (hop mode, channels 1–11, C5 tile in twelfth position), SYSTEM (PCAP, BRIGHT, LED, WEB), DECK (deck, user, DATA VAULT, WEB FILES). C5 tile green when enabled, dim when off. No separate C5 start-link workflow.
- Header hold 900 ms enters SENSE/NET when no run active; hotfix 7f0ed6e expands hit target to y<=30. Return by header hold; do not treat this fix as hardware-verified without confirmation. Run must be stopped for standalone tools.
- SENSE/NET four launcher programs ONLY: BLACK ICE // OVERWATCH (OVERWATCH/ICE WATCH), RF INTEL (SPECTRUM/SIGNAL/SURVEY), NET INTEL (LIVE APs/LOCAL LINK), GHOST SIGNAL. Header view selector for grouped tabs. Dixie contextual portrait/dialogue; no extra hardware/settings/GPS/archive/ROM launcher tiles, no boot selector. Internal legacy tool IDs do not mean visible launcher entries.
- Case stays monochrome, goggles down across moods; separate portraits including left/right glances, grit on run start, appropriate cigarette continuity (absent asleep, unlit low-energy, damaged broken, angry smoke). User approved moods and visual tests in V0.26. Preserve artwork and triggers.
- Character incursions Molly, Dixie, Wintermute, Neuromancer: red double frame, red-tinted title bar, animated portrait, stable dialogue. V0.27 hold implemented as 3 seconds excluding warning/open/close; hardware validation pending. ICEBREAKER, BLACK ICE, storage alerts unchanged. User accepted recent visual changes; live-run timing and C5 coexistence still require independent verification.

## C5 — automatic receiver, actual collection not yet working on hardware
- C5 auto monitor defaults ON, persisted in NVS; toggle only through current main HUD RADIO config, no need to enter SENSE/NET. Receiver eligible when CYD core not offline and web inactive; resumes automatically. C5 remains independently powered/scanning when CYD receiver off. One matching-key node supported.
- V0.25 companion implements passive AUTO-band surveys and signed advertisements; CYD authenticated GATT snapshot pull, bounded up to 128 AP records, 8/page, RAM only, freshness 35s. Signed advertisement alone is not a persistent paired BLE connection. No validated AP transfer yet; no merge into local totals or GPS-linked exports yet. See nodes/dual_core_c5/README.md for setup.
- Latest operator report 2026-11-30: C5 powered, GRID RUNNER running, no connection. c5 survey output: fresh=0 busy=0 epoch=0 seq=0 records=0 2G=0 5G=0 age=0 ms duration=0 ms completed=0 errors=0 truncated=0. No valid snapshot received; root cause unknown. Need preceding [DUAL] status/retry/receiver/verified/key line plus C5 boot/scan serial output. Do not regenerate keys or assume a scan failure from this alone.
- Diagnostic: serial c5 survey; inspect main HUD DUAL CORE page. NO KEY, POWER CYCLE, BLE INIT FAILED, LOW HEAP, NO SCANNER, BLE SCAN RETRY, RADIO PAUSED, SEARCHING, SIGNAL LOST, LINKED, C5 SCAN WAIT are source-defined reasons.
- C5 companion: nodes/dual_core_c5/dual_core_c5.ino, ESP32C5 Dev Module, Arduino ESP32 core 3.3.12, NimBLE-Arduino 2.6.0, 16MB flash / Huge APP 3MB / USB CDC enabled / PSRAM off per prior successful upload; 115200 baud. Retain ignored matching local key headers. C5 upload previously succeeded, but runtime transfer did not pass.

## V0.27 memory validation
CYD reported insufficient internal heap; boot internal_free=59944 largest=59380 min_free=62984. Guard requires 65536 free and 24576 contiguous. Initial optimization compacts station records (128 slots preserved), reduces HUD text cache, preserves AP run epoch/deduplication and all BLE guards, and adds rejection/post-init heap diagnostics. Estimated static savings, not measured. No C5 reflash/key changes. Build/upload, cold reboot, inspect [DUAL] and c5 survey; verify collector before further integration.

## Next milestone V0.27
1. Diagnose and validate C5 discovery, signed report, authenticated survey pull, retry/recovery and BLE coexistence. No claim of functional collector until actual records arrive.
2. Add selectable 5 GHz / dual-band / off as appropriate; only after transfer validation, integrate deduplicated public AP observations with accurate GPS timing and existing logging/database. Do not attach stale or fabricated coordinates.
3. Update HUD RF/C5 readouts only as needed, retaining automatic receiver and existing navigation. No dedicated SENSE/NET DUAL CORE tile.
4. Change character incursion hold to 3000 ms; preserve warning/transitions and other alerts.
5. Audit remaining SENSE/NET tools and outstanding queue items; preserve authorized diagnostics and avoid duplicate tools.
6. Build, deploy and test separately, including field validation. Keep DEVELOPMENT_QUEUE.md current.

## Latest validated milestone and storage update
- V0.27 boot internal free 69720 B, BLE pre-init 69164 B / largest 32756 B, post-init 49200 B. C5 LINKED, receiver=1 verified=1 key=1, 13 completed transfers, 0 errors; 5 APs (2 on 2.4 GHz, 3 on 5 GHz). Memory blocker and initial authenticated AP transfer passed. Automatic recovery and sustained collection still pending. C5 must act as a collection node sending data to CYD for SD storage; accurate observation timing/GPS and deduplication required before unified exports.
- DATA VAULT now has a red DEL button per eligible CSV file, exact-name permanent-delete confirmation, CANCEL, and result notification. Only when real/sim logging and web inactive. PCAP/database/NVS protected. Existing root inventory limit 24 files, names up to 24 bytes; longer names are omitted rather than truncated. No lifetime statistics reset. Compile and on-device deletion validation pending.

## C5 collector persistence pass 1
Authenticated fresh C5 snapshots now feed the existing NEURO.APS/NEURO.IDX SD inventory using exact BSSID deduplication and up to four remote records per database tick, without another snapshot buffer. Current GPS gate must be open for the entire reported scan interval. No coordinates are written by this inventory path; no remote CSV or run-total integration yet. Latest-snapshot delivery is best effort; replacement/expiry can omit unprocessed records. Validate [C5 STORE] and OVERALL WIFI after a valid fix; no C5 firmware change. Compile and hardware tests pending.

## Historical V0.27 requirements
- AP INTEL HUD page removed; eight data pages and three config pages. Preserve canonical AP database and existing authorized assessment safeguards.
- GPS controls location-dependent logging only. Local and C5 AP inventory persists without GPS; live cache survives fix transitions; current GPS epoch filters local CSV observations. Active run registry continues during GPS loss. User confirmed upload and C5 authenticated transfer/storage (survey 219, 5 processed, cumulative 17); no-fix storage test remains unconfirmed. Remote CSV and unified run statistics pending.
- Future NODE ARRAY: one C5 manager connects to CYD, other identical collector firmware nodes report to manager. Exclusive non-overlapping channel assignments across active collectors and CYD; manager dynamically redistributes on join/loss, with optional manual override. Manager initially communications-only; regional supported channel set, throughput, buffering, authentication, and failover require validation. CYD retains GPS and persistent storage. Finish single-node collection first. No multi-node firmware implemented yet.

## Unified statistics pass and NODE ARRAY hardware
- V0.27 combines AP IN RANGE by union of local 128-slot active cache and current authenticated C5 survey (30s age limit), without overwriting local GPS data. TOTAL uses shared exact BSSID session SD registry, remote survey interval must fit within run; NEW retains existing count of unique DB commits since run start and updates during GPS hold. Latest snapshot delivery remains best-effort, not lossless; pending commits may affect NEW timing. Remote CSV still disabled. Build and hardware validation pending. AP INTEL removal included.
- Initial NODE ARRAY hardware confirmed: CYD host, Waveshare ESP32-C5 N32R8-U manager, three ready XIAO ESP32-C5 collectors. Manager communications-only initially; identical collector firmware; exclusive channel assignments, dynamic redistribution, no GPS/SD on collectors. Keep single-node baseline until validated. No array firmware yet.

## GPS debounce and RGB hardware validation
- Physical LED tests: GPIO17 blue and GPIO16 green work. GPIO4 red remains dark/unconfirmed despite raw GPIO readback LOW=0 HIGH=1. User elected to proceed with blue/green; red diagnostic retained, automatic red output retired.
- Blue steady throughout boot terminal after plugin init until HUD drawn; existing 500 ms ICE shatter pulse retained. Green confirms actual run start (300 ms) and stop (1000 ms). Upload acceptance double pulse planned, not implemented. LED preference respected. Build and bench validation pending.
- GPS loss/recovery nonmodal; immediate location logging hold, amber reacquiring, sustained loss after 30 seconds red HUD indicator, three fresh RMC updates before resuming. Collection continues. Driving validation pending.
- User confirmed C5 survey 340: 4 records, C5 STORE cumulative 61, C5 RUN total 32; initial shared registry ingestion verified, duplicate and GPS loss tests remain pending.

## V0.27 accepted UI baseline and diagnostics
- User confirmed working boot/run LED, ICE animation, GPS and save/discard behavior; purple/magenta character incursion palette accepted. ICE blue solid before shield fracture then 80 ms alternating through dissolve. Run stop prompts save/discard current CSV only; power loss preserves file.
- SAT LINK now parses complete ordered GSV cycles, displays satellites used/view and peak C/N0, expires GSV diagnostics after 15s; latest complete talker cycle only (not combined constellation totals). Peak replaces altitude on compact HUD; existing parser altitude retained. Acquisition and logging freshness unchanged.
- Green upload acceptance double pulse 180ms on/off/on, triggered by existing backend confirmed acceptance (including queued, not final server processing). No pulse for failure or duplicate. Build and physical tests pending.
