# B04 · ui/presentation → contract

**D16.2 · B04-1**　`subscriptionRemovalBindsTheSourceInsteadOfTheGroupOrAllNodes` 在所选在本地、实际出口位于第 8 组的状态，核对单条命令使用来源 71，原双版本、代次、所选和实际出口完整。该确认不匹配全量或以组号代替的来源。受理期间保留目录。

**D16.0 · B04-1**　`clearUsesOnlyTheOriginalFullScopeAndNeverSubmitsASeparateStop` 以代理和直连两种在线快照，核对提交只包含一条全量删除命令，双版本、代次、所选与实际节点均取自原范围，订阅标识为空。受理不清空目录，不再接受同一确认。

**D07.4 · B04-4**　速率样本从 1 跳到 900，可靠水位仍为 39。退订前入队和退订后迟到的值都不再更新界面，可靠序号 40 的断开终态正常交付。原可靠订阅保持，快照和断开写入各一次。

**D01.6**　[协议投递测试](B04-ui-presentation-to-contract.integration-tests.cpp) 控制六项遗留请求的返回顺序，任一时刻至多四项补查。对照先收到待核查和跳过待核查，最终以同标识落盘事实为准。与 B05 的联合验证见 E2E-13。

层间集成设计，验收设计，框架测试覆盖部分分支。组合 [ui/presentation](../ui/presentation/presentation.integration-cases.md) 和 [contract](../contract/contract.integration-cases.md)。M12 独占协议转换和重新同步。以 CTest 运行 Qt Test，向 M12 注入三个 C++20 协议接口的替身和串行投递接口，不链接 SDK 实现。

- B04-1　未订阅时先读快照，以实例及末序号订阅。未知主版本停止使用，新增可选字段不影响已知字段。`accepted` 不能改变勾选。在工作线程交付快照与回执，推进 GUI 队列前模型不变，推进后仅 GUI 线程通知 M11。
- B04-2　已收 39，遗漏 r8 失败终态 40，收到可靠消息 41 和 42。M12 仅启动一次补同步，从近期结果或 `GetRequestResult` 恢复失败。M11 结束等待但不改当前节点，不重发写命令。将原受理回执延迟到终态之后，等待状态不得复活。
- B04-3　收到 `resyncRequired` 或更换实例时重建基线。即使新旧序号相同也丢弃旧实例迟到事件。查询为 `expired / unknown / instanceChanged` 时保留已确认状态，不把未知推断为成功或自动重试。目录核查中使原请求结果和核查事件分别先到，原请求只写一次，恢复快照中匹配的核查事实优先。其他停止故障不得打断目录补查。
- B04-4　暂停高频进度再恢复，不应出现可靠序号缺口。释放句柄后旧回调不更新视图。把消息先入 Qt 队列再销毁窗口，执行时检查旧上下文已失效，即使新窗口重新订阅同一实例也不接收旧投递。重开窗口时只依赖快照即可恢复暂停标识、分组身份及代理归还状态。
- B04-5　取消准备后让预览成功回复晚到，旧回复不得打开确认框。再以已交付预览触发返回，核对只发一次 `ReleaseImportPreview`，无 `CancelRequest` 或目录提交。写入已受理时取消只指向原请求。
- B04-6　一个全部更新意图只提交一份命令。让首组失败、后续组成功并移出早期结果，重建窗口后仅原组仍可改址。重新排序后核对改址绑定原订阅，成功后动作消失。全测与全部更新同时在途时重建，倒序返回两项查询，取消全测只发其原请求 ID。已结束项不恢复为可取消。

联合验收见 [B05](B05-sdk-application-to-contract.md)。记录交付线程、窗口及订阅代次、读取次数、活动订阅数、写入次数和最终模型。通过显式屏障推进队列，禁止靠固定休眠判定。

[协议](../../docs/architecture/integration-protocols.md) · [质量要求](../../docs/architecture/diagnostics-and-testing.md) · [全表](../../docs/architecture/module-test-matrix.md)
