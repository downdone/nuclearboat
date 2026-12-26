# 分组列表与工具带 · 单元测试设计

**D23.1 · U07-1**　`measurementAndRefreshCanBeWithdrawnWithoutLosingTheLastResult` 检查测速与更新权限往返，原节点测速值不丢，测速辅助名称与两格启用状态同步。

**D21.3 · U07-2**　`checkedTargetCanRequestSelectionAgainWithoutMovingTheMark` 以同名节点验证已勾选行再次激活时返回原 ID，勾选不动，撤权后不得交付。

**D21.2 · U07-1**　`fallbackSwitchNeverChangesItsOwnConfirmedState` 在开关两态分别核对鼠标和空格的交付次数，确认激活后标记与描述保持原值，移除动作后行禁用。

**D20.1 · U07-1**　`selectedSceneStillAllowsItsIndependentEditAction` 给已选场景配置单独的编辑回调，核对首列状态、尾列命名、空格与鼠标动作次数，选择回调保持为零。

**D16.2 · U07-2**　`subscriptionDetailsAreIndependentOfFoldRefreshAndNodeDetails` 在无改名权限下只授予删除，核对已折叠订阅的读屏名称、回车触发和撤权。本地组即使收到错误授权仍不可用。

**D13.1 · U07-2**　`disabledSelectedRowReservesTheCheckmarkBesideItsValue` 比较同一宽度禁用行的勾选区域，中文与英文状态值均不能覆盖标记。

**D12.4 · U07-2**　`independentDetailsColumnKeepsTheObjectAndExcludesHeadingClicks` 同时放置普通入口和双列对象。核对对象 ID、标题空白、详情点击与主列空格分别派发、列表禁用后不再派发。

**D11.4 · U07-3**　`replacementDetailsUseTheFailedGroupIdentityWithoutRenamePermission` 关闭重命名，只为失败组授权改址。核对详情列名称、键盘派发的原组 ID、相邻组禁用及撤权后不再派发。

**D11.3 · U07-2**　`U07_2_refreshAndExpansionUseConfirmedGroupState` 核对多组界面中全更和取消复用同一按钮，图标、提示与读屏名称同步，空格键只派发一次。取消中旧辅助接口无效，恢复全更不派发单组更新，本地目录隐藏入口。

**D11.1 · U07-3**　`singleRefreshKeepsTheGroupTimeAndKeyboardTarget` 用两个组核对更新时间、在途禁用、重试焦点、读屏按钮与旧接口撤权。重排改名后按原组 ID 重试，保留故障标记至成功，再回填新时间。本地组始终无更新动作。

**D16.1 · HOME-07**　`subscriptionDetailsAreIndependentOfFoldRefreshAndNodeDetails` 核对组头右列通过鼠标、Tab、回车及辅助技术激活时只传组 ID，组身仍可折叠。本地组、批量编辑、旧辅助接口撤权后均不能调用重命名。

**D12.1 · CONF-01**　`readOnlyRowsKeepObjectIdentityAndCanBeBrowsedByKeyboard` 核对默认和当前标记共存、默认圆点的实际橙色像素、方向键浏览时对象 ID 保持独立、点击与回车均不误触相邻动作。

**D17.3**　`switchTailSharesTheRowActionAndKeepsItsConfirmedStatus` 核对开关区域单击和空格共用动作，带修饰键不触发，读屏状态保持上次确认值。

**HOME-13**　五项中只匹配两项，点组名传两个 ID。点击测速与详情列无副作用，退出后单选恢复，原目标与临时批选独立。

[模块 M07](../../../../src/ui/containers/grouped-list/grouped-list.contract.md) · SYS-02、HOME-03、HOME-05 至 HOME-08、CONF-01 至 CONF-04、DATA-01 至 DATA-05、SET-01 至 SET-04 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `grouped-list.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

**D01.2 可执行分支**　U07-1 检查三列名称、动作、键鼠意图和重排后的焦点，覆盖按下到松开之间发生排序、无测速回调时跳过延迟列。U07-2 以两个订阅和一个本地组核对更新时间、节点数、展开回填、更新来源及批次意图。U07-4 以 5,000 条样本核对无工具带、无逐行控件和间隙命中。U07-3 仅覆盖单条延迟变化的通知角色与焦点，真实订阅恢复和实测延迟待联验。

稳定 ID、可见顺序、分组类型、数据副行、可用动作和局部错误 → 分组插槽与选中、测速、详情等意图。

**D01.3 可执行分支**　U07-1 用 40 个同名节点重建列表，同时调整窗口尺寸及分组和节点顺序，检查同一 ID 的详情列相对视口偏移保持不变。另测越界偏移、只有滚动没有可见焦点、测速撤权、节点移除、组折叠和整组消失。回退动作在可视区，选中标记不变，选线、详情和展开回调均为零。

- U07-1　同一节点名称、延迟、详情各触发一种意图并携带同一稳定 ID。排序变更后 ID 不变。用 Qt Test 向树视口发送单击、Tab、Shift+Tab、空格和回车。焦点移动仅换列，激活仅触发一次。读取三格可访问名称和动作。
- U07-2　本地组与无成功记录的订阅组均不含更新时间。仅后者可显示指定更新操作，前者显示节点数。折叠后再应用父项展开值，不得因模型回填重复报告折叠。空白更新格不占用键盘焦点。注入两个订阅和一个本地组，点全部更新只发一次意图，无逐行更新回调。
- U07-3　传入某一分组更新失败模型，仅该组显示恢复动作，旧时间和其他组的行不变。用信号观察器核对延迟变化仅通知对应父项下的列与角色，不重置模型，焦点保持在原节点详情。失败组改名、排序后重试，回调仍指向原来源，重试中故障仍可见。成功输入只移除该组旧故障。
- U07-4　传入无工具带的列表时不占 40 px 空白。分组收起时不产生多余空行。在 5,000 条压力样本下核对树视口无逐行常驻控件，组间仅留 13 逻辑像素。压力规模不代表导入上限。

[层内集成](../containers.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)

D01.4　U07-1 补充复核 Windows 可读名称与可见标题相互独立。持有一个原本可测速的可访问接口，依次在所属窗口打开模态、撤销模态、隐藏列表后触发，三次增量为 0 / 1 / 0。两种树在 Shift+Enter、Alt+Return、Ctrl+空格下零次意图，小键盘回车各一次。分组名称的 `Show Menu` 与 `Toggle` 各只触发一次，节点格忽略 `Show Menu`。
