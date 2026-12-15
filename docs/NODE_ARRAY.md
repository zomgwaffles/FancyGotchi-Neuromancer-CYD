# Node array guide (bridge + collectors)

The node array is optional. It gives the CYD more radios: a 5 GHz Wi-Fi view, a dedicated BLE scanner, and a
second 2.4 GHz scanner. It talks to the CYD over Bluetooth LE using **protocol v2**
([nodes/PROTOCOL_V2.md](../nodes/PROTOCOL_V2.md)).

> **Status:** protocol v2 (milestone P5.2F) is in bench validation. It runs reliably on the bench; field testing
> is not finished. Set up the CYD first: [INSTALL_CYD.md](INSTALL_CYD.md).

## 1. Hardware

| Role | Board | Sketch | Count |
|---|---|---|---|
| Bridge | Waveshare ESP32-C5 | `nodes/grid_bridge/grid_bridge.ino` | 1 |
| Collector | Seeed Studio XIAO ESP32-C5 | `nodes/grid_node/grid_node.ino` | up to 3 |

Fit the antennas **before** powering any board. All collectors run the same sketch; you do not choose a band per
board, the bridge assigns roles.

## 2. How it works

- Collectors find the bridge over BLE and ask for a job. The bridge hands out a **role** (2.4 GHz Wi-Fi, 5 GHz Wi-Fi
  or BLE) with a **30 s lease**.
- Each collector surveys, uploads the results to the bridge and renews its lease with every exchange. If a
  collector disappears, its lease runs out and the bridge marks that role as uncovered.
- The CYD connects to the bridge, says which **profile** it needs and pulls the survey records.
- After a reboot the bridge waits **40 s** (boot guard: one lease plus 10 s) before handing out new roles, so
  collectors that still hold a valid lease can keep it.

| Profile (chosen by the CYD) | 2.4 GHz / 5 GHz / BLE collectors |
|---|---|
| IDLE (home screens) | 1 / 1 / 1 |
| GRID RUN | 1 / 1 / 1 |
| NET INTEL | 1 / 2 / 0 |
| GHOST SIGNAL | 0 / 0 / 3 |

## 3. Arduino IDE setup

1. Install the [Arduino IDE](https://www.arduino.cc/en/software) (2.x).
2. **Boards Manager:** install **esp32 by Espressif Systems, version 3.3.12** (add
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json` under *Preferences > Additional boards
   manager URLs* if it is not listed).
3. **Library Manager:** install **NimBLE-Arduino by h2zero, version 2.6.0**.

These exact versions are the ones validated on hardware.

## 4. The shared key

Every board and the CYD must use the **same** private key file, `dualcore_key.local.h`. It authenticates every
message; a board with a different key is ignored.

1. If you have not created it yet, do step 3 of [INSTALL_CYD.md](INSTALL_CYD.md). It creates
   `include/dualcore_key.local.h`.
2. Copy that file into both sketch folders:

   ```powershell
   Copy-Item include\dualcore_key.local.h nodes\grid_bridge\
   ```

   ```powershell
   Copy-Item include\dualcore_key.local.h nodes\grid_node\
   ```

3. Never commit, share or paste these files. They are in `.gitignore`. Arduino IDE also copies the key into its
   temporary build folder; delete build folders you created yourself (for example with `--build-path`) when done.

Never make a new key for an existing setup unless you plan to reflash the CYD and every board with it.

## 5. Board settings

Use these **Tools** menu settings. Leave anything not listed at its default.

| Setting | Bridge | Collectors |
|---|---|---|
| Board | ESP32C5 Dev Module | XIAO_ESP32C5 |
| USB CDC On Boot | Disabled | **Enabled** |
| CPU Frequency | 240 MHz | 240 MHz |
| Flash Frequency / Mode | 80 MHz / QIO | 80 MHz / QIO |
| Flash Size | 4MB (32Mb) | 8MB (64Mb) |
| Partition Scheme | Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS) | 8M with spiffs (3MB APP/1.5MB SPIFFS) |
| PSRAM | Disabled | Disabled |
| Upload Speed | 921600 | 921600 |
| Erase All Flash Before Sketch Upload | **Disabled** | **Disabled** |

Keep *Erase All Flash* disabled; it is the validated setting and there is no reason to wipe the boards.

## 6. Flash

1. Bridge: open `nodes/grid_bridge/grid_bridge.ino`, select the bridge's port, **Upload**.
2. Each collector: open `nodes/grid_node/grid_node.ino`, select that collector's port, **Upload**. Repeat for every
   collector with the same sketch and settings.
3. **Close the Serial Monitor** afterwards (see troubleshooting).

The bridge and all collectors must run the same protocol build: a collector refuses a bridge with a different
lease length, so after protocol changes flash the bridge and all collectors together.

## 7. Power on and check

1. Power the bridge, then the collectors, then the CYD. Order is not critical; everything recovers on its own.
2. Within about a minute each collector should have a role. On the CYD, open **SENSE/NET > NET INTEL > ARRAY
   CONTROL** to see the bridge and each collector's role and records. The home screen channel panel shows
   **CYD+ARRAY** and a 5 GHz line once array data flows.

Serial monitor checks (115200 baud), if you want them:

| Board | Healthy lines |
|---|---|
| Bridge | `[BRIDGE] GRID-BRIDGE v2 P5.2F / ONLINE / ... BOOT GUARD=40000 ms`, then every 5 s `[BRIDGE] REGISTRY ... settled=1 unmet=0 workers=3` and a `[BRIDGE] LINK ...` line with `wd_drops=0` |
| Collector | `[NODE] RENEW status=ASSIGNED role=WIFI_5G gen=... lease_ms=30000 bridge=...`, `[NODE] RF COMPLETE ...`, `[NODE] ACK COMPLETE ...` |
| CYD | `[ARRAY HOST] VERIFIED bridge=... settled=1 workers=3 unmet=0 window=LIVE`, `[ARRAY RECORD] COMPLETE ...` |

`unmet` is a bit mask of uncovered roles: 1 = 2.4 GHz, 2 = 5 GHz, 4 = BLE.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| A collector re-registers (`claim=STANDBY/0/0`) when you open or close its serial port | Expected. The XIAO's built-in USB port resets the board when a program opens or closes it. Not an issue in the field. |
| Upload or a capture tool says `Access is denied` | Another program holds the port, usually the Arduino IDE Serial Monitor. Close it. |
| Collectors drop their lease on the bench while plugged into a PC | Fixed in the current collector sketch (serial output never waits for the PC). Reflash collectors built before 2026-12-04. |
| A collector reboots when another board is plugged into the same USB hub | Hub power dip. Use a powered hub or separate ports, or run collectors from power banks. |
| `unmet` stays non-zero | A role has no collector: check that collector is powered, flashed with the same key and in range. In IDLE the bridge does not move other collectors to fill a gap. |
| Nothing connects at all | Same key in all three places (`include/`, `nodes/grid_bridge/`, `nodes/grid_node/`), same build on bridge and collectors, `Erase All Flash` disabled. |
| CYD shows `CYD ONLY` | The CYD has no fresh array data: bridge off, out of range or not settled yet. The CYD keeps working on its own radio. |

## Retired sketches

Do **not** flash `nodes/node_manager`, `nodes/node_collector`, `nodes/node_ble_collector`, `nodes/dual_core_c5` or
`nodes/node_rf_test`. They are earlier designs kept for history and do not work with the current CYD firmware.
