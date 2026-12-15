# P5.2F coordinated v2 migration — plan for review

Status 2026-12-02: **plan approved by the user as written, decisions D1-D5 as recommended. Nothing built, uploaded or flashed.** Production stays v1 (P5.1C CYD, `grid_bridge`, 3 × `grid_node`). No upload of any board until the user approves this plan and then each pre-flash gate (F6).

Inputs: [PROTOCOL_V2.md](PROTOCOL_V2.md) (P5.2B–E design), pure models `include/grid_scheduler.h`, `grid_protocol_v2.h`, `grid_lease.h`, `grid_survey_store.h`, `grid_profile.h`, `grid_ingest.h` (all host-tested), and a review of the deployed v1 code listed below.

## 1. What changes, by board

### Version matrix

| Board | Sketch / env | Now (v1) | Target (v2) | Advert | GATT chars |
|---|---|---|---|---|---|
| Bridge — Waveshare ESP32-C5 N32R8 | `nodes/grid_bridge/grid_bridge.ino` | "HOST P4C.1", source last changed `b0e9542` | v2 bridge | v1/kind 20 → v2/kind 21 | `2a03–2a0a` → `2a11–2a18` (`2a02` challenge kept) |
| Collectors ×3 — XIAO ESP32-C5 | `nodes/grid_node/grid_node.ino` | "SURVEY P3", `b0e9542` | v2 node | finds v1/20 → finds v2/21 only | v1 → v2 |
| CYD — ESP32-2432S028R | PlatformIO `cyd_ili9341` | P5.1C (`4670373` dualcore; accepted checkpoint `d8fc03d`) | P5.2F | finds v1/20 → v2/21 only | v1 → v2 |

Toolchain unchanged: external boards Arduino ESP32 core 3.3.12 + NimBLE-Arduino 2.6.0; CYD PlatformIO espressif32 + NimBLE-Arduino 2.6.0. Key: the existing ignored `dualcore_key.local.h` in each sketch dir and the CYD build, unchanged.

### Mixed states are safe-idle, not wrong-data

v1 and v2 never decode each other's adverts, so any partial deployment just goes quiet; it can't mix data:

| Bridge | Nodes | CYD | Result |
|---|---|---|---|
| v2 | v1 | any | Nodes log `BRIDGE NOT FOUND`, stay STANDBY. Bridge has no workers |
| v1 | v2 | any | v2 nodes find no v2 bridge, stay STANDBY |
| v2 | v2 | v1 | Array runs (idle profile after the 45 s controller hold); CYD shows SEARCHING / SIGNAL LOST |
| v1 | v1 | v2 | CYD SEARCHING; local CYD scan unaffected |

That lets the flash go one board at a time with a serial check after each (§5), and any rollback (§6) also lands safe.

## 2. Code changes (in place, sub-stages F1–F5, build-only)

**Recommendation: modify the existing sketches in place. No new `_v2` directories.** Reasons:
- Operators keep flashing the same sketch names.
- No new key copies are needed.
- Recovery uses archived v1 binaries plus the recorded v1 commit (§6), not old sketch folders that could be flashed by accident.

Each sub-stage ends with a build-only check and a commit. Nothing is flashed until F6.

### F1 Shared headers and CYD record facade (pure, host-tested) — DONE 2026-12-02

Result: `tools/sync_node_headers.py` and `include/grid_cyd_records.h` (`GridCydRecords::entries/record/Cursors`) with `tools/grid_cyd_records_test.cpp` PASS (22/22 mutations). The facade is a pure header next to the unchanged `FGArrayRecords` API; `fg_dualcore.cpp` adopts it in F4. The v1-only header retirement and `grid_records.h` move happen with the sketch changes in F2/F3. CYD v1 baseline build: RAM 102,864 B, flash 2,096,777 B.


- **Header copies.** Arduino sketches compile only their own folder. Copy `grid_scheduler.h`, `grid_protocol_v2.h`, `grid_lease.h` and `grid_survey_store.h` into `nodes/grid_bridge/`. Copy all of them except `grid_survey_store.h` into `nodes/grid_node/`. This follows the existing practice (identical copies confirmed in P5.2B).
- **`tools/sync_node_headers.py`.** Default mode copies from `include/`. `--check` fails on any drift. Run `--check` before every build.
- **Retire the v1-only headers.** Remove `job_protocol.h`, `job_registry.h` and `survey_upload.h`, and the v1 parts of `grid_host_*.h`, from the build once nothing includes them.
  - Keep `array_protocol.h` and `array_gatt.h`: they hold the HMAC helpers, `DualAP` and `dualAPValid`.
  - Move the v1 BLE record layout (`GridBleRecord`, `gridBleValid`) into a small shared `grid_records.h`. `GridIngest::recordValid` must accept exactly the same bytes.
