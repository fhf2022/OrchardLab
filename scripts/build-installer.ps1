# SPDX-License-Identifier: GPL-3.0-or-later
# Reproduce the Honguo Go/arm64 TLS and startup overlays without WSL.
param(
    [ValidateSet('Auto','Core','Upstream')][string]$GuestMode='Auto',
    [ValidatePattern('^[a-fA-F0-9]{64}$')][string]$LocalGuestSha256,
    [switch]$WithGpu,
    [switch]$TestOnly
)
. "$PSScriptRoot\env.ps1"
$gp="$ProjectRoot\out\go"
$env:GOROOT="$ProjectRoot\out\tools\go"
$llvm="$NativeSdk\llvm\bin"
$env:PATH="$env:GOROOT\bin;$llvm;$env:PATH"
$env:GOPATH="$gp\path"
$env:GOCACHE="$gp\cache"
$env:GOTMPDIR=$env:TEMP
$env:GOTELEMETRY='off'
$env:GOTOOLCHAIN='local'
$env:GOENV='off'
$env:GOFLAGS='-buildvcs=false'
$env:GOMODCACHE="$gp\pkg"
$fw="$ProjectRoot\out\native-src\idroid\tools\fwprep"
$port="$ProjectRoot\out\native-src\honguo\app\ports\idroid"
if (!(Test-Path -LiteralPath "$env:GOROOT\bin\go.exe")) {
    $file='go1.26.12.windows-amd64.zip'
    $hash='9c7ccefaccc9865cc5493fb02f6eddc053d45acbc6e86f30ab6c400613d7fcf4'
    $folder="$ProjectRoot\out\tools"
    New-Item -ItemType Directory -Path $folder -Force | Out-Null
    $zip="$folder\$file"
    Invoke-WebRequest -UseBasicParsing -Uri "https://go.dev/dl/$file" -OutFile $zip
    if ((Get-FileHash -LiteralPath $zip).Hash -ne $hash) { throw 'Go download mismatch' }
    Invoke-Checked tar.exe @('-xf',$zip,'-C',$folder)
    Remove-Item -LiteralPath $zip
}
if ((go version) -notmatch 'go1\.26\.12 windows/amd64') { throw 'Expected project Go 1.26.12' }
Push-Location $fw
try {
    if ($TestOnly) {
        $tests = @('policy.go','network.go','network_test.go','asset_publish.go','asset_publish_test.go','ipa.go','share.go','documents.go','share_windows.go','policy_test.go','ipa_test.go','share_test.go','documents_test.go')
        $files = @($tests | ForEach-Object { Join-Path "$ProjectRoot\native\installer" $_ })
        Invoke-Checked go (@('test','-count=1','-v') + $files)
        return
    }
    Invoke-Checked go @('mod','download')
} finally { Pop-Location }
$work="$gp\build";$ms="$work\fwprep";$ap="$work\apfs";$drv="$ProjectRoot\out\logs\go-build.log";
New-Item -ItemType Directory -Path $work -Force | Out-Null
if (!(Test-Path $ap)) {
    Push-Location $fw
    try {
        $path=go list -m -f '{{.Dir}}' github.com/blacktop/go-apfs
        if (!$path -or !(Test-Path "$path\reader.go")){throw 'go-apfs module missing'}
        Copy-Item -LiteralPath $path -Destination $ap -Recurse
        Get-ChildItem -LiteralPath $ap -File -Recurse | ForEach-Object { $_.IsReadOnly=$false }
    } finally {Pop-Location}
}
if(!(Test-Path "$ap\.orchard-patched")) {
    foreach ($part in @('go-apfs','go-apfs-owner','go-apfs-meta')){
            git -C $ap -c core.autocrlf=false apply --unidiff-zero --no-index --whitespace=nowarn "$fw\$part.patch"
            if ($LASTEXITCODE){throw "$part"}
        }
    [IO.File]::WriteAllText("$ap\.orchard-patched","v1")
}
if(!(Test-Path $ms)){Copy-Item -LiteralPath $fw -Destination $ms -Recurse}
Copy-Item "$port\ohos\installer\links.go" "$ms\honguo_links.go" -Force
foreach ($name in @("data.go","install.go","launchd.go")) { Copy-Item "$fw\$name" "$ms\$name" -Force }
git -C $ms -c core.autocrlf=false apply --no-index --whitespace=error "$ProjectRoot\patches\fwprep-ios.patch"
if ($LASTEXITCODE) { throw 'iOS installer patch' }
Copy-Item "$ProjectRoot\native\installer\policy.go" "$ms\orchard_policy.go" -Force
Copy-Item "$ProjectRoot\native\installer\network.go" "$ms\orchard_network.go" -Force
Copy-Item "$ProjectRoot\native\installer\services.go" "$ms\orchard_services.go" -Force
Copy-Item "$ProjectRoot\native\installer\ipa.go" "$ms\orchard_ipa.go" -Force
Copy-Item "$ProjectRoot\native\installer\documents.go" "$ms\orchard_documents.go" -Force
Copy-Item "$ProjectRoot\native\installer\share.go" "$ms\orchard_share.go" -Force
Copy-Item "$ProjectRoot\native\installer\share_linux.go" "$ms\orchard_share_linux.go" -Force
Copy-Item "$ProjectRoot\native\installer\phone.go" "$ms\orchard.go" -Force
Copy-Item "$ProjectRoot\native\installer\assets.go" "$ms\orchard_assets.go" -Force
Copy-Item "$ProjectRoot\native\installer\asset_publish.go" "$ms\orchard_asset_publish.go" -Force
Copy-Item "$ProjectRoot\native\installer\core.go" "$ms\orchard_core.go" -Force
$profileFile = if ($WithGpu) { 'graphics.go' } else { 'software.go' }
Copy-Item "$ProjectRoot\native\installer\$profileFile" "$ms\orchard_graphics.go" -Force
$archive="$ProjectRoot\out\tools\guest.zip"
if ($LocalGuestSha256 -and $GuestMode -ne 'Auto') { throw 'Specify either GuestMode or LocalGuestSha256.' }
$tags=@()
if ($GuestMode -eq 'Core' -or ($GuestMode -eq 'Auto' -and !$LocalGuestSha256 -and !(Test-Path -LiteralPath $archive))) {
    # Keep a clean checkout buildable after upstream Actions artifacts expire.
    if($WithGpu) { throw 'The iOS graphics driver requires a verified guest archive.' }
    $tags=@('-tags=orchard_core')
    Write-Host 'Source build without optional iDroid helpers.'
} else {
    $cli=Get-Command gh.exe -ErrorAction SilentlyContinue
    $gh=if ($cli) { $cli.Source } else { "$env:ProgramFiles\GitHub CLI\gh.exe" }
    if ($LocalGuestSha256) { $archive="$ProjectRoot\out\tools\guest-local.zip" }
    $arguments=@('-B',"$ProjectRoot\native\installer\guest.py","$port\guest.lock",
        $archive,"$ms\orchard-guest",$gh)
    if ($LocalGuestSha256) { $arguments += $LocalGuestSha256 }
    if ($WithGpu) { $tags=@('-tags=orchard_gpu'); $arguments += '--graphics' }
    Invoke-Checked python $arguments
    if ($WithGpu) {
        if (!(Test-Path "$ProjectRoot\out\tools\rust\lib\rustlib\x86_64-pc-windows-gnu\bin\rust-lld.exe")) {
            Invoke-Checked python @('-B', "$PSScriptRoot\gpu-rust.py")
        }
        Invoke-Checked python @('-B', "$PSScriptRoot\build-status.py", $llvm,
            "$ms\orchard-guest\usr\libexec\orchard-status")
    }
    Write-Host 'Building with arm64e iDroid helpers.'
}
$rt="$env:GOROOT\src\runtime"
$srcTls="$rt\tls_arm64.s"
$srcStart="$rt\rt0_linux_arm64.s"
$destStart="$work\rt0_linux_arm64.s"
$destTls="$port\ohos\installer\tls_arm64.s"
if(!([IO.File]::ReadAllText($srcTls).Contains('GLOBL runtime·tls_g+0(SB), TLSBSS'))){throw 'Go TLS ABI changed'}
$code = [IO.File]::ReadAllText("$rt\rt0_android_arm64.s")
if(!$code.Contains('_rt0_arm64_android_lib(SB)') -or !$code.Contains('_rt0_arm64_android_argv')){throw 'Go c-archive startup changed'}
[IO.File]::WriteAllText($destStart,$code.Replace('_rt0_arm64_android','_rt0_arm64_linux'))
$overlay = @{Replace=@{$srcTls=$destTls; $srcStart=$destStart}}|ConvertTo-Json
[IO.File]::WriteAllText("$work\overlay.json",$overlay)
$env:GOOS='linux';$env:GOARCH='arm64';$env:CGO_ENABLED='1'
$env:CC='clang.exe --target=aarch64-linux-ohos "--sysroot='+$NativeSdk.Replace('\','/')+'/sysroot"'
$env:AR='llvm-ar.exe'
Push-Location $ms
try {
go mod edit '-replace=github.com/blacktop/go-apfs=../apfs'
if ($LASTEXITCODE){throw 'go mod edit'}
go build @tags "-overlay=$work\overlay.json" -trimpath -buildmode=c-archive '-ldflags=-s -w' -o "$work\fwprep.a" . *> $drv
if ($LASTEXITCODE) { Get-Content $drv -Tail 10; throw 'fwprep build failed' }
} finally { Pop-Location }
