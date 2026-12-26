# B12 · bootstrap → sdk/application

**D28.2 · B12-3**　maintenanceKeepsExclusiveOwnershipAndRechecksAfterMigration 让 M25 在 M15 首次恢复、迁移与再次只读核查期间一直持有独占资格。分别注入重新引用、引用未知、记录未结、守护未停及正常归还，确认第二次核查不会重复恢复，实例资格在返回后释放。

**D23.1 · HOME-12**　[宿主与 SDK](B12-bootstrap-to-sdk-application.integration-tests.cpp) 在窗口创建前投递首次离线，首次查询即见离线、原选择与空命令历史。随后投递在线及旧离线，水位只推进一次。退出时接收者已解除。

**D05.0 · B12-3**　[启动测试](B12-bootstrap-to-sdk-application.integration-tests.cpp) 将 M15 接入宿主，核查一次，未明时零业务构造，核查通过后才可载入内存目录。

**D01.5 · B12-1**　[边界测试](B12-bootstrap-to-sdk-application.integration-tests.cpp) 在受理回调中暂停，宿主重复申请退出，核对未执行开启取消一次、停止一次且只在宿主队列释放一次。

层间集成设计，验收设计，框架测试覆盖部分分支。箭头表示允许的依赖方向，测试同时核对返回路径。

- 组合 [bootstrap](../bootstrap/bootstrap.integration-cases.md) 和 [sdk/application](../sdk/application/application.integration-cases.md) 的真实模块，固定其他边界。

以 CTest 运行无窗口 Qt Test，M25 对接真实 SDK 应用层和可控适配器，标准 C++20 入口不依赖控件。

- B12-1　没有视图时调用查询、连接、取消与关闭，M26 仍可分派。M25 只等待用例确认，不能自行写代理。由受控执行队列延后回执，验证退出等待期间不会阻塞回复投递。另以无内核且无遗留租约的会话关闭，M15 只确认会话停止。M26 核对所有写执行者后返回退出就绪，M25 不等待虚构的进程通知。
- B12-2　租约归还失败时 M15 不发 `stopPermit`。M25 不以窗口关闭或超时强制释放，查询和恢复重试可用，普通新写不可用。后续许可只允许回收对应代次一次。未收到对应完成通知不释放外围依赖。记录 M25 等待期间的查询及恢复反馈次数，证明超时没有触发通用析构。先回收进程，再分别放行守护退出、写出结果及 M27 最终发布。任一缺失均不发送退出就绪。无进程但清单替换在途时也须等待。丢弃最后通知后复查同一退出轮次，不重复替换或归还。
- B12-3　单实例宿主启动发现遗留记录时，先由 M15 请求 M21 核查，首次核查前不得打开或迁移业务库，未处理完成不允许重新接管。旧回调与旧守护都不能改变新会话。未解决时阻止升级与卸载，业务库打开失败仍能继续归还。

保留 SDK 实例、运行代次、许可状态和回收确认顺序。检查重复退出不会启动第二次停机流程。

[协议](../../docs/architecture/integration-protocols.md) · [全表](../../docs/architecture/module-test-matrix.md)
