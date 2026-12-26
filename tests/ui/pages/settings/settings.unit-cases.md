# 设置 · 单元测试设计

**D18.3**　`probeMethodPickerKeepsItsRootAndOnlyShowsTheConfirmedCheck` 检查双语标题、来源根页、三种方法顺序、重选不提交和修改后勾选仍等待确认。

**D17.3**　`switchesRequireConfirmedValuesAndSubmitOnlyTheirOwnOpposite` 核对三行未确认时禁用、中英文开关描述、各行独立提交反值与回读前保持原值。

**D17.2**　`updateFrequenciesOnlySubmitAnExplicitChange` 逐个检查三项的中英文四档显示、读屏确认值、重复选择无写入及键盘改变只提交一次。

**桌面分组验收**　`sectionsAlignValuesWithoutInferringPermissions` 核对三组标题、图标行、三条更新源、九个值槽及行高。注入已确认值不开放修改。

**D17.4**　[三份资料的入口与正文](settings.unit-tests.cpp)核对三个标题和原文标识。U05 验证禁资源与只读，I2 验共用窗口，B01 在 660 × 480 下打开并逐级返回。

[模块 M04](../../../../src/ui/pages/settings/settings.contract.md) · SET-01 至 SET-04 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `settings.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

已确认偏好、可用项和修改结果 → 分区、选择标记与单项修改意图。

- U04-1　传入 HTTP 偏好时该方法被选中，选择 TCP 仅发单项修改意图。用容器替身记录控件回填和模态重开，修改次数不增加。依次核对 TCP、HTTP、ICMP 三个选项和不可用状态，禁用项不能发起修改。
- U04-2　给含诊断、隧道等能力的输入，仍不装配基线暂缓项。核对实际分区槽位与动作表，暂缓项不留下可聚焦的空条目。关于页逐项打开功能、视觉和参考分析，检查三项目标各自正确、无保存动作。
- U04-3　更新失败时旧值仍可见。显示更新频率不产生定时任务。切换后交付新偏好，回填不再次触发保存或覆盖其他字段。逐项覆盖跟随系统、简体中文、English 三个选项、配置与订阅及 GeoLite2 各四档频率、VPN 提醒、温和策略机制和排除路由三个开关。每次只发变更项。

[层内集成](../pages.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
