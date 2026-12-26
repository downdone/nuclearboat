# E2E-16 · 原生 UI Automation 只检查独立样例进程，记录三列的真实激活回调。
# 正式工具链只写入样例进程环境。验证见 tests/e2e/desktop-connection-recovery.md。
using namespace System.Windows.Automation
[CmdletBinding()]
param(
    [string] $BuildDirectory = 'out/build/windows-x64',
    [string] $QtRoot = $(if ($env:NUCLEARBOAT_QT_ROOT) { $env:NUCLEARBOAT_QT_ROOT } else { 'out/kits/6.12.1/mingw_64' }),
    [string] $CompilerRoot = $(if ($env:NUCLEARBOAT_MINGW_ROOT) { $env:NUCLEARBOAT_MINGW_ROOT } else { 'out/kits/mingw1510_64' }),
    [switch] $InspectOnly
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$program = (Resolve-Path "$BuildDirectory/bin/nuclearboat_desktop_accessibility_host.exe").Path
$folder = (New-Item -ItemType Directory -Force -Path "out/D01.4-uia-$(Get-Date -Format 'yyyyMMdd-HHmmss-fff')").FullName
$events = Join-Path $folder 'actions.txt'
$info = [Diagnostics.ProcessStartInfo]::new($program)
$info.UseShellExecute = $false
$info.ArgumentList.Add($events)
$info.Environment['PATH'] = "$(Resolve-Path -LiteralPath $CompilerRoot)\bin;$(Resolve-Path -LiteralPath $QtRoot)\bin;$env:PATH"
$info.Environment['QT_QPA_PLATFORM'] = 'windows'
[void] $info.Environment.Remove('QT_SCALE_FACTOR')

function Wait-ForWindowState([scriptblock] $Condition, [string] $Message) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        if (& $Condition) { return }
        Start-Sleep -Milliseconds 50
    } while ($clock.Elapsed.TotalSeconds -lt 6)
    throw $Message
}

# UI Automation 的目标必须是可交互的可见顶层窗口，不从桌面根节点枚举其他进程。
$sample = [Diagnostics.Process]::Start($info)
try {
    Wait-ForWindowState {
        $sample.Refresh()
        $sample.MainWindowHandle -ne 0 -and (Test-Path $events)
    } '未找到样例窗口'
    $root = [AutomationElement]::FromHandle($sample.MainWindowHandle)
    if (!$root -or $root.Current.ProcessId -ne $sample.Id) { throw '窗口身份不匹配' }
    # 在 WM_GETOBJECT 发布前主 HWND 已可见。重新取得 provider，不能缓存系统的早期占位元素。
    Wait-ForWindowState {
        $sample.Refresh()
        $check = [AutomationElement]::FromHandle($sample.MainWindowHandle)
        $items = $check.FindAll([TreeScope]::Descendants, [Condition]::TrueCondition)
        "$($check.Current.Name) $($check.Current.FrameworkId) $($check.Current.ClassName) $($items.Count)" |
            Add-Content "$folder/ready.txt"
        $check.Current.FrameworkId -eq 'Qt' -and $items.Count -gt 0
    } '样例列表未就绪'
    $root = [AutomationElement]::FromHandle($sample.MainWindowHandle)
    $all = $root.FindAll([TreeScope]::Descendants, [Condition]::TrueCondition)
    $list = foreach ($item in $all) {
        if ($item.Current.Name) {
            [pscustomobject]@{
                Name = $item.Current.Name
                Role = $item.Current.ControlType.ProgrammaticName
                Help = $item.Current.HelpText
                Enabled = $item.Current.IsEnabled
                Patterns = ($item.GetSupportedPatterns().ProgrammaticName -join ',')
            }
        }
    }
    $list | ConvertTo-Json -Depth 3 | Set-Content "$folder/elements.json" -Encoding utf8
    Write-Output $folder
    if ($InspectOnly) {
        $list | Where-Object Name -Match '东京|大阪|测试分组|节点列表' | Format-List
        return
    }
    function Get-SampleElement([string] $Name) {
        $found = $root.FindAll([TreeScope]::Descendants, [Condition]::TrueCondition) |
            Where-Object { $_.Current.Name -eq $Name -and $_.Current.IsEnabled }
        if (@($found).Count -ne 1) { throw "找不到唯一的可用项 $Name" }
        return $found
    }
    function Invoke-SampleElement([string] $Name, [string] $Expected) {
        $element = Get-SampleElement $Name
        $element.SetFocus()
        Wait-ForWindowState { $element.Current.HasKeyboardFocus } "无原生焦点 $Name"
        "focused $Name" | Add-Content "$folder/focus.txt"
        $element.GetCurrentPattern([InvokePattern]::Pattern).Invoke()
        Wait-ForWindowState { (Get-Content -LiteralPath $events) -contains $Expected } "未收到 $Expected"
    }
    if (!($list.Name -contains '东京，已选中')) { throw '选中状态未交付 Windows' }
    $group = Get-SampleElement '测试分组'
    $expansion = $group.GetCurrentPattern([ExpandCollapsePattern]::Pattern)
    if ($expansion.Current.ExpandCollapseState -ne [ExpandCollapseState]::Expanded) {
        throw '分组未报告已展开'
    }
    $expansion.Collapse()
    Wait-ForWindowState { (Get-Content -LiteralPath $events) -contains 'collapsed' } '未收起分组'
    if ($expansion.Current.ExpandCollapseState -ne [ExpandCollapseState]::Collapsed) {
        throw '分组未报告已折叠'
    }
    $expansion.Expand()
    Wait-ForWindowState { (Get-Content -LiteralPath $events) -contains 'expanded' } '未展开分组'
    if ($expansion.Current.ExpandCollapseState -ne [ExpandCollapseState]::Expanded) {
        throw '分组重新展开后状态不符'
    }
    Invoke-SampleElement '大阪' 'select 22'
    Invoke-SampleElement '大阪，测速' 'measure 22'
    Invoke-SampleElement '大阪，详情' 'details'
    $actions = @(Get-Content -LiteralPath $events | Where-Object { $_ -match '^(select|measure|details|toggle|expanded|collapsed)' })
    if (($actions -join ',') -ne 'collapsed,expanded,select 22,measure 22,details') { throw '节点动作错误或重复' }
    Get-Content -LiteralPath $events
} finally {
    if (!$sample.HasExited) {
        $dialog = if ($root) { $root.FindFirst([TreeScope]::Descendants,
            [PropertyCondition]::new([AutomationElement]::NameProperty,'节点详情')) }
        if ($dialog -and $dialog.Current.ControlType -eq [ControlType]::Window) {
            $dialog.GetCurrentPattern([WindowPattern]::Pattern).Close()
        }
        [void] $sample.CloseMainWindow()
        if (!$sample.WaitForExit(3000)) { $sample.Kill() }
    }
    $sample.Dispose()
}
