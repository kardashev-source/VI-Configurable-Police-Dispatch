# Police Response Time — VISE global cooldown port 0.7.0

A VISE plugin for GTA build `1.0.2.1` that applies one shared cooldown to police service dispatches.

## Behaviour

* Default cooldown: 30 seconds.
* Adjustable in-game from 1–500 seconds with **F7**.
* The first police dispatch attempt starts the global timer and is held.
* While the timer is running, all police dispatch attempts are held, regardless of crime or incident.
* When the timer expires, one police dispatch attempt is allowed and starts the next cooldown.
* No incident IDs, per-crime timers, or queued dispatches.
* Fire and ambulance service dispatches are unaffected.
* Left/Down: -1 second; Right/Up: +1 second; Page Up/Page Down: -/+10 seconds.
* Saves `response\\\_delay\\\_seconds` in `police\\\_response\\\_time.ini` beside the `.asi`.

## Build

```powershell
$proj = "$env:USERPROFILE\\\\Downloads\\\\police-response-time-vise-port7-global-cooldown\\\\police-response-time-vise"
$sdk = "$env:USERPROFILE\\\\Downloads\\\\VISE-Developer-SDK-0.9.0-windows-x64\\\\VISE-Offline-Luau-0.1.0-windows-x64"
cmake -S $proj -B "$proj\\\\build" -G "Visual Studio 18 2026" -A x64 "-DVISE\\\_SDK\\\_ROOT=$sdk"
if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed" }
cmake --build "$proj\\\\build" --config Release
if ($LASTEXITCODE -ne 0) { throw "Compilation failed" }
Get-ChildItem "$proj\\\\build" -Filter police\\\_response\\\_time.asi -Recurse
```

Copy `police\\\_response\\\_time.asi` into `bin\\\\vise\\\\plugins`, replacing the previous version. Keep a backup of the old file.

## Install

Put police_response_time.asi into the folder with all your asi plugins. It might be bin/plugins or bin/vise/plugins. VISE is required.
