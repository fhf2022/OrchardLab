# SPDX-License-Identifier: GPL-3.0-or-later
param([string]$Path = "$PSScriptRoot\..\entry\build\default\outputs\default\entry-default-unsigned.hap")
. "$PSScriptRoot\env.ps1"
$zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Path).Path)
try {
    $stream = [IO.StreamReader]::new($zip.GetEntry('module.json').Open())
    try { $manifest = $stream.ReadToEnd() | ConvertFrom-Json } finally { $stream.Dispose() }
    if ($manifest.app.bundleName -cne 'cn.fhf.orchardlab' -or !$manifest.app.debug -or
        ($manifest.module.deviceTypes -join ',') -cne 'phone' -or $manifest.module.mainElement -cne 'EntryAbility') {
        throw 'Unexpected phone package metadata'
    }
    if ($manifest.module.requestPermissions) { throw 'The diagnostic HAP must not request any permissions' }
    foreach ($required in @('ets/modules.abc','libs/arm64-v8a/libc++_shared.so')) {
        if (!$zip.GetEntry($required).Length) { throw "Missing $required" }
    }
    if ($zip.Entries.FullName -match '(\.(apk|dex|ipa|ipsw|dmg|aea|p12|p7b)$)|(^|/)rootfs/') { throw 'Unexpected payload' }
    foreach ($name in @('liborchard.so','libikernel.so')) {
        $item = $zip.GetEntry("libs/arm64-v8a/$name")
        if (!$item.Length) { throw "Missing $name" }
        $proc = [Diagnostics.Process]::new()
        $proc.StartInfo.FileName = "$NativeSdk\llvm\bin\llvm-readelf.exe"
        $proc.StartInfo.Arguments = '--wide --file-header --dynamic --dyn-syms -'
        $proc.StartInfo.UseShellExecute = $false
        $proc.StartInfo.RedirectStandardInput = $true
        $proc.StartInfo.RedirectStandardOutput = $true
        $proc.StartInfo.CreateNoWindow = $true
        $source = $item.Open()
        try {
            [void]$proc.Start()
            $result = $proc.StandardOutput.ReadToEndAsync()
            $source.CopyTo($proc.StandardInput.BaseStream)
            $proc.StandardInput.Close()
            $proc.WaitForExit()
            $elf = $result.GetAwaiter().GetResult()
            if ($proc.ExitCode -or $elf -notmatch 'Machine:\s+AArch64' -or $elf -notmatch 'Type:\s+DYN' -or
                $elf -match 'TEXTREL|libandroid\.so|liblog\.so|libart\.so') { throw "ELF check failed: $name" }
            if ($name -eq 'libikernel.so') {
                foreach ($symbol in @('OrchardProbe','OrchardHostCheck','OrchardSum')) {
                    if ($elf -notmatch "GLOBAL\s+DEFAULT\s+\d+\s+$symbol\b") { throw "Missing export: $symbol" }
                }
            }
            if ($name -eq 'liborchard.so' -and $elf -notmatch 'UND\s+OH_Ability_StartNativeChildProcess\b') {
                throw 'Native Child Process binding is missing'
            }
        } finally { $source.Dispose(); $proc.Dispose() }
        Write-Output "$name ARM64, $($item.Length) bytes"
    }
    Write-Output "$($manifest.app.bundleName) · native phone debug HAP · OK"
} finally { $zip.Dispose() }
