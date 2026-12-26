<#
.SYNOPSIS
    Writes Qt-third-party.txt: the notices of the code by others inside the Qt
    DLLs that go with the app (zlib, FreeType, HarfBuzz...).

.DESCRIPTION
    Takes them from Qt's own documentation, which has a page per library with
    its copyright and its license. Run it after changing the version of Qt;
    make_release.ps1 stops if the file is of another version.

.PARAMETER QtRoot
    The folder where Qt was installed, with its documentation (Docs).

.PARAMETER Version
    The version of Qt the app is built with.
#>
param(
    [string]$QtRoot = "C:\Qt",
    [Parameter(Mandatory = $true)][string]$Version
)

$ErrorActionPreference = "Stop"
$docs = Join-Path $QtRoot "Docs\Qt-$Version"
if (-not (Test-Path $docs)) { throw "Qt's documentation is not in $docs. Add it with Qt's MaintenanceTool." }

# The modules in the installer; the rest of Qt's plugins belong to these. Left
# out: what only goes into Qt for other systems.
$pages = foreach ($module in "qtcore", "qtgui", "qtwidgets", "qtsvg", "qtnetwork") {
    Get-ChildItem (Join-Path $docs $module) -Filter "$module-attribution-*.html" | Sort-Object Name |
        Where-Object { $_.Name -notmatch 'android|cocoa|dispatcher-cf|xcb|xserver' }
}
if (-not $pages) { throw "No license pages found in $docs" }

$out = New-Object Text.StringBuilder
[void]$out.Append("Code by others inside Qt $Version`n`nQt's own license is the LGPL 3 (LGPL-3.0.txt). Its libraries include the code`nbelow, each part under its own license. Taken from Qt's documentation.`n")
foreach ($page in $pages) {
    $html = [IO.File]::ReadAllText($page.FullName, [Text.Encoding]::UTF8)
    $title = [regex]::Match($html, '(?s)<h1 class="title">(.*?)</h1>').Groups[1].Value
    $body = [regex]::Match($html, '(?s)<div class="descr"[^>]*>(.*?)<!-- @@@').Groups[1].Value
    if (-not $title -or -not $body) { throw "Cannot read $($page.FullName): Qt has changed its pages" }
    $text = $body -replace "`r", "" -replace '</p>|</pre>|</li>|</h\d>', "`n" -replace '<br\s*/?>', "`n" -replace '<[^>]+>', ''
    $text = [Net.WebUtility]::HtmlDecode($text) -replace '[ \t]+\n', "`n" -replace '\n{3,}', "`n`n"
    [void]$out.Append("`n" + ("=" * 78) + "`n" + [Net.WebUtility]::HtmlDecode($title) + "`n" + ("=" * 78) + "`n`n" + $text.Trim() + "`n")
}
$file = Join-Path $PSScriptRoot "Qt-third-party.txt"
[IO.File]::WriteAllText($file, ($out.ToString() -replace "`n", "`r`n"), (New-Object Text.UTF8Encoding $true))
Write-Host "$(@($pages).Count) notices written to $file"
