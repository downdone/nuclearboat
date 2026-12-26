# B06 · sdk/application → sdk/domain

层间集成设计，验收设计，框架测试覆盖部分分支。箭头表示允许的依赖方向，测试同时核对返回路径。

- 组合 [sdk/application](../sdk/application/application.integration-cases.md) 和 [sdk/domain](../sdk/domain/domain.integration-cases.md) 的真实模块，固定其他边界。

CTest 运行 Qt Test。通过标准 C++20 值交付固定的版本、规则、样本和时间，领域只返回判定，应用依据授权和版本执行。两个生产目标均不链接 Qt、Windows 或适配器。

- B06-1　将同一目录差异分别标为远程刷新、主动删除、清空。M16 调用 M18，刷新遇到当前目标消失时拒绝，主动删除经确认后只将断开前置条件交给 M15。验证目录输入保持不变，返回值不借用已销毁的临时集合。
- B06-2　M15 交付失效、重复、乱序、无授权的样本给 M19。不可用时不得静默直连，手动测试不得发换线指令。
- B06-3　M15 固定规则版本调用 M19，同时模拟新规则到达，预测只对所标版本有效。未知规则明确无法判定。断言无外部网络 I/O。

**D14.1 · B06-3**　[计划与预测](B06-sdk-application-to-sdk-domain.integration-tests.cpp) 从内存目录载入启用的工作配置。存储替身更新后、重新加载前，对照原计划的规则行号、拒绝动作和全局直连覆盖。加载新版本后拒绝过期预测，按新启用的内置规则返回代理命中和直连覆盖。IP 输入保持无法判定。只注入内存存储端口，预测阶段写入次数为零，实际流量另由 E2E-07 核验。

记录输入版本、判定值、应用实际提交次数与两目标依赖清单。确认无反向引用和隐含时钟读取。

[协议](../../docs/architecture/integration-protocols.md) · [全表](../../docs/architecture/module-test-matrix.md)
