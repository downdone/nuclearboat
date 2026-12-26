# B11 · bootstrap → contract

**D01.6 · B11-3**　[绑定测试](B11-bootstrap-to-contract.integration-tests.cpp) 分别转移、重复释放、析构订阅和查询句柄。其他接收者继续有效，不产生写入。遥测接入后另验。

层间集成设计，验收设计，框架测试覆盖部分分支。组合 [bootstrap](../bootstrap/bootstrap.integration-cases.md) 和 [contract](../contract/contract.integration-cases.md)。通过 CTest 运行 Qt Test，在同一进程以窄接口替身检查可调用范围、资源释放与协议版本拒绝。生产契约目标不链接 Qt。

**D01.1 当前分支**　[可执行测试](B11-bootstrap-to-contract.integration-tests.cpp) 以 2.0 验证 B11-1 拒绝绑定、撤销临时登记、不创建窗口。B11-2 在 1.9 下按静态类型核对三项能力，检查异步快照、只读替身的写入拒绝回执与独立可靠订阅。拒绝不发布终态。高频订阅尚未接入 M14，不计为已验证。

- B11-1　协商不兼容的主版本，终止绑定并回收已经注册的临时资源。不得留下可调用的写命令。使用同一工具链构建的版本不兼容样本，禁止通过加载 ABI 不兼容的二进制进行验证。
- B11-2　版本兼容时仅注入 `runQuery`、`submitCommand`、`subscribeToDesktopEvents` 和 `subscribeToTelemetry` 所属能力。核对类型化回复、受理回执、可靠与高频订阅彼此独立，未开启额外 HTTP 监听。未知操作、原始控制 URL、任意文件路径及诊断缓冲均不可访问。
- B11-3　显式释放及析构后，各订阅对象的取消注册只发生一次。核对接口清单、释放次数和派发日志。解除绑定不产生业务命令，也不能绕过租约释放许可。

[协议](../../docs/architecture/integration-protocols.md) · [质量要求](../../docs/architecture/diagnostics-and-testing.md) · [全表](../../docs/architecture/module-test-matrix.md)
