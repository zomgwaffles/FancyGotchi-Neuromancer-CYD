# GRID protocol v2 — P5.2B design

Status 2026-12-02: **design + pure model + host fixture only.** No firmware uses v2. Production stays on v1 (`grid_bridge`, `grid_node`, CYD P5.1C) until the coordinated P5.2F migration. Do not flash anything for this document.

Code: `include/grid_protocol_v2.h` (wire layouts, structural validators), `include/grid_lease.h` (bridge registry, node lease tracker, challenge gate), `tools/grid_lease_test.cpp` (fixture). Builds on `include/grid_scheduler.h` (P5.2A).

## Why v1 cannot be extended in place

| v1 limit | Consequence |
|---|---|
| `JobRequest` carries no capabilities, profile or current state | Bridge cannot plan by capability; node cannot report what it runs |
| `Registry` = one owner per role; bridge `surveys[3]`; `GridHostReply.slots[3]` | Two collectors on one role would overwrite each other's surveys and fail host identity checks |
| Upload fenced only by per-connection job nonce | A survey collected under an earlier assignment or profile looks fresh after a profile change |
| No CYD → bridge profile request | Bridge cannot follow GRID RUN / RF / NET / GHOST; no fallback if the CYD disappears |

## Isolation and version negotiation

- Every v2 message has a new magic byte and `version=2`. The HMAC (existing key, HMAC-SHA256 truncated to 16 bytes over all bytes before `tag`) therefore never verifies across message types or versions.
- v2 characteristics use new UUIDs `7a3c2a11`–`7a3c2a18` in the existing service; the challenge characteristic `7a3c2a02` keeps its layout.
- v2 bridge advert: ArrayMsg-compatible bytes with `version=2, kind=21`. v1 nodes/CYD require `1/20` and ignore it; v2 peers require `2/21` and ignore v1 bridges.
- No mixed mode and no downgrade: a v2 peer that finds only v1 characteristics reports *upgrade required* and stays idle. All boards migrate together (P5.2F).

## Messages

| Message | Magic | Bytes | Key fields beyond v1 |
|---|---|---:|---|
| Advert | d9 | 26 | version 2, kind 21 |
| JobRequest (node→bridge) | c5 | 68 | `capabilities`, `claimedRole`, `claimedGeneration`, `claimedEpoch` |
| JobReply | c6 | 76 | `status` (Standby/Assigned/Guard/Full/Incompatible), `profile`, `generation`, `epoch` |
| SurveyUpload | d5 | 236 | `generation` (fence), `epoch` (at scan start) |
| SurveyAck | d6 | 68 | `generation` echo |
| HostRequest (CYD→bridge) | e5 | 60 | desired `profile`, `flags.gridBle` |
| HostReply | e6 | 272 | desired + effective profile, `epoch`, `settled`, `unmetMask`, up to 6 `WorkerSlot`s (id, role, caps, generation, acked, survey id/epoch/age/records/flags) |
| RecordRequest | e7 | 82 | addressed by `worker` + `survey` + `generation` (not role) |
| RecordReply | e8 | 245 | same binding |

Upload (236) and record page (245) fit one ATT PDU at MTU 247. HostReply (272) needs a GATT long read; safe because the bridge serves one connection and sets the value per request.

## State

- **generation** — per-worker assignment fence, from one 32-bit bridge counter (skips 0, compared only for equality). Changes when that worker's role changes or it registers. The bridge accepts an upload only for the worker's current role + generation with an unexpired lease. The node drops any held snapshot when its generation changes.
- **epoch** — effective-profile counter. Changes when the effective profile (or GRID RUN BLE flag) changes. Surveys record the epoch in force when the scan started, so the CYD can open a logical window at epoch *E* and accept only surveys tagged *E*. An epoch change with no role change keeps generations and snapshots: Wi-Fi data stays valid, it is just labelled with the older epoch.
- **acked / settled** — a worker is acked when its latest request echoes its current role, generation and epoch. `settled` = guard over, desired == effective, all live workers acked. This is the explicit acknowledgement the CYD uses before calling a profile change effective.

## Timing (bridge)

| Rule | Value |
|---|---|
| Node lease | 30 s (15 s until P5.2F F7; too short while the bridge serves one connection at a time), granted only to Assigned. Node computes it from *before* its request write, so it always expires no later than the bridge's view |
| Worker expiry | Bridge removes a worker at its lease deadline and replans the survivors (GRID RUN: Wi-Fi first) |
| Boot guard | 40 s (one lease + 10 s) after bridge boot: workers register, all get Guard/standby; the first plan sees the full population and the desired profile |
| Controller hold | 45 s without an authenticated host poll → desired falls back to IDLE (CYD polls every 10–12 s; tolerates several failed polls) |
| Replay | One signed request per issued challenge (`Challenge::consume`) |
| Capacity | 6 workers (model ceiling, not inventory); 7th gets Full. Zero/invalid capabilities → Incompatible and removed |
| Clocks | All deadlines use wrap-safe signed differences; fixture runs across `millis()` and counter wrap |

Bridge reboot: new random session + guard. Old generations are meaningless; nodes get Guard, drop their snapshots and re-register. A worker's claimed role from an earlier session is only a retention hint; it always gets a new generation.

During a reassignment the old and new holder may both scan the same band until the old one renews (≤ one renewal interval). This is harmless for passive scanning; uploads from the old holder are fenced.

## Validated by `tools/grid_lease_test.cpp`

