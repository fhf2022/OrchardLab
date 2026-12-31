# SPDX-License-Identifier: GPL-3.0-or-later
# Windows host test. Uses the same panel headers as the phone build.
. "$PSScriptRoot\env.ps1"
$native = Join-Path $ProjectRoot 'out\native-src'
$honguo = Join-Path $native 'honguo\app'
$panel = Join-Path $honguo 'entry\src\main\cpp\macos'
if (!(Test-Path -LiteralPath "$panel\panel_wire.h")) {
    throw 'Run scripts/prepare-native.ps1 first.'
}
# Clang supports the _Float16 conversion used by Scanout. Use the installed
# x86-64 MinGW C++ runtime for the host-side headers, thread support and link.
$cxx = (Get-Command g++.exe).Source
$target = (& $cxx -dumpmachine).Trim()
if ($target -ne 'x86_64-w64-mingw32') { throw 'Use x86-64 MinGW-w64 g++.' }
$clang = "$NativeSdk\llvm\bin\clang++.exe"
$builtin = (& $clang -print-resource-dir).Trim()
$gcc = [IO.Path]::GetFullPath((& $cxx -print-file-name=include).Trim())
$sysroot = Join-Path (Split-Path (Split-Path $cxx)) $target
$includes = @("$builtin\include", "$gcc\c++", "$gcc\c++\$target", "$gcc\c++\backward", "$sysroot\include")
$options = @('-std=c++17','-O2','-mf16c','-fno-exceptions','-DORCHARD_PHONE','-DORCHARD_FRAMES',
    '-I', "$ProjectRoot\native", '-I', $panel, '-I', "$honguo\ports\idroid", '-I', "$native\idroid\kernel")
foreach ($include in $includes) {
    if (!(Test-Path -LiteralPath $include -PathType Container)) { throw "Missing C++ headers in $include" }
    $options += @('-isystem', $include)
}
$test = Join-Path $env:TEMP ("frames-" + [guid]::NewGuid().ToString('N'))
try {
    Invoke-Checked $clang ($options + @('-idirafter',$gcc,'-c',"$ProjectRoot\tests\phone_frames.cpp",'-o',"$test.o"))
    Invoke-Checked $cxx @("$test.o",'-o',"$test.exe")
    Invoke-Checked "$test.exe" @()
} finally {
    foreach ($file in "$test.exe","$test.o") {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
}
