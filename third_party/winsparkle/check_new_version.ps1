<#
.SYNOPSIS
    Tells, with a Windows notification, when there is a new version of
    WinSparkle (whose code this folder holds) or of expat (which it uses).

.DESCRIPTION
    Compares the latest releases on GitHub with the versions used here. The
    notification opens the release's page, and comes again every week until
    the new version is brought here (update_winsparkle.ps1) or, when it brings
    nothing of interest, silenced with -Ignore.

    It also says so when it has not been able to check for a month: silence
    has to mean there is nothing new.

.PARAMETER Register
    Checks every Monday at 10:00 on this computer, for this user (at the next
    chance if it was off). Again after moving the repository.

.PARAMETER Unregister
    Stops checking.

.PARAMETER Ignore
    A version not to mention again, e.g. "winsparkle 0.9.5" or "expat 2.11.1".

.PARAMETER Print
    Only writes the result here, with no notification. The exit code is 2 if
    there is something new, 1 if it could not check.
#>
param(
    [switch]$Register,
    [switch]$Unregister,
    [string]$Ignore = "",
    [switch]$Print,
    # For trying it out:
    [string]$Folder = $PSScriptRoot,
    [string]$StateFile = (Join-Path $env:LOCALAPPDATA "TallerMatrixHarris-dev\winsparkle_check.json"),
    [string]$Api = "https://api.github.com",
    [int]$Tries = 5,
    [int]$WaitSeconds = 60
)

$ErrorActionPreference = "Stop"
$TASK = "Taller Matrix Harris - new WinSparkle versions"

# -- The weekly check ----------------------------------------------------------
if ($Unregister) {
    Unregister-ScheduledTask -TaskName $TASK -Confirm:$false
    Write-Host "Not checked any more."
    exit 0
}
if ($Register) {
    # conhost --headless: with no console window flashing by.
    $run = "--headless powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    $action = New-ScheduledTaskAction -Execute (Join-Path $env:WINDIR "System32\conhost.exe") -Argument $run
    $trigger = New-ScheduledTaskTrigger -Weekly -DaysOfWeek Monday -At "10:00"
    $settings = New-ScheduledTaskSettingsSet -StartWhenAvailable -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -ExecutionTimeLimit (New-TimeSpan -Minutes 15)
    $user = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Limited
    Register-ScheduledTask -TaskName $TASK -Action $action -Trigger $trigger -Settings $settings -Principal $user -Force `
        -Description "Compares WinSparkle's latest release with the copy in $PSScriptRoot and notifies when it is newer." | Out-Null
    Write-Host "Checked every Monday at 10:00 (task '$TASK')."
    exit 0
}

# -- What is remembered --------------------------------------------------------
$state = @{ last_check = ""; ignored = @() }
if (Test-Path $StateFile) {
    try {
        $saved = Get-Content $StateFile -Raw -Encoding UTF8 | ConvertFrom-Json
        $state.last_check = [string]$saved.last_check
        $state.ignored = @($saved.ignored | Where-Object { $_ })
    } catch { } # damaged: starts again
}
function Save-State {
    New-Item -ItemType Directory -Force (Split-Path -Parent $StateFile) | Out-Null
    [IO.File]::WriteAllText($StateFile, (ConvertTo-Json $state), (New-Object Text.UTF8Encoding $false))
}
if ($Ignore) {
    $state.ignored = @($state.ignored) + $Ignore.Trim().ToLower() | Select-Object -Unique
    Save-State
    Write-Host "Not mentioned again: $Ignore"
    exit 0
}

# -- The notification ----------------------------------------------------------
function Show-Notice([string]$title, [string]$text, [string]$page) {
    if ($Print) { return }
    try {
        [void][Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime]
        [void][Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom, ContentType = WindowsRuntime]
        $esc = { param($s) [Security.SecurityElement]::Escape($s) }
        # "reminder": it stays on the screen until it is answered.
        $xml = "<toast scenario=`"reminder`" activationType=`"protocol`" launch=`"$(& $esc $page)`"><visual><binding template=`"ToastGeneric`">" +
            "<text>$(& $esc $title)</text><text>$(& $esc $text)</text></binding></visual><actions>" +
            "<action content=`"Ver la versión`" activationType=`"protocol`" arguments=`"$(& $esc $page)`"/>" +
            "<action content=`"Cerrar`" activationType=`"system`" arguments=`"dismiss`"/></actions></toast>"
        $doc = New-Object Windows.Data.Xml.Dom.XmlDocument
        $doc.LoadXml($xml)
        # In PowerShell's name: a notification needs an app of the Start menu.
        $app = "{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\WindowsPowerShell\v1.0\powershell.exe"
        $notifier = [Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($app)
        $notifier.Show((New-Object Windows.UI.Notifications.ToastNotification $doc))
        Start-Sleep -Seconds 2 # it is handed over in the background
        # Only known after the first one has been sent.
        if ($notifier.Setting -ne [Windows.UI.Notifications.NotificationSetting]::Enabled) { throw "Notifications are off: $($notifier.Setting)" }
    }
    catch {
        # An ordinary window instead (it closes on its own after ten minutes).
        $answer = (New-Object -ComObject WScript.Shell).Popup("$text`n`n¿Abrir la página?", 600, $title, 4 + 64 + 4096)
        if ($answer -eq 6) { Start-Process $page }
    }
}

