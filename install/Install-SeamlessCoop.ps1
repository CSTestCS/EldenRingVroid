<#
.SYNOPSIS
  Installs Seamless Co-op into the ER-VRoid folder so er-vroid.me3 can load it together with ER-VRoid.

  Copies SeamlessCoop\ (ersc.dll, locale, crashpad, ersc_settings.ini) from the official Seamless Co-op zip.
  An existing ersc_settings.ini (your password, scaling, save extension) is kept. ersc_launcher.exe is not
  needed: er-vroid.me3 / Mod Engine 2 launch the game without Easy Anti-Cheat and load ersc.dll themselves.
#>
param([string]$Package = "")
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
function Fail($msg) { Write-Host "`nERROR: $msg" -ForegroundColor Red; exit 1 }

if (-not $Package) {
  Add-Type -AssemblyName System.Windows.Forms
  $dlg = New-Object System.Windows.Forms.OpenFileDialog
  $dlg.Filter = "Seamless Co-op zip (*.zip)|*.zip"
  $dlg.Title = "Choose the Seamless Co-op zip downloaded from Nexus Mods"
  if ($dlg.ShowDialog() -ne "OK") { exit 0 }
  $Package = $dlg.FileName
}
if (-not (Test-Path $Package)) { Fail "file not found: $Package" }

$tmp = Join-Path $env:TEMP ("ersc_" + [guid]::NewGuid().ToString("N"))
Expand-Archive -Path $Package -DestinationPath $tmp
$dll = Get-ChildItem -Path $tmp -Recurse -Filter ersc.dll | Select-Object -First 1
if (-not $dll) { Remove-Item -Recurse -Force $tmp; Fail "this zip does not contain SeamlessCoop\ersc.dll" }

$dest = Join-Path $Root "SeamlessCoop"
$keepIni = Join-Path $dest "ersc_settings.ini"
$savedIni = $null
if (Test-Path $keepIni) { $savedIni = Get-Content $keepIni -Raw }
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
Copy-Item -Recurse $dll.DirectoryName $dest
if ($savedIni) { Set-Content -NoNewline -Path $keepIni -Value $savedIni; Write-Host "Kept your existing ersc_settings.ini" }
Remove-Item -Recurse -Force $tmp

$ini = Get-Content (Join-Path $dest "ersc_settings.ini") -Raw
$ext = if ($ini -match "save_file_extension\s*=\s*(\S+)") { $Matches[1] } else { "co2" }
Write-Host "`nSeamless Co-op installed to $dest" -ForegroundColor Green
Write-Host "Saves use the .$ext extension (separate from your vanilla .sl2 save)."
Write-Host "Set a session password in SeamlessCoop\ersc_settings.ini (cooppassword) before playing together."
Write-Host "Launch with er-vroid.me3 - not with Steam and not with ersc_launcher.exe."