- **New `FGArrayRecords` v2 facade** (`include/fg_array_records.h`, `src/fg_dualcore.cpp`):
  - The `Snapshot` identity gains `worker` (replaces `owner`), `generation` and `role`.
  - New calls:
    - `unsigned entries(Snapshot* out, unsigned cap)`: every cached snapshot, with live age.
    - `bool record(const Snapshot&, uint16_t index, uint8_t (&)[52])`: identity-checked, as today.
    - `RoleStatus coverage(role)`: Disabled / Unmet / Missing / Stale / Partial / Fresh.
    - `GridProfile::State window()`.
  - Consumers keep their own unions (they already hold `WifiUnion` and `FGArrayCount::Key` sets). Nobody calls `Cache::unite` under the lock.
  - `FGArrayCount::same()` compares worker + generation + survey (+ bridge/session).
- **Host fixture `tools/fg_array_records_test.cpp`.** Drives the facade logic over `GridIngest::Cache`: entries, identity failure after replacement, coverage mapping, and cursor behaviour with 1–3 sources per role.

### F2 Bridge (`grid_bridge.ino`) — DONE (compile only) 2026-12-02

Result: as below, plus shared `include/grid_records.h` and `include/grid_v2_mac.h`; `GridScheduler::bit` renamed `roleBit` (Arduino `bit()` macro). Compile only with the IDE's stored options (`esp32:esp32:esp32c5`, 4M, default partitions, PSRAM disabled, EraseFlash=none): flash 754,139 B, globals 87,620 B (v1 baseline 745,999 / 47,116). v1-only headers removed from the bridge folder. Not flashed.


- **Registry and storage.** Replace `Registry` + `surveys[3]` with `GridLease::Bridge` + `GridSurvey::BridgeStore` (60,456 B static; record the free heap at boot).
- **Locking.** Use one FreeRTOS mutex, not `portMUX`, around Bridge + Store. Today `portMUX` covers only the registry and leaves `surveys[]` unlocked. A spinlock held through record copies and `sync` is too long.
- **GATT.** Use v2 characteristics only. Create `HOST_REPLY` with max length `sizeof(HostReply)` = 272 B; it is a long read, and the value is set per request. Use `GridLease::Challenge` for the one-shot challenge on each connection.
- **Handlers.** Each one follows the documented call order (MAC verify → structural validator → model → sign):
  - **Job:** `Bridge::worker(...)`.
  - **Upload:** `uploadAllowed` → per-record validity → `Store::upload` → `Store::ack`.
  - **Host:** `Bridge::host(...)` → `Bridge::fill` → `Store::fill`. Host auth is kept for 6 s for record reads.
  - **Record:** `recordRequestValid` → `Store::page`.
  - Call `Store::sync` after every registry change.
- **`loop()`.** Every 5 s: `Bridge::tick` + `Store::sync`. Log lines:
  - `REGISTRY`: guard, desired/effective profile, epoch, settled, unmet, and per worker id/caps/role/gen/acked.
  - `PROFILE` on every epoch change.
  - `SURVEY COMPLETE` with worker/gen/epoch.
- **Advert.** `version=2, kind=21`. Boot banner `GRID-BRIDGE v2 P5.2F`.

### F3 Node (`grid_node.ino`) — DONE (compile only) 2026-12-03

Result: as below. Capabilities from `SOC_WIFI_SUPPORT_5G` / `SOC_BLE_SUPPORTED`; records checked with the shared `GridRecords::valid` before they are kept; v1-only headers removed from the node folder. Compile only with the IDE's stored options (`esp32:esp32:XIAO_ESP32C5`, 8M, `default_8MB`, PSRAM disabled, EraseFlash=none): flash 1,386,335 B, globals 60,772 B (v1 baseline 1,384,811 / 60,748). Not flashed.


- **Bridge discovery.** Accept only the v2 advert. Keep the ambiguity rule and bridge pinning.
- **JobRequest v2:**
  - `capabilities = Wifi2G|Wifi5G|Ble` (all three XIAO C5 boards are identical; derived from build constants, not assumed per unit).
  - Claimed role, generation and epoch come from `GridLease::Node`.
