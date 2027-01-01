# Installs, updates and uninstalls silently, and checks the result. Used by GitHub Actions.
# Refuses to run where TV Toggle is already installed, so it can't remove a copy that is in use.
param([Parameter(Mandatory)][string]$Setup)
$ErrorActionPreference = 'Stop'
$app = "$env:LOCALAPPDATA\Programs\TV Toggle"
$desktop = Join-Path ([Environment]::GetFolderPath('Desktop')) 'TV Toggle.lnk'
$start = Join-Path ([Environment]::GetFolderPath('Programs')) 'TV Toggle.lnk'
if (Test-Path $app) { throw "TV Toggle is already installed in $app." }

function Assert($condition, $what) { if (-not $condition) { throw "FAIL  $what" }; "PASS  $what" }
function Invoke-Setup($file, $arguments) {
    $p = Start-Process $file $arguments -PassThru -Wait
    if ($p.ExitCode) { throw "$file exited with $($p.ExitCode)" }
}
$silent = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'

Invoke-Setup $Setup $silent
Assert ((Test-Path "$app\TvToggle.exe") -and (Test-Path "$app\TvToggleMenu.dll")) 'installed in AppData'
Assert (Test-Path $start) 'Start menu shortcut'
Assert (-not (Test-Path $desktop)) 'no desktop shortcut unless asked'

Set-Content "$app\TvToggle.ini" '; settings'
$held = [IO.File]::Open("$app\TvToggleMenu.dll", 'Open', 'Read', 'Read, Delete')  # as if Explorer had it loaded
try { Invoke-Setup $Setup ($silent + '/TASKS=desktopicon') } finally { $held.Dispose() }
Assert (Test-Path "$app\TvToggleMenu.dll") 'updated while the menu DLL was in use'
Assert (Test-Path "$app\TvToggle.ini") 'settings kept when updating'
Assert (Test-Path $desktop) 'desktop shortcut when asked'

Invoke-Setup "$app\unins000.exe" $silent
for ($i = 0; $i -lt 40 -and (Test-Path $app); $i++) { Start-Sleep -Milliseconds 250 }  # it finishes from a temporary copy
Assert (-not (Test-Path $app)) 'uninstalled completely'
Assert (-not (Test-Path $start) -and -not (Test-Path $desktop)) 'shortcuts removed'
