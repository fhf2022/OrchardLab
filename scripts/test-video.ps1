# SPDX-License-Identifier: GPL-3.0-or-later
# Open the --modern-link --video ABI app on the 390 x 844 point virtual phone first.
param(
    [string]$Target,
    [ValidateRange(5,90)][int]$Seconds=35,
    [switch]$HD,
    [switch]$AllowSoftware
)
. "$PSScriptRoot\phone-env.ps1"
. "$PSScriptRoot\phone-ui.ps1"
Add-Type -AssemblyName System.Drawing
$window = Get-OrchardWindow
$rect = Get-OrchardBounds $window.Win 'ios-touch'
if ([math]::Abs($rect.width/$rect.height - 390/844) -gt 0.003) { throw 'Unexpected guest aspect' }
$jobs = Invoke-Phone @('shell','ps -e -o uid,pid,comm')
$line = @($jobs | Where-Object { $_ -match "^\s*(\d+)\s+$($window.Process)\s+.*orchardlab" })
if ($line.Count -ne 1) { throw 'Missing guest host' }
$uid = ($line[0].Trim() -split '\s+')[0]
if (!($jobs -match "^\s*$uid\s+\d+\s+\[?OrchardABI\]?\s*$")) { throw 'Open the video test IPA first' }

function Assert-PlayerWindow {
    $w = Get-OrchardWindow
    if ($w.Process -ne $window.Process -or $w.Win -ne $window.Win) { throw 'Host changed' }
}
function Get-DecoderEvents {
    $log = Invoke-Phone @('shell','hilog -x -T OrchardVideo')
    $log | Where-Object { $_ -match "\s+$($window.Process)\s+\d+ .*orchardlab/OrchardVideo:" }
}
function Get-PlayerPixel([int]$x,[int]$y) {
    $bmp.GetPixel([int]($rect.left+$rect.width*$x/390),[int]($rect.top+$rect.height*$y/844))
}
function Read-PlayerScreen([switch]$CheckLayout) {
    Assert-PlayerWindow
    $null = Invoke-Phone @('shell',"snapshot_display -f $remote")
    Assert-PlayerWindow
    $null = Invoke-Phone @('file','recv',$remote,$local)
    $bmp = [System.Drawing.Bitmap]::new($local)
    try {
        if ($CheckLayout) {
            # Both green buttons flank a gap, below the preview row.
            foreach ($x in @(36,352)) {
                $p = Get-PlayerPixel $x 521
                if ($p.R -gt 50 -or $p.G -lt 60 -or $p.G -gt 110 -or $p.B -gt 94) {
                    throw 'Video test controls not visible'
                }
            }
            if ((Get-PlayerPixel 195 521).R -lt 200 -or (Get-PlayerPixel 213 585).R -lt 224) {
                throw 'Unexpected test screen'
            }
            return
        }
        $p = Get-PlayerPixel 195 404
        if ($HD -and [Math]::Min([int]$p.R, [Math]::Min([int]$p.G,[int]$p.B)) -lt 90) {
            # Only sampled screen positions, not an assertion about every display refresh.
            for ($x=59; $x -lt 331; $x+=2) {
                $mark = Get-PlayerPixel $x 465
                if ($mark.R -gt 215 -and $mark.G -gt 215 -and $mark.B -gt 215) {
                    $markers.Add($x)
                    break
                }
            }
        }
        if ($p.R -gt 145 -and $p.G -lt 110 -and $p.B -lt 110) { return 'R' }
        if ($p.G -gt 145 -and $p.R -lt 110 -and $p.B -lt 110) { return 'G' }
        if ($p.B -gt 145 -and $p.R -lt 110 -and $p.G -lt 110) { return 'B' }
        return '-'
    } finally { $bmp.Dispose() }
}

$id = [guid]::NewGuid().ToString('N')
$remote = "/data/local/tmp/orchard-video-$id.jpeg"
$local = "$ProjectRoot\out\tmp\orchard-video-$id.jpeg"
$markers = [Collections.Generic.List[int]]::new()
$sequence = ''
$last = '-'
try {
    Read-PlayerScreen -CheckLayout
    $prior = @(Get-DecoderEvents)
    Assert-PlayerWindow
    $px = [int]($rect.left+$rect.width*284/390)
    $py = [int]($rect.top+$rect.height*604/844)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $null = Invoke-Phone @('shell',"uitest uiInput click $px $py")
    do {
        $color = Read-PlayerScreen
        if ($color -ne '-' -and $color -ne $last) {
            $sequence += $color
            $last = $color
            Write-Host ('{0:N2}s {1}' -f $timer.Elapsed.TotalSeconds,$color)
        }
        if ($sequence -eq 'RGB' -and $color -eq '-') { break }
    } while ($timer.Elapsed.TotalSeconds -lt $Seconds)
} finally {
    if (Test-Path -LiteralPath $local -PathType Leaf) { Remove-Item -LiteralPath $local }
    & $Hdc -t $Target shell "rm -f $remote" | Out-Null
}
# The layer can disappear a little before the remote decoder finishes.
# Require one complete playback. Do not add up unrelated partial sessions.
$expected = if ($HD) { 72 } else { 18 }
$first = if ($HD) { 'first returned frame 1280x720 NV12 bytes=1382400' } else { 'first returned frame 320x180 NV12 bytes=86400' }
$grace = [Diagnostics.Stopwatch]::StartNew()
do {
    $new = @(Get-DecoderEvents | Where-Object { $_ -notin $prior })
    $decoded = 0
    $complete = $false
    foreach ($event in $new) {
        if ($event -match 'close stage=\w+ error=0 inputs=(\d+) returned=(\d+)\b') {
            $decoded = [Math]::Max($decoded, [int]$Matches[2])
            if ([int]$Matches[1] -eq $expected -and [int]$Matches[2] -eq $expected) { $complete = $true }
        }
    }
    if ($complete -or $AllowSoftware -or $sequence -ne 'RGB') { break }
    Start-Sleep -Milliseconds 300
} while ($grace.Elapsed.TotalSeconds -lt 4)
Write-Host "Observed $sequence. Decoder returned $decoded of $expected frame(s) in one session."
if ($sequence -ne 'RGB') { throw 'Missing or out-of-order displayed colors' }
if ($HD) {
    Write-Host "Marker positions $($markers -join ', ')"
    if (($markers | Sort-Object -Unique | Measure-Object).Count -lt 3) { throw 'Insufficient moving marker samples' }
    for ($i=1; $i -lt $markers.Count; ++$i) {
        if ($markers[$i] -lt $markers[$i-1]) { throw 'Displayed marker moved backwards' }
    }
}
if (!$AllowSoftware -and (!($new -match $first) -or !$complete)) {
    throw 'No complete hardware playback in this test interval'
}
