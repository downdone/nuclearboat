# D00 · 只调整本进程环境。验证套件、生成构建树并运行 CTest，不部署或启动系统代理。
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$QtRoot,
    [Parameter(Mandatory)][string]$CompilerRoot,
    [switch]$CompatibilityKit,
    [switch]$Headless,
    [switch]$IncludeCoreInspection,
    [switch]$SkipEndpointTests,
    [ValidateRange(1, 32)][int]$Jobs = 8
)
$ErrorActionPreference = 'Stop'
$preset = if ($CompatibilityKit) { 'framework-compat' } else { 'windows-x64' }
$originalPath = $env:PATH
$originalQt = $env:NUCLEARBOAT_QT_ROOT
$originalCompiler = $env:NUCLEARBOAT_MINGW_ROOT
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    $env:NUCLEARBOAT_QT_ROOT = (Resolve-Path -LiteralPath $QtRoot).Path
    $env:NUCLEARBOAT_MINGW_ROOT = (Resolve-Path -LiteralPath $CompilerRoot).Path
    $env:PATH = "$env:NUCLEARBOAT_MINGW_ROOT\bin;$env:NUCLEARBOAT_QT_ROOT\bin;$originalPath"
    foreach ($file in @("$QtRoot\bin\Qt6Core.dll", "$CompilerRoot\bin\g++.exe")) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
    }
    $desktop = if ($Headless) { 'OFF' } else { 'ON' }
    $build = if ($Headless) { "out/build/$preset-sdk" } else { "out/build/$preset" }
    $cmake = (Get-Command cmake.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
    $ctest = Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
    if (!(Test-Path -LiteralPath $ctest -PathType Leaf)) { throw "CTest missing next to $cmake" }
    & $cmake --preset $preset -B $build "-DNUCLEARBOAT_BUILD_DESKTOP=$desktop"
    if ($LASTEXITCODE) { throw 'CMake configuration failed' }
    & $cmake --build $build --parallel $Jobs
    if ($LASTEXITCODE) { throw 'Compilation failed' }
    # 真实内核独立执行，需要锁定副本与本机监听归属读取权限。普通构建保持无内核副作用。
    $scope = @()
    if (-not $IncludeCoreInspection) {
        $scope = @('--label-exclude', '^native-core$')
        Write-Host 'Native core checks are separate. Use -IncludeCoreInspection to run them.'
    }
    if ($SkipEndpointTests) {
        $excluded = if ($IncludeCoreInspection) { '^native-endpoint$' } else { '^native-(core|endpoint)$' }
        $scope = @('--label-exclude', $excluded)
        Write-Host 'Run ctest -L native-endpoint separately where local connections are allowed.'
    }
    & $ctest --test-dir $build --parallel 4 --output-on-failure --no-tests=error @scope
    if ($LASTEXITCODE) { throw 'CTest failed' }
} finally {
    $env:PATH = $originalPath
    $env:NUCLEARBOAT_QT_ROOT = $originalQt
    $env:NUCLEARBOAT_MINGW_ROOT = $originalCompiler
    Pop-Location
}
