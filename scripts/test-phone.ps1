# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [string]$Target,
    [switch]$RequireOriginal,
    [switch]$RequireRuntime,
    [switch]$ExerciseUI,
    [ValidateRange(0,20)][int]$WarmRuns = 0,
    [ValidateRange(1,20)][int]$Runs = 1,
    [string]$HapPath = "$PSScriptRoot\..\entry\build\default\outputs\default\entry-default-signed.hap"
)
. "$PSScriptRoot\phone-env.ps1"
$bundle = 'cn.fhf.orchardlab'
if (!(Test-Path -LiteralPath $HapPath -PathType Leaf)) { throw 'Build a signed debug HAP with DevEco before testing.' }
$hap = (Resolve-Path -LiteralPath $HapPath).Path
& "$PSScriptRoot\check-hap.ps1" -Path $hap
$unsigned = $hap.Replace('-signed.hap','-unsigned.hap')
if ((Test-Path $unsigned) -and (Get-Item $unsigned).LastWriteTimeUtc -gt (Get-Item $hap).LastWriteTimeUtc) {
    throw 'A newer unsigned HAP exists. Rebuild the signed HAP first.'
}

function Get-OrchardLines([string]$ProcessId) {
    $logs = Invoke-Phone @('shell','hilog -x -T OrchardLab')
    foreach ($line in $logs) {
        if ($ProcessId -and $line -notmatch "\s+$ProcessId\s+\d+\s+I\s+") { continue }
        # HiTrace sometimes prefixes a log entry with [chain span parent].
        if ($line -match 'cn\.fhf\.orchardlab/OrchardLab:\s*(?:\[[0-9a-f ]+\]\s*)?((?:ok|fail|info)\|[a-z]+\|[^\r\n]+)') {
            $Matches[1].Trim()
        }
    }
}

$install = Invoke-Phone @('install','-r',$hap)
$install | Out-Host
if (!($install -match 'successfully|install success')) { throw 'HAP install not confirmed' }

. "$PSScriptRoot\phone-ui.ps1"

function Get-OrchardFrame {
    $logs = Invoke-Phone @('shell', 'hilog -x -T OrchardFrame')
    $logs | Where-Object { $_ -match 'cn\.fhf\.orchardlab/OrchardFrame:.*BGRA 272x96 verified and submitted' } |
        Select-Object -Last 1
}
function Assert-NewFrame($PreviousFrame, $WarmWindow, [int]$Expected = 42) {
    $deadline = [datetime]::UtcNow.AddSeconds(6)
    do {
        $frame = Get-OrchardFrame
        if ($frame -and $frame -ne $PreviousFrame) {
            $app = Get-OrchardWindow
            if ($WarmWindow -and ($app.Win -ne $WarmWindow.Win -or $app.Process -ne $WarmWindow.Process)) {
                throw 'Foreground window changed during retest'
            }
            $ui = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $($app.Win) -inspector'")
            if ($frame -match "\s+$($app.Process)\s+\d+\s+I\s+" -and
                ($ui -match '双进程画面一致') -and ($ui -match "^\s*accessibilityText: $Expected\s*$")) { return }
        }
        Start-Sleep -Milliseconds 240
    } while ([datetime]::UtcNow -lt $deadline)
    throw 'No new native frame and matching result from the current app'
}
function Invoke-OrchardCheck($WarmWindow) {
    $previousFrame = Get-OrchardFrame
    $previous = @(Get-OrchardLines | Where-Object { $_ -match '^info\|start\|' })
    $current = $WarmWindow
    if (!$current) {
        Invoke-Phone @('shell',"aa force-stop $bundle") | Out-Null
        $launch = Invoke-Phone @('shell',"aa start -a EntryAbility -b $bundle")
        if (!($launch -match 'success')) { throw 'EntryAbility start failed' }
        $until = [datetime]::UtcNow.AddSeconds(10)
        do {
            Start-Sleep -Milliseconds 300
            try {
                $current = Get-OrchardWindow
                Get-OrchardPoint $current.Win 'run-check' | Out-Null
                break
            } catch {
                if ($_.Exception.Message -notmatch 'App window absent|control unavailable: run-check' -or
                    [datetime]::UtcNow -ge $until) { throw }
            }
        } while ($true)
    }
    $xy = Get-OrchardPoint $current.Win 'run-check'
    $focused = Get-OrchardWindow
    if ($focused.Win -ne $current.Win -or $focused.Process -ne $current.Process) {
        throw 'Foreground window changed before diagnostics'
    }
    Invoke-Phone @('shell',"uitest uiInput click $xy") | Out-Null
    $deadline = [datetime]::UtcNow.AddSeconds(32)
    do {
        Start-Sleep -Milliseconds 700
        $lines = @(Get-OrchardLines $current.Process)
        $first = -1
        for ($i = 0; $i -lt $lines.Count; ++$i) {
            if ($lines[$i] -match '^info\|start\|') {
                $first = -1
                if ($lines[$i] -match '^info\|start\|P28-\d+$' -and $lines[$i] -notin $previous) { $first = $i }
            }
            if ($first -ge 0 -and $lines[$i] -eq 'info|end|P28') {
                $report = $lines[$first..$i]
                if (!($report -match '^fail\|' | Where-Object { $_ -notin $controls })) {
                    Assert-NewFrame $previousFrame $current
                }
                return $report
            }
        }
    } while ([datetime]::UtcNow -lt $deadline)
    throw 'No complete report for this launch. Check the foreground display and OrchardLab tag.'
}

