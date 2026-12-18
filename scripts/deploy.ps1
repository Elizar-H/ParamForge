# Keep app\ParamForge.exe at its fixed path throughout a local update. The
# stage, live files and rollback copies share a volume so File.Replace can
# exchange an existing file without first removing it from the application.
function Install-ParamForgeApplication {
    param([Parameter(Mandatory)][string]$ProjectRoot, [Parameter(Mandatory)][string]$Stage)
    $ErrorActionPreference = 'Stop'
    $root = (Get-Item -LiteralPath $ProjectRoot -Force).FullName
    $build = Join-Path $root 'build'
    $staging = Join-Path $build 'staging'
    $app = Join-Path $root 'app'
    $source = Get-Item -LiteralPath $Stage -Force
    if (-not $source.PSIsContainer -or $source.Parent.FullName -ne $staging -or $source.Name -notmatch '^app-[0-9a-f]{32}$') {
        throw 'Expected a private application stage under build\staging.'
    }
    $entry = Join-Path $source.FullName 'ParamForge.exe'
    if (-not [IO.File]::Exists($entry) -or (Get-Item -LiteralPath $entry).Length -eq 0) {
        throw 'Application stage has no ParamForge.exe.'
    }

    function Assert-DeployPath([string]$Path) {
        if ((Test-Path -LiteralPath $Path) -and
            ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Refusing to deploy through a link: $Path"
        }
    }

    function Get-ParamForgeExampleHash([string]$Path) {
        $stream = [IO.File]::OpenRead($Path)
        try {
            $sha = [Security.Cryptography.SHA256]::Create()
            try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
            finally { $sha.Dispose() }
        } finally { $stream.Dispose() }
    }

    $archive = Join-Path $build 'archive'
    $backup = Join-Path $archive ('previous-' + $source.Name)
    $lockFile = Join-Path $build 'deploy.lock'
    foreach ($path in @($build, $staging, $source.FullName, $archive, $app, $lockFile)) { Assert-DeployPath $path }
    $lock = [IO.File]::Open($lockFile, 'OpenOrCreate', 'ReadWrite', 'None')
    try {
        if (Test-Path -LiteralPath $backup) { throw 'Application stage has already been used.' }
        $items = Get-ChildItem -LiteralPath $source.FullName -Force -Recurse
        $pending = foreach ($item in $items) {
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Application stage contains a link.' }
            $name = $item.FullName.Substring($source.FullName.Length + 1)
            $target = Join-Path $app $name
            Assert-DeployPath $target
            if (-not $item.PSIsContainer) {
                [pscustomobject]@{ Source = $item.FullName; Target = $target; Previous = Join-Path $backup $name }
            }
        }
        $installed = Join-Path $app 'ParamForge.exe'
        # Windows can allow an exclusive read and even a rename of a
        # running image. Probe write access without changing its contents.
        foreach ($file in $pending) {
            if ($file.Target -like '*.exe' -and [IO.File]::Exists($file.Target)) {
                try { [IO.File]::Open($file.Target, 'Open', 'ReadWrite', 'None').Dispose() }
                catch { throw "Cannot update $($file.Target). Close the application and check write access. $_" }
            }
        }
        # Remember only files delivered by this installer. Never scan local folders for
        # duplicates. The index lives outside app, so the portable ZIP stays unchanged.
        $examples = @{}
        foreach ($file in $pending) {
            $name = $file.Target.Substring($app.Length + 1)
            if ($name -match '^Модели\\.+\.ste?p$') {
                $examples[$name] = Get-ParamForgeExampleHash $file.Source
            }
        }
        $retired = @()
        if ($examples.Count) {
            $index = Join-Path $build 'installed-examples.sha256'
            Assert-DeployPath $index
            $prior = @{}
            if ([IO.File]::Exists($index)) {
                foreach ($line in [IO.File]::ReadAllLines($index)) {
                    if ($line -notmatch '^([0-9A-F]{64})  (Модели\\[^:/]+\.ste?p)$') {
                        throw 'Invalid installed example index.'
                    }
                    $prior[$Matches[2]] = $Matches[1]
                }
            } else {
                # Original flat catalog, before the index. Two shafts also changed names.
                # An exact match in the incoming package is required for all four.
                foreach ($name in @(
                    'Втулка с двумя внутренними уступами и канавкой.step'
                    'Втулка с расточками с двух торцов.step'
                    'Приводной вал 148 с четырьмя шейками.step'
                    'Вал 124 с шестью ступенями и двумя канавками.step'
                )) { $prior['Модели\' + $name] = $null }
            }
            $newNames = foreach ($name in $examples.Keys) { [IO.Path]::GetFileName($name) }
            foreach ($name in $prior.Keys) {
                if ($examples.ContainsKey($name)) { continue }
                $target = [IO.Path]::Combine($app, $name)
                if ([IO.Path]::GetFullPath($target) -cne $target) { throw 'Invalid installed example path.' }
                $path = $app
                foreach ($part in $name.Split('\')) {
                    $path = [IO.Path]::Combine($path, $part)
                    Assert-DeployPath $path
                }
                if (-not [IO.File]::Exists($target)) { continue }
                $hash = Get-ParamForgeExampleHash $target
                $expected = $prior[$name]
                if ($expected -and $hash -ne $expected) { continue }
                if (-not $examples.ContainsValue($hash) -and
                    (-not $expected -or $newNames -notcontains [IO.Path]::GetFileName($name))) { continue }
                $retired += [pscustomobject]@{ Source = $null; Target = $target; Previous = Join-Path $backup $name }
            }
            $indexName = $source.Name + '.sha256'
            $newIndex = Join-Path $staging $indexName
            Assert-DeployPath $newIndex
            $lines = foreach ($name in ($examples.Keys | Sort-Object)) { $examples[$name] + '  ' + $name }
            [IO.File]::WriteAllLines($newIndex, [string[]]$lines)
            $pending = @($pending) + [pscustomobject]@{
                Source = $newIndex; Target = $index; Previous = Join-Path $archive $indexName
            }
        }
        $applied = [Collections.Stack]::new()
        try {
            foreach ($file in $retired) {
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file.Previous))
                [IO.File]::Move($file.Target, $file.Previous)
                $applied.Push($file)
            }
            # Publish the executable last. File.Move refuses an unexpected
            # destination, unlike moving a directory into a recreated app.
            foreach ($file in ($pending | Sort-Object @{ Expression = { $_.Source -eq $entry } }, Source)) {
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file.Target))
                if ([IO.File]::Exists($file.Target)) {
                    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file.Previous))
                    [IO.File]::Replace($file.Source, $file.Target, $file.Previous)
                } else {
                    [IO.File]::Move($file.Source, $file.Target)
                }
                $applied.Push($file)
            }
        } catch {
            $failures = @()
            foreach ($file in $applied) {
                try {
                    if ($null -eq $file.Source) {
                        [IO.File]::Move($file.Previous, $file.Target)
                    } elseif ([IO.File]::Exists($file.Previous)) {
                        [IO.File]::Replace($file.Previous, $file.Target, $file.Source)
                    } else {
                        [IO.File]::Move($file.Target, $file.Source)
                    }
                } catch { $failures += $_.Exception.Message }
            }
            if ($failures.Count) { throw "Deployment failed: $_. Rollback incomplete. Check $backup. $($failures -join ' ')" }
            throw
        }
        Write-Output $installed
    } finally { $lock.Dispose() }
}
