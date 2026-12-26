# 模态外壳 · 单元测试设计

**D26.2 · U08-3**　`clearingLogsRequiresAnExplicitChoiceAfterCancelGetsFocus` 验证双语清空按钮无障碍名称。焦点位于取消时回车只结束为取消，迟到点击不能改为确认。

**D16.2 · U08-3**　`destructiveConfirmationStartsOnCancelAndRevocationIsFinal` 在全量确认撤销后打开单组确认。旧弹窗再次接受无效，新弹窗默认聚焦取消，显式确认仅结束一次。

**D16.0 · U08-3**　`destructiveConfirmationStartsOnCancelAndRevocationIsFinal` 检查取消键的初始焦点和键盘动作，撤销后送达的确认不得再次交付。

**D14.1 · U08-3**　`predictionWithoutAnActionCanOnlyClose` 覆盖只读结果的隐藏确认、重复授权、直接接受和 Esc 关闭，仅一次拒绝结果。

**D12.5 · U08-3**　`secondaryActionAndConfirmationCannotBothRun` 验证从独立动作按回车后重复点击或调用接受都不会触发另一项写入。撤权后旧按钮不可用，关闭仍然可用。

**D10.5 · U08-3**　等待中按 Esc 无效，显式授权后按 Esc、点击取消再调用 reject，只交付一次取消意图，摘要仍在。解绑并授权正常关闭后只发出一次结束信号。

**D10.2、D10.3 · HOME-01、HOME-02**　`subscriptionPreviewWaitsForTheSaveResult` 核对摘要的滚动范围与取消焦点，回车保存后不能再次确认或取消，待上层核对后仅关闭一次。

**D12.3 · CONF-01**　`pendingUrlPreviewKeepsCancellationAndRejectsLateCompletion` 检查回车只启动一次、读取期间确认禁用、取消持有焦点，空格取消后迟到的预览不可恢复弹窗。

**D12.2 · CONF-01**　`fileProfileSummaryIsPlainTextAndRevocationIsFinal` 用含特殊字符的名称和两项计数核对纯文本和辅助名称。撤销后确认无效，Esc 仅返回一次取消结果。

**D12.1 · CONF-01**　`previewNeedsASecondConfirmationAndCannotReviveAfterCancel` 检查首次确认不结束模态，连续请求只预览一次，摘要替换输入后才允许保存，提前取消后迟到的摘要不能使旧确认生效。

**D25.1 · U08-3**　`revokedExportCannotAdvanceToAFilePicker` 用两行纯文本核对数量和字段说明的辅助名称。排队确认后先撤权，再尝试重新启用，处理队列后确认仍无效。Esc 只结束一次。

**D24.2 · U08-3**　`completedResultClosesOnceWithoutAnotherConfirmation` 检查结果模式隐藏并永久撤销确认，关闭按钮的文字与辅助名称一致。迟到授权和主动确认均无效，回车关闭和重复取消只产生一次结束结果。

[模块 M08](../../../../src/ui/containers/form-dialog/form-dialog.contract.md) · SYS-03、HOME-01 至 HOME-04、HOME-07、HOME-08、CONF-01 至 CONF-04、DATA-01、DATA-03、SET-01 至 SET-04 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `form-dialog.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

**D01.3 执行记录**　正式套件离屏运行，100%、125%、150%、200% 均通过。U08-1 用两个窗口分别接收鼠标输入，模态期间只有所属窗口拦截。长表单从确认键 Tab 回首字段时，曾实测焦点落到 `QScrollArea`。改为仅无可聚焦正文且滚动范围非空时开放视口焦点，复测双向循环和静态说明 PageDown。U08-2 覆盖触发项存续、移除、稳定 ID 换行及结束回调打开另一弹窗。U08-3 覆盖取消受限、空动作、Ctrl+Enter、迟到授权、排队确认和重复结束。验证止于窗口结果，破坏性操作与目录版本在 D16.0 联验。

标题、正文插槽、触发锚点、可用动作和提交状态 → 确认、取消、关闭或恢复焦点意图。

- U08-1　插入任意正文后，Tab 与 Shift+Tab 在模态内循环，超长正文可滚动且确认区可达。以异步打开方式验证调用方立即返回，弹窗仍存活且仅阻塞所属窗口输入。
- U08-2　Esc 仅转交一次取消意图。闭合后恢复原触发项，引用失效时报告恢复需求，不消费页面返回。分别让触发控件失效或条目换行，核对弱引用与稳定锚点两条恢复路径。
- U08-3　给不可提交状态时点击或回车都不触发确认。使用静态说明正文时不要求字段对象。并发模拟提交中按 Esc 与标题栏关闭，依据允许动作判定，结束回调最多一次。确认对象已失效时更换输入，送入先前排队的确认动作，不交付新一轮结果。

[层内集成](../containers.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
