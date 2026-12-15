# FancyGotchi // Neuromancer (CYD)

A cyberpunk RF companion for the ESP32 "Cheap Yellow Display" (CYD). It logs Wi-Fi networks with GPS for
wardriving, watches the local radio environment, tracks Bluetooth LE devices you care about, and wraps it
all in a Neuromancer-themed touch interface with a character that reacts to what it sees.

The CYD works **on its own**. You can optionally add a small **node array**: one ESP32-C5 bridge and up to three
ESP32-C5 collectors. The array adds 5 GHz Wi-Fi coverage and dedicated BLE scanning and feeds the results back
to the CYD over Bluetooth.

> **Status:** active development on the `dev/v0.28` branch. The CYD firmware is in daily use. The v2 node array
> (protocol v2, milestone P5.2F) is in bench validation: it works on the bench, but field testing is not finished.
> See [PROJECT_HANDOFF.md](PROJECT_HANDOFF.md) for the detailed record.

## What it does

| Area | What you get |
|---|---|
| **GRID RUNNER** | Wardriving runs: Wi-Fi networks logged with GPS position to WiGLE 1.6 CSV files on the SD card. Shows run stats, satellites, speed and a live summary. A run only logs real data with a valid GPS fix. |
| **SENSE/NET** | A home screen with tap-to-cycle panels (RF alerts, channels 1-6 / 7-11 with per-channel AP counts, best signal, frames and disconnects, a 5 GHz line when the array covers it, system status) and a launcher. |
| **NET INTEL** | Live access points, the local link, and ARRAY CONTROL (bridge, collectors, roles, record flow). |
| **GHOST SIGNAL** | BLE watchlist: enroll devices you own, see when they appear, disappear or come back, with an event log. |
| **DATA VAULT** | SD card file management, a Wi-Fi web file browser (`GRID-RUNNER` access point), and optional CSV upload. |
| **Character** | Moods, idle behaviours and Neuromancer flavour text driven by what the device observes. |

Everything is passive: the device listens and records. It does not transmit attacks or deauth frames.

## Hardware

**Required (CYD only)**
- ESP32-2432S028 "Cheap Yellow Display", ILI9341 variant (2.8" 320x240 touchscreen, XPT2046 touch, microSD slot)
- microSD card (FAT32)
- GPS module with 3.3 V UART output, for example a NEO-6M (only needed for GRID RUNNER logging)

**Optional node array**
- 1 x Waveshare ESP32-C5 board: the **bridge**
- up to 3 x Seeed Studio XIAO ESP32-C5: the **collectors** (2.4 GHz Wi-Fi, 5 GHz Wi-Fi, BLE)
- antennas for each C5 board, USB power for each (power banks are fine)

## How the pieces fit

```
  XIAO C5 collector (2.4 GHz) --+
  XIAO C5 collector (5 GHz)  ---+-- BLE --> Waveshare C5 bridge <-- BLE --> CYD
  XIAO C5 collector (BLE)    ---+          (assigns jobs, stores       (chooses the profile,
                                            surveys, 30 s leases)       pulls the records)
```

The CYD tells the bridge which **profile** it needs (IDLE, GRID RUN, NET INTEL or GHOST). The bridge assigns each
collector a role for that profile, collectors survey and upload, and the CYD pulls the records and merges them
with its own radio's view. If the array is missing, the CYD screens fall back to the CYD's own radio.

## Quick start

1. **CYD:** follow [docs/INSTALL_CYD.md](docs/INSTALL_CYD.md) (PlatformIO build, SD card, GPS wiring, first boot).
2. **Node array (optional):** follow [docs/NODE_ARRAY.md](docs/NODE_ARRAY.md) (shared key, Arduino IDE settings,
   flashing the bridge and collectors, checking it works).

Both guides use the same private key file. The CYD and every array board must share it, and it must never be
committed or shared.

## Repository layout

| Path | Contents |
|---|---|
| `src/`, `include/` | CYD firmware (PlatformIO project, `platformio.ini`) |
| `nodes/grid_bridge/` | Bridge sketch (Arduino IDE) |
| `nodes/grid_node/` | Collector sketch (Arduino IDE), the same sketch on every collector |
| `nodes/PROTOCOL_V2.md` | Array protocol v2 reference |
| `tools/*_test.cpp` | Host-side test fixtures for the shared logic |
| `tools/sync_node_headers.py` | Copies shared headers from `include/` into the sketch folders (`--check` to verify) |
| `tools/New-DualCoreKey.ps1` | Creates the private key file if none exists |
| `PROJECT_HANDOFF.md`, `DEVELOPMENT_QUEUE.md` | Development log and roadmap |

**Retired sketches, do not flash:** `nodes/node_manager`, `nodes/node_collector`, `nodes/node_ble_collector`,
`nodes/dual_core_c5`, `nodes/node_rf_test`. They are kept for history only and do not work with the current CYD.

## Use it responsibly

This is a passive receiver, but logging networks and devices still carries legal and ethical obligations that
vary by country. Only enroll Bluetooth devices you own or have permission to track, respect local radio and
privacy laws, and do not upload data you are not allowed to share.
