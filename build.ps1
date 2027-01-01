# Builds dist\TvToggle.exe and dist\TvToggleMenu.dll. Needs Visual Studio with C++ and the Windows SDK.
#   .\build.ps1                     build
#   .\build.ps1 -Test               ... and run the checks in tests\ that change nothing
#   .\build.ps1 -Installer          ... and make dist\TvToggle-Setup-<version>.exe (needs Inno Setup 6.6 or later)
#   .\build.ps1 -Version 1.2.3      version number to stamp on the files
#   .\build.ps1 -NewPackage         make a new menu package and certificate (after editing package\AppxManifest.xml)
param([string]$Version = '0.0.0', [switch]$Test, [switch]$Installer, [switch]$NewPackage)
$ErrorActionPreference = 'Stop'
if ($Version -notmatch '^\d{1,4}\.\d{1,4}\.\d{1,4}$') { throw "Version must look like 1.2.3, not '$Version'." }
Set-Location $PSScriptRoot

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with the C++ tools was not found.' }
$env:PATH += ";$(Split-Path $vswhere)"
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
}
function Invoke-Tool {
    $rest = @($args | Select-Object -Skip 1)
    & $args[0] @rest
    if ($LASTEXITCODE) { throw "$($args[0]) failed ($LASTEXITCODE)" }
}

New-Item -ItemType Directory -Force build\obj, build\package, build\tests, dist | Out-Null
"#define VERSION_NUMBERS $($Version -replace '\.', ','),0", "#define VERSION_TEXT `"$Version`"" | Set-Content build\obj\version.h -Encoding Ascii

# The menu package is signed with a certificate made here, for this one package. Its private key is
# thrown away straight after signing, so nobody can use the certificate to sign anything else.
# The package is kept between builds: a new certificate means trusting it again.
if ($NewPackage -or -not (Test-Path build\package\TvToggle.msix) -or -not (Test-Path build\package\TvToggle.cer)) {
    $root = Join-Path $PWD 'build\package\files'
    New-Item -ItemType Directory -Force "$root\Assets" | Out-Null
    Copy-Item package\AppxManifest.xml $root -Force
    Copy-Item assets\Logo44.png, assets\Logo150.png "$root\Assets" -Force
    $msix = Join-Path $PWD 'build\package\TvToggle.msix'
    Invoke-Tool makeappx pack /o /nv /d $root /p $msix | Out-Null

    $publisher = ([xml](Get-Content package\AppxManifest.xml)).Package.Identity.Publisher
    $key = New-Object System.Security.Cryptography.RSACng 3072
    $request = New-Object System.Security.Cryptography.X509Certificates.CertificateRequest $publisher, $key, 'SHA256', ([System.Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $usage = New-Object System.Security.Cryptography.OidCollection
    [void]$usage.Add((New-Object System.Security.Cryptography.Oid '1.3.6.1.5.5.7.3.3'))  # code signing only
    $request.CertificateExtensions.Add((New-Object System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension $usage, $true))
    $request.CertificateExtensions.Add((New-Object System.Security.Cryptography.X509Certificates.X509BasicConstraintsExtension $false, $false, 0, $true))
    $request.CertificateExtensions.Add((New-Object System.Security.Cryptography.X509Certificates.X509KeyUsageExtension 'DigitalSignature', $true))
    $cert = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddYears(20))
    $password = [guid]::NewGuid().ToString('N')
    $pfx = Join-Path $PWD 'build\package\signing.pfx'
    try {
        [IO.File]::WriteAllBytes($pfx, $cert.Export('Pfx', $password))
        Invoke-Tool signtool sign /q /fd SHA256 /f $pfx /p $password $msix
    } finally { Remove-Item $pfx -Force -ErrorAction SilentlyContinue }
    [IO.File]::WriteAllBytes((Join-Path $PWD 'build\package\TvToggle.cer'), $cert.Export('Cert'))
}

# Files in use can't be overwritten, but they can be renamed out of the way.
$built = Join-Path $PWD 'dist\TvToggle.exe'  # an installed copy is none of our business
if (Get-Process TvToggle -ErrorAction SilentlyContinue | Where-Object Path -eq $built) { Start-Process $built --quit -Wait }
Remove-Item dist\*.old -Force -ErrorAction SilentlyContinue
foreach ($file in 'TvToggle.exe', 'TvToggleMenu.dll') {
    if (Test-Path "dist\$file") {
        try { Remove-Item "dist\$file" -Force } catch { Move-Item "dist\$file" "dist\$file.$(Get-Random).old" }
    }
}

$flags = '/nologo', '/std:c++20', '/EHsc', '/W4', '/wd4324', '/permissive-', '/utf-8', '/O1', '/GL', '/Gy', '/MT', '/guard:cf', '/MP',
    '/DUNICODE', '/D_UNICODE', '/DNOMINMAX', '/DWIN32_LEAN_AND_MEAN', '/D_WIN32_WINNT=0x0A00', '/DNTDDI_VERSION=NTDDI_WIN10_NI'
$link = '/link', '/LTCG', '/OPT:REF', '/OPT:ICF', '/guard:cf', '/CETCOMPAT'
$system = 'user32.lib', 'gdi32.lib', 'advapi32.lib', 'shell32.lib', 'shlwapi.lib', 'ole32.lib', 'crypt32.lib'

Invoke-Tool rc /nologo /i build\obj /fo build\obj\app.res src\app.rc
$exe = 'main', 'switcher', 'helper', 'settings', 'menu_package', 'ui', 'display', 'config', 'controller', 'tv' | ForEach-Object { "src\$_.cpp" }
Invoke-Tool cl @flags /Fobuild\obj\ /Fedist\TvToggle.exe @exe build\obj\app.res @link /SUBSYSTEM:WINDOWS /MANIFEST:NO @system `
    comctl32.lib uxtheme.lib dwmapi.lib gdiplus.lib winhttp.lib ws2_32.lib iphlpapi.lib cfgmgr32.lib hid.lib windowsapp.lib
