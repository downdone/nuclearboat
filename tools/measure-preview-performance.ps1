# D28.3 · 复跑固定数据的列表回填、取消和空目录暖启动。独立进程运行，预算见 acceptance.md。
# 从仓库根目录用 PowerShell 7 调用。仅写出本次原始证据，不覆盖已有测量目录。
param([ValidatePattern('^[a-zA-Z0-9.-]+$')][string]$Report = ('local-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff')))
$ErrorActionPreference='Stop'
$qt=(Resolve-Path 'out/kits/6.12.1/mingw_64').Path
$gcc=(Resolve-Path 'out/kits/mingw1510_64').Path
$env:PATH="$gcc\bin;$qt\bin;$env:PATH"
$env:QT_QPA_PLATFORM='offscreen'
$env:QT_QPA_FONTDIR="$env:WINDIR/Fonts"
$dir=(New-Item -ItemType Directory -Path "out/$Report-list").FullName
$env:NUCLEARBOAT_LIST_REPORT=$dir
$env:QT_SCALE_FACTOR='1'
foreach($phase in 'sample','medium','large') {
 & out/build/windows-x64/bin/nuclearboat_node_list_rendering_tests.exe "updateVisibleCell:$phase" -o "$dir/$phase.xml,xml"
 if($LASTEXITCODE){throw "Cells failed $phase"}
}
& out/build/windows-x64/bin/nuclearboat_node_list_rendering_tests.exe batchInputAndCancellation -o "$dir/input.xml,xml"
if($LASTEXITCODE){throw "Batch failed"}
foreach($row in 18,500,5000) {
 $r=Get-Content "$dir/list-$row.json" -Raw|ConvertFrom-Json
 $r|Select-Object rows,medianMs,p95Ms,maxMs,resetCount,peakWorkingSetBytes|ConvertTo-Json -Compress
 $limit=@{18=5;500=8;5000=25}[$row]
 if($r.rows -ne $row -or $r.samplesMs.Count -ne 30 -or $r.p95Ms -gt $limit -or $r.resetCount -or $r.changedCells -ne 30 -or $r.peakWorkingSetBytes -gt 128MB){throw 'List budget'}
}
./tools/measure-desktop-startup.ps1 -Samples 30 -IdleMs 15000 -Platform offscreen *>"out/$Report-startup.log"
$dir=(Get-Content "out/$Report-startup.log" -Tail 1).Trim()
$r=Get-Content "$dir/summary.json" -Raw|ConvertFrom-Json
$r|Select-Object warmCount,snapshotP95Ms,interactiveP95Ms,failed,cancelled,foreground,minimized|ConvertTo-Json -Depth 4 -Compress
if($r.failed -or $r.cancelled -or $r.warmCount -ne 30 -or $r.snapshotP95Ms -gt 450 -or $r.interactiveP95Ms -gt 450 -or $r.foreground.privateWorkingSetBytes -gt 64MB -or $r.minimized.privateWorkingSetBytes -gt 64MB){throw 'Startup budget'}
