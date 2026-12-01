# Windows-only end-to-end test of ER-VRoid.exe (used by CI):
# fake game folder + fake ersc.dll + the real er_vroid.dll.
param([Parameter(Mandatory)] [string]$Build)   # folder with ER-VRoid.exe, er_vroid.dll, fakegame.exe, fakeersc.dll
$ErrorActionPreference = "Stop"
$repo = Resolve-Path "$PSScriptRoot\..\.."
$t = Join-Path $env:RUNNER_TEMP "launcher_test"
if (Test-Path $t) { Remove-Item -Recurse -Force $t }
New-Item -ItemType Directory -Force "$t\game", "$t\rel\SeamlessCoop", "$t\rel\mod\data" | Out-Null
Copy-Item "$Build\fakegame.exe" "$t\game\eldenring.exe"
Copy-Item "$Build\fakeersc.dll" "$t\rel\SeamlessCoop\ersc.dll"
Copy-Item "$Build\ER-VRoid.exe" "$t\rel\"
Copy-Item "$Build\er_vroid.dll" "$t\rel\mod\"
Copy-Item "$repo\runtime\data\*.json" "$t\rel\mod\data\"
$settings = Get-Content "$repo\install\settings.default.json" -Raw | ConvertFrom-Json
$settings | Add-Member -NotePropertyName gameDir -NotePropertyValue "$t\game"
$settings | ConvertTo-Json | Set-Content "$t\rel\mod\settings.json"

function Check($cond, $msg) { if ($cond) { Write-Host "ok   $msg" } else { Write-Host "FAIL $msg"; $script:failed = $true } }
$failed = $false

# 1. normal launch: both DLLs loaded before the game's main(), Steam app id set
$p = Start-Process -FilePath "$t\rel\ER-VRoid.exe" -ArgumentList "--quiet" -Wait -PassThru
Check ($p.ExitCode -eq 0) "launcher exit code $($p.ExitCode)"
Get-Content "$t\rel\launcher.log" | ForEach-Object { "    $_" }
Start-Sleep -Seconds 6
$report = Get-Content "$t\game\fakegame_report.txt" -Raw
Check ($report -match "ersc_loaded_at_main=1") "ersc.dll loaded before the game started"
Check ($report -match "er_vroid_loaded_at_main=1") "er_vroid.dll loaded before the game started"
Check ($report -match "SteamAppId=1245620") "SteamAppId passed to the game"
$log = Get-Content "$t\rel\mod\er_vroid.log" -Raw
Check ($log -match "Seamless Co-op detected") "er_vroid.dll saw Seamless Co-op"
Get-Content "$t\rel\mod\er_vroid.log" | Select-Object -First 6 | ForEach-Object { "    $_" }

# 2. Seamless missing: launcher refuses, game never starts
Remove-Item "$t\game\fakegame_report.txt"
Remove-Item "$t\rel\SeamlessCoop\ersc.dll"
$p = Start-Process -FilePath "$t\rel\ER-VRoid.exe" -ArgumentList "--quiet" -Wait -PassThru
Check ($p.ExitCode -ne 0) "refuses to launch without Seamless Co-op"
Start-Sleep -Seconds 2
Check (-not (Test-Path "$t\game\fakegame_report.txt")) "game not started without Seamless Co-op"

if ($failed) { exit 1 } else { Write-Host "all launcher checks passed" }