Layouts and validators (binding, v1 bytes rejected, status/role/lease consistency, capability limits, sorted unique workers, complete/empty slot rules, record binding); challenge single use; three-collector lifecycle (guard → GRID RUN 1/1/1 → RF INTEL with only the BLE worker moving and its old generation fenced → GHOST 0/0/3 → GRID RUN BLE off/on); acked/settled including epoch-only changes; Wi-Fi collector loss with BLE moving to Wi-Fi, then rejoin; stale-controller IDLE fallback; counter and `millis()` wraparound; capacity, incompatible and capability change; bridge reboot; node snapshot rules. Mutation check: 16 deliberate model/validator faults were each caught (the remove-capacity-limit fault shows up as an out-of-bounds hang, not an assertion).

## P5.2C bridge survey storage — `include/grid_survey_store.h`

Model + host fixture only (`tools/grid_survey_test.cpp`). Per worker: a **done** snapshot the host reads and a **staging** buffer for the upload in progress; uploads span several node connections, so staging persists between them. Publish swaps buffer ownership, so the previous done snapshot stays readable until the new one is complete (v1 lost it for the whole upload).

| Upload case | Store result | Ack |
|---|---|---|
| offset == next | append; Published when next == total | next / complete |
| offset < next (resend) or > next (gap) | nothing copied | bridge's next |
| unknown survey or generation, offset > 0 | Restart | next = 0 |
| header differs from staged (role, total, filtered, scanMs, truncated, epoch) | Rejected | none |
| already-published survey | Duplicate (age unchanged) | complete |

Bridge call order: MAC verify → `uploadValid` → `Bridge::uploadAllowed` → per-record validity → `upload()` → sign ack from `Store::ack()`. Host poll: `Bridge::fill()` then `Store::fill()`. Record read: `recordRequestValid` → `Store::page()`. Call `Store::sync()` after every registry change. Snapshots are served only for the worker's current generation, role and survey, within 60 s of bridge receipt.

Memory (host `sizeof`): survey buffer 6,656 B; `BridgeStore` = 6 slots / 9 buffers = 60,456 B (three collectors never evict staging); 2 × workers buffers never evicts; smaller pools evict the least recently active other staging, never a done snapshot.

## P5.2D CYD profile control — `include/grid_profile.h`

Model + host fixture only (`tools/grid_profile_test.cpp`).

- **Selection:** active GRID RUN → GRID RUN (BLE flag from the CYD); RF INTEL group → RF INTEL; NET INTEL group → NET INTEL; GHOST SIGNAL → GHOST; launcher, BLACK ICE // OVERWATCH, DATA VAULT and anything else → IDLE. Subpages inside a program map to the same profile, so navigation never reassigns collectors.
- **Polling:** a selection change polls 500 ms later (coalescing navigation), never within 2 s of the previous poll; otherwise every 10–12 s, well inside the bridge's 45 s controller hold.
- **Window:** opened on each selection change. *Switching* until a reply (outside guard) shows the requested profile effective; then it binds to that session + epoch. A worker survey counts only if complete, of a role the profile requires, tagged with the bound epoch, and received by the bridge after the window opened (bound: request write time − `ageMs`). States: Offline (no reply 30 s), Switching, Acquiring, Partial (some roles, or unmet/truncated), Live (every required role fresh ≤ 30 s), Stale. A new session or epoch (bridge reboot, stale-controller fallback) rebinds and restarts acquisition.
- **Limitation:** with no epoch change (tool closed and reopened between polls), a scan that began just before the reopen but reached the bridge after it is accepted; `WorkerSlot` has no scan start time.

## P5.2E CYD ingestion — `include/grid_ingest.h`

Model + host fixture only (`tools/grid_ingest_test.cpp`). The CYD keeps a bounded cache of per-worker snapshots instead of one slot per role.

- **Identity:** bridge, session, worker, generation, survey. Reads (`record()`) are identity-checked, so a cursor over an old snapshot fails cleanly once it is replaced.
- **Admission:** a survey is pulled only if `Window::accepts` it; a cached snapshot is kept only while `Window::admits` it (same session and epoch, a role the profile requires, received after the window opened) and while it is at most 60 s old.
- **Retirement on each reply (`sync`):** worker left, new generation or role, other bridge or session; an in-flight pull is abandoned when its worker offers a newer survey.
- **Pull order (`plan`):** a role with no fresh snapshot first, then a worker with no snapshot, then the oldest snapshot; ties rotate. A held survey is never pulled again. With fewer cache slots than workers, a fresh snapshot of a covered role is never evicted to hold another worker; otherwise the oldest snapshot of the same role (or of a role held twice) is evicted.
- **Pull (`begin`/`page`/`finish`):** exact offset, identity and non-decreasing bridge age per page; every record checked (Wi-Fi BSSID/SSID/RSSI/channel and band, BLE address/type/flags/name); duplicate keys rejected. Any fault discards the pull; the previous snapshot stays readable. Publish swaps buffers.
- **Coverage per role:** Disabled (profile does not ask for it), Unmet (bridge has no capable worker), Missing, Stale, Partial (fresh but truncated), Fresh.
- **Unions:** exact Wi-Fi BSSID and BLE address + type over fresh snapshots; strongest Wi-Fi record across workers.
- **Memory:** `CydCache` = 3 snapshots + 1 staging = 26,896 B (the v1 heap path peaks at the same today).

## Not in P5.2B/C/D/E (next stages)

- **F:** sketch changes, version matrix, recovery steps, coordinated flash of bridge + 3 nodes + CYD, hardware validation. Plan: [P52F_MIGRATION_PLAN.md](P52F_MIGRATION_PLAN.md) (for review; nothing built or flashed).
- Not designed yet: channel partitioning within a band, per-worker dwell/cadence, manual override.
