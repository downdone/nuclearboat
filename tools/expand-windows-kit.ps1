#Requires -Version 7.0
# D00.1 · 从 out/kit-cache 离线复现 windows-x64。仅发布完整的新目录，不合并已有安装。
# 下载来源见 windows-kit.lock.json 的 url，按键名保存。sha1 来自归档的 .sha1，sha256 锁定实际内容。
# 验证　./tools/expand-windows-kit.ps1 -VerifyOnly 只核对三个包，不要求已安装 Qt。
[CmdletBinding()]
param([switch]$VerifyOnly)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$outRoot = Join-Path (Split-Path -Parent $PSScriptRoot) 'out'
$cache = Join-Path $outRoot 'kit-cache'
$destination = Join-Path $outRoot 'kits'
$lock = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'windows-kit.lock.json') |
    ConvertFrom-Json -AsHashtable
$archives = [ordered]@{
    'qtbase.7z'    = '6.12.1/mingw_64'
    'qtsvg.7z'     = '6.12.1/mingw_64'
    'mingw1510.7z' = 'mingw1510_64'
}

foreach ($directory in @($outRoot, $cache)) {
    $item = Get-Item -LiteralPath $directory -Force
    if (-not $item.PSIsContainer -or $item.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a local directory without redirection: $directory"
    }
}
if (-not $VerifyOnly -and (Test-Path -LiteralPath $destination)) {
    throw "Refusing to overwrite existing kit directory: $destination"
}

$streams = @{}
$staging = $null
try {
    foreach ($name in $archives.Keys) {
        $path = Join-Path $cache $name
        $expected = $lock[$name]
        $item = Get-Item -LiteralPath $path -Force
        if ($item.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) {
            throw "Refusing redirected archive: $path"
        }
        # 验证后保持只读共享，直到 tar 读完，避免两次打开间包被替换。
        $stream = [IO.File]::OpenRead($path)
        $streams[$name] = $stream
        if ($stream.Length -ne $expected.sizeBytes) { throw "Size mismatch: $path" }
        foreach ($algorithm in 'SHA256', 'SHA1') {
            $stream.Position = 0
            $digest = Get-FileHash -InputStream $stream -Algorithm $algorithm
            if ($digest.Hash -ne $expected[$algorithm.ToLowerInvariant()]) {
                throw "$algorithm mismatch: $path"
            }
        }
        if (Test-Path -LiteralPath "$path.sha1") {
            $sidecar = Get-Item -LiteralPath "$path.sha1" -Force
            if ($sidecar.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
                (Get-Content -Raw -LiteralPath $sidecar.FullName).Trim() -ne $expected.sha1) {
                throw "Invalid official checksum: $path.sha1"
            }
        }
        Write-Output "Verified $name ($($expected.version)) SHA256 $($expected.sha256)"
    }
    if ($VerifyOnly) { return }

    $tar = Join-Path ([Environment]::SystemDirectory) 'tar.exe'
    $staging = New-Item -ItemType Directory -Path $outRoot -Name "kits-$([guid]::NewGuid())"
    foreach ($name in $archives.Keys) {
        $archive = $streams[$name].Name
        $members = & $tar -tf $archive
        if ($LASTEXITCODE -or -not $members -or $members -match '(^[\\/]|:|(^|[\\/])\.\.([\\/]|$))') {
            throw "Invalid archive or unsafe entry: $archive"
        }
        $target = Join-Path $staging.FullName $archives[$name]
        [void][IO.Directory]::CreateDirectory($target)
        & $tar -xf $archive -C $target
        if ($LASTEXITCODE) { throw "Extraction failed: $archive" }
    }
    $required = @(
        '6.12.1/mingw_64/bin/Qt6Core.dll', '6.12.1/mingw_64/bin/Qt6Test.dll',
        '6.12.1/mingw_64/bin/Qt6Widgets.dll', '6.12.1/mingw_64/bin/Qt6Svg.dll',
        '6.12.1/mingw_64/plugins/imageformats/qsvg.dll',
        'mingw1510_64/bin/g++.exe', 'mingw1510_64/opt/include/sqlite3.h'
    )
    foreach ($relative in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $staging.FullName $relative) -PathType Leaf)) {
            throw "Missing kit file: $relative"
        }
    }
    # 同一父目录内一次发布。并发安装抢先创建目标时，Directory.Move 会拒绝覆盖。
    [IO.Directory]::Move($staging.FullName, $destination)
    $staging = $null
    Write-Output "Installed windows-x64 kit in $destination"
} finally {
    foreach ($stream in $streams.Values) { $stream.Dispose() }
    if ($staging -and $staging.Parent.FullName -eq $outRoot) {
        Remove-Item -LiteralPath $staging.FullName -Recurse -Force
    }
}
