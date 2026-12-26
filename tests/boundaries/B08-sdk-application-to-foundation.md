# B08 · sdk/application → foundation

**D03.4 · B08-3**　`unresolvedWriteKeepsOnePublicErrorAcrossIndependentRecovery` 核对未确认、迟到恢复事实和旧版本 `RUNTIME.STALE`，分别校验原请求、阶段和序号。未接入在线补偿。

**D01.5 · B08-4**　[边界测试](B08-sdk-application-to-foundation.integration-tests.cpp) 让受控开启丢弃诊断并抛出含私有内容的异常，逐字段核对公开错误、快照、回查和恢复后的原结果。

层间集成设计，验收设计，框架测试覆盖部分分支。组合 [sdk/application](../sdk/application/application.integration-cases.md) 和 [foundation](../foundation/foundation.integration-cases.md)。使用可控运行端口与诊断输出，检查错误投影、恢复决策和关联记录。CTest 运行 Qt Test，以受控的 C++20 执行队列交错递交故障和取消，检查运行结果与诊断各自的输出。

- B08-1　取消与内核自发退出并发，原操作只产生一个终态。取消有独立请求标识，自发退出使用 `operationId`，不伪造用户请求。检查补偿记录可关联原变更。
- B08-2　分别注入外部改写、仍持有、无法确认。M15 区分 `LEASE.CONFLICT`、`LEASE.STILL_OWNED` 和 `LEASE.UNKNOWN`。归还未确认时不能发布正常关闭，诊断失败不改变处置。
- B08-3　同代旧变更写回晚到，记录 `RUNTIME.STALE` 并重新核对。若实际状态不可确认，记录 `RUNTIME.UNCONFIRMED`。核对变更标识、运行版本和补偿阶段，不用旧计划覆盖新选择。
- B08-4　应用投影保留允许的公开错误字段，内部关联标识、原始异常与秘密不出现在回复、终态或快照。拥塞丢弃诊断时请求结果仍可查询。保留公开错误值与脱敏诊断样本，验证原异常未穿过完成回调，基础层没有引用公开协议。

[协议](../../docs/architecture/integration-protocols.md) · [质量要求](../../docs/architecture/diagnostics-and-testing.md) · [全表](../../docs/architecture/module-test-matrix.md)
