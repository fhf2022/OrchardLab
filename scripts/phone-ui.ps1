# SPDX-License-Identifier: GPL-3.0-or-later
function Get-OrchardWindow {
  $window=Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-a'")
  $orchard=($window | Select-String '^\s*orchardlab\d*\s+\d+\s+(\d+)\s+(\d+)\s+'| Select-Object -First 1)
  if(!$orchard){throw 'App window absent'}
  $wid=$orchard.Matches[0].Groups[2].Value
  if (!($window -match "^Focus window:\s+$wid\s*$")) {
    # IME transitions can transiently remove focus. Do not click until
    # the exact same app window has regained focus.
    $until = [datetime]::UtcNow.AddSeconds(3)
    do {
      Start-Sleep -Milliseconds 220
      $window=Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-a'")
      if ($window -match "^Focus window:\s+$wid\s*$") { break }
    } while ([datetime]::UtcNow -lt $until)
    if (!($window -match "^Focus window:\s+$wid\s*$")) {throw 'Phone in use'}
  }
  return @{Win=$wid;Process=$orchard.Matches[0].Groups[1].Value}
}
function Get-OrchardBounds($wid, [string]$Id) {
  $inspector=Invoke-Phone @('shell',"hidumper -s WindowManagerService -a '-w $wid -inspector'")
  if (!$Id) { throw 'Missing control identifier' }
  $pattern = '^\s*compid: ' + [regex]::Escape($Id) + '\s*$'
  $line=($inspector|Select-String $pattern|Select-Object -Last 1).LineNumber
  if (!$line){ throw "OrchardLab control unavailable: $Id" }
  $info = $inspector[($line-3)..($line+12)]
  if (!($info -match 'visible: 1')) {throw 'Control not visible'}
  if ($Id -eq 'run-check' -and !($info -match 'clickable: 1')) {throw 'Button unavailable'}
  $rect=@{}
  foreach($l in $info) { if($l -match '^\s*(top|left|width|height):\s*([0-9.]+)'){$rect[$Matches[1]]=[double]$Matches[2]} }
  if($rect.Count -ne 4 -or !$rect.width -or !$rect.height){throw 'No bounds'}
  return $rect
}
function Get-OrchardPoint($wid, [string]$Id) {
  $rect=Get-OrchardBounds $wid $Id
  return "$([int]($rect.left+$rect.width/2)) $([int]($rect.top+$rect.height/2))"
}

# Read only this signed debug HAP's current session trace. Backboardd
# outlives SpringBoard, so the display socket cannot identify the shell.
function Get-GuestShell {
    $pattern = '^host-exec .*program=SpringBoard$|^ikernel: pid [0-9]+ .*/SpringBoard, host '
    $trace = 'data/storage/el2/base/haps/entry/files/orchard-boot.log'
    # The supervisor unlinks both logs at session start and keeps one
    # earlier segment when the active log grows beyond 4 MiB.
    $query = "if [ -r $trace.previous ]; then grep -E '$pattern' $trace.previous; fi; grep -E '$pattern' $trace"
    $lines = @(Invoke-Phone @('shell','-b','cn.fhf.orchardlab',$query))
    $starts = @($lines | Where-Object { $_ -match '^host-exec .*program=SpringBoard$' })
    if (!$starts.Count -or $lines[-1] -notmatch '^host-exec ms=(\d+) host=(\d+) guest=(\d+) .*program=SpringBoard$') {
        return
    }
    [pscustomobject]@{ Identity="$($Matches[1])-$($Matches[2])-$($Matches[3])"
        HostPid=$Matches[2]; GuestPid=$Matches[3]; Starts=$starts.Count }
}
