# D28.1 · 在 out 下新建不可混入旧 DLL 的便携预览目录。测试见 desktop-portable-preview。
# 使用 PowerShell 7。只复制已锁定的套件、程序和源码快照，禁止打包用户数据或测试库。
param(
    [Parameter(Mandatory)][ValidatePattern('^nuclearboat-[A-Za-z0-9.-]+$')][string]$PackageName,
    [switch]$Live
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    $root=Join-Path (Resolve-Path out) $PackageName
    if(Test-Path -LiteralPath $root){ throw "Refusing to merge into $root" }
    $bin=Resolve-Path out/build/windows-x64/bin
    $qt=Resolve-Path out/kits/6.12.1/mingw_64
    $gcc=Resolve-Path out/kits/mingw1510_64
    $lock=Get-Content -Raw core/mihomo.lock.json | ConvertFrom-Json
    $core=Join-Path $lock.sourceRoot $lock.relativePath
    if ((Get-FileHash -LiteralPath $core).Hash -ne $lock.sha256) { throw 'Core hash mismatch' }
    $snapshot="mihomo-$($lock.observedSourceHead).zip"
    $sourceFile=Join-Path (Resolve-Path out) $snapshot
    if (!(Test-Path -LiteralPath $sourceFile)) {
        git -C $lock.sourceRoot archive --format=zip --output=$sourceFile $lock.observedSourceHead
        if ($LASTEXITCODE) {throw 'Cannot archive pinned source'}
    }
    if ((Get-FileHash -LiteralPath $sourceFile).Hash -ne '39211a6d3ddfc405bf763c6ad12cb434a222823551f2fb9fe73ba575031995e1') {
        throw 'Pinned source archive mismatch'
    }
    $kit=Get-Content -Raw out/build/windows-x64/kit.txt
    if (!$kit.Contains('Qt 6.12.1') -or !$kit.Contains('15.1.0') -or
        !$kit.Contains($qt.Path.Replace('\','/')) -or !$kit.Contains($gcc.Path.Replace('\','/'))) {
        throw 'Unexpected Windows kit'
    }
    $runtime=(New-Item -ItemType Directory -Path "$root/runtime" -Force).FullName
    $notices=(New-Item -ItemType Directory -Path "$root/Notices").FullName
    if ($Live) {
        Copy-Item -LiteralPath "$bin/nuclearboat-live-launcher.exe" -Destination "$root/nuclearboat.exe"
        Copy-Item -LiteralPath "$bin/nuclearboat.exe" -Destination "$runtime/nuclearboat-desktop.exe"
    } else {
        Copy-Item -LiteralPath "$bin/nuclearboat-portable-launcher.exe" -Destination "$root/nuclearboat.exe"
        Copy-Item -LiteralPath "$bin/nuclearboat-preview.exe" -Destination $runtime
    }
    Copy-Item -LiteralPath "$bin/nuclearboat-proxy-guard.exe" -Destination $runtime
    Copy-Item -LiteralPath $core -Destination "$runtime/mihomo.exe"
    foreach($module in 'Core','Gui','Svg','Widgets','Network') {
        Copy-Item -LiteralPath "$qt/bin/Qt6$module.dll" -Destination $runtime
    }
    foreach($file in 'libgcc_s_seh-1.dll','libwinpthread-1.dll','libstdc++-6.dll') {
        Copy-Item -LiteralPath "$gcc/bin/$file" -Destination $runtime
    }
    foreach($plugin in 'platforms/qwindows.dll','tls/qschannelbackend.dll','iconengines/qsvgicon.dll',
                         'imageformats/qsvg.dll','imageformats/qico.dll','styles/qmodernwindowsstyle.dll') {
        $directory=Split-Path -Parent "$runtime/$plugin"
        New-Item -ItemType Directory -Force -Path $directory | Out-Null
        Copy-Item -LiteralPath "$qt/plugins/$plugin" -Destination $directory
    }
    if ($Live) {
        $network=New-Item -ItemType Directory -Path "$runtime/networkinformation"
        Copy-Item -LiteralPath "$qt/plugins/networkinformation/qnetworklistmanager.dll" -Destination $network.FullName
    }
    Set-Content -LiteralPath "$runtime/qt.conf" -Encoding ascii -Value "[Paths]`nPrefix=.`nPlugins=."
    $guide = if($Live){'tests/preview/LIVE.txt'}else{'tests/preview/README.txt'}
    Copy-Item -LiteralPath $guide -Destination "$root/README.txt"
    Copy-Item -LiteralPath tests/preview/licenses/LGPL-3.0-only.txt,tests/preview/licenses/GPL-3.0-only.txt -Destination $notices
    Copy-Item -LiteralPath tests/preview/COMPONENTS.txt,core/mihomo.lock.json,tools/windows-kit.lock.json,$sourceFile -Destination $notices
    Copy-Item -LiteralPath "$($lock.sourceRoot)/LICENSE" -Destination "$notices/mihomo-LICENSE.txt"
    Copy-Item -LiteralPath "$qt/sbom/qtbase-6.12.1.spdx","$qt/sbom/qtsvg-6.12.1.spdx" -Destination $notices
    Copy-Item -LiteralPath "$gcc/licenses/gcc","$gcc/licenses/mingw-w64" -Destination $notices -Recurse
    if ($Live) {
        $notice=Join-Path $notices 'COMPONENTS.txt'
        $body=[IO.File]::ReadAllText($notice).Replace('Preview components','Desktop components').Replace('The preview does not invoke it.', 'The desktop application starts this core on request.').Replace('This preview','This test build')
        [IO.File]::WriteAllText($notice,$body)
    }
    $manifest=foreach($file in Get-ChildItem -LiteralPath $runtime -File -Recurse | Sort-Object FullName) {
        $path=[IO.Path]::GetRelativePath($root,$file.FullName).Replace('\','/')
        $digest=(Get-FileHash -LiteralPath $file.FullName).Hash.ToLowerInvariant()
        "$digest  $path"
    }
    [IO.File]::WriteAllText("$root/SHA256SUMS",($manifest -join "`n")+"`n",[Text.UTF8Encoding]::new($false))
    if ((Get-FileHash "$runtime/mihomo.exe").Hash -ne $lock.sha256) {throw 'Copied core mismatch'}
    Write-Output "$root   $($manifest.Count) runtime files"
} finally {
    Pop-Location
}
