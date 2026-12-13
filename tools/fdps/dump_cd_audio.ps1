# Use a private cache when uv is not installed. No profile or PATH changes.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$uv = (Get-Command uv.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if (-not $uv) {
    $version = '0.12.13'
    $dir = Join-Path $env:LOCALAPPDATA "fdpssdl\uv\$version"
    $uv = Join-Path $dir 'uv.exe'
    if (-not (Test-Path -LiteralPath $uv -PathType Leaf)) {
        $url = "https://files.pythonhosted.org/packages/69/1b/f40b1ad51226c2ae8707aa124f3b31f9b176a00482048dadd42d9b953d1e/uv-$version-py3-none-win_amd64.whl"
        $sha = '3efae0a910a25e18732f38ac1ef7b02e23f47b7fe67735039921fceff01d518c'
        [void][IO.Directory]::CreateDirectory($dir)
        $temp = Join-Path $dir ([IO.Path]::GetRandomFileName())
        try {
            Write-Host "Downloading uv $version for Windows x64..."
            [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile "$temp.whl"
            if ((Get-FileHash -LiteralPath "$temp.whl" -Algorithm SHA256).Hash -ine $sha) {
                throw 'uv SHA-256 mismatch'
            }
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            $zip = [IO.Compression.ZipFile]::OpenRead("$temp.whl")
            try {
                $entry = $zip.GetEntry("uv-$version.data/scripts/uv.exe")
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $temp)
            } finally {
                $zip.Dispose()
            }
            try {
                [IO.File]::Move($temp, $uv)
            } catch [IO.IOException] {
                if (-not (Test-Path -LiteralPath $uv -PathType Leaf)) { throw }
            }
        } finally {
            [IO.File]::Delete("$temp.whl")
            [IO.File]::Delete($temp)
        }
    }
}

$run = @('run', '--no-config', '--no-project', '--managed-python', '--python', '3.12', '--no-build')
$tool = @('python', '-I', (Join-Path $PSScriptRoot 'dump_cd_audio.py'))
$helpRequested = $false
$requestedEncoder = $null
for ($i = 0; $i -lt $args.Count; $i++) {
    $arg = [string]$args[$i]
    if ($arg -eq '--') { break }
    if ($arg -eq '-h' -or $arg -eq '--help') { $helpRequested = $true }
    elseif ($arg -eq '--encoder' -and $i + 1 -lt $args.Count) { $requestedEncoder = [string]$args[++$i] }
    elseif ($arg -like '--encoder=*') { $requestedEncoder = $arg.Substring('--encoder='.Length) }
}
if (-not $helpRequested -and $requestedEncoder -ne 'oggenc') {
    $hasSystemFfmpeg = $false
    $ffmpeg = Get-Command ffmpeg.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($ffmpeg) {
        $prevErrorAction = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $encoders = & $ffmpeg.Source -hide_banner -encoders 2>$null
            $hasSystemFfmpeg = ($LASTEXITCODE -eq 0) -and (($encoders -join "`n") -match '\blibvorbis\b')
        } catch {
            $hasSystemFfmpeg = $false
        } finally {
            $ErrorActionPreference = $prevErrorAction
        }
    }
    if (-not $hasSystemFfmpeg) {
        if (-not $requestedEncoder -and (Get-Command oggenc.exe -CommandType Application -ErrorAction SilentlyContinue)) {
            $tool += @('--encoder', 'oggenc')
        } else {
            $run += @('--with-requirements', (Join-Path $PSScriptRoot 'ffmpeg.txt'))
        }
    }
}
& $uv @run @tool @args
exit $LASTEXITCODE
