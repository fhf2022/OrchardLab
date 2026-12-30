# SPDX-License-Identifier: GPL-3.0-or-later
# The diagnostic interpreter's upstream.lock is intentionally independent.
. "$PSScriptRoot\env.ps1"
$honguo = '998bb77fae1959bb96870bdf267e7063dd0788de'
$kernel = 'a749a5a11c5b209576969e65f9df2eae7563145c'
$tree = '8bc8944f4f0111659f441564720927c972c8ff25'
$src = "$ProjectRoot\out\native-src"
function Get-NativeSource([string]$Name, [string]$Url, [string]$Rev) {
    $repo = "$src\$Name"
    if (!(Test-Path -LiteralPath "$repo\.git")) {
        if (Test-Path -LiteralPath $repo) { throw "Unexpected directory $repo" }
        Invoke-Checked git @('init','-q',$repo)
        Invoke-Checked git @('-C',$repo,'remote','add','origin',$Url)
    }
    if ((git -C $repo remote get-url origin) -cne $Url) { throw "Unexpected remote for $Name" }
    Invoke-Checked git @('-C',$repo,'config','core.autocrlf','false')
    $head = git -C $repo rev-parse --verify -q HEAD
    if (!$head) {
        if ((git -C $repo ls-files) -or (git -C $repo ls-files --others)) { throw "Uncommitted files in $Name" }
        Invoke-Checked git @('-C',$repo,'fetch','--no-tags','--depth=1','origin',$Rev)
        Invoke-Checked git @('-C',$repo,'checkout','--detach','-q',$Rev)
        $head = git -C $repo rev-parse HEAD
    }
    if ($head -ne $Rev -or (git -C $repo ls-files --others --exclude-standard)) {
        throw "Unexpected revision or untracked files in $Name. Local changes preserved."
    }
}
function Set-PhonePatch([string]$Name, [string]$Patch) {
    $repo = "$src\$Name"
    $file = "$ProjectRoot\patches\$Patch"
    git -C $repo diff --quiet
    if (!$LASTEXITCODE) {
        Invoke-Checked git @('-C',$repo,'apply','--whitespace=error',$file)
    }
    # Compare the working changes against the exact expected diff. Neither
    # a new checkout nor a reset is needed on subsequent builds.
    $actual = "$ProjectRoot\out\tmp\native-$Name-$PID.diff"
    try {
        Invoke-Checked git @('-C',$repo,'-c','core.abbrev=7','diff','--no-ext-diff','--no-color',
             '--src-prefix=a/','--dst-prefix=b/',"--output=$actual")
        if ((Get-FileHash $file).Hash -ne (Get-FileHash $actual).Hash) {
            throw "Unexpected edits in $Name. Local changes preserved."
        }
    } finally {
        if (Test-Path -LiteralPath $actual) { Remove-Item -LiteralPath $actual }
    }
}
Get-NativeSource 'honguo' 'https://github.com/hackeris/honguo.git' $honguo
Get-NativeSource 'idroid' 'https://github.com/tiann/iDroid.git' $kernel
$port = "$src\honguo\app\ports\idroid"
if ((Get-Content -LiteralPath "$port\upstream.lock" -Raw).Trim() -ne $kernel) { throw 'iDroid pin mismatch' }
Invoke-Checked git @('-C',"$src\honguo",'diff','--cached','--quiet')
Set-PhonePatch 'honguo' 'native-session.patch'
$series = @(Get-Content -LiteralPath "$port\patches\series")
if ($series.Count -ne 64 -or ($series -cnotmatch '^[a-z0-9-]+\.patch$')) { throw 'Unexpected Honguo series' }
$base = "$src\idroid"
if ((git -C $base write-tree) -eq (git -C $base rev-parse 'HEAD^{tree}')) {
    Invoke-Checked git @('-C',$base,'diff','--quiet')
    $paths = @($series | ForEach-Object { "$port\patches\$_" })
    Invoke-Checked git (@('-C',$base,'apply','--index','--whitespace=error') + $paths)
}
if ((git -C $base write-tree) -ne $tree) { throw 'Unexpected patched iDroid tree. Local changes preserved.' }
Set-PhonePatch 'idroid' 'native-ios-cache.patch'
Write-Host "Honguo $($honguo.Substring(0,7)) · $($series.Count) patches · iDroid $($kernel.Substring(0,7))"
