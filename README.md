# ArduHarness

A Windows C++ Dear ImGui launcher for ArduPilot SITL fleets. Its top navigation switches between Platform, Settings, Logs, and Controller pages, with one page visible at a time. Platform shows a fleet list on the left and the selected platform's editor on the right, including per-platform flight mode and arm/disarm controls; Settings contains wind and DIS output configuration; Logs shows tagged stdout and stderr. Controller uses SDL joystick input to send MAVLink RC overrides to a selected running platform while it reports a supported direct-control mode: Manual for Plane and Manual or ACRO for Rover. Copter and Helicopter use ACRO. It supports selecting a USB controller or throttle, mapping and inverting axes, and adjusting the stick deadzone. Enable RC control on the Controller page only after confirming the selected device, platform, and axis mappings.

## SITL executables

Copy the executables into the project's `sitl/bin/` folder. The app expects `ArduPlane.exe`, `ArduCopter.exe`, `ArduHeli.exe`, and `ArduRover.exe` for Plane, Copter, Helicopter, and Boat/Car respectively. Windows filename matching is case-insensitive. Boats and cars both use Rover; set the editable model field to a model supported by your SITL build. See [sitl/bin/README.md](sitl/bin/README.md).

Parameter files are optional. Choose a `.parm` file to pass it as `--defaults`, or leave the field empty to use SITL defaults. Each platform has a unique MAVLink sysID from 1 to 255; ArduHarness passes it to SITL with `--sysid`. The right panel contains logs, global wind settings, and DIS network output settings. Wind values are written into each platform's generated SITL defaults file. SITL telemetry is received locally and each platform can forward MAVLink UDP to its own configured IPv4 address and port. DIS 7 Entity State PDUs can also be published. DIS site and application IDs are configurable; each platform's DIS entity ID matches its MAVLink sysID. The settings are saved with the fleet JSON. Set each platform's home latitude, longitude, altitude in metres, heading, unique MAVLink sysID, and MAVLink network output. The launcher starts each executable directly and does not start MAVProxy or a ground station.

## Build

Source is split by responsibility: `main.cpp` owns the application window and event loop, `config_store.*` reads and writes fleet JSON, `telemetry_bridge.*` handles MAVLink parsing, forwarding, commands, and DIS publishing, `controller.*` manages RC input, `vehicle_types.*` contains platform names, modes, and defaults, and `app_types.h` defines shared data structures.

Requirements: CMake 3.20+, Visual Studio C++ build tools, and an internet connection on the first configure so CMake can fetch Dear ImGui, GLFW, SDL2, nlohmann/json, and Open-DIS C++ (DIS 7).

```powershell
cmake -S . -B out/build/x64-Debug
cmake --build out/build/x64-Debug
```

Run `out/build/x64-Debug/ArduHarness.exe`. If your build uses a different output directory, run the executable from there; the app checks the project `sitl/bin/` folder first and the executable's adjacent `sitl/bin/` folder second.
