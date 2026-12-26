# D28.4 · 只从锁定构建创建新的便携目录与单根归档。验收请从重解压目录执行 portableRelease。
# 在 PowerShell 7 中运行。输出与已有文件重名时立即退出，保留旧版本以供回退。
param([Parameter(Mandatory)][ValidatePattern('^nuclearboat-[A-Za-z0-9.-]+[A-Za-z0-9]$')][string]$PackageName,[switch]$Live)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    $stage=Join-Path (Resolve-Path out) $PackageName
    $zip="$stage.zip"
    $check="$stage-verify"
    foreach($path in $stage,$zip,$check,"$zip.sha256") {
        if (Test-Path -LiteralPath $path) {throw "Already exists $path"}
    }
    ./tools/build-portable-preview.ps1 -PackageName $PackageName -Live:$Live
    $top=@(Get-ChildItem -Force -LiteralPath $stage | Select-Object -ExpandProperty Name)
    $expected='nuclearboat.exe','runtime','Notices','README.txt','SHA256SUMS'
    if(Compare-Object $top $expected) {throw 'Unexpected package root'}
    $inventory=@{}
    foreach ($file in Get-ChildItem -LiteralPath $stage -Recurse -Force) {
        if($file.Attributes -band [IO.FileAttributes]::ReparsePoint) {throw 'Rejected reparse point'}
        if($file.PSIsContainer){continue}
        $key=[IO.Path]::GetRelativePath($stage,$file.FullName)
        if($file.Name -match '\.(sqlite.*|lock|log|pdb|dmp|png)$'){throw "Unexpected preview file $key"}
        $inventory[$key]=(Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    [IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip,[IO.Compression.CompressionLevel]::Optimal,$true)
    [IO.Compression.ZipFile]::ExtractToDirectory($zip,$check)
    $unpacked=Join-Path $check $PackageName
    $count=$inventory.Count
    foreach($file in Get-ChildItem -LiteralPath $check -Recurse -File -Force) {
        $key=[IO.Path]::GetRelativePath($unpacked,$file.FullName)
        if (!$inventory.ContainsKey($key) -or $inventory[$key] -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
            throw "Archive mismatch $key"
        }
        $inventory.Remove($key)
    }
    if($inventory.Count){throw 'Missing packaged files'}
    $sha=(Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText("$zip.sha256","$sha  $PackageName.zip" + [char]10,[Text.Encoding]::ASCII)
    Write-Output "$count files verified. $((Get-Item -LiteralPath $zip).Length) bytes. SHA256 $sha"
} finally {
    Pop-Location
}
