# 适配层 · 层内集成设计

**D27.1 · I8-5**　[流量与活动隔离](adapters.integration-tests.cpp) 在临时目录分别保存目录与偏好、活动、流量。变更保留期和清理代理范围后，追加同小时缺口。重开仍保留实测字节和缺口，核对日志保留范围、目录回执与租约归还。

**D26.2 · I8-5**　[日志、偏好与归还](adapters.integration-tests.cpp) 在独立活动库清理已读代理范围，误传目录库时拒绝清理。核对新增活动、DNS、保留期、原提交回执和内存租约。旧租约归还不能改变当前归属，当前租约仍可归还。临时库重开复核剩余记录，不接触系统设置。

**I8-1、I8-4 · 本机联验**　[控制与导入隔离](controller-import-isolation.integration-tests.cpp) 先收到真实回环控制 GET，在返回前对相同主机和端口执行隔离的离线 HTTPS 跳转与下载。核对控制凭据、用户代理、Cookie、缓存策略、正文及在途状态。来源收发仅由 [受控回复](../../support/controlled-import-reply.hpp) 替代。[两种测量独立取消](parallel-probe.integration-tests.cpp) 等待两路均已接入且工作未结束，再分别取消 HTTP 或 TCP，核对两端的身份、状态、延迟及释放。仅在 native-endpoint 运行。

**I8-1 · D19.5**　[临时目录回读与候选编译](adapters.integration-tests.cpp)模拟已存 XUDP 的旧 VLESS 记录。M22 读回原选择与旧值，M20 拒绝候选、零次解包，旧目录不变。显式关闭并提交后重新打开，沿用原密文编译仅 TCP 的 VLESS，核对无 XUDP 和分包编码。测试仅组合 M22 与 M20，不启动内核。

**I8-4 扩展 · D08.1**　手测执行端在未就绪和控制对象销毁后均不可用，不能借 TCP 或隐式启动代替。已就绪、回读与实际流量另见 managed-forwarding。

**D18.2 · I8-3、I8-4**　[方法隔离](adapters.integration-tests.cpp) 验证 TCP 和 ICMP 对错配方法与用途均不可用。用两条独立结果通道验证取消不串线。HTTP 和端点的装配联验另见 D08.1。

**D26.3 · I8-5**　[偏好与租约隔离](adapters.integration-tests.cpp) 使用已提交的临时目录和替身租约，过期 leaseId 归还与保留期写入并发。复核归还未写、原 changeId 仍可查。真实注销、日志清空与导出分别在 D05.3、D26.2、D25.1 联验。

**D05.4 · I8-3**　[层内组合](adapters.integration-tests.cpp) 在受控租约、已取消清单和超时测量同时存在时切换网络观察。解除后旧通知无效，租约仍由原端口持有。

验收设计，框架测试覆盖部分分支。组合本层真实模块，由测试夹具分别调用端口，不调用真实用户平台和内核。检查各适配器给出的事实及能力隔离。运行提交、授权和补偿顺序由 [B07](../../boundaries/B07-sdk-adapters-to-sdk-application.md) 验证。在 CTest 中运行无窗口 Qt Test 夹具，Qt Network 替身由受控事件循环驱动。Win32 进程、WinINet、守护与文件授权均为记录调用的替身。SQLite 事务验证只使用每例独立的临时库。

覆盖 [内核适配](proxy-core/proxy-core.unit-cases.md)、[系统代理租约](system-proxy-lease/system-proxy-lease.unit-cases.md)、[本地持久化](local-storage/local-storage.unit-cases.md)、[网络状态观察](network-status/network-status.unit-cases.md)、[导入来源读取](import-source-reader/import-source-reader.unit-cases.md)、[端点探测](endpoint-probe/endpoint-probe.unit-cases.md)。

- I8-1　从测试存储取回上次成功的计划输入，夹具生成受限计划交给内核适配器。读回节点和模式符合预期，控制地址未进入存储或日志。夹具同时向 M32 投递远端样本，核对控制端与远端请求管理器的身份、凭据和缓存隔离。
- I8-2　内核准备失败时未发生隐式系统设置写入，最近已提交版本仍可读。令 Job 归组失败，同时令业务库迁移失败，仍可用独立记录核对租约，不产生未受管进程。换成环境变量污染与伪造监听，核对适配器未接触其他进程的控制入口，M21 仍可独立核查。
- I8-3　模拟持有租约时发生网络变化、导入取消和端点测量超时。三个只读或测量端口各自释放资源，检查适配器间无直接控制调用，租约写入次数不变。分别释放已失效的观察与网络完成通知，核对旧通知不能再产生一次结果。
- I8-4　分别向 M20 和 M33 提交 HTTP 与 TCP 测量。返回结果区分方法和目标类别，关闭其中一个测量任务不会关闭另一端口的请求。
- I8-5　活动清空或偏好写入与旧守护核查同时发生，按 `changeId` 仍可查询原目录提交。旧守护无法用过期 `leaseId` 覆盖后续系统设置。将 M22 的清单写出绑定到独立文件替身，写出失败不改变业务库、代理租约或 M32 的只读权限。

[跨层测试索引](../../../docs/architecture/module-test-matrix.md)
