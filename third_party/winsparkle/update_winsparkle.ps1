<#
.SYNOPSIS
    Brings a new version of WinSparkle here, keeping what was changed in this copy.

.DESCRIPTION
    Downloads the source code of the version used now and of the new one, and
    puts into each file what changed between them (a three-way merge, as git
    does). Nothing is built or committed: look at the changes with git diff.

    What it cannot do by itself, it says:
      - a change that touches the same lines as ours is left in the file
        between <<<<<<< and >>>>>>> marks;
      - src\ui.cpp here is ours, not a changed copy: what changed in
        WinSparkle's own is written to a file, to be looked at;
      - files WinSparkle adds or removes, and new versions of the libraries it
        comes with.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File third_party\winsparkle\update_winsparkle.ps1 -Version 0.9.5
#>
param(
    [Parameter(Mandatory = $true)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    # For trying it out:
    [string]$Folder = $PSScriptRoot
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
$LF = New-Object Text.UTF8Encoding $false

$header = Get-Content (Join-Path $Folder "include\winsparkle-version.h") -Raw
$parts = foreach ($p in "MAJOR", "MINOR", "MICRO") {
    if ($header -notmatch "#define\s+WIN_SPARKLE_VERSION_$p\s+(\d+)") { throw "WinSparkle's version not found in winsparkle-version.h" }
    $Matches[1]
}
$current = $parts -join "."
if ($current -eq $Version) { Write-Host "This is $Version already."; exit 0 }
Write-Host "From WinSparkle $current to $Version"

# -- Both versions, as published -----------------------------------------------
$work = Join-Path $env:TEMP ("winsparkle-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $work | Out-Null
function Get-Source([string]$v) {
    $zip = Join-Path $work "$v.zip"
    Invoke-WebRequest "https://github.com/vslavik/winsparkle/archive/refs/tags/v$v.zip" -OutFile $zip -UserAgent "version-check" -UseBasicParsing
    Expand-Archive $zip (Join-Path $work $v)
    (Get-ChildItem (Join-Path $work $v) -Directory | Select-Object -First 1).FullName
}
$ProgressPreference = "SilentlyContinue"
$old = Get-Source $current
$new = Get-Source $Version

# Line ends differ between a download and a checkout: compared without them.
function Read-Plain([string]$path) { [IO.File]::ReadAllText($path).Replace("`r`n", "`n") }
function Write-Plain([string]$path, [string]$text) { [IO.File]::WriteAllText($path, $text, $LF) }

# -- Each file -----------------------------------------------------------------
$conflicts = @(); $changed = @()
$shared = @("COPYING", "include\winsparkle.h", "include\winsparkle-version.h", "tools\winsparkle-tool.cpp") +
    @(Get-ChildItem (Join-Path $Folder "src") -File | Where-Object { $_.Name -ne "ui.cpp" } | ForEach-Object { "src\$($_.Name)" })
foreach ($f in $shared) {
    $was = Join-Path $old $f; $is = Join-Path $new $f; $here = Join-Path $Folder $f
    if (-not (Test-Path $is)) { Write-Host "GONE in ${Version}: $f (still here)" -ForegroundColor Yellow; continue }
    $a = Read-Plain $was; $b = Read-Plain $is
    if ($a -ceq $b) { continue }
    $changed += $f
    $names = "ours", "base", "theirs" | ForEach-Object { Join-Path $work $_ }
    $text = [IO.File]::ReadAllText($here)
    Write-Plain $names[0] $text.Replace("`r`n", "`n"); Write-Plain $names[1] $a; Write-Plain $names[2] $b
    & git.exe merge-file -L "Matrix Harris" -L "WinSparkle $current" -L "WinSparkle $Version" $names[0] $names[1] $names[2]
    if ($LASTEXITCODE -lt 0 -or $LASTEXITCODE -gt 127) { throw "git merge-file failed on $f" }
    if ($LASTEXITCODE -gt 0) { $conflicts += $f }
    $merged = [IO.File]::ReadAllText($names[0])
    if ($text.Contains("`r`n")) { $merged = $merged.Replace("`n", "`r`n") }
    Write-Plain $here $merged
}
foreach ($f in Get-ChildItem (Join-Path $new "src") -File -Include *.cpp, *.h -Recurse) {
    if (-not (Test-Path (Join-Path $old "src\$($f.Name)"))) {
        Copy-Item $f.FullName (Join-Path $Folder "src")
        Write-Host "NEW file, copied: src\$($f.Name) (add it to CMakeLists.txt)" -ForegroundColor Yellow
    }
}
Write-Host "Changed: $(if ($changed) { $changed -join ', ' } else { 'nothing' })"

# -- What needs a look ---------------------------------------------------------
if ((Read-Plain (Join-Path $old "src\ui.cpp")) -cne (Read-Plain (Join-Path $new "src\ui.cpp"))) {
    $diff = Join-Path $env:TEMP "winsparkle-ui-$current-to-$Version.diff"
    # Its exit code is 1 when they differ.
    & git.exe -c core.autocrlf=false diff --no-index --output=$diff -- (Join-Path $old "src\ui.cpp") (Join-Path $new "src\ui.cpp")
    Write-Host "WinSparkle's windows changed; see whether src\ui.cpp or the app's UpdateFlow.cpp should follow:`n    $diff" -ForegroundColor Yellow
}
foreach ($lib in "ed25519", "argparse", "expat") {
    try {
        $at = foreach ($v in $current, $Version) {
            (Invoke-RestMethod "https://api.github.com/repos/vslavik/winsparkle/contents/3rdparty/${lib}?ref=v$v" -UserAgent "version-check" -UseBasicParsing)
        }
        if ($at[0].sha -ne $at[1].sha) {
            Write-Host "WinSparkle now comes with another ${lib}: $($at[1].html_url) (see README.md)" -ForegroundColor Yellow
        }
    } catch { Write-Host "Could not see whether $lib changed: $($_.Exception.Message)" -ForegroundColor Yellow }
}
Remove-Item $work -Recurse -Force

if ($conflicts) {
    Write-Host "`nTO FINISH BY HAND (look for <<<<<<<): $($conflicts -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "`nDone. Now: git diff, build, and run winsparkle_tests and app_logic_tests."