$checks = @('nativeios','page','abi','atomics','self','macho','invalid','mapped','overlap',
    'image','stack','cache','comm','heap','bsd','mach','bounds','direct','indirect','machframe','errorframe',
    'exclude','allocate','release','compact','replay','large','reclaim','samecode','native',
    'kernelargs','stacklimits','client','gateway','reply','guard','fork','workers','ipc','private','reaped',
    'disconnect','arena','recycle','unmap','ports','messages','rights','retry','guest','launch','badarg','imports',
    'binding','bindguard','interactive','frames','surfaces','seeds','retired','handoff','stream','authreturn','processes','unbound','gueststack','stdout','dylib','hello','terminal')
$runtimeChecks = @('runtime', 'cachemap', 'cacheindex', 'cacheguard', 'cachefree', 'dyld', 'launchd', 'linkdeps', 'chained', 'fixups', 'linkgraph', 'resolve', 'linkexports', 'linkscope', 'slidepages', 'slidechains', 'slideguard', 'slidelaunch', 'fiximage', 'fixcache', 'fixauth', 'dynamicguest', 'dynamiclibs', 'dynamicguard', 'dynamicbind', 'linkselect', 'dynamickernel', 'dynamicpid', 'bootstart', 'bootcompare', 'bootcpu', 'bootguard', 'bootipc', 'bootservices', 'bootrequest', 'boottest', 'bootcache', 'bootentry', 'bootheap', 'bootunload', 'bootretire', 'bootnoaccess', 'bootconfig', 'bootpost', 'bootvolumes', 'bootfile', 'bootpathguard', 'bootrebase', 'bootbind', 'bootappauth', 'bootsealed', 'bootpager', 'bootapis', 'bootsystem', 'bootstubs', 'bootkernel')
$controls = @('fail|child|NCP=16010004','fail|address|errno=17')
if ($RequireOriginal) {
    $checks += @('child','address','transport')
    $controls = @()
}
function Assert-OrchardReport([string[]]$Report) {
    foreach ($failure in ($Report -match '^fail\|')) {
        if ($failure -notin $controls) { throw "Probe failed: $failure" }
    }
    if (@($Report -match '^ok\|nativeios\|NCP=(16010004 fork|0) Honguo ikernel exit=42$').Count -ne 1) {
        throw 'No verified native iPhone fixture result.'
    }
    $mandatory = $checks
    if ($RequireRuntime -or $Report -notcontains 'info|runtime|absent') { $mandatory += $runtimeChecks }
    foreach ($key in $mandatory) {
        if (@($Report -match "^ok\|$key\|").Count -ne 1) { throw "Missing or duplicate check: $key" }
    }
    foreach ($key in @('child', 'address')) {
        if (@($Report -match "^(ok|fail)\|$key\|").Count -ne 1) { throw "Missing or duplicate control: $key" }
    }
    if ($Report -contains 'fail|child|NCP=16010004') {
        if ($Report -notcontains 'ok|library|libikernel.so') { throw 'Local kernel did not run' }
    } elseif ($Report -notcontains 'ok|transport|complete') {
        throw 'No child response'
    }
}
function Save-OrchardRun($Report, $Name) {
    $Report | Set-Content -Encoding utf8 -LiteralPath "$ProjectRoot\out\logs\phone.txt"
    Assert-OrchardReport $Report
    $limits = @($Report -match '^fail\|') -join ', '
    $count = $checks.Count
    if ($Report -notcontains 'info|runtime|absent') { $count += $runtimeChecks.Count }
    Write-Output "$Name · $($Report[0]) · $count required checks + native frame passed · $limits"
}
for ($run = 1; $run -le $Runs; ++$run) {
    $report = @(Invoke-OrchardCheck)
    if ($run -eq 1) { $report }
    Save-OrchardRun $report "Cold $run/$Runs"
}
if ($WarmRuns) {
    $window = Get-OrchardWindow
    $baseline = $report[1..($report.Count-1)]
    # The cumulative instruction counter up to libSystem can vary slightly
    # within a process. Keep the ABI checks, all other lines and order exact.
    $systemEntry = '^ok\|bootsystem\|([1-9]\d*) A64 · argv \+ envp \+ apple \+ ProgramVars$'
    for ($run = 1; $run -le $WarmRuns; ++$run) {
        $report = @(Invoke-OrchardCheck $window)
        Assert-OrchardReport $report
        if ($baseline.Count -ne $report.Count - 1) { throw "Retest $run changed the report length" }
        for ($i = 0; $i -lt $baseline.Count; ++$i) {
            $before = $baseline[$i]
            $after = $report[$i+1]
            if ($before -ceq $after) { continue }
            if ($before -cmatch $systemEntry) {
                $firstSteps = [long]$Matches[1]
                if ($after -cmatch $systemEntry) {
                    $delta = [long]$Matches[1] - $firstSteps
                    if ([math]::Abs($delta) -le 512) {
                        Write-Output "Retest $run · libSystem instruction delta $delta"
                        continue
                    }
                }
            }
            throw "Retest $run changed a result within one process ($before -> $after)"
        }
        Save-OrchardRun $report "Warm $run/$WarmRuns"
    }
}

