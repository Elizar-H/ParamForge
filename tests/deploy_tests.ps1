param([Parameter(Mandatory)][string]$Run)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\scripts\deploy.ps1')
$root = Join-Path (Get-Item -LiteralPath $Run).FullName ('test deploy ' + [Guid]::NewGuid().ToString('N'))
$app = Join-Path $root 'app'
$exe = Join-Path $app 'ParamForge.exe'
$library = Join-Path $app 'cad\a.dll'
$late = Join-Path $app 'z.dll'
$reader = Join-Path $app 'cad\ParamForge.Step.exe'
$extra = Join-Path $app 'new.dll'

function New-TestStage([string]$Version) {
    $dir = Join-Path $root ('build\staging\app-' + [Guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory((Join-Path $dir 'cad'))
    [IO.File]::WriteAllText((Join-Path $dir 'ParamForge.exe'), $Version)
    [IO.File]::WriteAllText((Join-Path $dir 'cad\a.dll'), $Version)
    [IO.File]::WriteAllText((Join-Path $dir 'cad\ParamForge.Step.exe'), $Version)
    [IO.File]::WriteAllText((Join-Path $dir 'z.dll'), $Version)
    return $dir
}

function Assert-TestInstallation([string]$Version) {
    foreach ($path in @($exe, $reader, $library, $late)) {
        if ([IO.File]::ReadAllText($path) -ne $Version) { throw "Wrong installed version: $path" }
    }
    if (Get-ChildItem -LiteralPath $app -Directory -Filter 'app-*') { throw 'Nested deployment.' }
}

function Assert-InstallRefused([string]$Stage) {
    try { Install-ParamForgeApplication -ProjectRoot $root -Stage $Stage | Out-Null }
    catch { return }
    throw "Invalid deployment succeeded: $Stage"
}

$first = New-TestStage 'one'
if ((Install-ParamForgeApplication -ProjectRoot $root -Stage $first) -ne $exe) { throw 'Unexpected shortcut target.' }
Assert-TestInstallation 'one'

# Reproduce the old race: an unrelated writer creates app after the
# previous installation has been archived and before the stage is moved.
$archived = Join-Path $root 'old'
[IO.Directory]::Move($app, $archived)
$second = New-TestStage 'two'
[void][IO.Directory]::CreateDirectory($app)
$local = Join-Path $app 'local.txt'
[IO.File]::WriteAllText($local, 'keep')
Install-ParamForgeApplication -ProjectRoot $root -Stage $second | Out-Null
Assert-TestInstallation 'two'
if ([IO.File]::ReadAllText($local) -ne 'keep') { throw 'Local file lost.' }

# A locked dependency must undo the previous replacement and the new file.
$blocked = New-TestStage 'three'
[IO.File]::WriteAllText((Join-Path $blocked 'new.dll'), 'new')
$busy = [IO.File]::Open($late, 'Open', 'Read', 'None')
try { Assert-InstallRefused $blocked } finally { $busy.Dispose() }
Assert-TestInstallation 'two'
if ([IO.File]::Exists($extra) -or [IO.File]::ReadAllText((Join-Path $blocked 'cad\a.dll')) -ne 'three') {
    throw 'Partial deployment after failure.'
}

$complete = New-TestStage 'four'
foreach ($file in @($exe, $reader, (Join-Path $root 'build\deploy.lock'))) {
    $busy = [IO.File]::Open($file, 'Open', 'Read', 'None')
    try { Assert-InstallRefused $complete } finally { $busy.Dispose() }
    Assert-TestInstallation 'two'
    $archive = Join-Path $root ('build\archive\previous-' + [IO.Path]::GetFileName($complete))
    if (Test-Path -LiteralPath $archive) { throw 'A busy executable must be detected before changing any files.' }
}
$invalid = New-TestStage 'bad'
[IO.File]::WriteAllText((Join-Path $invalid 'ParamForge.exe'), '')
Assert-InstallRefused $invalid
Assert-InstallRefused $app
Assert-TestInstallation 'two'
Install-ParamForgeApplication -ProjectRoot $root -Stage $complete | Out-Null
Assert-TestInstallation 'four'
$previous = Join-Path $root ('build\archive\previous-' + [IO.Path]::GetFileName($complete))
if ([IO.File]::ReadAllText((Join-Path $previous 'ParamForge.exe')) -ne 'two') { throw 'Backup missing.' }
if ([IO.File]::ReadAllText($local) -ne 'keep') { throw 'Local file lost after update.' }
function Write-TestExample([string]$Folder, [string]$Name, [string]$Contents) {
    $path = Join-Path $Folder ('Модели\' + $Name)
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
    [IO.File]::WriteAllText($path, $Contents)
}

# Older installations had no catalog index. Only move an exact copy of a shipped model.
$oldName = 'Втулка с расточками с двух торцов.step'
$oldPath = Join-Path $app ('Модели\' + $oldName)
Write-TestExample $app $oldName 'sleeve'
Write-TestExample $app 'Личные\Копия.step' 'sleeve'
Write-TestExample $app 'Приводной вал 148 с четырьмя шейками.step' 'local edit'
$examples = New-TestStage 'five'
Write-TestExample $examples ('Расточка\' + $oldName) 'sleeve'
Write-TestExample $examples 'Наружное точение\Приводной вал 148 с двумя фасками.step' 'shaft'
Write-TestExample $examples 'Валы\Вал.step' 'A'
Write-TestExample $examples 'Валы\Другой.step' 'B'
Write-TestExample $examples 'Валы\Правка.step' 'C'
Install-ParamForgeApplication -ProjectRoot $root -Stage $examples | Out-Null
Assert-TestInstallation 'five'
$previous = Join-Path $root ('build\archive\previous-' + [IO.Path]::GetFileName($examples))
if ([IO.File]::Exists($oldPath) -or [IO.File]::ReadAllText((Join-Path $previous ('Модели\' + $oldName))) -ne 'sleeve') {
    throw 'The old copy of the bundled sleeve was not archived.'
}
Write-TestExample $app 'Валы\Правка.step' 'user version'
Write-TestExample $app 'Личные\Вал.step' 'A'

# Move, rename, and revise examples. A late failure must restore the old catalog for the retry.
$moved = New-TestStage 'six'
Write-TestExample $moved ('Расточка\' + $oldName) 'sleeve'
Write-TestExample $moved 'Наружное точение\Приводной вал 148 с двумя фасками.step' 'shaft'
Write-TestExample $moved 'Точение\Вал.step' 'A2'
Write-TestExample $moved 'Точение\Ступенчатый.step' 'B'
Write-TestExample $moved 'Точение\Правка.step' 'C'
$models = Join-Path $app 'Модели'
$busy = [IO.File]::Open($late, 'Open', 'Read', 'None')
try { Assert-InstallRefused $moved } finally { $busy.Dispose() }
Assert-TestInstallation 'five'
if ([IO.File]::ReadAllText((Join-Path $models 'Валы\Вал.step')) -ne 'A' -or
    [IO.File]::ReadAllText((Join-Path $models 'Валы\Другой.step')) -ne 'B' -or
    [IO.File]::Exists((Join-Path $models 'Точение\Вал.step'))) { throw 'Example rollback failed.' }
$retry = New-TestStage 'six'
Copy-Item -LiteralPath (Join-Path $moved 'Модели') -Destination $retry -Recurse
Install-ParamForgeApplication -ProjectRoot $root -Stage $retry | Out-Null
Assert-TestInstallation 'six'
$previous = Join-Path $root ('build\archive\previous-' + [IO.Path]::GetFileName($retry) + '\Модели')
foreach ($name in @('Валы\Вал.step', 'Валы\Другой.step')) {
    if ([IO.File]::Exists((Join-Path $models $name)) -or -not [IO.File]::Exists((Join-Path $previous $name))) {
        throw "Duplicate bundled example: $name"
    }
}
foreach ($entry in @{
    'Личные\Копия.step' = 'sleeve'
    'Личные\Вал.step' = 'A'
    'Приводной вал 148 с четырьмя шейками.step' = 'local edit'
    'Валы\Правка.step' = 'user version'
    'Точение\Вал.step' = 'A2'
    'Точение\Ступенчатый.step' = 'B'
    'Точение\Правка.step' = 'C'
}.GetEnumerator()) {
    if ([IO.File]::ReadAllText((Join-Path $models $entry.Key)) -ne $entry.Value) { throw "Wrong model: $($entry.Key)" }
}
Write-Output 'Deployment checks passed.'
