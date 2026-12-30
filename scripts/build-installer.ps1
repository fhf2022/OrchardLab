# SPDX-License-Identifier: GPL-3.0-or-later
# Reproduce the Honguo Go/arm64 TLS and startup overlays without WSL.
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
try { Invoke-Checked go @('mod','download') } finally { Pop-Location }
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
Copy-Item "$ProjectRoot\native\installer\services.go" "$ms\orchard_services.go" -Force
Copy-Item "$ProjectRoot\native\installer\phone.go" "$ms\orchard.go" -Force
Copy-Item "$ProjectRoot\native\installer\assets.go" "$ms\orchard_assets.go" -Force
$cli=Get-Command gh.exe -ErrorAction SilentlyContinue
$gh=if ($cli) { $cli.Source } else { "$env:ProgramFiles\GitHub CLI\gh.exe" }
Invoke-Checked python @('-B',"$ProjectRoot\native\installer\guest.py","$port\guest.lock",
    "$ProjectRoot\out\tools\guest.zip","$ms\orchard-guest",$gh)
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
go build "-overlay=$work\overlay.json" -trimpath -buildmode=c-archive '-ldflags=-s -w' -o "$work\fwprep.a" . *> $drv
if ($LASTEXITCODE) { Get-Content $drv -Tail 10; throw 'fwprep build failed' }
} finally { Pop-Location }
