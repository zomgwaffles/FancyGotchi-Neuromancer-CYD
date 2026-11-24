FancyGotchi // Neuromancer V0.14 GPS35 integration patch

Source: user's uploaded FancyGotchi-Neuromancer-CYD.zip
This is a minimal 3-file overlay, NOT a full replacement project.

Copy to C:\Users\zomgw\Documents\GitHub\FancyGotchi-Neuromancer-CYD\
- include/fg_gps.h (enable hardware GPS UART)
- src/fg_gps.cpp (RX GPIO35, TX disabled, baud 9600)
- src/fg_wardrive.cpp (correct GPS logging diagnostics and WiGLE appRelease metadata)

GPS wiring: NEO-6M TX -> IO35; VCC -> verified 3.3V; GND -> GND; GPS RX unconnected.
Existing display, main.cpp, animations, storage, and AP code remain untouched.
Valid GPS satellite fix and UTC required before real WiGLE logging starts.
This patch has not been hardware tested or compiled in this environment.
