# B09 · sdk/adapters → foundation

D19.3　invalidProtectedBytesCannotReachDiagnostics 轮流交给 HTTP、SOCKS5、Shadowsocks、Trojan 四种凭据上下文。错误包不触发凭据回调，诊断仍为受限失败分类。TLS 端点的临时证书失败由受控回环套件单独证明。

**D03.1**　无效保护材料不得到达回调，诊断只记录不可用分类和持久化阶段。

层间集成设计，验收设计，框架测试覆盖部分分支。组合 [sdk/adapters](../sdk/adapters/adapters.integration-cases.md) 和 [foundation](../foundation/foundation.integration-cases.md)。只观察端口返回和诊断记录。使用模拟系统设置、受控文件和隔离进程替身。以 CTest 运行 Qt Test。M20 的 Qt Network 对象仅在所属线程使用，测试端复制脱敏结果后释放资源。

- B09-1　端口冲突、解析异常和下载失败分别给出受限分类及阶段。用虚构控制密钥、订阅 URL、系统路径和文件内容验证错误值与诊断缓冲均无泄漏。覆盖进程创建失败、重定向拒绝、SQLite 事务失败和 DPAPI 失败。底层对象与原错误文本不得透传，句柄及语句按 RAII 释放。
- B09-2　模拟归还写超时，回读分别为原设置、外部改写、本次仍持有、不可判定。核对 M21 返回 `restored / externalChange / stillOwned / unknown` 及相应的错误分类，禁止对外部更改继续写入。
- B09-3　关闭诊断输出再执行相同恢复。受限端口结果与输出正常时一致，独立恢复记录不随日志丢失。适配器不发布业务终态。对照输出受阻前后的调用顺序、租约标识和恢复次数，保留脱敏分类与丢弃计数。

[协议](../../docs/architecture/integration-protocols.md) · [质量要求](../../docs/architecture/diagnostics-and-testing.md) · [全表](../../docs/architecture/module-test-matrix.md)
