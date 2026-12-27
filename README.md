# Configurable Police Dispatch

A VISE plugin for GTA build `1.0.2.1` that adds a configurable delay to
the initial police response. Slow down police dispatch across all
incidents and crimes.

[Video preview](https://www.youtube.com/watch?v=zvKkI-RyCbM)

## Dispatch Behaviour

-   Default initial response delay: 30 seconds.
-   Adjustable in-game from 1--500 seconds.
-   The initial response delay starts when a wanted period is detected.
-   Police dispatch attempts are held until the configured delay
    expires.
-   Once the delay expires, police dispatch is fully released. Vanilla
    GTA can send as many units as its normal wanted-level logic
    requests.
-   The initial response delay does not restart after each unit or after
    another crime during the same heat period.
-   Fire and ambulance service dispatches are unaffected.
-   No incident IDs, per-crime timers, or queued dispatches.

## Heat Management

-   Configurable automatic Heat Reset Timer: 0--500 seconds.
-   Set the timer to `0` to disable automatic heat resetting.
-   When enabled, the timer automatically clears the player's wanted
    level after the configured duration.
-   Manual **Clear Heat** command available by pressing `C` while the
    menu is open.
-   Temporary zero wanted-level readings do not reset an active heat
    period or restart the initial response delay.
-   Once heat is successfully cleared, the system resets and the next
    wanted period gets a fresh initial response delay.

## In-Game Controls

-   **F7:** Open/close configuration menu (default key).
-   **Tab:** Switch between configuration settings.
-   **Left/Down:** Decrease selected setting by 1 second.
-   **Right/Up:** Increase selected setting by 1 second.
-   **Page Down:** Decrease selected setting by 10 seconds.
-   **Page Up:** Increase selected setting by 10 seconds.
-   **C:** Clear Heat (while the menu is open).

The menu key can be changed through the INI configuration file.

## Configuration

Settings are saved in `police_response_time.ini` beside the `.asi` file.

``` ini
response_delay_seconds=30
heat_reset_seconds=0
menu_key=F7
```

-   `response_delay_seconds`: Initial police response delay (1--500
    seconds).
-   `heat_reset_seconds`: Automatic heat reset timer (0--500 seconds; 0
    disables it).
-   `menu_key`: Key used to open the configuration menu.

## Build

Requirements: - Visual Studio 2026 Build Tools - CMake - VISE Developer
SDK 0.9.0

``` powershell
$proj = "$env:USERPROFILE\Downloads\police-response-time-vise-port12-heat-reset-fixed\police-response-time-vise"
$sdk = "$env:USERPROFILE\Downloads\VISE-Developer-SDK-0.9.0-windows-x64\VISE-Offline-Luau-0.1.0-windows-x64"

cmake -S $proj -B "$proj\build" -G "Visual Studio 18 2026" -A x64 "-DVISE_SDK_ROOT=$sdk"
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed" }

cmake --build "$proj\build" --config Release
if ($LASTEXITCODE -ne 0) { throw "Compilation failed" }

Get-ChildItem "$proj\build" -Filter police_response_time.asi -Recurse
```

## Installation

1.  Make sure VISE is installed.
2.  Place `police_response_time.asi` into `bin\vise\plugins`.
3.  Replace any previous version of the plugin.
4.  Launch the game.

Keep a backup of your previous `.asi` file in case you need to revert.
