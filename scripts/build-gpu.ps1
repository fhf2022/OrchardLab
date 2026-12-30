# SPDX-License-Identifier: GPL-3.0-or-later
# Windows host equivalent of Honguo's app/ports/idroid/gpu/build.py.
. "$PSScriptRoot\env.ps1"
$gr="$ProjectRoot\out\gpu"
$rt="$ProjectRoot\out\tools\rust"
$llvm="$NativeSdk\llvm\bin"
$port="$ProjectRoot\out\native-src\honguo\app\ports\idroid"
$tt='aarch64-unknown-linux-ohos'
& python -B "$PSScriptRoot\gpu-cache.py" check $NativeSdk
if (!$LASTEXITCODE) { Write-Host 'Using verified OHOS GPU runtime'; return }
if ($LASTEXITCODE -ne 3) { throw 'GPU cache validation failed' }
Invoke-Checked python @('-B',"$PSScriptRoot\prepare-gpu.py")
Invoke-Checked python @('-B',"$PSScriptRoot\gpu-rust.py")
$vars=@{
    CARGO_HOME="$gr\cargo"; CARGO_TARGET_DIR="$gr\target"
    PATH="$rt\bin;$rt\lib\rustlib\x86_64-pc-windows-gnu\bin;$rt\lib\rustlib\x86_64-pc-windows-gnu\bin\self-contained;$llvm;$env:PATH"
    OHOS_SDK_NATIVE=$NativeSdk; HONGUO_SPIRV="$port\gpu\spirv.rs"
    CARGO_BUILD_JOBS='6'; CARGO_PROFILE_RELEASE_DEBUG='0'; CARGO_PROFILE_RELEASE_INCREMENTAL='false'
    CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_LINKER="$gr\ohos-clang.exe"
    CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_RUSTFLAGS='--cfg aes_armv8'
    CARGO_TARGET_X86_64_PC_WINDOWS_GNU_RUSTFLAGS='-C link-self-contained=yes'
    CC_aarch64_unknown_linux_ohos="$gr\ohos-clang.exe"
    CXX_aarch64_unknown_linux_ohos="$gr\ohos-clang++.exe"
    AR_aarch64_unknown_linux_ohos="$llvm\llvm-ar.exe"
    RUSTC_WRAPPER="$gr\host-rustc.exe"
}
$before=@{}
Push-Location $gr
try {
    foreach ($name in $vars.Keys) {
        $before[$name]=[Environment]::GetEnvironmentVariable($name)
        [Environment]::SetEnvironmentVariable($name,$vars[$name])
    }
    $wrapper="$PSScriptRoot\gpu-clang.rs"
    $adapter="$gr\ohos-clang.exe"
    if (!(Test-Path -LiteralPath $adapter) -or (Get-Item $wrapper).LastWriteTimeUtc -gt (Get-Item $adapter).LastWriteTimeUtc) {
        Invoke-Checked "$rt\bin\rustc.exe" @('--edition=2021','-C','strip=symbols','-C','link-self-contained=yes','-O','-o',$adapter,$wrapper)
    }
    foreach($name in 'ohos-clang++.exe','host-rustc.exe') {
        if (!(Test-Path -LiteralPath $name) -or (Get-FileHash $name).Hash -ne (Get-FileHash $adapter).Hash) {
            Copy-Item -LiteralPath $adapter -Destination $name -Force
        }
    }
    $log="$ProjectRoot\out\logs\cargo-gpu.log"
    $params=@('rustc','--locked','--manifest-path',"$gr\reims-vgpu\Cargo.toml",'--release','--target',$tt,
        '-p','reims-vgpu-c','--lib','--crate-type','cdylib','--no-default-features','--','-C','link-arg=-Wl,-soname,libreims_vgpu.so')
    & "$rt\bin\cargo.exe" @params *> $log
    if ($LASTEXITCODE) { Get-Content $log -Tail 16; throw 'GPU library build failed' }
    $result="$gr\libreims_vgpu.so"
    Invoke-Checked "$llvm\llvm-strip.exe" @('--strip-unneeded','-o',"$result.tmp","$gr\target\$tt\release\libreims_vgpu_c.so")
    $dynamic=(& "$llvm\llvm-readelf.exe" -d "$result.tmp") -join ' '
    if ($LASTEXITCODE -or $dynamic -notmatch 'Library soname: \[libreims_vgpu\.so\]' -or
            $dynamic -match 'libSDL|libandroid\.so|liblog\.so|libart\.so') { throw 'Unexpected GPU dependencies' }
    if (!(Test-Path $result) -or (Get-FileHash $result).Hash -ne (Get-FileHash "$result.tmp").Hash) {
        Move-Item -LiteralPath "$result.tmp" -Destination $result -Force
    } else { Remove-Item -LiteralPath "$result.tmp" }
    Invoke-Checked python @('-B',"$PSScriptRoot\gpu-cache.py",'write',$NativeSdk)
    Invoke-Checked python @('-B',"$PSScriptRoot\gpu-cache.py",'check',$NativeSdk)
    Write-Host 'Validated ARM64 OHOS GPU runtime'
} finally {
    foreach($name in $before.Keys){[Environment]::SetEnvironmentVariable($name,$before[$name])}
    Pop-Location
}
