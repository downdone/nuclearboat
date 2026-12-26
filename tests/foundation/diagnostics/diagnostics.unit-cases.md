# 诊断记录与脱敏 · 单元测试设计

[模块 M24](../../../src/foundation/diagnostics/diagnostics.contract.md) · E06、E07 · D00.2 实测范围见 [U24](diagnostics.unit-tests.cpp) 和 [I9](../foundation.integration-tests.cpp)，暂停输出由 I9-2 共同验证

用 Qt Test 提供独立墙钟和单调时钟、有限队列与可暂停输出端。分别在入队后和输出后核查字段与计数。

- U24-1　用户操作在多个阶段保留 `operationId` 与 `requestId`，模拟墙上时间回退，耗时仍由单调时钟给出。
- U24-2　用虚构密钥、订阅链接、异常及路径填充非允许字段。缓冲与持久输出均找不到样本原文。允许字段不接受伪装成标识的任意长文本。释放原输入缓冲后才放行输出，允许字段保持原值，输出不能引用已失效的输入内存。
- U24-3　启动恢复只有 `operationId` 和内部租约关联值，输出不捏造用户请求。另一变更的 `changeId` 不混入本次记录。
- U24-4　阻塞输出并写满缓冲，记录调用可返回且丢弃计数增长。输出失败不会生成无限的新日志。不解除输出阻塞也能观察到丢弃计数，解除后只消费原先接受的记录。

[层内集成](../foundation.integration-cases.md) · [质量要求](../../../docs/architecture/diagnostics-and-testing.md)
