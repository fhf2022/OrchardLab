# SPDX-License-Identifier: GPL-3.0-or-later
. "$PSScriptRoot\env.ps1"
if (!$Target) {
    $Target = (Get-Content -LiteralPath "$ProjectRoot\out\phone.local" -Raw).Trim()
}
if (!$Target -or $Target -notmatch '^[\w.:-]+$') { throw 'Specify one phone HDC target.' }
$connected = @(& $Hdc list targets | ForEach-Object { $_.Trim() })
if ($Target -notin $connected) {
    if ($Target -notmatch '^(\d{1,3}\.){3}\d{1,3}:\d+$') { throw 'Selected phone is not connected.' }
    & $Hdc tconn $Target | Out-Host
}
function Invoke-Phone([string[]]$Arguments) {
    $output = & $Hdc -t $Target @Arguments
    if ($LASTEXITCODE -or ($output -match '\[Fail\]')) { throw "HDC failed: $($output -join ' ')" }
    $output
}
$kind = ((Invoke-Phone @('shell','param get const.product.devicetype')) -join '').Trim()
if ($kind -ne 'phone') { throw "Selected target is '$kind'. Only phones are supported." }
$model = ((Invoke-Phone @('shell','param get const.product.model')) -join '').Trim()
$level = ((Invoke-Phone @('shell','param get const.ohos.apiversion')) -join '').Trim()
if ($level -notmatch '^\d+$' -or [int]$level -lt 22) { throw "Unsupported phone API $level" }
Write-Host "Phone $model · API $level"
