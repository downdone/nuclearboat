# D01.1 · 正式套件的独立进程基线。输出逐次实测、设备信息和分位数。验证见 tests/performance。
param(
    [ValidateRange(1,100)][int]$Samples=30,
    [ValidateRange(1000,1800000)][int]$IdleMs=10000,
    [string]$QtRoot='out/kits/6.12.1/mingw_64',
    [string]$CompilerRoot='out/kits/mingw1510_64',
    [ValidateSet('offscreen','windows')][string]$Platform='offscreen'
)
$ErrorActionPreference='Stop'
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    $program=(Resolve-Path -LiteralPath 'out/build/windows-x64/bin/nuclearboat_desktop_startup_tests.exe').Path
    $qt=(Resolve-Path -LiteralPath $QtRoot).Path
    $gcc=(Resolve-Path -LiteralPath $CompilerRoot).Path
    $dir=(New-Item -ItemType Directory -Path "out/measure-startup-$Platform-$(Get-Date -Format yyyyMMdd-HHmmss-fff)").FullName
    $info=[Diagnostics.ProcessStartInfo]::new($program)
    $info.UseShellExecute=$false
    $info.CreateNoWindow=$true
    $info.Environment['PATH']="$gcc\bin;$qt\bin;$env:PATH"
    $info.Environment['QT_QPA_PLATFORM']=$Platform
    $info.Environment['QT_QPA_FONTDIR']="$env:WINDIR\Fonts"
    $info.Environment['QT_SCALE_FACTOR']='1'
    $info.Environment['QTEST_FUNCTION_TIMEOUT']=[string](20000+2*$IdleMs)
    $info.WorkingDirectory=$dir
    $info.Arguments='-o current.xml,xml'
    $attempts=@()
    $failures=0
    # 首次进程与其后的暖缓存进程分列。不清空操作系统缓存，不假定已复现冷启动。
    for($i=0; $i -le $Samples; $i++) {
        $path=Join-Path $dir "sample-$i.json"
        $info.Environment['NUCLEARBOAT_SAMPLE_PATH']=$path
        $info.Environment['NUCLEARBOAT_IDLE_MS']=if($i -eq $Samples){"$IdleMs"}else{'0'}
        $info.Environment['NUCLEARBOAT_CAPTURE_DIR']=if($i -eq $Samples){$dir}else{''}
        $process=[Diagnostics.Process]::Start($info)
        try {
            if (!$process.WaitForExit(20000+2*$IdleMs)) {
                $process.Kill()
                $process.WaitForExit()
                throw "Test process timed out. See $dir"
            }
            if ($process.ExitCode -ne 0 -or !(Test-Path -LiteralPath $path)) {
                $failures++
                if(Test-Path -LiteralPath "$dir/current.xml") {
                    Copy-Item -LiteralPath "$dir/current.xml" -Destination "$dir/failed-$i.xml"
                }
                break
            }
            $attempts+=Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        } finally {
            $process.Dispose()
        }
    }
    if($failures) {throw "Startup validation failed. See $dir"}
    function Get-StartupPercentile([string]$Field,[double]$Probability) {
        $sorted=@($attempts | Select-Object -Skip 1 -ExpandProperty $Field | Sort-Object)
        if ($Probability -eq 0.5 -and $sorted.Count % 2 -eq 0) {
            $middle=$sorted.Count / 2
            return ($sorted[$middle-1]+$sorted[$middle])/2
        }
        $sorted[[math]::Ceiling($sorted.Count*$Probability)-1]
    }
    $summary=[ordered]@{
        executable=(Get-FileHash -LiteralPath $program).Hash
        os=[System.Environment]::OSVersion.VersionString
        cpu=(Get-ItemProperty -LiteralPath 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor\0' -Name ProcessorNameString).ProcessorNameString
        power=(powercfg.exe /getactivescheme)
        first=$attempts[0]
        warmCount=$Samples
        failed=$failures
        cancelled=0
        snapshotMedianMs=Get-StartupPercentile snapshotMs 0.5
        snapshotP95Ms=Get-StartupPercentile snapshotMs 0.95
        interactiveMedianMs=Get-StartupPercentile interactiveMs 0.5
        interactiveP95Ms=Get-StartupPercentile interactiveMs 0.95
        foreground=$attempts[-1].foreground
        minimized=$attempts[-1].minimized
    }
    $summary | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$dir/summary.json" -Encoding utf8
    Write-Output $dir
} finally {
    Pop-Location
}