Invoke-Tool cl @flags /LD /Fobuild\obj\ /Fedist\TvToggleMenu.dll src\menu_dll.cpp src\display.cpp src\config.cpp @link `
    runtimeobject.lib /DEF:src\menu_dll.def /IMPLIB:build\obj\TvToggleMenu.lib @system

if ($Test) {
    $flags = '/nologo', '/std:c++20', '/EHsc', '/W4', '/permissive-', '/utf-8', '/DUNICODE', '/D_UNICODE', '/DNOMINMAX', '/Fobuild\tests\'
    Invoke-Tool cl @flags /Febuild\tests\display_check.exe tests\display_check.cpp src\display.cpp user32.lib
    Invoke-Tool cl @flags /Febuild\tests\menu_check.exe tests\menu_check.cpp ole32.lib shell32.lib user32.lib
    # These two are only built here. Run them with:
    #   python tests\switch_check.py build\tests\switch_check.exe
    #   python tests\helper_check.py build\tests\helper_check.exe
    Invoke-Tool cl @flags /DWIN32_LEAN_AND_MEAN /Febuild\tests\switch_check.exe tests\switch_check.cpp src\config.cpp src\tv.cpp src\ui.cpp user32.lib gdi32.lib `
        advapi32.lib crypt32.lib comctl32.lib uxtheme.lib dwmapi.lib gdiplus.lib winhttp.lib ws2_32.lib iphlpapi.lib
    Invoke-Tool cl @flags /DWIN32_LEAN_AND_MEAN /Febuild\tests\helper_check.exe tests\helper_check.cpp src\config.cpp src\display.cpp src\tv.cpp user32.lib `
        advapi32.lib crypt32.lib winhttp.lib ws2_32.lib iphlpapi.lib hid.lib
    Invoke-Tool build\tests\display_check.exe
    Invoke-Tool build\tests\menu_check.exe dist\TvToggleMenu.dll
}

if ($Installer) {
    $iscc = Get-Item "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 was not found. Get it from https://jrsoftware.org/isinfo.php' }
    Invoke-Tool $iscc.FullName /Qp "/DAppVersion=$Version" installer\TvToggle.iss
}
Get-Item dist\TvToggle.exe, dist\TvToggleMenu.dll, "dist\TvToggle-Setup-$Version.exe" -ErrorAction SilentlyContinue | Select-Object Name, Length
