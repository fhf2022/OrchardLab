# SPDX-License-Identifier: GPL-3.0-or-later
# Requires the installed system volume and foreground signed HAP.
# This checks a real guest frame. Home and input require separate observations.
param(
    [string]$Target,
    [switch]$Lean,
    [switch]$Observe,
    [switch]$StopAfter,
    [switch]$RequireStartup,
    [ValidateRange(1,10000)][int]$MinFrames = 1,
    [ValidateRange(5,1800)][int]$TimeoutSeconds = 180
)
. "$PSScriptRoot\phone-env.ps1"
. "$PSScriptRoot\phone-ui.ps1"
if ($Observe -and ($StopAfter -or $Lean)) { throw 'Observation cannot start or stop a session.' }

function Get-GuestFrameLog($appProcess) {
    $logs = Invoke-Phone @('shell','hilog -x -T OrchardPanel')
    $logs | Where-Object {
        $_ -match "\s+$appProcess\s+\d+\s+I\s+\S*cn\.fhf\.orchardlab/OrchardPanel:.*guest width=\d+ height=\d+ frames=\d+ varied=1\b"
    } | Select-Object -Last 1
}

$window = Get-OrchardWindow
$wid = $window.Win
function Assert-BootWindow {
    $now = Get-OrchardWindow
    if ($now.Win -ne $wid -or $now.Process -ne $window.Process) { throw 'Foreground application changed.' }
}

function Stop-BootSession {
    Assert-BootWindow
    $xy = Get-OrchardPoint $wid 'stop-session'
    Assert-BootWindow
    Invoke-Phone @('shell',"uitest uiInput click $xy") | Out-Null
    $until = [datetime]::UtcNow.AddSeconds(12)
    $bundle = (Invoke-Phone @('shell','bm dump -n cn.fhf.orchardlab')) -join ' '
    if ($bundle -notmatch '"uid"\s*:\s*(\d+)') { throw 'No application UID' }
    $uid = $Matches[1]
    do {
        Start-Sleep -Milliseconds 300
        Assert-BootWindow
        $view = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $wid -inspector'")
        if ($view -match '^\s*compid: stop-session\s*$' -or
            !($view -match '^\s*compid: run-system\s*$')) { continue }
        $tasks = @(Invoke-Phone @('shell',"ps -e -o uid,pid,comm |grep '^ *$uid '"))
        if ($tasks.Count -eq 1 -and $tasks[0] -match "^\s*$uid\s+$($window.Process)\s+") {
            Write-Output 'Stopped. Only the original OrchardLab host remains.'
            return
        }
    } while ([datetime]::UtcNow -lt $until)
    throw 'Could not confirm guest cleanup and return to the launcher.'
}

$previous = ''
if (!$Observe) {
    $button = if ($Lean) { 'run-light' } else { 'run-system' }
    $xy = Get-OrchardPoint $wid $button
    $previous = Get-GuestFrameLog $window.Process
    Assert-BootWindow
    Invoke-Phone @('shell',"uitest uiInput click $xy") | Out-Null
}
$timer = [Diagnostics.Stopwatch]::StartNew()
$seen = $false
$pass = $false
$last = ''
try {
    do {
        Assert-BootWindow
        $ui = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $wid -inspector'")
        if (!($ui -match '^\s*compid: stop-session\s*$')) {
            if ($Observe -or $seen -or $timer.Elapsed.TotalSeconds -gt 8) { throw 'No running guest session.' }
        } else {
            $seen = $true
            $state = ($ui | Select-String '^\s*text: .*·.*(启动|加载|文件|挂载)' | Select-Object -Last 1).Line
            if ($state -and $state -ne $last) {
                Write-Host $state.Trim()
                $last = $state
            }
            if ($state -match '(\d+) × (\d+) +· +(\d+) 帧 +· +(已启动 SpringBoard|SpringBoard 启动完成)' -and
                [int]$Matches[3] -ge $MinFrames -and (!$RequireStartup -or $Matches[4] -eq 'SpringBoard 启动完成')) {
                $width = $Matches[1]
                $height = $Matches[2]
                $frames = $Matches[3]
                $line = Get-GuestFrameLog $window.Process
                if ($line -and $line -ne $previous -and $line -match "guest width=$width height=$height frames=(\d+) varied=1\b") {
                    if ($RequireStartup) {
                        Write-Output 'SpringBoard finishedstartup notification received for this session.'
                    }
                    Write-Output "ARM64 guest displayed $width x $height, $frames frame(s). Check the actual display and touch separately."
                    $pass = $true
                    break
                }
            }
        }
        Start-Sleep -Milliseconds 2000
    } while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds)
    if (!$pass) { throw 'No matching guest display or requested startup evidence before timeout.' }
} finally {
    if ($seen -and $StopAfter) {
        Stop-BootSession
    }
}
