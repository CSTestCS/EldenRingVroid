<#
.SYNOPSIS
  Installs an avatar exported by the ER-VRoid configurator and makes it the active avatar.

  1. unpacks <name>.ervroid.zip into mod\avatars\<name>
  2. builds it (tools\build_avatar.exe): rig + meshes + textures
  3. builds the game model (tools\FlverBuilder.exe) from the vanilla template part
  4. selects it in mod\settings.json
#>
param(
  [string]$Package = "",
  [string]$GameDir = ""
)
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Mod = Join-Path $Root "mod"
$Tools = Join-Path $Root "tools"

function Fail($msg) { Write-Host "`nERROR: $msg" -ForegroundColor Red; exit 1 }

if (-not $Package) {
  Add-Type -AssemblyName System.Windows.Forms
  $dlg = New-Object System.Windows.Forms.OpenFileDialog
  $dlg.Filter = "ER-VRoid avatar (*.ervroid.zip)|*.ervroid.zip|Zip files (*.zip)|*.zip"
  $dlg.Title = "Choose the avatar exported from the configurator"
  if ($dlg.ShowDialog() -ne "OK") { exit 0 }
  $Package = $dlg.FileName
}
if (-not (Test-Path $Package)) { Fail "package not found: $Package" }

# ---------------------------------------------------------------- game folder (for the template part and oodle)
function Find-GameDir {
  $candidates = @()
  $steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamPath -ErrorAction SilentlyContinue).SteamPath
  if ($steam) {
    $candidates += Join-Path $steam "steamapps\common\ELDEN RING\Game"
    $vdf = Join-Path $steam "steamapps\libraryfolders.vdf"
    if (Test-Path $vdf) {
      foreach ($m in [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"')) {
        $candidates += Join-Path ($m.Groups[1].Value -replace '\\\\', '\') "steamapps\common\ELDEN RING\Game"
      }
    }
  }
  foreach ($c in $candidates) { if (Test-Path (Join-Path $c "eldenring.exe")) { return $c } }
  return $null
}
if (-not $GameDir) { $GameDir = Find-GameDir }
if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir "eldenring.exe"))) { Fail "Elden Ring not found. Re-run with -GameDir 'C:\...\ELDEN RING\Game'." }
Write-Host "Game: $GameDir"

# ---------------------------------------------------------------- unpack
$tmp = Join-Path $env:TEMP ("ervroid_" + [guid]::NewGuid().ToString("N"))
Expand-Archive -Path $Package -DestinationPath $tmp
$profileFile = Get-ChildItem -Path $tmp -Recurse -Filter avatar.json | Select-Object -First 1
if (-not $profileFile) { Fail "the package has no avatar.json (export it with 'Export mod package')" }
$name = Split-Path -Leaf $profileFile.DirectoryName
$dest = Join-Path $Mod "avatars\$name"
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
New-Item -ItemType Directory -Force -Path (Split-Path $dest) | Out-Null
Move-Item $profileFile.DirectoryName $dest
Remove-Item -Recurse -Force $tmp
Write-Host "Unpacked avatar '$name'"

# ---------------------------------------------------------------- build rig/meshes
& (Join-Path $Tools "build_avatar.exe") $dest --data (Join-Path $Mod "data")
if ($LASTEXITCODE -ne 0) { Fail "building the avatar failed (see messages above)" }

# ---------------------------------------------------------------- build the game model
$classes = Join-Path $Mod "data\material_classes.json"
$templateRel = (Get-Content $classes -Raw | ConvertFrom-Json).template.part
if (-not $templateRel) { Fail "material_classes.json has no template part configured (see docs/REVERSE_ENGINEERING.md, 'Model')" }
$unpacked = Join-Path $GameDir $templateRel
if (-not (Test-Path $unpacked)) { Fail "template part '$templateRel' not found in the game folder. Unpack the game once with UXM Selective Unpacker, then run this again." }
$outPart = Join-Path $Mod ("parts\" + (Split-Path -Leaf $unpacked))
& (Join-Path $Tools "FlverBuilder.exe") build --input (Join-Path $dest "build") --template $unpacked --classes $classes `
  --out $outPart --oodle $GameDir --texconv (Join-Path $Tools "texconv.exe")
if ($LASTEXITCODE -ne 0) { Fail "building the game model failed (see messages above)" }

# ---------------------------------------------------------------- select it
$settingsPath = Join-Path $Mod "settings.json"
$settings = Get-Content $settingsPath -Raw | ConvertFrom-Json
$settings.avatar = $name
$settings | ConvertTo-Json -Depth 5 | Set-Content -Encoding UTF8 $settingsPath
Write-Host "`n'$name' is installed and selected. Launch the game with er-vroid.me3 (F9 toggles the avatar in game)." -ForegroundColor Green
