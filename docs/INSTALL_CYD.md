# Installing the CYD firmware

This guide builds and flashes the FancyGotchi // Neuromancer firmware onto the Cheap Yellow Display (CYD).
For the optional bridge and collectors, see [NODE_ARRAY.md](NODE_ARRAY.md) after this.

## 1. What you need

- ESP32-2432S028 "Cheap Yellow Display", ILI9341 variant, and a USB data cable
- microSD card, FAT32
- optional: GPS module with 3.3 V UART output (NEO-6M or similar) for GRID RUNNER logging
- a PC with [VS Code](https://code.visualstudio.com/) and the [PlatformIO](https://platformio.org/) extension,
  or the PlatformIO Core CLI
- the USB-serial driver for your CYD (most use a CH340)

## 2. Get the code

```powershell
git clone https://github.com/zomgwaffles/FancyGotchi-Neuromancer-CYD.git
cd FancyGotchi-Neuromancer-CYD
git checkout dev/v0.28
```

## 3. Create the private key

The CYD signs and checks every message to and from the node array with a 32-byte key kept in a local file,
`include/dualcore_key.local.h`. The file is in `.gitignore`. **Never commit it, share it or paste it anywhere.**

- **New setup, no key yet:** run the helper from the repository root. It creates a random key, and it refuses
  to overwrite an existing one:

  ```powershell
  powershell -ExecutionPolicy Bypass -File tools\New-DualCoreKey.ps1
  ```

- **You already have array boards flashed:** do **not** make a new key. Copy your existing
  `dualcore_key.local.h` into `include/`. A new key would lock the CYD out of the boards until every one of them is
  reflashed with it.

Without a key the firmware still builds and runs, but the array link stays disabled.

## 4. Build and flash

The project has one environment, `cyd_ili9341`, with the pins and libraries already set in `platformio.ini`
(TFT_eSPI for the ILI9341, XPT2046 touch, NimBLE-Arduino 2.6.0). A pre-build script generates the screen layout
header automatically.

In VS Code: open the folder, pick the `cyd_ili9341` environment, then **Build** and **Upload**.

From a terminal (replace `COM43` with your CYD's port):

```powershell
pio run -e cyd_ili9341
```

```powershell
pio run -e cyd_ili9341 -t upload --upload-port COM43
```

If the board does not go into download mode on its own, hold **BOOT**, tap **RST**, release **BOOT**, and upload again.
If the serial port goes quiet after an upload, unplug the USB cable and plug it back in.

## 5. SD card

Format the card as FAT32 and insert it before power-on. The firmware creates what it needs:

- `/NEURO0001.CSV`, `/NEURO0002.CSV`, ...: one WiGLE 1.6 CSV per real GRID RUN. Existing files are never overwritten.
- `/NEURO_SIM.CSV`: simulation output, kept apart from real logs.
- an access point database (APDB) used for deduplication and the NET INTEL and channel views.

The SENSE/NET home screen shows the card state (OK, NO SD or SD ERROR).

## 6. GPS wiring (optional)

| GPS pin | CYD |
|---|---|
| TX | IO35 (on the CYD's extension connector) |
| VCC | 3.3 V (check your module accepts 3.3 V) |
| GND | GND |
| RX | not connected |

The firmware reads the GPS at 9600 baud on IO35 and never transmits to it. GRID RUNNER only writes real CSV rows
once the GPS has a valid fix and UTC time. Give the module a clear view of the sky; the first fix can take minutes.

## 7. First boot

1. Power the CYD from USB. Optionally open a serial monitor at **115200** baud to watch the log.
2. **Touch calibration:** if no calibration is stored, a wizard starts. Tap each crosshair and release. You can
   rerun it later by sending `touch calibrate` over serial (`touch status` shows whether it is valid).
3. The device boots into **GRID RUNNER**. Hold the header to switch between **GRID RUNNER** and **SENSE/NET**
   (switching is blocked while a run is active: stop the run first).
4. On **SENSE/NET**, tap the home panel to cycle its views, and use the launcher for **NET INTEL** and
   **GHOST SIGNAL**.

## 8. Web files (DATA VAULT)

DATA VAULT can start a small web server for browsing and downloading SD files:

- it opens a Wi-Fi access point named **`GRID-RUNNER`**
- a fresh random password is created each time it starts and printed on serial:
  `[WEB] WiFi and case login password: ...`
- connect to the access point, open the IP address shown on the CYD (also printed on serial as
  `[WEB] AP ON ssid=GRID-RUNNER ip=...`), and log in as user **`case`** with that password

The web server cannot start during a GRID RUN, and Wi-Fi channel hopping pauses while it is on. Stop it when you
are done.

## Troubleshooting

| Symptom | What to check |
|---|---|
| `NO SD` on the home screen | Card seated, FAT32, inserted before power-on. |
| GRID RUN never logs | GPS wiring (TX to IO35), 3.3 V, outdoors, wait for a fix. Serial shows `[WARDRIVE]` status. |
| Touch is offset | Rerun calibration with `touch calibrate` over serial. |
| Array panels say `CYD ONLY` / `NO SOURCE` | Normal without a node array. With one, see [NODE_ARRAY.md](NODE_ARRAY.md). |
| Upload fails | Correct COM port, data (not charge-only) cable, BOOT + RST sequence, no other program holding the port. |
