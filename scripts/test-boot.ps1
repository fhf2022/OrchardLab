# SPDX-License-Identifier: GPL-3.0-or-later
# Requires the installed system volume and foreground signed HAP.
# This checks a real guest frame. Home and input require separate observations.
param(
    [string]$Target,
    [switch]$Lean,
    [switch]$Gpu,
    [switch]$Observe,
    [switch]$StopAfter,
    [switch]$RequireStartup,
    [ValidateRange(1,10000)][int]$MinFrames = 1,
    [ValidateRange(5,1800)][int]$TimeoutSeconds = 360
)
. "$PSScriptRoot\phone-env.ps1"
. "$PSScriptRoot\phone-ui.ps1"
if ($Gpu -and $Lean) { throw 'Choose either GPU testing or the CPU-only lean session.' }
if ($Observe -and ($StopAfter -or $Lean -or $Gpu)) { throw 'Observation cannot start or stop a session.' }

function Get-GuestFrameLog($appProcess) {
    # varied is the first non-uniform frame number. Zero means none yet.
    $logs = Invoke-Phone @('shell','hilog -x -T OrchardPanel')
    $logs | Where-Object {
        $_ -match "\s+$appProcess\s+\d+\s+I\s+\S*cn\.fhf\.orchardlab/OrchardPanel:.*guest width=\d+ height=\d+ frames=\d+ varied=[1-9]\d*\b"
    } | Select-Object -Last 1
}

function Get-OrchardStartupLog($appProcess) {
    $logs = Invoke-Phone @('shell','hilog -x -T OrchardStartup')
    $logs | Where-Object {
        $_ -match "\s+$appProcess\s+\d+\s+I\s+\S*cn\.fhf\.orchardlab/OrchardStartup:.*session=\d+ firstMs=\d+ readyMs=\d+ displayMs=\d+"
    } | Select-Object -Last 1
}

$window = Get-OrchardWindow
$wid = $window.Win
function Assert-BootWindow {
    $now = Get-OrchardWindow
    if ($now.Win -ne $wid -or $now.Process -ne $window.Process) { throw 'Foreground application changed.' }
}