- **Reply.** Check `jobReplyValid` + MAC, then `Node::apply`. Drop the snapshot when `apply` says so. Guard, Full and Incompatible mean STANDBY plus a log line.
- **Snapshots.** Tag each with the **generation and epoch at scan start**, not at freeze. `snapshotUsable` replaces the role/retention checks.
- **Upload.** v2 upload/ack (`ackValid`). A `next=0` restart rewinds. Keep the existing budget/page loop: ≤4 pages per connection, resume on the next renewal.
- **Scan code.** Wi-Fi band split and the BLE record build are unchanged.

### F4 CYD transport (`src/fg_dualcore.cpp` + selection input) — DONE (build only) 2026-12-03

Result: as below. GRID RUN has no BLE option in the UI, so `setSelection` passes `gridBle=true`. Per-role `FGArrayRecords::status/record` and `arrayStatus()` kept as compatibility reads over the new cache until F5; per-entry `entries/entryRecord/coverage/window` added. v1-only `grid_host_status.h` / `grid_host_records.h` removed. CYD build: RAM 102,904 B, flash 2,111,521 B (F1 baseline 102,864 / 2,096,777). Not flashed.


- **Advert:** v2.
- **Host poll:**
  - `HostRequest` v2 gets the profile and BLE flag from `GridProfile::Controller::request`.
  - `HostReply` is a 272 B long read (`readValue` handles the blob read; verify on hardware), checked with `hostReplyValid` + MAC.
  - Then `Window::observe` and `Cache::sync`.
- **Pull loop.** `Cache::plan` → `begin` → `RecordRequest` v2 pages → `page` → `finish`, with at most one attempt per worker per connection. Keep the 5 s app deadline inside the bridge's 6 s host auth, and the existing per-pull 4 s cap.
- **Poll timing.** `Controller::poller` replaces the fixed 10–12 s timer: 500 ms after a selection change, 2 s minimum gap.
- **Selection input.** New `FGDualCore::setSelection(runActive, gridBle, windowPage)`, called from the `main.cpp` loop. It maps the page through `GridProfile::programForWindow`.
  - Open item resolved in F4: there is no GRID RUN BLE option; `gridBle` is always true.
- **Locking.** The existing `reportMux` (short critical sections) guards every `Cache` call. `page()` copies at most 3 × 52 B. Readers copy one record at a time.
- **Memory.** See decision D2.
- **Unchanged:** local CYD 2.4 GHz scanning stays a separate source; the GHOST local advert counters stay as they are; `stop()` invalidates the cache.

### F5 Consumers (role slots → per-entry reads) — DONE (build only) 2026-12-03

Result: as below, with the merged-round design note that follows. The F4 compatibility shim (`FGArrayRecords::status/record`, per-role `FGArrayCount::Cursor`) was removed. The RF INTEL window state is shown in the AP range label (SWITCH / ACQ / STALE / PART). CYD build: RAM 104,592 B, flash 2,120,081 B (F4 102,904 / 2,111,521). 15 host fixtures PASS. Not flashed.


| Consumer | Today | Change |
|---|---|---|
| `fg_rfintel.cpp` | `remote(staged,1/2)`: one snapshot per band; `describe(status(3))` | Loop over fresh Wi-Fi entries (roles 1–2) into the same `WifiUnion` / top-24, with per-entry rollback on identity failure. `wifi2g`/`wifi5g`/`ble` Sources come from `coverage()`: Disabled is shown as OFF, not as a fault. Expose the window state (ACQUIRING / PARTIAL / LIVE / STALE) to the RF INTEL screen |
| `fg_apdb.cpp` | `Cursor remote[2]` per band | One cursor per cache entry, keyed by worker + generation + survey. Each survey is ingested once even when 2 workers share 5 GHz |
| `fg_runintel.cpp` | `Cursor remote[3]` per role | Same per-entry cursors. Exact run union across all sources (unchanged keys). `resetRemote` clears all of them |
| GHOST SIGNAL (`main.cpp`, `fg_ghost_session.h`) | single `status(3)` source; `Session::last_` single snapshot; history ingests per owner/survey | In GHOST, 0/0/3 gives **up to 3 BLE sources**. LIVE list = deduplicated union (address + type, strongest RSSI) over fresh BLE entries. History must ingest **one merged round** of all fresh BLE sources, so a device seen by one collector is not marked absent by another. Needs a design note plus its own host test (extend the ghost history fixture) before code |
| Array status UI (`main.cpp` ~607, ~2028, ~2514) | 3 fixed rows by role, owner id | Per-worker rows (role, generation age, records, truncated), plus profile/window line. Keep the current layout when there are ≤3 workers; show "+N" beyond 3. No other UI change |
| `rf stats` / serial | per-role lines | per-worker lines + window state; keep `raw = unique + duplicates` checks |

