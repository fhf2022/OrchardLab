# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [ValidateSet('Auto','Core','Upstream')][string]$GuestMode='Auto',
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$LocalGuestSha256,
    [switch]$WithGpu
)
. "$PSScriptRoot\env.ps1"
Push-Location $ProjectRoot
try {
    & "$PSScriptRoot\prepare.ps1"
    & "$PSScriptRoot\build-native.ps1" @PSBoundParameters
    Invoke-Checked ohpm.bat @('install','--cache',"$ProjectRoot\out\ohpm")
    Invoke-Checked hvigorw.bat @('--mode','module','-p','product=default','-p','module=entry@default','-p','buildMode=debug','assembleHap','--no-daemon')
    & "$PSScriptRoot\check-hap.ps1"
} finally { Pop-Location }
