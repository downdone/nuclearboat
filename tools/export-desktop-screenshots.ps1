# D01.4、D01.6、D03.3 · 仅复制有同轮 Qt Test 成功记录与摘要的 PNG，不扫描或收录桌面与业务目录。
# 验证方法见 docs/engineering/framework-build.md。每次输出到新目录，保留上轮验收证据。
[CmdletBinding()]
param(
    [string] $BuildDirectory = 'out/build/windows-x64',
    [string] $WindowsReport
)
$ErrorActionPreference = 'Stop'
$results = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'tests/results')).Path
$source = Join-Path $results 'desktop-visual'
$index = Join-Path $source 'index.html'
# 页面与导出清单公用截图编号。只接受在页面中声明的样例。
$names = [regex]::Matches([IO.File]::ReadAllText($index), "\['(\d{2}-[a-z-]+)',") |
    ForEach-Object { $_.Groups[1].Value }
if ($names.Count -ne 20 -or ($names | Sort-Object -Unique).Count -ne 20) {
    throw 'Expected 20 distinct desktop states'
}
$verified = [ordered]@{}
function Read-ScreenshotEvidence([string]$Report, [string]$Scope) {
    [xml]$document = Get-Content -LiteralPath $Report -Raw -Encoding utf8
    if ($document.SelectNodes('//Incident[@type="fail"]').Count) { throw "Failed suite $Report" }
    $recovery = $Scope -eq 'recovery'
    $suites = if ($recovery) { @('missingSelectionResult','offlineCatalogPersistsAcrossInstances','vlessEditorPersistsWithoutDisclosingIdentity') } else { @('protocolRejection','visualStates','pageStates') }
    $observed = @{}
    foreach ($suite in $suites) {
        $test = $document.SelectSingleNode("//TestFunction[@name='$suite']")
        if (!$test) { throw "Missing case $suite in $Report" }
        $tags = if ($recovery) { @('gap','last','expired') } else { @('default','narrow') }
        if ($suite -in @('offlineCatalogPersistsAcrossInstances','vlessEditorPersistsWithoutDisclosingIdentity')) {
            if (!$test.SelectSingleNode("Incident[@type='pass']")) { throw "Missing pass for $suite in $Report" }
            $tags = @()
        }
        foreach ($tag in $tags) {
            if (!$test.SelectSingleNode("Incident[@type='pass']/DataTag[text()='$tag']")) {
                throw "Missing pass for $suite/$tag in $Report"
            }
        }
        foreach ($record in $test.SelectNodes('Message/Description')) {
            if ($record.InnerText -match '^PNG ([a-z0-9/-]+\.png) ([a-f0-9]{64})$') {
                $path = $Matches[1]
                $hash = $Matches[2]
                if ($observed.ContainsKey($path)) { throw "Duplicate capture $path" }
                $observed[$path] = $hash
                if ($Scope -eq 'windows' -and $path -match '^windows/(100|125|150|175|200)/') {
                    $Scope = "windows/$($Matches[1])"
                }
            }
        }
    }
    $expected = if ($recovery) {
        'recovery/gap.png','recovery/last.png','recovery/expired.png','catalog/saved.png','catalog/reopened.png','catalog/appended.png',
        'selection/selected.png','selection/details.png','selection/reopened.png',
        'selection/vless.png','selection/vless-compact.png','selection/vless-list.png'
    } else {
        foreach ($size in '996x662','660x480') {
            foreach ($name in $names) { "$Scope/$size/$name.png" }
        }
    }
    foreach ($path in $expected) {
        if (!$observed.ContainsKey($path)) { throw "Missing screenshot evidence $path in $Report" }
        $verified[$path] = $observed[$path]
    }
}
Read-ScreenshotEvidence "$results/nuclearboat_desktop_interaction_tests.xml" 'offscreen/100'
Read-ScreenshotEvidence "$results/desktop_interaction_scale_1.25.xml" 'offscreen/125'
Read-ScreenshotEvidence "$results/desktop_interaction_scale_1.5.xml" 'offscreen/150'
Read-ScreenshotEvidence "$results/desktop_interaction_scale_2.xml" 'offscreen/200'
Read-ScreenshotEvidence "$results/nuclearboat_desktop_smoke_tests.xml" 'recovery'
if ($WindowsReport) { Read-ScreenshotEvidence $WindowsReport 'windows' }

$target = Join-Path $PSScriptRoot "../out/desktop-review-$(Get-Date -Format 'yyyyMMdd-HHmmss-fff')"
$target = (New-Item -ItemType Directory -Path $target).FullName
foreach ($path in $verified.Keys) {
    $output = Join-Path $target $path
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $output))
    Copy-Item -LiteralPath (Join-Path $source $path) -Destination $output
    if ((Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash -ne $verified[$path]) {
        throw "Image differs from test record $path"
    }
}
# 最后才生成入口，避免尚未核对完的目录被误用。
$verified | ConvertTo-Json | Set-Content -LiteralPath "$target/sha256.json" -Encoding utf8
Copy-Item -LiteralPath $index -Destination "$target/index.html"
[IO.Compression.ZipFile]::CreateFromDirectory($target, "$target.zip")
[pscustomobject]@{ Screenshots = $verified.Count; Report = "$target/index.html"; Archive = "$target.zip" }
