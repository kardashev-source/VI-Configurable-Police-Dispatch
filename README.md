# Configurable Police Dispatch

A VISE plugin for GTA build `1.0.2.1` that adds a delay to the initial police response. Now you can slow down the cops response. Applies to all incidents/crimes.

[Video preview here]((https://www.youtube.com/watch?v=coeah2vrH4I)

## Behaviour

- Default cooldown: 30 seconds.
- Adjustable in-game from 1–500 seconds with **F7**.
- The first police dispatch attempt during a wanted period starts the timer and is held, so the configured delay is added after vanilla first tries to dispatch.
- All police dispatch attempts are held until the configured delay expires.
- Once the delay expires, police dispatch is fully released: vanilla GTA can send as many units as its normal wanted-level logic requests.
- The timer does not restart after each unit or after another crime during the same wanted period.
- The cooldown resets only after the player returns to wanted level zero; the next wanted period gets a fresh delay.
- No incident IDs, per-crime timers, or queued dispatches.
- Fire and ambulance service dispatches are unaffected.
- Left/Down: -1 second; Right/Up: +1 second; Page Up/Page Down: -/+10 seconds.
- Saves `response_delay_seconds` in `police_response_time.ini` beside the `.asi`.

## Build

```powershell
$proj = "$env:USERPROFILE\Downloads\police-response-time-vise-port8-initial-response-delay\police-response-time-vise"
$sdk = "$env:USERPROFILE\Downloads\VISE-Developer-SDK-0.9.0-windows-x64\VISE-Offline-Luau-0.1.0-windows-x64"
cmake -S $proj -B "$proj\build" -G "Visual Studio 18 2026" -A x64 "-DVISE_SDK_ROOT=$sdk"
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed" }
cmake --build "$proj\build" --config Release
if ($LASTEXITCODE -ne 0) { throw "Compilation failed" }
Get-ChildItem "$proj\build" -Filter police_response_time.asi -Recurse
```

Copy `police_response_time.asi` into `bin\vise\plugins`, replacing the previous version. Keep a backup of the old file.

## Install

Place `police_response_time.asi` into your .asi scripts folder. It might be bin/plugins or bin/vise/plugins. VISE is required.
