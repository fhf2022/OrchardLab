# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [string]$Target,
    [string]$ImageRoot = (Join-Path $env:USERPROFILE 'Downloads\OrchardLab\24B156__iPhone14,7'),
    [switch]$VerifyOnly
)
. "$PSScriptRoot\phone-env.ps1"

# Layout of dyld_cache_header / dyld_subcache_entry from mach-o/dyld_cache_format.h.
# Only accept the split arm64e cache used by the pinned device and build.
$bundle = 'cn.fhf.orchardlab'
$base = 'data/storage/el2/base/haps/entry/files/orchard-runtime/24B156/root'
$ImageRoot = (Get-Item -LiteralPath $ImageRoot).FullName.TrimEnd('\')
$cache = Join-Path $ImageRoot 'System\Library\Caches\com.apple.dyld\dyld_shared_cache_arm64e'
function Get-Header([string]$Path, [int]$Length) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($Path))
    try {
        $bytes = $reader.ReadBytes($Length)
        if ($bytes.Length -ne $Length) { throw "Short input: $Path" }
        return ,$bytes
    } finally { $reader.Dispose() }
}
function Invoke-Sandbox([string]$Command) {
    ((Invoke-Phone @('shell','-b',$bundle,$Command)) -join ' ').Trim()
}
$header = Get-Header $cache 568
if ([Text.Encoding]::ASCII.GetString($header,0,16) -cne "dyld_v1  arm64e`0" -or
    [BitConverter]::ToUInt32($header,396) -ne 81) { throw 'Expected the 24B156 arm64e cache.' }
$start = [BitConverter]::ToUInt32($header,392)
if ($start -lt 568 -or $start -gt 4MB) { throw 'Invalid subcache directory.' }
$bytes = Get-Header $cache ($start + 81*56)
$files = @((Get-Item -LiteralPath "$ImageRoot\usr\lib\dyld"),(Get-Item -LiteralPath "$ImageRoot\sbin\launchd"))
foreach ($file in $files) {
    $mach = Get-Header $file.FullName 32
    $type = if ($file.Name -eq 'dyld') { 7 } else { 2 }
    if ([BitConverter]::ToUInt32($mach,0) -ne 4277009103 -or
        [BitConverter]::ToUInt32($mach,4) -ne 16777228 -or
        [BitConverter]::ToUInt32($mach,12) -ne $type) { throw "Unexpected arm64 Mach-O: $file" }
}
for ($index = 1; $index -le 81; $index++) {
    $pos = $start + ($index-1)*56
    $suffix = [Text.Encoding]::ASCII.GetString($bytes,$pos+24,32).TrimEnd([char]0)
    if ($suffix -cnotmatch '^\.(\d{2})(\.dyld(data|readonly|linkedit))?$' -or [int]$Matches[1] -ne $index) {
        throw "Invalid subcache index $index"
    }
    $part = Get-Item -LiteralPath "$cache$suffix"
    $prefix = Get-Header $part.FullName 104
    if ([BitConverter]::ToString($prefix,0,16) -ne [BitConverter]::ToString($header,0,16) -or
        [BitConverter]::ToString($prefix,88,16) -ne [BitConverter]::ToString($bytes,$pos,16)) {
        throw "Subcache identity mismatch: $suffix"
    }
    $files += $part
}
# Publish the main index last. HAP updates keep the verified split files in place.
$files += Get-Item -LiteralPath $cache
if (!$VerifyOnly) {
    Invoke-Sandbox "mkdir -p $base/sbin $base/usr/lib $base/System/Library/Caches/com.apple.dyld" | Out-Null
}
$sent = 0
$checked = 0
foreach ($file in $files) {
    $relative = $file.FullName.Substring($ImageRoot.Length).Replace('\','/')
    if ($relative -cnotmatch '^/(sbin/launchd|usr/lib/dyld|System/Library/Caches/com\.apple\.dyld/dyld_shared_cache_arm64e[.a-z0-9]*)$') {
        throw "Unsafe runtime path: $relative"
    }
    $remote = "$base$relative"
    $sha = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    $current = Invoke-Sandbox "if [ -f $remote ]; then sha256sum $remote; else echo MISSING; fi"
    if ($current -eq 'MISSING') {
        if ($VerifyOnly) { throw "Missing $($file.Name) on phone." }
        Invoke-Phone @('file','send','-b',$bundle,$file.FullName,"./$remote") | Out-Null
        $check = Invoke-Sandbox "sha256sum $remote"
        if (($check -split '\s+')[0] -ne $sha) { throw "Transfer failed for $($file.Name)" }
        $sent++
    } elseif (($current -split '\s+')[0] -ne $sha) {
        throw "Existing $($file.Name) differs. Refusing to overwrite it."
    }
    $checked++
    Write-Output "[$checked/$($files.Count)] SHA-256 OK $($file.Name)"
}
Write-Output "Verified $checked files, sent $sent files, $(($files | Measure-Object -Property Length -Sum).Sum) bytes total."
