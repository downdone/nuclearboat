# 数据 · 单元测试设计

**D27.2 · U03-1、U03-3**　`trafficChartShowsMeasuredZeroGapsAndEmptyPeriodsSeparately` 在中英文与窄正文下核对区间、精确字节和缩写、正负时区、键盘逐点、实测零和缺口。缺失、未采集、等待、失败和范围点数不匹配不得冒充已测数据。

**D26.2 · U03-2**　`logPagesDistinguishUncollectedEmptyAndReadOnlyRows` 依次验证两类日志有无清理权限的行数、分页后动作、双语读屏名和键盘激活。空页与未采集始终禁用。

**D26.1 · U03-2**　`logPagesDistinguishUncollectedEmptyAndReadOnlyRows` 双语核对两种日志标题、空和未采集状态、读屏时间和耗时、只读记录及下一页键盘动作。

**D25.2 · U03-3**　`clearHasItsOwnPermissionAndLosesFocusAfterCompletion` 逐语言切换无权限、授权、撤权，核对删除行读屏名、恢复焦点、键盘激活及导出权限独立。

**D16.0 · U03-3**　`deleteAll_usesSeparateAction` 检查禁用状态不能恢复到删除行，授权时依同一行恢复并触发独立动作，不影响日志。

**D25.1 · U03-3**　`exportRequiresItsOwnActionAndRestoresTheOriginalRow` 逐语言核对导出行辅助名称、独立授权、恢复目标和回车动作。缺少导出权限时，绑定导入和删除也不能激活导出。

**D24.4 · U03-3**　`sampleReceiverDoesNotGrantFileImportOrDeviceAccess` 检查双语未绑定、暂不可用及可用三种情况下的末行名称、可访问状态和空格激活次数。只有模拟接收动作可用时，文件导入仍禁用。

**D24.2 · U03-3**　`demoConflictSwitchesShowOnlyTheSuppliedPolicy` 逐一投影跳过、覆盖和改名，核对双语开关描述、焦点所在行和空格激活目标。页面不提前翻转开关，互斥转换与候选失效由 M11 核对。

**D24.1 · U03-3**　`importUsesOnlyItsOwnActionAndLeavesConflictPoliciesDisabled` 在两种语言下核对导入行的辅助名称和可用性，回车只触发一次导入，不调用删除。覆盖、自动改名和导出行均无操作权限。

**D26.3**　`retentionRequiresAConfirmedChoiceAndNeverStartsCleanup` 检查无确认值时首行不可操作，双语逐项回显、勾选、读屏状态与键盘切换。原值不提交，新值只提交一次，确认前不改勾选，不调用节点删除动作。

[模块 M03](../../../../src/ui/pages/data/data.contract.md) · DATA-01 至 DATA-05 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `data.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

**本轮可执行分支**　U03-3 区分删除全部节点与日志入口，取消、重复投影、过期范围和确认另见 M11 的窗口替身测试。

D01.3 补验统计正文与返回，未授权的时间范围不发查询。清单预览和日志类别分别用 I2-2、B02-2 的受控回调核对，实际数据及策略仍待联验。

类别、时间范围、已脱敏记录和同一范围的统计模型 → 分区、明细插槽与带范围的意图。

- U03-1　给近七天统计模型，图表和合计均标为近七天。切换到等待今日结果时不把旧图标成今日。今日模型到达后再注入旧范围结果，检查当前统计插槽的图、合计和范围一致。同范围有缺口和零值时，图中仅缺口标为不可用。
- U03-2　代理日志确认仅返回指定类别，取消不发清空动作。给代理为空、DNS 有记录的结果，DNS 分区仍显示原值。重开 DNS 确认框后排入旧代理确认回调，不得跨类别清空。区分空和未采集。依次注入关闭、24 小时、7 天、30 天，选择只发一次偏好意图，保存失败保留旧项，清空回调为零。
- U03-3　统计使用带返回标题的内容区，清空节点使用模态确认。设备传输在样例中标记模拟，不产生发现请求。切回数据主页后旧统计回调不得替换正文。清单复读只进演示本地组，核对冲突默认跳过和另两项互斥。改策略后旧确认无效，新预览确认后展示四类计数。导出只报本次意图与完成条数。全清确认与单组删除不可替代，目录变化后旧确认无效。

[层内集成](../pages.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
