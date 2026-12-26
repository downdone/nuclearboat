# 端点探测 · 单元测试设计

**D18.2**　[隔离测试](endpoint-probe.unit-tests.cpp) 注入解析、回显与单调时钟，所有 ICMP 分支均不访问网络。

- 回显目标　域名只解析一次，字面 IPv6 地址跳过查询。传给两个操作的期限与令牌相同。450 微秒和 2300 微秒分别记为 1、3 毫秒，零间隔不给成绩。
- 取消时序　解析与发送分别覆盖先取消、先到期两种顺序。迟到的成功无效。解析未完成时禁止发送，已发送的请求不重复。
- 方法边界　身份、用途、代次、端口、地址无效时拒绝。首个解析结果为组播时拒绝。分开验证拒绝访问、能力缺失、超时、目标不可达、来源错误和解析失败，均不附带延迟、不重试。

实际工作者与系统回环见 [B07-7](../../../boundaries/B07-endpoint-measurement.integration-tests.cpp)，无应用上下文见 [B13-4](../../../boundaries/B13-bootstrap-to-sdk-adapters.integration-tests.cpp)。

**D18.1**　[隔离测试](endpoint-probe.unit-tests.cpp)验证错误身份、已取消、过期和方法不符都没有拨号。[实际回环](../../../boundaries/B07-endpoint-measurement.integration-tests.cpp)另验单次握手、零应用数据、主动断开、拒绝和 SDK 指定节点。

[模块 M33](../../../../src/sdk/adapters/endpoint-probe/endpoint-probe.contract.md) · HOME-05、SET-02、E07 · 验收设计，框架测试覆盖部分分支

用 Qt Test 数据行驱动单端点替身和单调时钟。夹具独立控制提交、到期、取消及底层回调完成，统计资源持有数和终结次数。

- U33-1　成功时保留原采样标识、方法、目标类别与耗时，不报告代理路径已验证。同一任务完整结束后释放所有底层资源，成功值的耗时为正整数毫秒。
- U33-2　超时和取消均释放资源，不返回毫秒值。旧完成回调不产生第二个结果。分别先送取消和先送到期，检查仅出现对应的一次终态，底层完成后待释放资源数归零。
- U33-3　方法不可用或收到 HTTP、未授权端点时直接拒绝，无替代探测、内核控制或系统代理调用。核对任务结束时原目录版本、批次、稳定 ID 不变，输入不含代理凭据。

[层内集成](../adapters.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
