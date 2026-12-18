param([ValidateSet('Debug', 'Release')][string]$Configuration = 'Release', [switch]$NoDeploy)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'native-tools.ps1')
$tools = Initialize-ParamForgeNativeTools -Preset ('windows-' + $Configuration.ToLowerInvariant())
Invoke-ParamForgeBuild $tools $projectRoot
if (-not $NoDeploy -and $Configuration -eq 'Release') {
    . (Join-Path $PSScriptRoot 'deploy.ps1')
    $stage = Join-Path (Join-Path $projectRoot 'build') ('staging\app-' + [Guid]::NewGuid().ToString('N'))
    Copy-ParamForgeApplication $tools $projectRoot $stage
    Copy-ParamForgeExamples -ProjectRoot $projectRoot -Destination $stage
    Install-ParamForgeApplication -ProjectRoot $projectRoot -Stage $stage
}
