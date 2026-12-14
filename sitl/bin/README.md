# SITL executables

Place the ArduPilot SITL `.exe` files in this folder. The launcher looks for:

| Vehicle selection | Executable |
| --- | --- |
| Plane | `ArduPlane.exe` |
| Copter | `ArduCopter.exe` |
| Helicopter | `ArduHeli.exe` |
| Boat | `ArduRover.exe` |
| Car / Rover | `ArduRover.exe` |

Boats and cars use the Rover executable; their selected simulation model distinguishes them. The model names are editable in the app because available models depend on how your SITL executable was built.

The app starts each executable directly with `--model`, `--home`, and `--instance`. A selected parameter file is passed as `--defaults`; leaving it empty uses defaults embedded in the SITL executable. Give every vehicle a different instance number so SITL assigns separate ports. Each vehicle also gets its own working folder under `sitl/instances/` for its local SITL state and logs.