if ($ExerciseUI) {
    $window = Get-OrchardWindow
    function Invoke-AppInput([string]$Action) {
        $focused = Get-OrchardWindow
        if ($focused.Win -ne $window.Win -or $focused.Process -ne $window.Process) {
            throw 'OrchardLab lost focus, cancelling input'
        }
        Invoke-Phone @('shell',"uitest uiInput $Action") | Out-Null
    }
    function Invoke-AppTap([string]$Id) {
        $point = Get-OrchardPoint $window.Win $Id
        Invoke-AppInput "click $point"
        Start-Sleep -Milliseconds 360
    }
    function Set-AppDigits([string]$Id, [string]$Digits) {
        if ($Digits -notmatch '^[0-9]{1,4}$') {throw 'Expected digits'}
        Invoke-AppTap $Id
        Invoke-AppInput 'keyEvent 2072 2017'
        foreach ($digit in $Digits.ToCharArray()) { Invoke-AppInput "keyEvent 200$digit" }
        $view = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $($window.Win) -inspector'")
        $line = ($view | Select-String "^\s*compid: $Id\s*$" | Select-Object -First 1).LineNumber
        if (!$line -or !($view[($line-3)..($line+12)] -match "^\s*text: $Digits\s*$")) {
            throw "Digit entry failed: $Id"
        }
        # Close the input method only while it is actually in the visible
        # window stack. The keyboard can otherwise cover the run button.
        $stack = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-a'")
        if ($stack -match '^softKeyboard\d+\s+\d+\s+\d+\s+\d+\s+\d+\s+\d+\s+\d+\s+[1-9]\d*\s') {
            Invoke-AppInput 'keyEvent Back'
            Start-Sleep -Milliseconds 400
        }
    }
    function Assert-HelloLines([string]$Name) {
        $deadline = [datetime]::UtcNow.AddSeconds(5)
        do {
            $view = Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $($window.Win) -inspector'")
            $screen = $view -join "`n"
            if ($screen.Contains("pid 101, argc 1, argv[0] /usr/local/bin/$Name") -and
                $screen.Contains("pid 102, argc 2, argv[0] /orchard/$Name")) { return }
            Start-Sleep -Milliseconds 200
        } while ([datetime]::UtcNow -lt $deadline)
        throw 'Expected both guest stdout lines on screen'
    }
    Set-AppDigits 'operand-left' '987'
    Set-AppDigits 'operand-right' '65'
    $before = Get-OrchardFrame
    Invoke-AppTap 'guest-run'
    Assert-NewFrame $before $window 1052
    Invoke-AppTap 'mode-hello'
    Assert-HelloLines 'hello'
    $name = [string](Get-Random -Minimum 1000 -Maximum 10000)
    Set-AppDigits 'hello-name' $name
    Invoke-AppTap 'hello-run'
    Assert-HelloLines $name
    for ($pass = 1; $pass -le 2; $pass++) {
        $before = Get-OrchardFrame
        Invoke-AppTap 'mode-sum'
        Assert-NewFrame $before $window 1052
        if ($pass -eq 1) {
            Invoke-AppTap 'mode-hello'
            Assert-HelloLines $name
        }
    }
    Write-Output 'UI passed · 987 + 65 = 1052 · 2 stdout lines · both tabs restored'
}
