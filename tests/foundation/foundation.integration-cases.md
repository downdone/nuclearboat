# 基础层 · 层内集成设计

[D00.2](../../docs/product/delivery-sequence.md#d00-2) · E06、E07。用 [Qt Test 无窗口用例](foundation.integration-tests.cpp) 组合 [M23 内部错误分类](error-codes/error-codes.unit-cases.md) 和 [M24 诊断记录与脱敏](diagnostics/diagnostics.unit-cases.md)。CTest 目标 `nuclearboat_foundation_integration_tests`，标签 `I9`。输入为已确认的故障事实，输出端用内存替身。仅核对基础层可见的故障、关联字段和丢弃计数。

- I9-1　就绪失败后复用同一输入记录清理错误，销毁输入再消费。两条记录都保留 `operationId=11` 和 `requestId=8`。先得到启动阶段的 `CORE.NOT_READY`，再得到恢复阶段的 `LEASE.UNKNOWN`，只有后者附租约标识。
- I9-2　将首错放入单槽缓冲，启动 `DiagnosticWriter`。首次输出暂停时，生产者完成 `LEASE.STILL_OWNED` 分类和入队，丢弃计数仍为零。再写另一请求时队满，放行前可见丢弃一次。放行时模拟磁盘满，首次输出返回失败，下一次成功。回收线程后核对首错未变、恢复记录未被覆盖、共两次输出尝试、累计丢弃两次且缓冲已空。等待均有超时保护，替身自行超时退出会使断言失败。
- I9-3　启动恢复读回失败归 `LEASE.UNKNOWN`。检查缓冲值后再输出，按固定发生时间、耗时和完整允许字段比对。仅关联操作及租约，禁止伪造请求 ID 或附带代理原值、凭据。
- I9-4　同一 `runtimeGeneration=5` 中，先记录运行版本 22、变更 4 的 `RUNTIME.UNCONFIRMED`，再记录版本 21、变更 3 的迟到结果 `RUNTIME.STALE`。逐条核对 `runtimeRevision`、`changeId` 和稳定码，另用 `CATALOG.STALE` 验证目录过期独立分类。

磁盘满用输出端返回失败模拟。恢复是否实际完成、运行变更是否仍有资格及对外错误投影由应用层与边界用例验证。此处不启动内核，不读写用户设置。

[跨层测试索引](../../docs/architecture/module-test-matrix.md)
