# NODE ARRAY V0.28 — current deployment
Updated 2026-12-01. Authoritative baseline: ../PROJECT_HANDOFF.md.

- Waveshare manager: grid_bridge/grid_bridge.ino.
- All three XIAO collectors: grid_node/grid_node.ino, identical source and matching existing ignored local key. No manual band selection.
- CYD: existing accepted P4C firmware; no reflash needed for restored array.
- Arduino ESP32 3.3.12, NimBLE-Arduino 2.6.0, previously validated board-specific flash settings, USB CDC enabled, serial 115200.
- Manager assigns WIFI_2G, WIFI_5G, BLE_SCAN with 15s leases. Power manager, collectors and CYD; inspect registry, completed surveys and HOST STATUS; confirm live CYD data. Operator verified these on 2026-12-01.
- Legacy sketches node_manager, node_collector, node_ble_collector and dual_core_c5 are NOT current deployable firmware. Retained for history only. Do not use their commands or repeat their bench tests for P5.
- P5 work is on the CYD unified RF data layer initially; no external board changes planned.

## Historical bench notes — obsolete, do not follow

# NODE ARRAY V0.28 — bench stage
Keep CYD on V0.27 and power it off during bench RF tests. This stage tests three XIAOs and one Waveshare manager independently; it does not implement CYD uplink or AP record delivery.
Install Arduino ESP32 3.3.12 and NimBLE-Arduino 2.6.0. Copy the existing ignored dualcore_key.local.h from nodes/dual_core_c5 into node_manager and node_collector. Never commit or share keys. Use the same key for all four boards.
Flash node_manager/node_manager.ino onto the Waveshare C5 N32R8-U, select documented board flash/PSRAM settings. Flash node_collector/node_collector.ino onto all three XIAO ESP32-C5 boards, selecting the corresponding board settings. USB CDC on boot enabled, serial 115200. Connect antennas before power.
Power manager then collectors. First discovered collector gets slot 1 (4–7), next gets slot 2 (8–11), third slot 3 (36,40,44,48,149,153,157,161,165). Slots are reserved until manager reboot; no reassignment on disconnect yet. Collector stops scanning on lease expiry after 15s. Use only one manager at a time. Bench telemetry is signed aggregate scan counts, not unique AP counts; no record storage, no GPS tagging, no CYD integration. No encryption or replay protection across manager resets; isolated bench only. Driver and regulatory channel coverage, BLE coexistence, scan stability, compile and hardware tests pending.
Manager serial: [MANAGER] slot=1 ... ONLINE confirmed=1 last_scan=... seq=...
Collector serial: [COLLECTOR] assigned slot=1; [COLLECTOR] slot=1 CH=4 AP=...
Power-cycle the manager with all collectors off if resetting slot assignments. Confirm all three online, confirmed, sequence increments and only assigned channels scanned. Disconnect a collector and verify STALE then reconnect same device and confirm recovery.
