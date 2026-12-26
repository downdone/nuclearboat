#requires -Version 7.0
# 从项目设计文档生成离线手册。仅改写 docs/index.html，拒绝失效的本地链接。
# 生成后运行 node tests/verify-design-mapping.mjs 复核章节链接、模块和用例。
$ErrorActionPreference = 'Stop'
$chapters = [ordered]@{
  principles = @('项目原则','principles.md','principles')
  naming = @('命名规范','engineering/naming-conventions.md','principles')
  features = @('功能基线','product/desktop-feature-baseline.md','features')
  architecture = @('软件架构','architecture/README.md','architecture')
  desktop = @('运行与装配','architecture/desktop-software-architecture.md','architecture')
  modules = @('模块设计','architecture/module-design.md','architecture')
  viewModules = @('界面模块','architecture/ui-module-design.md','architecture')
  controlModules = @('请求与发布','architecture/control-module-design.md','architecture')
  catalogModules = @('目录与存储','architecture/catalog-module-design.md','architecture')
  protocols = @('集成协议','architecture/integration-protocols.md','architecture')
  ui = @('页面与容器','architecture/desktop-ui-composition.md','architecture')
  quality = @('质量与 DFX','architecture/diagnostics-and-testing.md','architecture')
  coverage = @('模块与测试','architecture/module-test-matrix.md','architecture')
  selection = @('技术选型','decisions/desktop-technology-selection.md','selection')
  mihomo = @('内核契约','architecture/mihomo-integration.md','selection')
  roadmap = @('开发顺序','product/delivery-sequence.md','roadmap')
  acceptance = @('逐步验收','product/acceptance.md','roadmap')
  style = @('编码规范','engineering/coding-style.md','roadmap')
  framework = @('框架构建','engineering/framework-build.md','roadmap')
}
$logo = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $PSScriptRoot '../assets/lockup.svg')))
$chapterLinks = @()
$articles = @()
foreach ($key in $chapters.Keys) {
  $label, $file, $group = $chapters[$key]
  $source = Join-Path $PSScriptRoot $file
  $html = (ConvertFrom-Markdown -LiteralPath $source).Html
  $html = [regex]::Replace($html, 'href="([^"]+)"', {
    param($m)
    $ref = $m.Groups[1].Value
    if ($ref -match '^https://') { return $m.Value }
    if ($ref.StartsWith('#')) { return 'href="#' + $key + '-' + $ref.Substring(1) + '"' }
    $parts = $ref.Split('#', 2)
    $target = [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $source) $parts[0]))
    if (-not (Test-Path -LiteralPath $target)) { throw "Broken link in $file -> $ref" }
    foreach ($other in $chapters.Keys) {
      if ($target -eq [IO.Path]::GetFullPath((Join-Path $PSScriptRoot $chapters[$other][1]))) {
        return 'href="#' + $other + $(if ($parts.Length -gt 1) { '-' + $parts[1] }) + '"'
      }
    }
    return 'href="' + [IO.Path]::GetRelativePath($PSScriptRoot, $target).Replace('\','/') + $(if ($parts.Length -gt 1) { '#' + $parts[1] }) + '"'
  })
  $html = $html -replace ' id="([^"]+)"', (' id="' + $key + '-$1"')
  $html = $html.Replace('<table>', '<div class="table"><table>').Replace('</table>', '</table></div>')
  $links = foreach ($match in [regex]::Matches($html, '<h2 id="([^"]+)">(.+?)</h2>')) {
    $caption = $match.Groups[2].Value -replace '<[^>]*>',''
    '<a href="#' + $match.Groups[1].Value + '">' + $caption + '</a>'
  }
  if ($group -eq $key) {
    $chapterLinks += '<a data-chapter="' + $key + '" href="#' + $key + '">' + $label + '</a>'
  }
  $directory = foreach($other in $chapters.Keys) {
    if($chapters[$other][2] -eq $group){
      '<a class="chapter" href="#' + $other + '">' + $chapters[$other][0] + '</a>'
      if($other -eq $key){ '<div class="outline">' + ($links -join '') + '</div>' }
    }
  }
  $articles += '<section id="' + $key + '" data-group="' + $group + '"><aside>' + ($directory -join '') + '</aside><article>' + $html + '</article></section>'
}
$template = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'handbook-template.html') -Raw -Encoding utf8
$output = $template.Replace('{{brand}}', $logo).Replace('{{tabs}}', ($chapterLinks -join '')).Replace('{{articles}}', ($articles -join [Environment]::NewLine))
Set-Content -LiteralPath (Join-Path $PSScriptRoot 'index.html') -Value $output -Encoding utf8NoBOM
Write-Output "Generated docs/index.html ($($chapters.Count) chapters)"