# -- The versions used here ----------------------------------------------------
$header = Get-Content (Join-Path $Folder "include\winsparkle-version.h") -Raw
$parts = foreach ($p in "MAJOR", "MINOR", "MICRO") {
    if ($header -notmatch "#define\s+WIN_SPARKLE_VERSION_$p\s+(\d+)") { throw "WinSparkle's version not found in winsparkle-version.h" }
    $Matches[1]
}
$cmake = Get-Content (Join-Path $Folder "CMakeLists.txt") -Raw
if ($cmake -notmatch 'libexpat/releases/download/R_(\d+)_(\d+)_(\d+)/') { throw "expat's version not found in CMakeLists.txt" }
$used = @(
    @{ name = "WinSparkle"; repo = "vslavik/winsparkle"; version = [version]($parts -join "."); ours = "$($parts -join '.')" },
    @{ name = "expat"; repo = "libexpat/libexpat"; version = [version]"$($Matches[1]).$($Matches[2]).$($Matches[3])"; ours = "$($Matches[1]).$($Matches[2]).$($Matches[3])" }
)

# -- The latest ones -----------------------------------------------------------
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
function Get-Latest([string]$repo) {
    for ($i = 1; ; $i++) {
        try { return Invoke-RestMethod "$Api/repos/$repo/releases/latest" -UserAgent "version-check" -TimeoutSec 30 -UseBasicParsing }
        catch {
            # Just turned on, perhaps: the network may take a while.
            if ($i -ge $Tries) { throw }
            Start-Sleep -Seconds $WaitSeconds
        }
    }
}

$new = @()
try {
    foreach ($lib in $used) {
        $tag = [string](Get-Latest $lib.repo).tag_name
        if ($tag -notmatch '(\d+)[._](\d+)(?:[._](\d+))?') { throw "Version of $($lib.name) not understood: $tag" }
        $latest = "$($Matches[1]).$($Matches[2]).$(if ($Matches[3]) { $Matches[3] } else { 0 })"
        Write-Host "$($lib.name): $($lib.ours) here, $latest is the latest."
        if ([version]$latest -gt $lib.version -and $state.ignored -notcontains "$($lib.name) $latest".ToLower()) {
            $new += @{ name = $lib.name; ours = $lib.ours; latest = $latest; page = "https://github.com/$($lib.repo)/releases/tag/$tag" }
        }
    }
}
catch {
    Write-Host "Could not check: $($_.Exception.Message)"
    $last = [datetime]::MinValue
    if (-not [datetime]::TryParse($state.last_check, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::None, [ref]$last)) {
        $state.last_check = (Get-Date).ToString("yyyy-MM-dd") # counted from now
        Save-State
    }
    elseif (((Get-Date) - $last).TotalDays -gt 30) {
        Show-Notice "No se sabe si hay un WinSparkle nuevo" "No se ha podido comprobar desde el $($last.ToString('dd/MM/yyyy')). Míralo en su página." "https://github.com/vslavik/winsparkle/releases"
    }
    exit 1
}
$state.last_check = (Get-Date).ToString("yyyy-MM-dd")
Save-State

foreach ($n in $new) {
    $how = if ($n.name -eq "WinSparkle") { "Para traerla: third_party\winsparkle\update_winsparkle.ps1 -Version $($n.latest)" }
           else { "La usa WinSparkle para leer el archivo de actualizaciones. Cómo traerla: third_party\winsparkle\README.md" }
    Write-Host "NEW: $($n.name) $($n.latest) - $($n.page)"
    Show-Notice "Hay una versión nueva de $($n.name): $($n.latest)" "Taller Matrix Harris usa la $($n.ours). $how" $n.page
}
if ($new) { exit 2 }
exit 0
