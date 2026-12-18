# N64 Gate Input

N64 Gate Input is an input plugin for Rosalie's Mupen GUI (RMG) that calibrates and corrects the analog stick gate of an N64 controller. It supports USB controllers and adapters recognized by SDL.

## Requirements

- Rosalie's Mupen GUI v0.9.1 for Windows x64.
- A supported USB controller or adapter recognized by SDL.
- The SDL library included with the emulator.

## Installation

1. Download the Windows x64 ZIP from the repository's **Releases** page.
2. Close RMG and extract the ZIP.
3. Copy `N64GateInput.dll` to the directory containing `RMG-Input.dll`. Do not replace the original plugin.
4. Open RMG and go to **Settings > Settings > Plugins**.
5. Select **N64 Gate Input** as the input plugin and apply.
6. Open **Settings > Input** (Ctrl+I).

## Controller setup

1. Connect your controller and select the physical USB device. Click **Refresh** if it is not listed.
2. Choose the horizontal and vertical stick axes. Move the stick and verify the Physical preview.
3. Click each button binding, then press the corresponding physical input. Shift+click clears a binding.
4. Select a gate style:

| Gate style | Cardinal | Diagonal (per axis) |
| --- | ---: | ---: |
| OEM (Mimi) | 85 | 70 |
| Hori Pad Mini (Mimi) | 100 | 75 |
| Custom | Adjustable | Adjustable |

The OEM and Hori presets match the reference values in [Mimi's Controller Test ROM](https://github.com/wermipls/mimi). Start with a 0% deadzone and **Enable correction** checked.

## Calibration

1. Click **Start calibration**.
2. Hold each requested position steady, then click **Capture** or tap F8. Capture all nine positions in order:
   1. Center (stick fully released)
   2. Up
   3. Up-right
   4. Right
   5. Down-right
   6. Down
   7. Down-left
   8. Left
   9. Up-left

   For the eight gate positions, hold the stick fully against the corresponding physical notch.
3. Verify the corrected preview, then click **Save**.
4. Start a ROM and test the stick and buttons. Mimi's Controller Test ROM can be used to compare against the selected gate.

## How correction works

Calibration records the neutral position and eight physical gate notches. The measured gate is divided into eight triangular sectors, each formed by the center and two adjacent notches.

The plugin uses piecewise-linear 2D interpolation with barycentric coordinates to map each measured sector to its corresponding sector on the selected target gate. It preserves relative position within each sector while correcting both angle and magnitude. Inputs beyond the calibrated edge are projected onto the target boundary. An optional deadzone rescales the radial fraction, and the final output is rounded to signed integer N64 stick coordinates.

The correction is deterministic: it uses only the current physical stick position and saved calibration. It does not use input smoothing, direction snapping, prediction, macros or game-state-dependent processing.

The core algorithm is in [`src/gate.hpp`](src/gate.hpp), with mathematical and profile tests in [`tests/gate_test.cpp`](tests/gate_test.cpp).

## Saved settings

Settings and calibration are stored in:

```text
%LOCALAPPDATA%\N64GateInput\controller.cfg
```

Changing the gate style does not require recalibrating the same physical controller. Recalibrate when changing controllers. Existing settings are retained when replacing the DLL.

## Troubleshooting

- If the plugin is missing, verify the DLL location and that RMG is the official Windows x64 version.
- If the controller is not detected, reconnect it and click Refresh.
- If calibration is rejected, check the X/Y axis selection and repeat all nine captures in the displayed order.
- To revert, select the original RMG input plugin.

Current support: Player 1 only. Controller Pak, rumble, transfer pak and VRU features are not supported.

## Building from source

The plugin uses C++17, the Mupen64Plus plugin API and the Windows API. The required Mupen64Plus API headers are included in `vendor/`. SDL is loaded dynamically at runtime from RMG's environment, so its development headers are not required to compile the plugin.

### Windows x64

Install CMake 3.16 or later and Visual Studio 2022 (or its Build Tools) with the Desktop development with C++ workload. From the repository root, run:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target N64GateInput
```

The compiled plugin will be at `build/Release/N64GateInput.dll`. Install it using the instructions above.

### Running the tests

Use a Debug configuration so the test assertions remain enabled:

```powershell
cmake --build build --config Debug --target gate_test
ctest --test-dir build -C Debug --output-on-failure
```

On Linux, the platform-independent gate and profile tests can also be compiled and run directly with a C++17 compiler:

```sh
g++ -std=c++17 -O2 -Wall -Wextra -Werror tests/gate_test.cpp -o /tmp/n64gate_test
/tmp/n64gate_test
```

## License

GPL-2.0-or-later. See [LICENSE.txt](LICENSE.txt). The included Mupen64Plus headers retain their original license and copyright notices.
