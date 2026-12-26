<#
.SYNOPSIS
    Builds a whole release of Taller Matrix Harris, from the source code to the
    two files to attach to the GitHub release.

.DESCRIPTION
    1. Reads the version from the repository's CMakeLists.txt (project VERSION)
       and checks it has not been released already.
    2. Builds the Release configuration (out\build\x64-release).
    3. Fills installer\deploy: the executable, WinSparkle.dll and what
       windeployqt adds (Qt's DLLs, plugins, translations), and checks that
       every DLL they need will be on the user's PC.
    4. Compiles installer\TallerMatrixHarris.iss with Inno Setup.
    5. Signs the installer with the private update key and writes the update
       file the installed apps check (appcast.xml).
    6. Opens the Output folder and GitHub's "new release" page, filled in.

    The results land in installer\Output:
        TallerMatrixHarris-<version>-setup.exe
        appcast.xml
    Attach BOTH to the GitHub release v<version>: the apps already installed
    find it through releases/latest/download/appcast.xml, and the download page
    (gh-pages) always offers the latest release's installer, so neither needs
    anything else.

    deploy and Output are ignored by git (installer\.gitignore).

.PARAMETER PrivateKey
    The private update key (winsparkle-tool generate-key). It must be outside
    the repository.

.PARAMETER NotesFile
    Optional. What is new in this version, one change per line (UTF-8). Shown
    in the update window and used as the release description.

.PARAMETER QtDir
    Optional. The Qt installation (the folder with bin\windeployqt.exe). By
    default, the one the app has been built with.

.PARAMETER Force
    Go on even with uncommitted changes or a version already released.

.PARAMETER NoBrowser
    Do not open the Output folder nor the GitHub page at the end.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File installer\make_release.ps1 -PrivateKey C:\keys\private.key -NotesFile notas-1.0.1.txt
#>
param(
    [Parameter(Mandatory = $true)][string]$PrivateKey,
    [string]$NotesFile = "",
    [string]$QtDir = "",
    [switch]$Force,
    [switch]$NoBrowser
)

$ErrorActionPreference = "Stop"
$here = $PSScriptRoot                  # installer\
$Repo = Split-Path -Parent $here       # the repository
$repoUrl = "https://github.com/javiersanandres/Matrix-Harris-app"

function Step($text) { Write-Host "`n== $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host "`nERROR: $text" -ForegroundColor Red; exit 1 }
function Warn($text) { Write-Host "WARNING: $text" -ForegroundColor Yellow }

# -- 0. Inputs -----------------------------------------------------------------
if (-not (Test-Path $PrivateKey)) { Fail "Private key not found: $PrivateKey" }
$PrivateKey = (Resolve-Path $PrivateKey).Path
if ($PrivateKey.StartsWith($Repo, [StringComparison]::OrdinalIgnoreCase)) {
    Fail "The private key is inside the repository; move it out so it can never be committed."
}
if ($NotesFile) {
    if (-not (Test-Path $NotesFile)) { Fail "Notes file not found: $NotesFile" }
    $NotesFile = (Resolve-Path $NotesFile).Path
}
if (-not (Test-Path (Join-Path $here "TallerMatrixHarris.iss"))) { Fail "TallerMatrixHarris.iss must be next to this script" }

# -- 1. Version ----------------------------------------------------------------
$cmake = Get-Content (Join-Path $Repo "CMakeLists.txt") -Raw
if ($cmake -notmatch 'project\s*\([^)]*VERSION\s+(\d+\.\d+\.\d+)') { Fail "VERSION not found in CMakeLists.txt" }
$version = $Matches[1]
$tag = "v$version"
Step "Version $version"

# What is released has to be what is in the repository, and the version has to
# be new: the installed apps only update to a higher one.
# (git may write to stderr, which Windows PowerShell would take as an error.)
function RepoGit { $ErrorActionPreference = "Continue"; & git.exe -C $Repo @args 2>$null }
$problems = @()
$dirty = RepoGit status --porcelain --untracked-files=no
if ($dirty) { $problems += "There are uncommitted changes; the release would contain code that is not in the repository." }
$remoteTag = RepoGit ls-remote --tags origin $tag
if ($remoteTag) { $problems += "$tag is already on GitHub. Raise VERSION in CMakeLists.txt first, or the installed apps will not see an update." }
if ($problems) {
    $problems | ForEach-Object { Warn $_ }
    if (-not $Force) { Fail "Fix the above, or run again with -Force." }
}

# The code that updates the app is WinSparkle's: a newer one may fix something.
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Repo "third_party\winsparkle\check_new_version.ps1") -Print -Tries 1
if ($LASTEXITCODE -eq 2) { Warn "There is a newer WinSparkle or expat (above). See third_party\winsparkle\README.md." }

# -- 2. Release build ----------------------------------------------------------
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Fail "Visual Studio not found (vswhere.exe)" }
$vs = & $vswhere -latest -products * -property installationPath
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) { Fail "vcvars64.bat not found in $vs" }

Step "Building the Release configuration"
$build = Join-Path $Repo "out\build\x64-release"
cmd /c "`"$vcvars`" >nul && cd /d `"$Repo`" && cmake --preset x64-release >nul && cmake --build `"$build`" --target TallerMatrixHarris winsparkle-tool"
if ($LASTEXITCODE -ne 0) { Fail "The build failed" }
$exe = Join-Path $build "app\TallerMatrixHarris.exe"
$winsparkle = Join-Path $build "app\WinSparkle.dll"
foreach ($f in $exe, $winsparkle) { if (-not (Test-Path $f)) { Fail "Not found after building: $f" } }

# The Qt the app has just been built with: its DLLs have to be the same ones.
if (-not $QtDir) {
    $qtCMake = Select-String -Path (Join-Path $build "CMakeCache.txt") -Pattern '^Qt6_DIR:[^=]*=(.+)/lib/cmake/Qt6$'
    if (-not $qtCMake) { Fail "Qt6_DIR not found in $build\CMakeCache.txt; pass -QtDir" }
    $QtDir = $qtCMake.Matches[0].Groups[1].Value
}
$windeployqt = Join-Path $QtDir "bin\windeployqt.exe"
if (-not (Test-Path $windeployqt)) { Fail "windeployqt.exe not found in $QtDir\bin" }
$qtVersion = "$(& $windeployqt --version)".Trim().Split(" ")[-1]
Write-Host "Qt $qtVersion ($QtDir)"
# The notices that go with Qt have to be those of this version.
$notices = Join-Path $Repo "THIRD_PARTY_NOTICES.md"
$qtNotices = Join-Path $Repo "licenses\Qt-third-party.txt"
foreach ($f in $notices, $qtNotices) {
    if (-not (Select-String -Path $f -SimpleMatch "Qt $qtVersion" -Quiet)) {
        Fail "$f is not for Qt $qtVersion. Run licenses\update_qt_licenses.ps1 -Version $qtVersion and correct the version in THIRD_PARTY_NOTICES.md."
    }
}

# -- 3. Deploy folder ----------------------------------------------------------
Step "Filling the deploy folder"
$deploy = Join-Path $here "deploy"
if (Test-Path $deploy) { Get-ChildItem $deploy | Remove-Item -Recurse -Force }
New-Item -ItemType Directory -Force $deploy | Out-Null
Copy-Item $exe, $winsparkle $deploy
# The Visual C++ runtime is not deployed here: the installer puts it next to the app.
# Neither are the OpenGL and Direct3D DLLs, which the app does not use: 25 MB of
# code by others, with licenses of its own.
& $windeployqt --release --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler (Join-Path $deploy "TallerMatrixHarris.exe")
if ($LASTEXITCODE -ne 0) { Fail "windeployqt failed" }

# The licenses of the app and of everything in it, which have to go with it
# ("Acerca de" opens this folder).
$ws = Join-Path $Repo "third_party\winsparkle"
$licenses = Join-Path $deploy "licenses"
New-Item -ItemType Directory -Force $licenses | Out-Null
Copy-Item (Join-Path $Repo "LICENSE") (Join-Path $licenses "GPL-3.0.txt")
Copy-Item (Join-Path $Repo "licenses\LGPL-3.0.txt"), $qtNotices $licenses
Copy-Item $notices (Join-Path $licenses "THIRD_PARTY_NOTICES.txt")
$highs = Join-Path $build "_deps\highs-src"
$parts = foreach ($f in "LICENSE.txt", "highs\pdlp\cupdlp\LICENSE", "extern\pdqsort\license.txt", "extern\rcm\LICENSE") {
    "== HiGHS: $f"; ""; [IO.File]::ReadAllLines((Join-Path $highs $f)); ""
}
[IO.File]::WriteAllLines((Join-Path $licenses "HiGHS.txt"), [string[]]$parts)
Copy-Item (Join-Path $build "_deps\json-src\LICENSE.MIT") (Join-Path $licenses "JSON for Modern C++.txt")
Copy-Item (Join-Path $ws "COPYING") (Join-Path $licenses "WinSparkle.txt")
Copy-Item (Join-Path $ws "ed25519\license.txt") (Join-Path $licenses "ed25519.txt")
Copy-Item (Join-Path $build "_deps\expat-src\COPYING") (Join-Path $licenses "expat.txt")

# The Visual C++ runtime DLLs (the newest of this Visual Studio).
$crt = Get-ChildItem (Join-Path $vs "VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT") -Directory -ErrorAction SilentlyContinue |
    Where-Object { Test-Path (Join-Path $_.FullName "msvcp140.dll") } |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $crt) { Fail "Visual C++ runtime DLLs not found under $vs\VC\Redist\MSVC" }

# Every DLL the deployed files load has to be in the folder, among the runtime
# DLLs the installer adds, or part of Windows: a DLL found only on this PC (like
# zlib1__.dll once was) would make the app fail to start everywhere else.
Step "Checking the DLLs the app needs"
$binaries = Get-ChildItem $deploy -Recurse -Include *.exe, *.dll
$listFile = Join-Path $env:TEMP "tmh_binaries.txt"
[IO.File]::WriteAllLines($listFile, [string[]]($binaries | ForEach-Object { "`"$($_.FullName)`"" }))
$dumpOut = cmd /c "`"$vcvars`" >nul && dumpbin /nologo /dependents @`"$listFile`""
Remove-Item $listFile -ErrorAction SilentlyContinue
$available = @{}
foreach ($f in @(Get-ChildItem $deploy -Filter *.dll) + @(Get-ChildItem $crt.FullName -Filter *.dll)) { $available[$f.Name.ToLower()] = $true }
$system = Join-Path $env:WINDIR "System32"
$missing = $dumpOut | Where-Object { $_ -match '^\s+(\S+\.dll)\s*$' } | ForEach-Object { $Matches[1].ToLower() } |
    Sort-Object -Unique | Where-Object {
        -not $available[$_] -and $_ -notmatch '^(api|ext)-ms-' -and -not (Test-Path (Join-Path $system $_))
    }
if ($missing) { Fail "The app would need DLLs that the installer does not include: $($missing -join ', ')" }
Write-Host "All of them are included or part of Windows."

# -- 4. Installer --------------------------------------------------------------
Step "Compiling the installer"
# Wherever Windows says it is installed (any version), else the usual folders.
$iscc = @(foreach ($key in "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*",
                          "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*",
                          "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*") {
        Get-ItemProperty $key -ErrorAction SilentlyContinue |
            Where-Object { $_.DisplayName -like "Inno Setup*" -and $_.InstallLocation } |
            ForEach-Object { Join-Path $_.InstallLocation "ISCC.exe" }
    }) + @(foreach ($v in 7, 6) { "$env:ProgramFiles\Inno Setup $v\ISCC.exe"; "${env:ProgramFiles(x86)}\Inno Setup $v\ISCC.exe" }) |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { Fail "Inno Setup not found (ISCC.exe). Install it from https://jrsoftware.org" }
$output = Join-Path $here "Output"
$icon = Join-Path $Repo "app\ui\resources\app\app.ico"
& $iscc /Q "/O$output" "/DMyAppVersion=$version" "/DMyAppDir=$deploy" "/DMyCrtDir=$($crt.FullName)" "/DMyAppIcon=$icon" (Join-Path $here "TallerMatrixHarris.iss")
if ($LASTEXITCODE -ne 0) { Fail "Inno Setup failed" }
$setupName = "TallerMatrixHarris-$version-setup.exe"
$setup = Join-Path $output $setupName
if (-not (Test-Path $setup)) { Fail "The installer was not produced: $setup" }

# -- 5. Signature and appcast.xml ----------------------------------------------
Step "Signing the installer and writing appcast.xml"
# winsparkle-tool.exe is built with the app (third_party\winsparkle).
$tool = Join-Path $build "app\third_party\winsparkle\winsparkle-tool.exe"
if (-not (Test-Path $tool)) { Fail "Not found after building: $tool" }
$signature = (& $tool sign -f $PrivateKey $setup | Select-Object -Last 1).Trim()
if ($LASTEXITCODE -ne 0 -or -not $signature) { Fail "Could not sign the installer" }

# Release notes: one change per line, shown as a list in the update window,
# as HTML (the apps up to 1.0.1 show it as a small web page: hence the font).
$changes = @()
if ($NotesFile) {
    $changes = @(Get-Content $NotesFile -Encoding UTF8 | Where-Object { $_.Trim() } |
        ForEach-Object { $_.Trim().TrimStart('-', '*', ' ') })
}
$notes = "<p>Mejoras y correcciones.</p>"
if ($changes) { $notes = "<ul>" + (($changes | ForEach-Object { "<li>" + [System.Net.WebUtility]::HtmlEncode($_) + "</li>" }) -join "") + "</ul>" }
$notes = "<div style=`"font-family:'Segoe UI',sans-serif;font-size:10pt;`">$notes</div>"

$date = [DateTime]::UtcNow.ToString("ddd, dd MMM yyyy HH:mm:ss +0000", [Globalization.CultureInfo]::InvariantCulture)
$appcast = @"
<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>Taller Matrix Harris</title>
    <link>$repoUrl</link>
    <item>
      <title>Taller Matrix Harris $version</title>
      <pubDate>$date</pubDate>
      <description><![CDATA[$notes]]></description>
      <enclosure url="$repoUrl/releases/download/$tag/$setupName"
                 sparkle:version="$version"
                 sparkle:os="windows"
                 sparkle:installerArguments="/SILENT /SP- /SUPPRESSMSGBOXES /NORESTART"
                 sparkle:edSignature="$signature"
                 length="$((Get-Item $setup).Length)"
                 type="application/octet-stream" />
    </item>
  </channel>
</rss>
"@
[IO.File]::WriteAllText((Join-Path $output "appcast.xml"), $appcast, (New-Object Text.UTF8Encoding $false))

# -- 6. Publishing (by hand) ---------------------------------------------------
Step "Ready"
Write-Host "In $output :"
Write-Host "    $setupName"
Write-Host "    appcast.xml"
Write-Host ""
Write-Host "Publish the release $tag on GitHub with BOTH files attached, as the latest"
Write-Host "release (not a pre-release). The installed apps will find it on their own."

if (-not $NoBrowser) {
    Start-Process explorer.exe "/select,`"$setup`""
    $body = "Novedades de la version $version."
    if ($changes) { $body = ($changes | ForEach-Object { "- $_" }) -join "`n" }
    $title = "Taller Matrix Harris $version"
    $page = "$repoUrl/releases/new?tag=$tag&title=$([uri]::EscapeDataString($title))&body=$([uri]::EscapeDataString($body))"
    Start-Process $page
}
