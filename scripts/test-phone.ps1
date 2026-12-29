# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [string]$Target,
    [switch]$LayoutOnly,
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

function Get-OrchardLines {
    $logs = Invoke-Phone @('shell','hilog -x -T OrchardLab')
    foreach ($line in $logs) {
        # HiTrace sometimes prefixes a log entry with [chain span parent].
        if ($line -match 'cn\.fhf\.orchardlab/OrchardLab:\s*(?:\[[0-9a-f ]+\]\s*)?((?:ok|fail|info)\|[a-z]+\|[^\r\n]+)') {
            $Matches[1].Trim()
        }
    }
}

$install = Invoke-Phone @('install','-r',$hap)
$install | Out-Host
if (!($install -match 'successfully|install success')) { throw 'HAP install not confirmed' }
function Invoke-OrchardCheck {
    $previous = @(Get-OrchardLines | Where-Object { $_ -match '^info\|start\|' })
    Invoke-Phone @('shell',"aa force-stop $bundle") | Out-Null
    $launch = Invoke-Phone @('shell',"aa start -a EntryAbility -b $bundle")
    if (!($launch -match 'success')) { throw 'EntryAbility start failed' }
    $deadline = [datetime]::UtcNow.AddSeconds(32)
    do {
        Start-Sleep -Milliseconds 700
        $lines = @(Get-OrchardLines)
        $first = -1
        for ($i = 0; $i -lt $lines.Count; ++$i) {
            if ($lines[$i] -match '^info\|start\|') {
                $first = -1
                if ($lines[$i] -match '^info\|start\|P5-\d+$' -and $lines[$i] -notin $previous) { $first = $i }
            }
            if ($first -ge 0 -and $lines[$i] -eq 'info|end|P5') { return $lines[$first..$i] }
        }
    } while ([datetime]::UtcNow -lt $deadline)
    throw 'No complete report for this launch. Check the foreground display and OrchardLab tag.'
}

$checks = @('page','abi','atomics','self','macho','invalid','mapped','overlap',
    'image','stack','cache','comm','heap','bsd','mach','bounds','direct','indirect','machframe','errorframe',
    'exclude','allocate','release','compact','replay','large','reclaim','samecode','native',
    'kernelargs','stacklimits','client','gateway','reply','guard','fork','workers','ipc','private','reaped',
    'disconnect','arena','recycle','unmap','ports','messages','rights','retry','guest','launch','badarg','imports',
    'binding','bindguard')
if ($LayoutOnly) {
    Write-Output 'Scope: fixture and handler checks only. Guest boot not tested.'
} else {
    $checks += @('child','address','transport')
}
for ($run = 1; $run -le $Runs; ++$run) {
    $report = @(Invoke-OrchardCheck)
    $report | Set-Content -Encoding utf8 -LiteralPath "$ProjectRoot\out\logs\phone.txt"
    if ($run -eq 1) { $report }
    foreach ($failure in ($report -match '^fail\|')) {
        if (!$LayoutOnly -or $failure -notin @('fail|child|NCP=16010004','fail|address|errno=17')) {
            throw "Run $run failed: $failure"
        }
    }
    if (!($report -match '^ok\|(library|child)\|')) { throw 'Core library did not run.' }
    foreach ($key in $checks) {
        if (@($report -match "^ok\|$key\|").Count -ne 1) { throw "Run $run missing or duplicate check: $key" }
    }
    Write-Output "Run $run/$Runs · $($report[0]) · $($checks.Count) required checks passed · $($report -match '^fail\|' -join ', ')"
}
