# SPDX-License-Identifier: GPL-3.0-or-later
. "$PSScriptRoot\env.ps1"
& "$PSScriptRoot\prepare-native.ps1"
& "$PSScriptRoot\build-installer.ps1"
$cmake = "$NativeSdk\build-tools\cmake\bin"
$build = "$ProjectRoot\out\honguo-hap"
$to = "$ProjectRoot\entry\libs\arm64-v8a"
Invoke-Checked "$cmake\cmake.exe" @('-S',"$ProjectRoot\native",'-B',$build,'-G','Ninja',
    "-DCMAKE_MAKE_PROGRAM=$cmake\ninja.exe","-DCMAKE_TOOLCHAIN_FILE=$NativeSdk\build\cmake\ohos.toolchain.cmake",
    '-DOHOS_ARCH=arm64-v8a','-DOHOS_STL=c++_shared','-DCMAKE_BUILD_TYPE=Release')
Invoke-Checked "$cmake\ninja.exe" @('-C',$build,'-j','8','honguo_ikernel','orchard_prepare')
New-Item -Path $to -ItemType Directory -Force | Out-Null
foreach ($lib in @('libhonguo_ikernel.so','liborchard_prepare.so')) {
    Copy-Item -LiteralPath "$build\$lib" -Destination "$to\$lib" -Force
}
