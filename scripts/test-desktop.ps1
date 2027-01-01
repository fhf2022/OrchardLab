# SPDX-License-Identifier: GPL-3.0-or-later
# Start on the first page of the guest Home Screen with no menu or alert open.
# Each pair swipes to the next page and back. Only the app's guest surface is measured.
# -Recent N only reads the last N completed touches of this running session.
[CmdletBinding(DefaultParameterSetName='Swipe')]
param(
    [string]$Target,
    [Parameter(ParameterSetName='Swipe')][ValidateRange(1,3)][int]$Pairs = 2,
    [Parameter(ParameterSetName='Swipe')][ValidateRange(1200,5000)][int]$SettleMs = 1700,
    [Parameter(ParameterSetName='Read',Mandatory)][ValidateRange(1,8)][int]$Recent
)
. "$PSScriptRoot\phone-env.ps1"
. "$PSScriptRoot\phone-ui.ps1"

function Get-OrchardPace($processId) {
    foreach ($line in (Invoke-Phone @('shell','hilog -x -T OrchardPace'))) {
        if ($line -match "\s+$processId\s+\d+ .*OrchardPace:.*windowUs=1000000 posts=(\d+) firstUs=(-?\d+) .*touchUs=(\d+)") {
            $posts = [int]$Matches[1]
            $first = [int]$Matches[2]
            $touch = [long]$Matches[3]
            # Older HAPs may not report conversion and relay costs.
            $cost = [regex]::Match($line, 'presentUs=(\d+) shared=(\d+) convertUs=(\d+) relayUs=(\d+)')
            $write = [regex]::Match($line, '\bwriteKiB=(\d+)\b')
            $peak = [regex]::Match($line, '\bpeakUs=(\d+)\b')
            [pscustomobject]@{
                Posts=$posts
                SharedPosts=if ($cost.Success) { [int]$cost.Groups[2].Value }
                PostGapMaxMs=if ($peak.Success -and $posts -gt 1) { [int]$peak.Groups[1].Value / 1000.0 }
                WriteKiB=if ($write.Success -and $posts) { [int]$write.Groups[1].Value }
                First=$first
                Touch=$touch
                SubmitMs=if ($cost.Success -and $posts) { [int]$cost.Groups[1].Value / 1000.0 }
                ConvertMs=if ($cost.Success -and [int]$cost.Groups[2].Value) { [int]$cost.Groups[3].Value / 1000.0 }
                RelayMs=if ($cost.Success -and [int]$cost.Groups[2].Value) { [int]$cost.Groups[4].Value / 1000.0 }
            }
        }
    }
}

function Get-OrchardPresent {
    $rows = Invoke-Phone @('shell',"hidumper -s RenderService -a 'ios-displaySurface fps'")
    if (@($rows | Where-Object { $_ -match '^\s*surface \[ios-displaySurface\]:\s*$' }).Count -ne 1) {
        throw 'Expected exactly one iOS surface in RenderService.'
    }
    # RSSurfaceFps::Dump prints flushTime:presentTime, both in monotonic nanoseconds.
    foreach ($row in $rows) {
        if ($row -match '^(\d+):(\d+)$' -and [long]$Matches[1] -gt 0 -and [long]$Matches[2] -ge [long]$Matches[1]) {
            [pscustomobject]@{ Flush=[long]$Matches[1]; Present=[long]$Matches[2] }
        }
    }
}

function Get-OrchardPercentile($samples, [double]$fraction) {
    if (!$samples.Count) { return $null }
    $ordered = @($samples | Sort-Object)
    [math]::Round($ordered[[int][math]::Ceiling($ordered.Count*$fraction)-1] / 1e6, 2)
}

