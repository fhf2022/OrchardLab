# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [ValidateSet('Auto','Core','Upstream')][string]$GuestMode='Auto',
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$LocalGuestSha256,
    [switch]$WithGpu
)
. "$PSScriptRoot\env.ps1"
& "$PSScriptRoot\prepare-native.ps1"
& "$PSScriptRoot\build-installer.ps1" @PSBoundParameters
$gpu = if ($WithGpu) { 'ON' } else { 'OFF' }
if ($WithGpu) { & "$PSScriptRoot\build-gpu.ps1" }
$cmake = "$NativeSdk\build-tools\cmake\bin"
$build = "$ProjectRoot\out\honguo-hap"
$to = "$ProjectRoot\entry\libs\arm64-v8a"
Invoke-Checked "$cmake\cmake.exe" @('-S',"$ProjectRoot\native",'-B',$build,'-G','Ninja',
    "-DCMAKE_MAKE_PROGRAM=$cmake\ninja.exe","-DCMAKE_TOOLCHAIN_FILE=$NativeSdk\build\cmake\ohos.toolchain.cmake",
    '-DOHOS_ARCH=arm64-v8a','-DOHOS_STL=c++_shared','-DCMAKE_BUILD_TYPE=Release',"-DORCHARD_GPU=$gpu")
$targets=@('-C',$build,'-j','8','honguo_ikernel','orchard_prepare')
if($WithGpu) { $targets += 'orchard_graphics' }
Invoke-Checked "$cmake\ninja.exe" $targets
New-Item -Path $to -ItemType Directory -Force | Out-Null
foreach($file in "$build\liborchard_graphics.so","$ProjectRoot\out\gpu\libreims_vgpu.so"){
    $dst=Join-Path $to (Split-Path $file -Leaf)
    if($WithGpu){
        Copy-Item -LiteralPath $file -Destination $dst -Force
    } elseif(Test-Path -LiteralPath $dst){
        if (!(Test-Path -LiteralPath $file) -or (Get-FileHash $dst).Hash -ne (Get-FileHash $file).Hash) {
            throw "Unknown optional library already in package: $dst"
        }
        Remove-Item -LiteralPath $dst
    }
}
foreach ($lib in @('libhonguo_ikernel.so','liborchard_prepare.so')) {
    Copy-Item -LiteralPath "$build\$lib" -Destination "$to\$lib" -Force
}
