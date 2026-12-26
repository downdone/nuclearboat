# 连接控制区 · 单元测试设计

**D23.2 · U06-2、U06-4**　`cancellationDescriptionFollowsOnlyTheLiveNetworkWait` 检查原开关的双语辅助说明与悬停提示，确认重新连接后清除提示且不提前取消勾选。

**D23.1 · U06-2**　`offlineLabelDoesNotTurnOffTheConfirmedConnection` 验证状态前缀更换后几何位置、可访问名、开关勾选及停止动作独立，停止确认后撤权。

**D22.1、D22.2 · U06-2**　`pauseTimeAndSwitchExposeSeparateResumeAndCancellationActions` 验双语暂停时刻、原位布局、开关勾选、键盘恢复、鼠标取消以及撤权和重新连接后的提示清理。

**D21.3 · U06-3**　`fallbackExitKeepsTheSwitchOnAndTheDetailsActionSeparate` 从正常连接切到中英文回退名称再恢复，核对完整读屏值、开关状态、原位布局和回车只打开详情。

**D21.2 · U06-4**　`reopeningGlobalRoutingPreservesTheActiveModeAndConnection` 核对键盘首次进入、撤权后点击无效、恢复后鼠标再次进入。保留原场景及映射读屏值，开关状态不变，测速与重连次数均为零。

**D21.1 · U06-3**　`interruptionKeepsTheOriginalRowAndTwoSeparateActions` 比较已连接和中断时首行两项矩形，核对名称、开关关闭、进入详情与直接重试分别计数。撤权后两处均不得交付。

**D20.1 · U06-4**　`sceneNameAndMappedRouteShareOneAccessibleValue` 核对中英场景及普通策略依次回填，读取整行描述与悬停值。只触发路由入口，不改开关。

**D13.2 · U06-1、U06-4**　`directSelectionKeepsTheSwitchOnAndTheRoutingValueSeparate` 两次投影所选名称，保留开关和直连提示，确认提供目标详情且无自动提交。

**D13.1 · U06-4**　`rebind_replacesRoutingWithoutRecreatingButtons` 验证重绑前后配置与代理的辅助说明和悬停值，撤权即清空，旧按钮不会重复派发。

**D06.2 · HOME-04**　U06-1 核对启动时描述和悬停、单击取消不勾选、撤回后描述和动作同时失效。

**D18.3**　`methodNameTracksTheConfirmedValueWithoutTriggeringMeasurement` 检查同一按钮在两次投影后的悬停与读屏名称，测量中打开方法不会取消测量，撤权和缺值时不遗留旧内容。

[模块 M06](../../../../src/ui/containers/connection-controls/connection-controls.contract.md) · HOME-04、HOME-05、HOME-09 至 HOME-12、SET-02 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `connection-controls.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

连接展示状态、可用动作、路由名称、测试方法 → 开关、恢复、路由、测速和方法选择意图。

D01.3 用同一个路由按钮反复撤回、重绑和在执行中解除绑定。新旧回调各只触发一次。连接详情与开关独立性另见 B02-1，真实连接和测速留待联验。

**D01.4**　U06-1、U06-2、U06-4 的焦点和按键分支以五个固定回调验证。Tab 从名称到开关、路由、全测和方法，逐项空格只发一次对应意图。开关、详情、方法和全测被撤回时分别回到同行可用入口，包括同一次投影内启用替代项的情形。焦点变化本身零次触发。禁用、回填与可访问动作见 [B03-2](../../../boundaries/B03-ui-containers-to-ui-components.md)。暂停、实际归还和全测执行待相应业务步骤联验。

- U06-1　给开启中模型，三行共 114，开关未点亮，点击只发取消意图。检查纵向布局上下边距与行间距为零，重复回填不再次触发开关。给已连接模型，首行名称经点击与键盘分别只发一次查看状态意图，开关回调不增加。
- U06-2　给暂停模型只呈现指定恢复时刻及允许操作。换成断开模型后不再显示自动恢复。移除原焦点动作后回到同一行的可用入口，不能自动发出操作。重复注入同一暂停及唤醒后的展示值，未到期仍仅显示原时刻，控件不自发恢复。
- U06-3　归还状态未知的模型显示原位故障，不显示正常断开，也不提供模型未授权的重试。由允许核查切到等待核查，首行矩形、路由行和全测行均不位移。
- U06-4　点击连通性测试与方法按钮分别产生全测和选方法意图。路由和回退入口不触发测速。分别以鼠标、Tab 后空格激活，核对一次输入仅一条回调。注入离线禁测模型，全测无动作，重新可用后也不自动补测。

[层内集成](../containers.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