#### F5 design note: GHOST merged round (D4)

Written before code; tested by `tools/ghost_session_test.cpp` (merged cases) and `tools/ghost_live_test.cpp`.

- **Sources.** Fresh BLE entries from `FGArrayRecords::entries(BLE)`: role 3, age ≤ 30 s, ≤ 128 records, non-zero bridge/session/worker/survey. At most 3, ordered by worker id. Entries from a different bridge session than the first are ignored.
- **Round.** The signature is bridge + session + each source's (worker, generation, survey). A round is pending when that signature has at least one source identity that the last committed round did not have. A round covers **all** current sources, including ones already used in an earlier round while they are still fresh.
- **Merge.** A watched device counts as seen in the round if any source has it. The record kept is the one with the strongest RSSI across sources. Rounds are ingested into `FGGhostHistory::History` under one synthetic owner with an increasing round id, so collector changes never reset history.
- **Absence.** It is counted only when every fresh source misses the device. A device seen by collector A stays SEEN while A's survey is fresh, even if B's newer survey misses it. If any source in the round is truncated, the round gives no negative evidence (same rule as before).
- **Atomicity.** All records of all sources are read before anything is committed, then each source is re-verified.
  - A read or verify failure (a source was replaced mid-read) commits nothing and is retried on the next 500 ms poll with the then-current set. It is not a gap: the next round includes the newer survey.
  - A record that fails to decode, or no fresh source at all, marks the view unavailable as before. A gap clears history at the next round.
- **Resets.** History clears on a bridge or session change, or after a gap. A worker or role reassignment inside one session does not clear it.
- **Baseline.** `configure` records the current signature, so data cached before enrollment is never backfilled (unchanged rule).
- **Counts.** "SURVEYS" now counts merged rounds in which the device was seen.
- **LIVE list.** A deduplicated union of the same fresh BLE sources (address + type, strongest RSSI), capped at 128 rows. Above the cap it shows as PARTIAL. It is rebuilt only when the source signature changes; each row is re-read by (source, index) and identity-checked.

## 3. Build-only checks (each of F1–F5, and the gate for F6)

1. **Host fixtures.** Run all of them: scheduler, lease, survey, profile, ingest, and the new facade/ghost ones. g++ 16.2.0, C++11 -O0/-O2 and gnu++17 -O2, `-Wall -Wextra -Werror`.
2. **Header drift:** `python tools/sync_node_headers.py --check`.
3. **CYD:** `platformio.exe run -e cyd_ili9341`.
   - Record RAM/flash usage against a baseline built at the v1 commit first.
   - Expected: static RAM +~27 KB if D2 = static, about +0 if lazy.
   - Flash must stay inside `huge_app.csv`.
4. **Bridge and node** with the bundled `arduino-cli.exe` (Arduino IDE install).
   - Use the **same FQBN and board options the IDE uses today**: flash size, partition scheme, PSRAM, USB CDC on boot. I will read these from the IDE settings and report them before the first build. They are not guessed.
   - Compile only: `arduino-cli compile --fqbn … --output-dir <scratch>`. Never `upload`.
5. **Static review checklist:**
   - Every v2 receive path does MAC verify before the validator and before use.
   - No v1 magic/UUID remains in v2 builds.
   - No key bytes logged.
   - No `Preferences`/NVS or SD erase added.
   - Lock coverage of Bridge/Store/Cache.

Build success is reported as build success only, not as acceptance.

## 4. F6 pre-flash gate (needs your explicit go)

Status 2026-12-03: item 1 done: v1 CYD, bridge and node images rebuilt from `d8fc03d` and archived (`backups/p52f-v1/`, SHA-256, offsets); v2 bridge/node rebuilt on core 3.3.12 (new IDE at `E:\Arduino IDE`), sizes identical to F2/F3. Items 2-4 pending with the operator.


1. **Baseline.** Build the v1 binaries from the recorded v1 commit (bridge, node, CYD) and archive them locally under `backups/p52f-v1/`. This is a new ignored path: add `backups/p52f-*/` to `.gitignore`; the existing `backups/` contents are left alone. Record the SHA-256 of each image.
   - The exact binary currently on each board has never been read back, so "v1" here means a rebuild of the recorded source. It is not a byte-identical restore.
