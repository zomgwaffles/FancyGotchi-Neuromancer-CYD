# GRID RUNNER / SENSE/NET — ordered development queue

New feedback is appended here. Do not drop or silently replace a pending item. Finish the current implementation milestone, then continue in order; compile/hardware checks remain separately marked until verified. User ideas do not imply hardware test success.

| ID | Accepted work | State |
|---|---|---|
| 01 | Direct header-hold switch GRID RUNNER ↔ SENSE/NET; no boot selector. BLACK ICE inside NET RUNNER. | Implemented V0.24; verify on hardware. |
| 02 | Consolidate SENSE/NET into BLACK ICE, RF INTEL, NET INTEL, GHOST SIGNAL. Remove duplicate hardware/settings/GPS/archive/ROM tools from launcher; Dixie provides contextual dialogue. No subtitle beneath SENSE/NET. | Active implementation. |
| 03 | Direct data access in GRID RUNNER (DATA / file inventory, browser exports and uploads); keep existing radio/C5/GPS settings in GRID RUNNER. | Pending. Existing browser retrieval remains available. |
| 04 | Expand RF INTEL with signal comparison and timed surveys; BLACK ICE with anomaly/event tools; NET INTEL with explicit authorized local network diagnostics; GHOST SIGNAL with aggregate BLE analysis sharing receiver. | Pending incremental implementation. |
| 05 | C5 actual AP record collection and authenticated transfer, default automatic reception. | V0.25 transfer implemented; two-board compile and hardware test pending. Volatile bounded records only; no GPS-linked exports yet. |
| 06 | C5 selectable 5 GHz / dual-band / off; GPS timing validation, combined deduplicated public AP observations in existing export/database, safe loss-of-fix behavior. | Pending after transfer validation. |
| 07 | Simplify AP INTEL: eliminate unnecessary L0–L4 presentation, preserve regular AP database; authorized security assessment completion inventory only. Do not build a credential-cracking or geolocated unauthorized-access target catalog. | Pending design and implementation. |

Do not erase SD/NVS or regenerate existing local C5 keys during ordinary updates. No change is marked hardware-tested without a real test result. Group deployments where practical, but do not skip validation blockers.