# A Wi-Fi outage must not start another iOS instance. Retry only the two
# observations, within the existing timeout, and check window ownership again.
function Resume-BootObservation([string]$Failure) {
    if ($Target -notmatch '^((?:\d{1,3}\.){3}\d{1,3}):(\d{1,5})$') { throw $Failure }
    $peer = $Matches[1]
    $port = [int]$Matches[2]
    if ($Failure -notmatch '^HDC failed:|^App window absent|^Empty window inspection') { throw $Failure }
    $online = '^' + [regex]::Escape($Target) + '\s+TCP\s+Connected\b'
    if ((& $Hdc list targets -v) -match $online) {
        $current = ((& $Hdc -t $Target shell 'param get const.product.model') -join '').Trim()
        if ($current -eq $model) { throw $Failure }
    }
    Write-Host 'Wireless link interrupted. Waiting for the same phone and running guest.'
    while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
        $client = [Net.Sockets.TcpClient]::new()
        try {
            $connected = $client.ConnectAsync($peer, $port).Wait(1500) -and $client.Connected
        } catch { $connected = $false } finally { $client.Dispose() }
        if ($connected) {
            if (!((& $Hdc list targets -v) -match $online)) { & $Hdc tconn $Target | Out-Null }
            if ((& $Hdc list targets -v) -match $online) {
                $current = ((& $Hdc -t $Target shell 'param get const.product.model') -join '').Trim()
                if ($current -ne $model) { throw 'Different phone after reconnect.' }
                Assert-BootWindow
                Write-Host 'Reconnected to the same window. Times after the gap are upper bounds.'
                return
            }
        }
        Start-Sleep -Seconds 3
    }
    throw 'Phone remained offline until the boot observation timed out.'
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
    $button = if ($Gpu) { 'run-gpu' } elseif ($Lean) { 'run-light' } else { 'run-system' }
    $xy = Get-OrchardPoint $wid $button
    $previous = Get-GuestFrameLog $window.Process
    if ($RequireStartup) { $priorStartup = Get-OrchardStartupLog $window.Process }
    Assert-BootWindow
    Invoke-Phone @('shell',"uitest uiInput click $xy") | Out-Null
}
$timer = [Diagnostics.Stopwatch]::StartNew()
$seen = $false
$pass = $false
$stableFrom = -1L
$checkShell = $RequireStartup -and $MinFrames -ge 2
$stableShell = ''
$earlyStartup = $null
$last = ''
try {
    do {
        try {
            Assert-BootWindow
            $ui = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $wid -inspector'")
            if (!$ui) { throw 'Empty window inspection' }
        } catch {
            $stableFrom = -1L
            Resume-BootObservation $_.Exception.Message
            continue
        }
        if (!($ui -match '^\s*compid: stop-session\s*$')) {
            if ($Observe -or $seen -or $timer.Elapsed.TotalSeconds -gt 8) { throw 'No running guest session.' }
        } else {
            $seen = $true
            $state = ($ui | Select-String '^\s*text: .*·.*(启动|加载|文件|挂载)' | Select-Object -Last 1).Line
            if ($state -and $state -ne $last) {
                Write-Host ('{0,6:N1}s  {1}' -f $timer.Elapsed.TotalSeconds, $state.Trim())
                $last = $state
            }
            $waiting = $ui -match '^\s*compid: guest-waiting\s*$'
            $eligible = $state -match '(\d+) × (\d+) +· +(\d+) 帧 +· +(已启动 SpringBoard|SpringBoard 启动完成)' -and
                [int]$Matches[3] -ge $MinFrames -and (!$RequireStartup -or $Matches[4] -eq 'SpringBoard 启动完成') -and
                ($MinFrames -lt 2 -or !$waiting)
            if (!$eligible) { $stableFrom = -1L }
            else {
                $width = $Matches[1]
                $height = $Matches[2]
                $frames = $Matches[3]
            }
            # A trial lost SpringBoard six seconds after the first picture.
            # Check the same process across several UI and supervisor polls.
            if ($checkShell -and $eligible) {
                try { $shell = Get-GuestShell } catch {
                    $stableFrom = -1L
                    Resume-BootObservation $_.Exception.Message
                    continue
                }
                if (!$shell) {
                    $eligible = $false
                    $stableFrom = -1L
                } elseif (!$Observe -and $shell.Starts -gt 1) {
                    throw "SpringBoard restarted during boot ($($shell.Starts) starts). Use -Observe to check recovery."
                } elseif ($stableFrom -lt 0 -or $stableShell -ne $shell.Identity) {
                    $stableShell = $shell.Identity
                    $stableFrom = $timer.ElapsedMilliseconds
                    # hilog can rotate before the 12 s stability check ends.
                    # Cache only the timing line. Never skip the final
                    # checks of the shell, notification and actual frames.
                    if (!$Observe -and !$earlyStartup) {
                        try {
                            $early = Get-OrchardStartupLog $window.Process
                            if ($early -and $early -ne $priorStartup) {
                                $earlyStartup = $early
                            }
                        } catch { Write-Verbose 'Early timing unavailable.' }
                    }
                }
            }
            if ($eligible -and (!$checkShell -or $timer.ElapsedMilliseconds - $stableFrom -ge 12000)) {
                try { $line = Get-GuestFrameLog $window.Process } catch {
                    $stableFrom = -1L
                    Resume-BootObservation $_.Exception.Message
                    continue
                }
                if ($line -and $line -ne $previous -and $line -match "guest width=$width height=$height frames=(\d+) varied=[1-9]\d*\b") {
                    if ($RequireStartup) {
                        if ($checkShell) {
                            Write-Output "SpringBoard stable for at least 12 s, host=$($shell.HostPid) guest=$($shell.GuestPid) starts=$($shell.Starts)."
                        }
                        Write-Output 'SpringBoard finishedstartup notification received for this session.'
                        if (!$Observe) {
                            # One-second device sampling. Never report a prior run as this boot.
                            $timed = $false
                            try {
                                $sample = $earlyStartup
                                if (!$sample) { $sample = Get-OrchardStartupLog $window.Process }
                                if ($sample -and $sample -ne $priorStartup -and
                                    $sample -match '(session=\d+ firstMs=\d+ readyMs=\d+ displayMs=\d+)') {
                                    Write-Output "On-device milestones $($Matches[1])"
                                    $timed = $true
                                }
                            } catch { Write-Verbose 'Device timing unavailable.' }
                            if (!$timed -and $checkShell) {
                                Write-Output "No device sample. HDC observed the stable candidate at $stableFrom ms after the start command returned, including polling."
                            }
                        }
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
