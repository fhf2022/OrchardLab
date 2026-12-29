# SPDX-License-Identifier: GPL-3.0-or-later
. "$PSScriptRoot\env.ps1"
$revision = (Get-Content -LiteralPath "$ProjectRoot\upstream.lock" -Raw).Trim()
if ($revision -notmatch '^[0-9a-f]{40}$') { throw 'Invalid upstream.lock' }
$dir = "$ProjectRoot\vendor\idroid"
if (-not (Test-Path "$dir\.git")) {
    if (Test-Path $dir) { throw 'Unexpected vendor/idroid. Keep your files and check the directory.' }
    Invoke-Checked git @('init','-q',$dir)
    Invoke-Checked git @('-C',$dir,'remote','add','origin','https://github.com/tiann/iDroid.git')
    Invoke-Checked git @('-C',$dir,'fetch','--depth=1','origin',$revision)
    Invoke-Checked git @('-C',$dir,'checkout','--detach','-q',$revision)
}
if ((git -C $dir rev-parse HEAD) -ne $revision) { throw 'Unexpected vendor revision. Preserve local work before updating.' }
foreach ($name in @('0001-ohos-library.patch','0002-explicit-trap-context.patch',
    '0003-vm-ceiling.patch','0004-loader-stack.patch','0005-shared-arena.patch','0006-ipc-session.patch',
    '0007-embedded-surface.patch','0008-embedded-process.patch')) {
    $patch = "$ProjectRoot\patches\$name"
    git -C $dir apply --reverse --check $patch 2>$null
    if ($LASTEXITCODE -ne 0) {
        Invoke-Checked git @('-C',$dir,'apply','--check',$patch)
        Invoke-Checked git @('-C',$dir,'apply',$patch)
    }
}
if (-not (Test-Path "$ProjectRoot\build-profile.json5")) {
    Copy-Item "$ProjectRoot\build-profile.base.json5" "$ProjectRoot\build-profile.json5"
}
Write-Output "Ready: $revision"
