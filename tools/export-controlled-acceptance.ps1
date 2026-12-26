# D06.1 起的受控验收索引。仅纳入有通过记录、双语成对、原生 Qt Test 摘要一致的窗口。
# 在仓库根目录使用 PowerShell 7 运行。缺少任意证据时保留原索引，验证见 docs/product/acceptance.md。
$ErrorActionPreference='Stop'
$all=Get-Content docs/product/acceptance.md -Raw
$blocks=@(); $count=0;$stale=@()
$steps=[regex]::Matches($all.Substring($all.IndexOf('## D06.1　')),'(?m)^## (D[0-9]+\.[0-9]+)　([^\r\n]+)')
foreach($match in $steps){
    $step=$match.Groups[1].Value
    if (!$all.Contains("· $step 受控验收通过**")) { continue }
    $record=$step
    [xml]$x=Get-Content "out/$record-windows.xml" -Raw
    if($x.SelectNodes("//Incident[@type='fail']").Count -or !$x.SelectNodes("//Incident[@type='pass']").Count){throw "Failed $step"}
    $title=[Net.WebUtility]::HtmlEncode($match.Groups[2].Value)
    $cards=@(); $pairs=[ordered]@{}
    foreach($item in $x.SelectNodes('//Message/Description')){
        if($item.InnerText -notmatch '^PNG (native-[a-z0-9-]+/([A-Za-z0-9_.-]+)\.png) ([a-f0-9]{64})$'){continue}
        $path=$Matches[1];$phase=$Matches[2];$digest=$Matches[3]
        $relative="build/windows-x64/tests/results/desktop-visual/$path"
        if((Get-FileHash -LiteralPath "out/$relative" -Algorithm SHA256).Hash -ne $digest){$stale+=$path; continue}
        $pairKey=($phase -replace '^(en|zh)-','')
        if(!$pairs.Contains($pairKey)){$pairs[$pairKey]=@()}
        $pairs[$pairKey]+="<a href='$relative' target='_blank'><img loading='lazy' alt='$phase' src='$relative'><span>$phase</span></a>"
    }
    if (!$pairs.Count) { throw "No screenshots for $step" }
    foreach($key in $pairs.Keys) {
        if ($pairs[$key].Count -ne 2 -or
            ($pairs[$key] -match "alt='en-").Count -ne 1 -or
            ($pairs[$key] -match "alt='zh-").Count -ne 1) { throw "Missing language or duplicate for $step/$key" }
        $cards+=@($pairs[$key] | Sort-Object)
    }
    $n=@($cards|Where-Object {$_ -ne "<i></i>"}).Count; $count+=$n
    $blocks+="<details><summary><em>$step</em><strong>$title</strong><small>$n 张</small></summary><article><a class='e' href='$record-windows.xml'>查看测试记录</a><div>$($cards -join '')</div></article></details>"
}
if($stale.Count){$stale |Select-Object -First 3;throw "stale screenshots $($stale.Count)"}
$html=@"
<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>nuclearboat · Windows 受控验收</title>
<style>*{box-sizing:border-box}body{background:#101215;color:#edf0f5;font:16px/1.6 "Segoe UI","Microsoft YaHei",sans-serif;margin:32px auto;width:min(94%,1344px)}header{padding:22px 0;display:flex;align-items:baseline;gap:1em}h1{margin:0;font-size:24px}small,span{color:#aab6c5;font-size:14px}details{background:#1b1d21;border-bottom:1px solid #32363e}summary{cursor:pointer;padding:13px 22px;display:flex;align-items:center;gap:1em}em,a{font-style:normal;color:#80b8ff;text-decoration:none}em{min-width:68px}summary small{margin-left:auto}summary:after{content:'＋'}details[open] summary:after{content:'−'}summary:hover{background:#282e38}article{padding:0 22px 22px}div{display:grid;grid-template-columns:1fr 1fr;gap:14px}a{display:block;background:#101215;text-align:center;padding:12px}.e{background:transparent;text-align:right;font-size:14px}img{max-width:100%;display:block;margin:auto}span{display:block;padding-top:8px}strong{font-weight:550}details[open] em{color:#93caff}@media(max-width:760px){header{flex-wrap:wrap}body{width:96%;margin:12px auto}div{grid-template-columns:1fr}i{display:none}summary{padding:10px;gap:6px}article{padding:0 6px 12px}}</style>
<header><h1>nuclearboat</h1><strong>Windows 受控验收</strong><small>$($blocks.Count) 项 · $count 张原生窗口截图</small></header>
$($blocks -join '
')
</html>
"@
Set-Content -LiteralPath out/controlled-acceptance.html -Encoding utf8 -Value $html
Write-Output "$($blocks.Count) steps, $count verified screenshots"
