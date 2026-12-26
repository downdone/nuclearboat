# D28.1 · 对全新包的副本进行两次常规启动和正常关闭。仅操作指定目录下的预览窗口。
# 从仓库根目录用 PowerShell 7 运行，逐次证据写到 out，系统代理与用户库均不参与。
param(
    [Parameter(Mandatory)][ValidatePattern('^nuclearboat-[A-Za-z0-9.-]+$')][string]$PackageName,
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z0-9.-]+$')][string]$Report,
    [switch]$Live,
    [switch]$FromArchive
)
$ErrorActionPreference='Stop'
$root=if ($FromArchive) { (Resolve-Path -LiteralPath "out/$PackageName-verify/$PackageName").Path }
      else { (Resolve-Path -LiteralPath "out/$PackageName").Path }
$dir=Join-Path (Resolve-Path out) ("$Report-isolated-"+[Guid]::NewGuid().ToString('N').Substring(0,8))
if(Test-Path -LiteralPath (Join-Path $root 'Data')) {throw 'Only a fresh preview without user data can be tested'}
Copy-Item -LiteralPath $root -Destination $dir -Recurse
$logs=@()
$processName=if($Live){'nuclearboat-desktop'}else{'nuclearboat-preview'}
for ($attempt=1;$attempt -le 2;$attempt++) {
    $info=[Diagnostics.ProcessStartInfo]::new((Join-Path $dir 'nuclearboat.exe'))
    $info.WorkingDirectory=$dir
    $info.UseShellExecute=$false
    $info.Environment['PATH']="$env:SystemRoot\System32"
    foreach($key in 'APPDATA','LOCALAPPDATA','USERPROFILE','HOME','TEMP','TMP') {$info.Environment[$key]=$dir}
    $sw=[Diagnostics.Stopwatch]::StartNew()
    $launcher=[Diagnostics.Process]::Start($info)
    $app=$null
    while (!$launcher.HasExited -and $sw.ElapsedMilliseconds -lt 12000) {
        $app=Get-Process -Name $processName -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Join-Path $dir "runtime/$processName.exe") -and $_.MainWindowHandle -ne 0 } |Select-Object -First 1
        if ($app) {break}
        Start-Sleep -Milliseconds 40
    }
    if(!$app) {throw "No preview window in temporary copy"}
    $startup=$sw.ElapsedMilliseconds
    Start-Sleep -Milliseconds 950
    $app.Refresh()
    $title=$app.MainWindowTitle
    if(!$app.CloseMainWindow() -or !$launcher.WaitForExit(15000) -or $launcher.ExitCode -ne 0) {throw "Controlled shutdown failed"}
    $files=@(Get-ChildItem -LiteralPath (Join-Path $dir 'Data') -File -Recurse)
    if(!$files.Count){throw 'No isolated data'}
    $logs+=[pscustomobject]@{run=$attempt;firstWindowMs=$startup;title=$title;dataFiles=$files.Count;exit=$launcher.ExitCode}
    $launcher.Dispose()
    $app.Dispose()
}
$logs|ConvertTo-Json |Set-Content "out/$Report.json" -Encoding utf8
$logs|Format-Table
