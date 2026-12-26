# 内部错误分类 · M23

`foundation/error-codes` · E06、E09 · [D00.2](../../../docs/product/delivery-sequence.md#d00-2) 错误与诊断。实现范围见[构建与验证](../../../docs/engineering/framework-build.md)

用稳定错误码区分失败阶段及可确认的事实，供应用、适配器和装配入口使用。

**输入与输出**　调用方按已验证的事实构造 `Failure{code, stage}`。`stableCode(ErrorCode)` 区分租约归属、运行变更资格、目录版本及请求重放冲突。`stableStage(FailureStage)` 独立映射故障发生的阶段。两者同步返回静态字符串视图，无分配、无副作用。定义及恢复规则见 [错误与恢复](../../../docs/architecture/diagnostics-and-testing.md)。

**阶段约定**　一次操作的受理、校验、写入、回读、持久化、补偿和结束分别用 `accept`、`validate`、`write`、`readback`、`persist`、`compensate` 和 `complete`。启动、分派、提交、恢复及关闭分别用 `startup`、`dispatch`、`commit`、`recovery` 和 `shutdown`。阶段只定位现场，写入与回读不能证明已经提交。

**边界与状态**　无业务状态，不引用公开协议、UI 或具体适配器。保留原故障的阶段与分类，补偿失败另记，不用后续异常覆盖原原因。应用层决策重试与恢复动作，按公开协议投影。

**失败路径**　调用方捕获未分类异常后以 `ErrorCode::Internal` 保留原阶段。该分类和未知错误码均映射为 `INTERNAL.UNEXPECTED`，不透传原始消息。未知阶段没有可输出的名称，`stableStage` 返回空视图，供 M24 拒绝不合规记录。无法确认写入结果与版本已过期使用不同错误码，前者须核对实际状态。

**错误值边界**　用标准 C++20 的强类型分类与阶段构造自持故障值。对外稳定码显式映射，不依赖枚举顺序或平台数值。调用方先将 Win32、SQLite 或 Qt Network 的错误归纳为已确认事实，不能把异常对象、系统句柄、翻译文案或库错误字符串送入本模块。

[所属层及依赖](../../../docs/architecture/README.md) · [集成协议](../../../docs/architecture/integration-protocols.md) · [单测用例](../../../tests/foundation/error-codes/error-codes.unit-cases.md)