2. **Arduino IDE.** Confirm **Tools → Erase All Flash Before Sketch Upload = Disabled** for both board types. NVS and keys must survive.
3. **Ports.** Confirm with you: CYD on COM37; bridge and each collector by their serial banners. Label the 3 collectors.
4. **Review.** Show the file list, build sizes and this checklist. You approve before any upload.

## 5. F7 coordinated flash and hardware validation (you flash, per board)

Order, with a serial check after each step. Stop at the first failure and go to §6.

1. **Bridge v2.** Banner, advert v2, `REGISTRY guard=1`, free heap ≥ the margin we agree, then guard clears with no workers.
2. **Collector 1 v2.** Registers (Guard → Assigned under the IDLE profile), uploads, `SURVEY COMPLETE` with gen/epoch.
3. **Collectors 2 and 3, one at a time.** IDLE gives 1/1/1, all acked, `settled=1`.
4. **CYD P5.2F.** Link LINKED, profile requests visible on the bridge, then the per-profile checks:
   - **GRID RUN (BLE on):** 1/1/1, then **BLE off:** 1/2/0. Both Wi-Fi bands fresh; run counts exact.
   - **RF INTEL / NET INTEL:** 1/2/0. Two 5 GHz snapshots, exact BSSID union, BLE shown as OFF (Disabled), Acquiring → Live after a change.
   - **GHOST SIGNAL:** 0/0/3. Three BLE sources, deduplicated LIVE list, history not flapping.
   - **IDLE (launcher / DATA VAULT):** idle profile; tool subpage navigation does not reassign.
5. **Dynamics:**
   - Each profile change → new epoch, no pre-change survey shown in the new window.
   - Unplug one collector → its lease expires (~30 s since F7), survivors are replanned, coverage shows Missing/Unmet correctly. Re-plug → rejoins with a new generation.
   - Bridge power cycle → new session, CYD rebinds, no stale data.
   - CYD off → bridge falls back to IDLE after 45 s.
6. **Load and health:**
   - High-density and low-density environments; truncated surveys shown as Partial.
   - CYD heap before/after pulls, with no low-heap deferral loop.
   - UI responsiveness during pulls; APDB and run storage still behave (P5.1C risks).
7. **Records.** Every pass/fail with serial excerpts goes into the PROJECT_HANDOFF log, keeping build, upload and hardware acceptance as separate entries.

## 6. Recovery

- **Any failure at steps 1–3:** flash the archived v1 bridge + v1 nodes for every board already changed. Mixed states are idle in the meantime (§1). The CYD keeps working on v1 the whole time.
- **Failure at step 4+:** reflash the archived v1 CYD image and v1 bridge + nodes as a set. Or, if only the CYD is wrong, keep v2 externals, fix the CYD and rebuild; this is your call at the time.
- **Never:** erase flash, NVS or SD; regenerate or copy keys elsewhere; flash `node_manager`, `node_collector`, `node_ble_collector`, `dual_core_c5` or `node_rf_test` (obsolete).
- **Source rollback:** never reset the branch. Restore by rebuilding the recorded v1 commit in a separate `git worktree` (the key file is ignored and must be present there; copy it locally, never commit it).

## 7. Decisions (approved 2026-12-02 as recommended)

| # | Decision | Recommendation |
|---|---|---|
| D1 | In-place sketches vs new `_v2` dirs | In place + archived v1 binaries (§2) |
| D2 | CYD `CydCache` memory (revised 2026-12-03 after F7: per-survey buffers, see PROJECT_HANDOFF) | **Allocate once when the array monitor starts, free on `stop()`** (one 26.9 KB block, same peak as v1's heap path). Static would take 27 KB from the no-PSRAM CYD even with the array off, against BLE init's 64 KB free-heap check. Fallback if allocation fails: retry later, the same as today's low-heap deferral |
| D3 | Who flashes | You flash every board; I provide exact commands and checklists, and never run uploads |
| D4 | GHOST multi-source history | Merged-round ingestion as in §2 F5; design note + fixture before code |
| D5 | Collector capabilities | All three advertise 2G + 5G + BLE (identical XIAO C5) |

## 8. Not in F

- Channel partitioning inside a band.
- Per-worker dwell/cadence.
- Manual role override.
- P5.3 recording policy.
- Any UI beyond the array status rows and coverage/window indicators listed above.
