# SPDX-License-Identifier: GPL-3.0-or-later
param([string]$Target)
. "$PSScriptRoot\phone-env.ps1"
$bundle = 'cn.fhf.orchardlab'
$hap = "$ProjectRoot\entry\build\default\outputs\default\entry-default-signed.hap"
if (!(Test-Path -LiteralPath $hap)) { throw 'Build a signed debug HAP with DevEco before testing.' }
& "$PSScriptRoot\check-hap.ps1" -Path $hap
$unsigned = $hap.Replace('-signed.hap','-unsigned.hap')
if ((Test-Path $unsigned) -and (Get-Item $unsigned).LastWriteTimeUtc -gt (Get-Item $hap).LastWriteTimeUtc) {
    throw 'A newer unsigned HAP exists. Rebuild the signed HAP first.'
}

function Get-OrchardLines {
    $logs = Invoke-Phone @('shell','hilog -x -T OrchardLab')
    foreach ($line in $logs) {
        if ($line -match 'OrchardLab:\s*((?:ok|fail|info)\|[a-z]+\|[^\r\n]+)') { $Matches[1].Trim() }
    }
}

$install = Invoke-Phone @('install','-r',$hap)
$install | Out-Host
if (!($install -match 'successfully|install success')) { throw 'HAP install not confirmed' }
$previous = @(Get-OrchardLines | Where-Object { $_ -match '^info\|start\|' })
Invoke-Phone @('shell',"aa force-stop $bundle") | Out-Null
$launch = Invoke-Phone @('shell',"aa start -a EntryAbility -b $bundle")
$launch | Out-Host
if (!($launch -match 'success')) { throw 'EntryAbility start failed' }

$deadline = [datetime]::UtcNow.AddSeconds(32)
do {
    Start-Sleep -Milliseconds 700
    $lines = @(Get-OrchardLines)
    $first = -1
    for ($i = 0; $i -lt $lines.Count; ++$i) {
        if ($lines[$i] -match '^info\|start\|P1-\d+$' -and $lines[$i] -notin $previous) { $first = $i }
        if ($first -ge 0 -and $lines[$i] -eq 'info|end|P1') {
            $report = $lines[$first..$i]
            $report | Tee-Object -FilePath "$ProjectRoot\out\logs\phone.txt"
            if ($report -match '^fail\|') { throw 'Native test reported a failure.' }
            foreach ($key in @('child','page','abi','atomics','address','self','fork','transport')) {
                if (!($report -match "^ok\|$key\|")) { throw "Missing check: $key" }
            }
            return
        }
    }
} while ([datetime]::UtcNow -lt $deadline)
throw 'No complete report for this launch. Check the foreground display and OrchardLab tag.'
