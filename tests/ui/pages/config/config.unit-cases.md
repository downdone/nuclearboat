# 配置 · 单元测试设计

**D14.1 · U02-3**　`ruleTestNeedsOneIdentifiableActiveProfile` 在中英文列表中检查无文件、无启用文件、多个启用文件、重复 ID 时禁用，唯一启用的非默认文件可用回车打开。

**D12.5 · U02-1、U02-2**　`restoreRequiresExactlyOneInactiveDefault` 检查空目录、默认与启用相同、多个默认项时禁用。唯一且未启用的默认项允许从键盘打开恢复确认，不派发普通启用。

**D12.4 · U02-1**　`profileNamesAndDetailsUseIndependentActions` 双语核对当前配置不重复启用，普通配置点名称只提交目标 ID，两份配置从右列都能按键读取详情。发出意图后读屏仍保留原标记。

**D12.3 · CONF-01**　`importRowAndUrlMenuShareOnlyTheUrlAction` 以中英文键盘行激活和鼠标菜单激活分别核对网址动作，不调用新建或本地文件替身。未提供网址动作的两项菜单仍按 D12.2 检查。

**D12.2 · CONF-01**　`addMenuSeparatesNewAndLocalFileFromTheImportRow` 核对中英文菜单只有两项，Esc 取消，键盘新建与鼠标导入只触发各自的回调。正文导入行无独立授权时不可用，失效旧页不派发命令。

**D12.1 · CONF-01**　`localProfilesKeepNameSizeAndIndependentMarks` 核对中英文本地摘要、内置配置无时间、普通配置的更新时间与字节数、默认与启用分离，以及三个无授权入口保持禁用。两标记共存见 U07，预览提交见 U11。

[模块 M02](../../../../src/ui/pages/config/config.contract.md) · CONF-01 至 CONF-04 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `config.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

D01.1 先验证标题栏加号与导入行分别触发各自的回调。未注入加号回调时的禁用状态见 I2-1。真实配置的预览、确认和恢复随对应功能验收。

文件展示项、默认与启用 ID、规则预测结果、待确认动作 → 文件行、标记、确认或复测意图。

- U02-1　输入默认 A、启用 B 时，仅 A 有圆点，仅 B 有勾。两者均为 A 时两种标记并存。切换列表焦点不改变两种标记。文件时间和大小仍是独立副行。
- U02-2　取消恢复只发取消意图，保留输入顺序和标记。导入完成但未获启用结果时不移动勾选。关闭后再交付旧模态的确认结果，不得启用另一文件。分别在预览前和预览后放弃，均只回传一次对应轮次，旧候选不能启用新弹窗确认。
- U02-3　给无法判定的预测结果，测试区呈现该状态，不假定直连或代理。用户确认后才转交切换意图。确认后等待已生效模型再复测。回填原预测不生成复测请求。

[层内集成](../pages.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
