# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [string]$Target,
    [string]$Source = (Join-Path $env:USERPROFILE 'Downloads\OrchardLab\members-24B156'),
    [switch]$ReadyOnly,
    [switch]$VerifyOnly
)
. "$PSScriptRoot\phone-env.ps1"
$bundle = 'cn.fhf.orchardlab'
$dir = 'data/storage/el2/base/haps/entry/files/orchard-runtime/24B156/firmware'
$members = [ordered]@{
    'DeviceTree.d27ap.im4p' = 51568
    '141-08824-252.dmg' = 16777216
    '141-09773-235.dmg.aea' = 2415919104L
    '141-10327-223.dmg.aea' = 8388608000L
}
function Invoke-FirmwareShell([string]$Command) {
    ((Invoke-Phone @('shell','-b',$bundle,$Command)) -join ' ').Trim()
}
function Get-RemoteDigest([string]$File) {
    $digest = Invoke-FirmwareShell "if [ -f $File ]; then sha256sum $File; else echo MISSING; fi"
    if ($digest -eq 'MISSING') { return $digest }
    if ($digest -notmatch '^([0-9a-f]{64})\s') { throw "Digest unavailable for $File" }
    $Matches[1]
}
if (!$VerifyOnly) { Invoke-FirmwareShell "mkdir -p $dir" | Out-Null }
$count = 0
foreach ($name in $members.Keys) {
    $path = Join-Path $Source $name
    if ($ReadyOnly -and !(Test-Path -LiteralPath $path -PathType Leaf)) { continue }
    $item = Get-Item -LiteralPath $path
    if ($item.Length -ne $members[$name]) { throw "Unexpected size for $name" }
    $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    $remote = "$dir/$name"
    $current = Get-RemoteDigest $remote
    if ($current -eq 'MISSING') {
        $current = Get-RemoteDigest "$remote.partial"
        if (!$VerifyOnly -and $current -ne $hash) { $current = 'MISSING' }
    }
    if ($current -eq 'MISSING' -and !$VerifyOnly) {
        Write-Output "Sending $name ($($item.Length) bytes)"
        Invoke-Phone @('file','send','-b',$bundle,$item.FullName,"./$remote.partial") | Out-Null
        if ((Get-RemoteDigest "$remote.partial") -ne $hash) { throw "Transfer failed for $name" }
        # The HDC sandbox permits file transfer but not rename. The in-app
        # installer promotes only complete, verified inputs.
    } elseif ($current -ne $hash) {
        throw "Missing or different $name. Existing data preserved."
    }
    Write-Output "Verified $name"
    ++$count
}
Write-Output "Verified $count of $($members.Count) firmware members."
