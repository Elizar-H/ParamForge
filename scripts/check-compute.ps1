$ErrorActionPreference = 'Stop'
if ($env:OS -ne 'Windows_NT') { throw 'Use CMake -S src/compute directly on this platform.' }
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'workspace.ps1')
$work = Get-ParamForgeWorkRoot
$run = Join-Path $work ('compute-checks\run-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $run | Out-Null

# Initialize only MSVC and the Visual Studio CMake/Ninja. Do not initialize Qt.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -version '[17.0,19.0)' -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'Visual Studio C++ x64 build tools were not found.' }
$vs = $vs | Select-Object -First 1
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ctest = Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
$ninja = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
foreach ($file in @($vcvars, $cmake, $ctest, $ninja)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw ('Required tool was not found: ' + $file) }
}
$variables = @('PATH','INCLUDE','LIB','LIBPATH','VCToolsInstallDir','VCToolsRedistDir','WindowsSdkDir','VCINSTALLDIR',
    'VSINSTALLDIR','VSLANG','CMAKE_PREFIX_PATH','CMAKE_MODULE_PATH','Qt6_DIR','Qt5_DIR','QT_DIR','QTDIR',
    'Qt6_ROOT','Qt5_ROOT','QT_ROOT','QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH','PARAMFORGE_QT_ROOT')
$saved = @{}
foreach ($name in $variables) { $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process') }

function Invoke-Checked([string]$Tool, [string[]]$Arguments, [string]$Log) {
    $previous = $ErrorActionPreference
    try {
        # PowerShell 5 considers benign native stderr a cmdlet error.
        $ErrorActionPreference = 'Continue'
        & $Tool @Arguments *> $Log
        if ($LASTEXITCODE -ne 0) {
            Get-Content -LiteralPath $Log -Tail 40
            throw ('Compute check failed: ' + $Log)
        }
    }
    finally { $ErrorActionPreference = $previous }
}
function Is-QtPath([string]$Path) {
    if ($Path -match '(?i)(^|[\\/])Qt[^\\/]*([\\/]|$)') { return $true }
    if (-not $Path -or -not (Test-Path -LiteralPath $Path -PathType Container)) { return $false }
    return (Test-Path -LiteralPath (Join-Path $Path 'Qt6Core.dll')) -or
           (Test-Path -LiteralPath (Join-Path $Path 'Qt5Core.dll'))
}

try {
    $compilerEnvironment = & cmd.exe /d /c ('call "' + $vcvars + '" x64 >nul && set')
    if ($LASTEXITCODE -ne 0) { throw 'Cannot initialize the C++ compiler environment.' }
    foreach ($line in $compilerEnvironment) {
        if ($line -match '^(PATH|INCLUDE|LIB|LIBPATH|VCToolsInstallDir|VCToolsRedistDir|WindowsSdkDir|VCINSTALLDIR|VSINSTALLDIR)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
    foreach ($name in @('PATH','INCLUDE','LIB','LIBPATH')) {
        $items = [Environment]::GetEnvironmentVariable($name, 'Process') -split ';'
        $clean = $items | Where-Object { $_ -and -not (Is-QtPath $_) }
        [Environment]::SetEnvironmentVariable($name, ($clean -join ';'), 'Process')
    }
    foreach ($name in @('CMAKE_PREFIX_PATH','CMAKE_MODULE_PATH','Qt6_DIR','Qt5_DIR','QT_DIR','QTDIR',
        'Qt6_ROOT','Qt5_ROOT','QT_ROOT','QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH','PARAMFORGE_QT_ROOT')) {
        [Environment]::SetEnvironmentVariable($name, $null, 'Process')
    }
    $compilerFolder = Join-Path $env:VCToolsInstallDir 'bin\Hostx64\x64'
    $compiler = Join-Path $compilerFolder 'cl.exe'
    $dumpbin = Join-Path $compilerFolder 'dumpbin.exe'
    $prefix = $null
    if (Test-Path -LiteralPath (Join-Path $compilerFolder '1033\clui.dll')) {
        $env:VSLANG = '1033'
        $prefix = 'Note: including file: '
    }
    elseif (Test-Path -LiteralPath (Join-Path $compilerFolder '1049\clui.dll')) {
        $env:VSLANG = '1049'
        $prefix = 'Примечание: включение файла: '
    }
    $arguments = @('-G','Ninja','-S',(Join-Path $projectRoot 'src\compute'),'-B',$run,
        ('-DCMAKE_MAKE_PROGRAM=' + $ninja),('-DCMAKE_CXX_COMPILER=' + $compiler),
        '-DCMAKE_BUILD_TYPE=Release','-DBUILD_TESTING=ON','-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
        '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded','-DCMAKE_PREFIX_PATH=',
        '-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF','-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF',
        '-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON','-DCMAKE_DISABLE_FIND_PACKAGE_Qt5=ON',
        '-DCMAKE_DISABLE_FIND_PACKAGE_QT=ON')
    if ($prefix) { $arguments += ('-DCMAKE_CL_SHOWINCLUDES_PREFIX=' + $prefix) }
    Invoke-Checked $cmake $arguments (Join-Path $run 'configure.txt')
    Invoke-Checked $cmake @('--build',$run,'--parallel','1','--verbose') (Join-Path $run 'build.txt')
    Invoke-Checked $ninja @('-C',$run,'-t','deps') (Join-Path $run 'headers.txt')
    $dependencies = Get-Content -LiteralPath (Join-Path $run 'headers.txt') -Raw
    if ($dependencies -match '#deps 0,' -or $dependencies -notmatch 'numerics\.h' -or
        $dependencies -notmatch 'axial_stock\.h' -or $dependencies -notmatch 'passes\.h') {
        throw ('MSVC include dependencies were not recorded: ' + $run)
    }
    Invoke-Checked $ninja @('-C',$run,'-t','commands','ParamForge.Compute.Tests') (Join-Path $run 'commands.txt')
    $exe = Join-Path $run 'ParamForge.Compute.Tests.exe'
    Invoke-Checked $dumpbin @('/nologo','/imports',$exe) (Join-Path $run 'imports.txt')
    $traces = @('headers.txt','commands.txt','compile_commands.json','imports.txt') | ForEach-Object { Join-Path $run $_ }
    if (Select-String -LiteralPath $traces -Quiet -Pattern '(?i)([\\/](Qt[56]?|QtCore|QtGui|QtWidgets)[\\/]|Qt[56][\w.-]*\.(dll|lib)|qmake|_autogen[\\/])') {
        throw ('Qt was found in the standalone compilation, link or runtime evidence: ' + $run)
    }
    Invoke-Checked $ctest @('--test-dir',$run,'--output-on-failure','--verbose') (Join-Path $run 'tests.txt')
    Write-Output ('Standalone compute checks: ' + $run)
}
finally {
    foreach ($name in $variables) { [Environment]::SetEnvironmentVariable($name, $saved[$name], 'Process') }
}
