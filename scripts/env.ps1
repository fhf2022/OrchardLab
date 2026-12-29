# SPDX-License-Identifier: GPL-3.0-or-later
$ErrorActionPreference = 'Stop'
$ProjectRoot = Split-Path $PSScriptRoot -Parent
if (-not $env:DEVECO_HOME) { $env:DEVECO_HOME = 'C:\Program Files\Huawei\DevEco Studio' }
if (-not $env:DEVECO_SDK_HOME) { $env:DEVECO_SDK_HOME = "$env:DEVECO_HOME\sdk" }
$env:JAVA_HOME = "$env:DEVECO_HOME\jbr"
$env:NODE_HOME = "$env:DEVECO_HOME\tools\node"
$env:HVIGOR_USER_HOME = "$ProjectRoot\out\hvigor"
$env:TEMP = "$ProjectRoot\out\tmp"
$env:TMP = $env:TEMP
$env:npm_config_cache = "$ProjectRoot\out\npm"
$env:TMPDIR = $env:TEMP
$env:PATH = "$env:NODE_HOME;$env:JAVA_HOME\bin;$env:DEVECO_HOME\tools\ohpm\bin;$env:DEVECO_HOME\tools\hvigor\bin;$env:PATH"
$Toolchains = "$env:DEVECO_SDK_HOME\default\openharmony\toolchains"
$NativeSdk = "$env:DEVECO_SDK_HOME\default\openharmony\native"
$Hdc = "$Toolchains\hdc.exe"
foreach ($orchardDirectory in @($env:TEMP, $env:HVIGOR_USER_HOME, "$ProjectRoot\out\logs", "$ProjectRoot\signing")) {
    New-Item -Path $orchardDirectory -ItemType Directory -Force | Out-Null
}
function Invoke-Checked([string]$Program, [string[]]$Options) {
    & $Program @Options
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}
