# 诊断记录与脱敏 · M24

`foundation/diagnostics` · E06、E07 · 设计契约，已建立框架。实现范围见[构建与验证](../../../docs/engineering/framework-build.md)

提供 `DiagnosticEventSink`。应用、适配器和装配入口按允许字段记录阶段事实，排查同一次操作中的写入、回读和恢复。

**输入与输出**　结构化诊断事件 → 经校验和脱敏的本地记录、合并与丢弃计数。`operationId` 关联一次操作。自发恢复没有用户请求，禁止伪造 `requestId`。内部 `leaseId`、`changeId` 仅限受控、不含凭据的关联值。

**边界与状态**　只管理有限缓冲、轮转及输出健康度。先筛选字段再入队，不引用业务模块，不直接提供产品日志查询，不保存恢复记录、可靠事件或请求结果。

**失败路径**　输出受阻可丢弃诊断并统计，禁止递归记录同一输出故障、阻塞代理归还、改变原故障或代替应用发布终态。

**异步所有权**　标准 C++20 接口只收结构化字段，先校验长度、类型与用途，再复制允许值或移交所有权。队列不保留调用方字符串视图、原始异常、Qt 消息对象或系统句柄。事件时间与单调耗时分别记录。输出失败仅更新受限计数，禁止回调业务模块。

[所属层及依赖](../../../docs/architecture/README.md) · [集成协议](../../../docs/architecture/integration-protocols.md) · [单测用例](../../../tests/foundation/diagnostics/diagnostics.unit-cases.md)

## D00.2　故障输出

记录事件时把单调起点与当前时刻相减计算 elapsed，墙钟仅作时间戳。可选的 runtimeGeneration 与 runtimeRevision 分别表示进程代次和运行版本。缺少的字段不序列化。仅允许固定分类、阶段、来源、操作和整型数值。当前事件类型只记录失败，固定级别 error 和结果 failed。

单个消费端通过 drainOne 取走一条，再调用 DiagnosticOutput 同步写入已筛选的单行。返回 false 或抛错均计一次丢弃，消费结果仅表示是否取到事件。DiagnosticWriter 借用队列和输出，两者须比工作线程长寿。启动时可带入待写事件，生产者先退出，停止时排空已收事件。M25 在数据目录锁内装配 DiagnosticFile，默认 256 KiB 轮转，保留一份旧文件。
