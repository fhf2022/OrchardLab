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
    if (($manifest.module.requestPermissions.name -join ',') -cne 'ohos.permission.INTERNET,ohos.permission.GET_WIFI_INFO') {
        throw 'Unexpected HAP permissions. Only internet and Wi-Fi status are used.'
    }
    foreach ($required in @('ets/modules.abc','libs/arm64-v8a/libc++_shared.so')) {
        if (!$zip.GetEntry($required).Length) { throw "Missing $required" }
    }
    if ($zip.Entries.FullName -match '(\.(apk|dex|ipa|ipsw|dmg|aea|p12|p7b)$)|(^|/)(rootfs/|dyld_shared_cache_[^/]*$|dyld$|launchd$)') { throw 'Unexpected payload' }
    $libs=@('liborchard.so','libikernel.so','libhonguo_ikernel.so','liborchard_prepare.so')
    if ($zip.GetEntry('libs/arm64-v8a/libreims_vgpu.so') -or $zip.GetEntry('libs/arm64-v8a/liborchard_graphics.so')) {
        $libs += @('libreims_vgpu.so','liborchard_graphics.so')
    }
    foreach ($name in $libs) {
        $item = $zip.GetEntry("libs/arm64-v8a/$name")
        if (!$item.Length) { throw "Missing $name" }
        $proc = [Diagnostics.Process]::new()
        $proc.StartInfo.FileName = "$NativeSdk\llvm\bin\llvm-readelf.exe"
        $proc.StartInfo.Arguments = '--wide --file-header --section-headers --program-headers --dynamic --dyn-syms -'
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
                $elf -cmatch '\bTEXTREL\b' -or $elf -match 'libandroid\.so|liblog\.so|libart\.so') { throw "ELF check failed: $name" }
            $segments = [regex]::Matches($elf, '(?im)^\s*LOAD(?:\s+0x[0-9a-f]+){5}\s+([RWE ]+)\s+0x')
            if (!$segments.Count -or $elf -notmatch '(?m)^\s*GNU_STACK\s+.*\sRW\s+0x') {
                throw "Missing program headers or non-executable stack: $name"
            }
            foreach ($segment in $segments) {
                $flags = $segment.Groups[1].Value
                if ($flags.Contains('W') -and $flags.Contains('E')) { throw "Writable executable segment: $name" }
            }
            if ($name -eq 'liborchard_graphics.so' -and ($elf -notmatch 'GLOBAL\s+DEFAULT\s+\d+\s+RunOrchardGraphics\b' -or
                $elf -notmatch 'NEEDED.*libreims_vgpu\.so' -or $elf -notmatch 'NEEDED.*libvulkan\.so')) {
                throw 'Invalid graphics process library'
            }
            if ($name -eq 'libikernel.so') {
                $code = [regex]::Match($elf,'(?m)\.orchard_program\s+PROGBITS\s+([0-9a-f]+)\s+[0-9a-f]+\s+0*4000\s+00\s+AX\s')
                $tables = [regex]::Match($elf,'(?m)\.orchard_tables\s+NOBITS\s+([0-9a-f]+)\s+[0-9a-f]+\s+0*8000\s+00\s+WA\s')
                if (!$code.Success -or !$tables.Success -or
                    [Convert]::ToInt64($tables.Groups[1].Value,16) - [Convert]::ToInt64($code.Groups[1].Value,16) -ne 16384) {
                    throw 'Signed guest code/table layout changed.'
                }
                foreach ($symbol in @('OrchardProbe','OrchardHostCheck','OrchardSum','OrchardHello')) {
                    if ($elf -notmatch "GLOBAL\s+DEFAULT\s+\d+\s+$symbol\b") { throw "Missing export: $symbol" }
                }
            }
            if ($name -eq 'liborchard_prepare.so') {
                foreach ($symbol in @('RunOrchardPrepare', 'RunOrchardShare')) {
                    if ($elf -notmatch "GLOBAL\s+DEFAULT\s+\d+\s+$symbol\b") { throw "Missing $symbol" }
                }
            }
            if ($name -eq 'libhonguo_ikernel.so') {
                foreach ($symbol in @('RunHonguoSession','RunOrchardPhone')) {
                    if ($elf -notmatch "GLOBAL\s+DEFAULT\s+\d+\s+$symbol\b") { throw "Missing export: $symbol" }
                }
            }
            if ($name -eq 'liborchard.so') {
                foreach ($symbol in @('OH_Ability_StartNativeChildProcess','OH_NativeBuffer_Map',
                    'OH_NativeBuffer_Unmap','OH_NativeWindow_NativeWindowFlushBuffer')) {
                    if ($elf -notmatch "UND\s+$symbol\b") { throw "Missing native import: $symbol" }
                }
            }
        } finally { $source.Dispose(); $proc.Dispose() }
        Write-Output "$name ARM64, $($item.Length) bytes"
    }
    Write-Output "$($manifest.app.bundleName) · native phone debug HAP · OK"
} finally { $zip.Dispose() }
