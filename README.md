# ArduHarness

A Windows C++ Dear ImGui launcher for ArduPilot SITL fleets. It uses one borderless application view with a custom top bar. The fleet page shows compact platform cards; selecting a card opens its editor in the same left-side area while the live output stays visible on the right. stdout and stderr lines are tagged with the platform name.

## SITL executables

Copy the executables into the project's `sitl/bin/` folder. The app expects `ArduPlane.exe`, `ArduCopter.exe`, `ArduHeli.exe`, and `ArduRover.exe` for Plane, Copter, Helicopter, and Boat/Car respectively. Windows filename matching is case-insensitive. Boats and cars both use Rover; set the editable model field to a model supported by your SITL build. See [sitl/bin/README.md](sitl/bin/README.md).

Parameter files are optional. Choose a `.parm` file to pass it as `--defaults`, or leave the field empty to let the executable load its built-in defaults. The right-hand panel is split between logs and global wind settings. Wind speed, direction, and gust/turbulence settings are written into each platform's generated SITL defaults file when it starts; the settings are saved with the fleet JSON. Each platform can send MAVLink over UDP to its configured IPv4 address and port (enabled by default at `127.0.0.1:14550`); turn this off to keep the executable's default serial transport. Set each platform's home latitude, longitude, altitude in metres, heading in degrees, and unique SITL instance number. UDP uses ArduPilot's `--serial0=udpclient:<IP>:<port>` transport. The launcher starts each executable directly and saves/reopens the full fleet as JSON. It does not start MAVProxy or a ground station.

## Build

Requirements: CMake 3.20+, Visual Studio C++ build tools, and an internet connection on the first configure so CMake can fetch Dear ImGui, GLFW, and nlohmann/json.

```powershell
cmake -S . -B out/build/x64-Debug
cmake --build out/build/x64-Debug
```

Run `out/build/x64-Debug/ArduHarness.exe`. If your build uses a different output directory, run the executable from there; the app checks the project `sitl/bin/` folder first and the executable's adjacent `sitl/bin/` folder second.
