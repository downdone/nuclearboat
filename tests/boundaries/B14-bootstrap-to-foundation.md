# B14 · bootstrap → foundation

层间集成设计，验收设计，框架测试覆盖部分分支。组合 [bootstrap](../bootstrap/bootstrap.integration-cases.md) 和 [foundation](../foundation/foundation.integration-cases.md)。用可控输出端与模拟释放许可验证启动失败和关闭时的资源寿命。CTest 运行 Qt Test，注入标准 C++20 诊断接口替身，在显式屏障处控制最后一次写入与释放顺序。

**D01.1 当前分支**　[B14-1 可执行测试](B14-bootstrap-to-foundation.integration-tests.cpp) 注入常规输出初始化异常，核对 M24 缓冲先保留 `SERVICE.UNAVAILABLE`，随后协议不兼容单独记录为 `FEATURE.UNSUPPORTED`。两条记录共用启动操作标识，没有用户请求标识。检查格式化行包含启动阶段和原错误码，虚构的私有异常文本不出现。无可用输出端时不承诺跨进程保留。

- B14-1　常规诊断输出端初始化失败，仍可通过受限错误通道报告启动阶段、原错误和 `operationId`，没有用户命令时不生成 `requestId`。
- B14-2　模拟关闭期间输出阻塞。等待诊断排空必须有界。没有运行资源释放许可时，输出失败或超时均不能被当成关闭内核的许可。
- B14-3　给予释放许可后按依赖顺序释放资源，诊断出口最后关闭。重复释放不得覆盖最初故障、递归写日志或更改租约恢复记录。保留各输出调用与析构顺序、丢弃计数、错误标识，确认悬挂的输出任务不访问已销毁的窗口或宿主对象。

[协议](../../docs/architecture/integration-protocols.md) · [质量要求](../../docs/architecture/diagnostics-and-testing.md) · [全表](../../docs/architecture/module-test-matrix.md)
