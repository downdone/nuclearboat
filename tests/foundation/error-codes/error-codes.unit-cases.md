# 内部错误分类 · 单元测试设计

[模块 M23](../../../src/foundation/error-codes/error-codes.contract.md) · E06、E09 · [D00.2 单测](error-codes.unit-tests.cpp) · CTest 标签 `M23`

通过 Qt Test 数据行逐项核对稳定码和阶段短名。未知代码须保守分类，未知阶段须返回空视图。由应用层验证恢复动作及请求是否重新执行。

- U23-1　就绪检查失败归 `CORE.NOT_READY`，第三方改写归 `LEASE.CONFLICT`，当前仍属本次租约与无法确认分别归 `LEASE.STILL_OWNED` 和 `LEASE.UNKNOWN`。
- U23-2　注入未识别的异常，得到 `INTERNAL.UNEXPECTED`，保留阶段但不包含底层文本或自动重试命令。释放故障来源的消息缓冲后复查返回值，仍只含原阶段与稳定分类。
- U23-3　旧目录、已失去变更资格、运行结果无法确认分别归 `CATALOG.STALE`、`RUNTIME.STALE`、`RUNTIME.UNCONFIRMED`。补偿错误保留独立分类。将两份失败事实分别保存，改变后续补偿分类不影响首个错误的稳定码。
- U23-4　已登记标识对应不同内容与历史结果过期分别归 `REQUEST.CONFLICT`、`REQUEST.EXPIRED`，两者都不能当成新请求。

[层内集成](../foundation.integration-cases.md) · [质量要求](../../../docs/architecture/diagnostics-and-testing.md)
