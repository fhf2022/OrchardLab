# SPDX-License-Identifier: GPL-3.0-or-later
. "$PSScriptRoot\env.ps1"
& "$PSScriptRoot\prepare.ps1"
$cmake = "$NativeSdk\build-tools\cmake\bin"
$target = "$ProjectRoot\out\kernel"
Invoke-Checked "$cmake\cmake.exe" @('-S',"$ProjectRoot\vendor\idroid",'-B',$target,'-G','Ninja',
  "-DCMAKE_MAKE_PROGRAM=$cmake\ninja.exe", "-DCMAKE_TOOLCHAIN_FILE=$NativeSdk\build\cmake\ohos.toolchain.cmake",
  '-DOHOS_ARCH=arm64-v8a','-DCMAKE_BUILD_TYPE=Release')
Invoke-Checked "$cmake\ninja.exe" @('-C',$target,'-j','5','ikernel')
$elf = & "$NativeSdk\llvm\bin\llvm-readelf.exe" -h -d "$target\libikernel.so"
if ($LASTEXITCODE -or !($elf -match 'Machine:\s+AArch64') -or !($elf -match 'Type:\s+DYN') -or ($elf -match 'TEXTREL|libandroid\.so')) { throw 'Unexpected ELF' }
$elf | Select-String 'Type:|Machine:|NEEDED'
