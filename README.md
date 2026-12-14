# ArduHarness

A Windows C++ Dear ImGui launcher for ArduPilot SITL fleets. It uses one borderless application view with a custom top bar. The fleet page shows compact platform cards; selecting a card opens its editor in the same left-side area while the live output stays visible on the right. stdout and stderr lines are tagged with the platform name.

## SITL executables

Copy the executables into the project's `sitl/bin/` folder. The app expects `ArduPlane.exe`, `ArduCopter.exe`, `ArduHeli.exe`, and `ArduRover.exe` for Plane, Copter, Helicopter, and Boat/Car respectively. Windows filename matching is case-insensitive. Boats and cars both use Rover; set the editable model field to a model supported by your SITL build. See [sitl/bin/README.md](sitl/bin/README.md).

Parameter files are optional. Choose a `.parm` file to pass it as `--defaults`, or leave the field empty (or click **Use SITL defaults**) to let the executable load its built-in defaults. Set each platform's home latitude, longitude, altitude in metres, heading in degrees, and unique SITL instance number. The launcher starts each executable directly and saves/reopens the full fleet as JSON. It does not start MAVProxy or a ground station.

## Build

Requirements: CMake 3.20+, Visual Studio C++ build tools, and an internet connection on the first configure so CMake can fetch Dear ImGui, GLFW, and nlohmann/json.

```powershell
cmake -S . -B out/build/x64-Debug
cmake --build out/build/x64-Debug
```

Run `out/build/x64-Debug/ArduHarness.exe`. If your build uses a different output directory, run the executable from there; the app checks the project `sitl/bin/` folder first and the executable's adjacent `sitl/bin/` folder second.