$window = Get-OrchardWindow
$shell = Get-GuestShell
if (!$shell) { throw 'No running SpringBoard in this session.' }
function Assert-OrchardDesktop {
    $current = Get-GuestShell
    if (!$current -or $current.Identity -ne $shell.Identity) {
        throw 'SpringBoard exited or restarted during the gesture test.'
    }
}
$surface = Get-OrchardBounds $window.Win 'ios-touch'
if ($surface.width -lt 300 -or $surface.height -lt $surface.width) { throw 'Expected portrait guest.' }
function Measure-OrchardGesture($touch, $records, $i, $direction) {
    $t = $touch.Touch * 1000L
    if (!$records.Count) { throw 'Surface disappeared.' }
    $frames = @($records | Where-Object { $_.Flush -ge $t -and $_.Present -lt $t + 1000000000L } |
        Sort-Object -Property Present -Unique)
    $gaps = @(for ($j=1; $j -lt $frames.Count; $j++) { $frames[$j].Present - $frames[$j-1].Present })
    $delays = @($frames | ForEach-Object { $_.Present - $_.Flush })
    if (!$frames.Count) {
        # A stalled gesture can leave us on the same page. A blind
        # reversal from there goes to Today View and corrupts the run.
        Assert-OrchardDesktop
        $reason = if (!$touch.Posts) { 'no native submissions' } else { "$($touch.Posts) submissions without a matching presentation" }
        throw "Swipe $($i+1) had 0 displayed frames in one second ($reason). Check the page before continuing."
    }
    [pscustomobject]@{
        Swipe=$i+1
        Direction=$direction
        TouchUs=$touch.Touch
        Posts=$touch.Posts
        Presented=$frames.Count
        FirstPostMs=if ($touch.First -ge 0) { [math]::Round($touch.First/1000,2) }
        FirstPresentMs=if ($frames.Count) { [math]::Round(($frames[0].Present-$t)/1e6,2) }
        GapP50Ms=Get-OrchardPercentile $gaps 0.5
        GapP90Ms=Get-OrchardPercentile $gaps 0.9
        GapMaxMs=Get-OrchardPercentile $gaps 1
        FlushToPresentP50Ms=Get-OrchardPercentile $delays 0.5
        # Stage means describe submissions, which can include the last
        # frame of the interval even if its display came after 1 s.
        ConvertMeanMs=$touch.ConvertMs
        RelayMeanMs=$touch.RelayMs
        NativeSubmitMeanMs=$touch.SubmitMs
        NativeWriteMeanKiB=$touch.WriteKiB
        SharedPosts=$touch.SharedPosts
        PostGapMaxMs=$touch.PostGapMaxMs
    }
}

# Query completed gestures only. No input is sent in this mode. Refuse
# recycled surface records, a different shell, and overlapping windows.
if ($Recent) {
    $touches = @(Get-OrchardPace $window.Process | Select-Object -Last $Recent)
    if ($touches.Count -ne $Recent) { throw 'Not enough completed touch records.' }
    $first = $touches[0].Touch
    if ($first -lt 1000L * [long]($shell.Identity.Split('-')[0])) { throw 'Touch predates this SpringBoard.' }
    $records = @(Get-OrchardPresent)
    if (!$records.Count -or ($records.Flush | Measure-Object -Minimum).Minimum -gt $first * 1000L) {
        throw 'RenderService no longer has the complete gesture window.'
    }
    $rows = for ($i=0; $i -lt $Recent; $i++) {
        if ($i -and $touches[$i].Touch - $touches[$i-1].Touch -lt 1000000L) {
            throw 'Gestures overlap. Leave at least one second between touches.'
        }
        Measure-OrchardGesture $touches[$i] $records $i 'Observed'
    }
    $active = Get-OrchardWindow
    if ($window.Win -ne $active.Win -or $window.Process -ne $active.Process) { throw 'App changed.' }
    Assert-OrchardDesktop
    $rows
    return
}
$startX = [int]($surface.left + $surface.width * 0.93)
$endX = [int]($surface.left + $surface.width * 0.06)
$y = [int]($surface.top + $surface.height * 0.777)
$lastTouch = [long](@(Get-OrchardPace $window.Process | Select-Object -Last 1)[0].Touch)
if (!@(Get-OrchardPresent).Count) { throw 'No RenderService timestamps for the iOS surface.' }

for ($i=0; $i -lt 2*$Pairs; $i++) {
    $active = Get-OrchardWindow
    if ($window.Win -ne $active.Win -or $window.Process -ne $active.Process) { throw 'App changed.' }
    $bounds = Get-OrchardBounds $active.Win 'ios-touch'
    foreach ($name in 'top','left','width','height') {
        if ($bounds[$name] -ne $surface[$name]) { throw 'Guest display moved.' }
    }
    Assert-OrchardDesktop
    $action = if ($i%2) { "$endX $y $startX $y" } else { "$startX $y $endX $y" }
    $null = Invoke-Phone @('shell',"uinput -T -m $action 508")
    Start-Sleep -Milliseconds $SettleMs
    # A busy renderer may flush the completed sample late. Only poll the
    # same gesture. Never inject another swipe or reuse an earlier record.
    $retrieval = [Diagnostics.Stopwatch]::StartNew()
    do {
        $touches = @(Get-OrchardPace $window.Process | Where-Object { $_.Touch -gt $lastTouch })
        if ($touches.Count -or $retrieval.ElapsedMilliseconds -ge 1800) { break }
        Start-Sleep -Milliseconds 200
    } while ($true)
    if ($touches.Count -ne 1) { Assert-OrchardDesktop; throw "Expected one new OrchardPace record, found $($touches.Count)." }
    $touch = $touches[0]
    $lastTouch = $touch.Touch
    $direction = if ($i%2) { 'Right' } else { 'Left' }
    Measure-OrchardGesture $touch @(Get-OrchardPresent) $i $direction
}
# The host surface can still show the spinner after a shell exit. Recheck
# the process after the last frame window and before accepting the sample.
Assert-OrchardDesktop
