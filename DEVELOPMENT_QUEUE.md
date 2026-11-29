# GRID RUNNER / SENSE/NET — ordered development queue

New feedback is appended here. Do not drop or silently replace a pending item. Finish the current implementation milestone, then continue in order; compile/hardware checks remain separately marked until verified. User ideas do not imply hardware test success.

| ID | Accepted work | State |
|---|---|---|
| 01 | Direct header-hold switch GRID RUNNER ↔ SENSE/NET; no boot selector. BLACK ICE inside NET RUNNER. | Implemented V0.24; verify on hardware. |
| 02 | Consolidate SENSE/NET into BLACK ICE, RF INTEL, NET INTEL, GHOST SIGNAL. Remove duplicate hardware/settings/GPS/archive/ROM tools from launcher; Dixie provides contextual dialogue. No subtitle beneath SENSE/NET. | Four-program launcher, subtitle removal, grouped tabs and Dixie commentary implemented; build/hardware verification pending. |
| 03 | Direct data access in GRID RUNNER (DATA / file inventory, browser exports and uploads); keep existing radio/C5/GPS settings in GRID RUNNER. | DATA category opens existing file inventory directly from GRID RUNNER. Browser exports/uploads remain available through WEB. Build/hardware verification pending; unified DATA-to-browser shortcut still pending. |
| 04 | Expand RF INTEL with signal comparison and timed surveys; BLACK ICE with anomaly/event tools; NET INTEL with explicit authorized local network diagnostics; GHOST SIGNAL with aggregate BLE analysis sharing receiver. | RF survey tab, ICE WATCH tab, aggregate GHOST SIGNAL receiver and read-only NET INTEL local-link tab implemented. Authorized LAN connect/ping/DNS and enhanced RF comparisons pending. |
| 05 | C5 actual AP record collection and authenticated transfer, default automatic reception. | V0.25 transfer implemented; two-board compile and hardware test pending. Volatile bounded records only; no GPS-linked exports yet. |
| 06 | C5 selectable 5 GHz / dual-band / off; GPS timing validation, combined deduplicated public AP observations in existing export/database, safe loss-of-fix behavior. | Pending after transfer validation. |
| 07 | Simplify AP INTEL: eliminate unnecessary L0–L4 presentation, preserve regular AP database; authorized security assessment completion inventory only. Do not build a credential-cracking or geolocated unauthorized-access target catalog. | Pending design and implementation. |

| 08 | SENSE/NET feedback: borderless BACK, distinct tool icons, remove all tile subtext, larger view navigation, remove meaningless sector-opened dialogue and redundant mute control. | Implemented: header opens full-width view selector; distinct icons and no descriptions; plain BACK; useful Dixie messages retained without redundant controls. Build/hardware verification pending. |

| 09 | Eliminate blinking during live tool refresh. | Implemented small off-screen strip compositor with unchanged-pixel skipping; low-memory direct-render fallback. Build, display and BLE coexistence validation pending. |

| 10 | GRID RUNNER unified tall data/config panel, gear in former GPS location, header GPS and C5 link indicators, page arrows. | Implemented: tall panel, nine data views, three inline config pages, gear toggle, header GPS/C5 status to the left of right-aligned uptime, direct DATA VAULT and web enable. Changed-row refresh. Build/hardware verification pending; legacy layout-lab preview does not yet model the inline panel. |

| 11 | Restore dynamic operator // deck identity in GRID RUNNER header, with GPS and C5 icons left of uptime and right-packed footer. | Implemented; compile/display verification pending. |

| 12 | Subtle animation of Case's existing mood artwork without changing mood triggers or HUD layout. | Active portrait-only UI enhancement; prior validation and functional backlog retained. |

Do not erase SD/NVS or regenerate existing local C5 keys during ordinary updates. No change is marked hardware-tested without a real test result. Group deployments where practical, but do not skip validation blockers.
