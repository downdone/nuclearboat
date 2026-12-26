# 桌面生命周期 · M25

**实核便携启动**　nuclearboat-live-launcher 只启动当前包的 runtime/nuclearboat-desktop.exe。常规装配显式提供在线测速、读写控制端、HTTPS 获取端与统计历史。M25 负责服务实例和监测线程的生命周期，M15 保留发布、停止和恢复权。便携版读写包内 Data，受控预览和实核包分别导出。验证 desktop_local_proxy 和 tools/test-live-portable.py。

**D28.2 · E06、E07**　[PortableMaintenance](portable-maintenance.hpp) 只处理显式指定的独立 Windows 预览包。宿主注入租约判定、整包校验和候选库迁移。首次检查或提交前复核得到未确认、仍有引用、异常时均不换包。拒绝盘根、相对或重叠目录、路径重定向、硬链接、活动 `Data/preview.lock` 和已存在的同名暂存目录。维护操作独占同级 `.maintenance.lock`。目标需具备启动器、运行宿主、独立守护和摘要清单。

升级只读无 Data 的候选源，在同级 `.upgrading` 副本迁移旧 Data 并核验。成功才整包改名，旧包和旧数据留在 `.rollback`。新包根的 `.portable-rollback` 将两个包根及各自 Data 的卷和文件标识配对，拒绝覆盖既有备份。回退只接收配对且校验通过的原包。两次改名的第二次失败时尝试原位恢复，若外部占据目标，保留已改名的整包。卸载只移除已核验的安装及其配对备份。隔离目录清理前复核身份和目录树，身份异常时保留现场。此入口不启动内核、不替代 M21 归还核查，不承诺进程被强制终止时的多目录原子性。验证 U25-2、U25-5 与 [升级回退进程测试](../../../tests/e2e/desktop-portable-preview.e2e-tests.cpp)。

**D28.1 · E01、E04**　[便携启动器](portable-launcher.cpp) 是 Windows x64 预览包的独立原生入口。按自身绝对路径定位同级 `SHA256SUMS` 及 `runtime`，使用 Windows BCrypt 校验 SHA-256。清单采用无 BOM 的 UTF-8，每行 64 位小写十六进制、两个空格和正斜杠相对路径。只按实际目录打开文件。必备预览宿主、独立守护、内核、Qt Core、Gui、Widgets、Windows 平台和 Schannel TLS 插件必须在清单内。拒绝缺失、重复、损坏、清单外文件、运行目录重解析点和根目录 DLL。已核实文件在宿主退出前保持只读句柄。清单验证包内一致性，发布者身份和签名另验。

无参数启动预览。`--verify` 只核验包文件。启动器仅向[预览宿主](../../../tests/preview/preview-main.cpp)原样转交一个固定参数。`--capture-zh` 和 `--capture-en` 使用包内临时目录。`--reopen-zh` 和 `--reopen-en` 打开包内 `Data`，只为当前窗口切换语言，保留已保存的偏好。首次初始化使用默认中文。两组截图都要求目录双版本可用、SDK 确认断开且受控运行时空闲。宿主向包根目录写入 `capture-zh.png` 或 `capture-en.png`，经正常退出握手后返回。其他参数一律拒绝。

**D28.2 · E06、E07**　启动器先持有包根及其父目录的禁止共享删除句柄。除只读的 `--verify` 外，校验前和启动前都要求包目录同级的 `<包名>.maintenance.lock` 明确不存在。维护中或无法核实锁状态时不启动宿主。句柄保留到子进程退出。禁止经命令解释器或当前目录搜寻程序，子进程使用指定的预览宿主绝对路径、`runtime` 工作目录、系统目录 PATH 和包内 Qt 插件目录。保留系统语言和缩放。启动器等候并返回子进程状态，校验失败返回非零，带参数时不显示弹窗。启动器不链接 Qt，不打开用户数据库，不启动内核或守护，不参与系统代理接管和归还。验证 U25-2、U25-5 及 [便携入口进程测试](../../../tests/e2e/desktop-portable-preview.e2e-tests.cpp)。

**D23.1 · HOME-12**　[DesktopNetwork](desktop-network.hpp) 在平台线程复用 D05.4 的单份 M31 观察，M15 仍借用只读端口。[runDesktopHost](desktop-ports.hpp) 先绑定同一 SDK 的接收者，交付最新样本，再创建窗口。后续变化只送 M26，由应用层裁定新旧与取消。正常退出和构造失败均在 SDK 析构前释放接收者，M31 保留至会话销毁后退订。守护不装配该绑定。验证 U25、B12、B13-4。

D22.2　宿主事件循环中注册唤醒过滤器，先注销再销毁 SDK，只通知重新计算等待。

**D06.3 · HOME-04**　DesktopBinding 在本轮开始后通知 M12 撤销普通操作。仅等待期间向 M11 转交状态与重试。命令成功或已断开均不代替当前轮的 SDK 就绪回调。验证 B10-2。

D19.7　回调还原密码协议的快速打开偏好，M22 拒绝和 VLESS 混用，传输开关不改变凭据绑定。

D19.6　装配凭据解封时保留计划中的证书身份。

D19.3　受管 Trojan 成员只允许使用 TrojanTls 认证上下文，不传递证书配置。

D19.2　只在组装受管凭据回读时把单密码协议映射为对应的本地域，不转用旧协议解包。

D10.1　M25 单独构造 HttpsImportReader，经 M16 只读端口注入离线目录。装配期间不读远端，不共享控制面的密钥、会话或文件授权。B13-4 验证预取消和明文拒绝。

**D12.2**　宿主文件框根据用途区分 .conf 和 JSON。取消不签发令牌。选择配置时只交付 RoutingProfile 用途的读授权，M32 独立检查后缀、上限和对象身份。验证 B13 和桌面配置导入。

**D25.1**　M25 在宿主保存选择器确认后以当前实例申请 M22 写令牌，M12 仅可选择或撤销。目标路径留在宿主和 M22。写端口与导入授权不同，关闭等待 M26 完成。验证 B13 和 E2E-22。

**D24.1**　宿主给 M15 注入同一只读授权服务，给桌面绑定注入不可见路径的 M12 选择器。仅用户点击后打开系统文件框，取消与授权失败分别交付。守护、无窗口和未注入选择器的客户端不打开对话框。

**D10.4**　`ImportFileGrants` 独占路径到授权的转换，`bindImportPicker` 在选择完成后绑定实例与用途。M12 只收可撤销的令牌，守护不获取签发能力。选择取消不签发，窗口或实例失效不交付。

**D05.2**　生产守护 `--watch` 仅装配 M21 的受保护记录和原设置还原能力，拒绝缺少本轮握手的调用。测试专用进程使用临时目录、模拟设置和相同监视逻辑，不读取普通用户目录。B13 验证宿主退出，B12 验证回收不能代替整轮退出确认。

**D04.1**　[凭据绑定](managed-credentials.hpp) 仅在隔离装配下将密文、稳定 ID、主机和端口绑定到 M22。M20 不访问业务库。重开与绑定错位见 managed_control。

**D02.1**　专用核查宿主先取得独立目录资格，生命周期依次包含 M21、M20 和短时 M15 核查请求。必须在释放 M20 和实例锁前完成回收。生产桌面启动与守护自检均不装配真实内核。

**D05.4**　Qt 上下文之后、M15 之前创建 M31 观察。会话销毁后先退订，再释放 Qt 上下文。守护不装配网络观察。

**D05.0**　[启动装配](desktop-startup.hpp) 先取得 M21 的排他资格，由 M15 请求旧租约核查。通过后才创建 Qt 应用、诊断输出、业务库和窗口。实例锁最后释放。独立 `--check-recovery` 入口仅装配 M21，不接受任意用户路径或设置参数。

`bootstrap/desktop-lifecycle` · SYS-01、E01、E02、E06、E07 · 设计契约，已建立框架。实现范围见[构建与验证](../../../docs/engineering/framework-build.md)

**当前实现**　[离线入口](desktop-main.cpp) 在用户数据目录持锁并注入 SQLite。关闭核查未明时再次关窗只请求停止与核查。系统接管和守护恢复仍待单独实现。见[模块设计](../../../docs/architecture/module-design.md)。

**D01.1 首开**　[装配入口](desktop-ports.hpp) 持有端口提供者，主版本兼容后才创建窗口。窗口只接收命令、查询、可靠事件三个窄接口及本轮关闭回调。[窗口绑定](desktop-binding.cpp) 在 GUI 线程把公开接口交给 M12，将关闭意图交给 M11。首个快照由 M12 核实，订阅沿用快照的实例与末序号。M11 保有页面导航，切页不重建 SDK。独立的[受控替身](../../../tests/support/desktop-protocol-double.hpp) 异步交付已加载的空目录，未选中、未连接、无租约，拒绝写入。此组合不创建业务库、内核或守护，也不使用用户目录。

**D01.1 启动中断**　仅适用于尚未接管的装配。初始化失败后不再启动后续依赖。按已取得的对象逆序撤销等待中的查询或已建立的订阅、解除窗口绑定、释放端口提供者。此时不提交关闭命令或签发退出许可。[启动诊断](desktop-lifecycle.cpp) 以预先分配的 M24 缓冲为入口，常规输出初始化异常记录为 `SERVICE.UNAVAILABLE`，保留后续故障的独立记录，均使用本次启动的 `operationId`。无用户命令时不带 `requestId`，不收录异常原文。输出不可用时仅保留进程内记录。验证见 [U25](../../../tests/bootstrap/desktop-lifecycle/desktop-lifecycle.unit-cases.md)、[I10](../../../tests/bootstrap/bootstrap.integration-cases.md)、[B10](../../../tests/boundaries/B10-bootstrap-to-ui-presentation.md)、[B11](../../../tests/boundaries/B11-bootstrap-to-contract.md)、[B14](../../../tests/boundaries/B14-bootstrap-to-foundation.md)。

装配 UI、公开协议、应用服务、适配器和诊断依赖。输入运行环境与受限依赖工厂，输出可启动和请求关闭的实例。支持 UI 加协议替身、无窗口 SDK、完整宿主三种组合。仅持有资源句柄、绑定与释放进度。

**装配**　按应用层定义的能力逐一注入，M20 提供 HTTP 测量，M33 提供端点测量，手测方法由 M26 确认，M17 根据方法选择对应端口。M21 不向 M31、M32、M33 或 UI 暴露写入口。宿主对导入签发只读 `fileToken`，对明确选择的导出目标签发一次性 `writeToken`。M16 的 `NodeListExportWriter` 绑定 M22 下独立于业务库的写出实现，M32 只读。UI 不取得文件系统能力。禁止在装配点编排选线、导入提交、决策恢复或发布业务终态。

**授权与守护。** B10 向 M12 提供限用途文件选择回调，B13 分别绑定 M32 的读授权与 M22 的写授权。选择器结果绑定实例和原交互，迟到结果撤销，不向界面提供裸路径。为 M21 装配仅限本次守护的进程与寿命能力。按[监视协议](../../../docs/architecture/integration-protocols.md#guard-lifecycle)区分随宿主启动的守护与独立重启核查。监视模式不争抢宿主持有的单实例资格。任务启动、绑定检查与资源收尾不决定归还结论。

**退出**　向应用层请求关闭，暂停普通新写，保留查询、归还重试和恢复反馈。窗口订阅可以独立释放。M15 负责收敛在途写入并处理租约。M15 经 M21 复核引用后移交 `stopPermit`。M20 是唯一消费者，只核验许可绑定与代次后回收本代进程。M15 只报告会话收尾。M25 通过 B12 等待 M26 发出的本实例、本轮 `DesktopShutdownReady`，再释放外围资源。许可仅一次有效，不能把窗口关闭、超时、析构或重复退出当作授权。

**失败处理**　初始化失败时仅逆序释放已构造且允许释放的资源。未获回收授权时保持必要的内核、守护与恢复通道，交由 M15 继续处理。异常崩溃后由独立守护或下次启动按同一租约核查。禁止绕过 M15 直接终止在用内核或删除恢复记录。

**冷启动**　正式宿主先取当前用户单实例锁，再开放 M15 经 M21 核查旧租约所需的最小依赖。第二实例不归还、不迁移。初次核查先于业务库打开、迁移和桌面初始化，既不要求 `QCoreApplication` 已存在，也不提前创建窗口。归还未明时保持独立恢复入口，禁止新接管及升级卸载。桌面插件、业务库或业务凭据不可用时仍能核查。

**入口隔离**　桌面入口创建 `QApplication`，无窗口 SDK 入口只在需要事件循环时使用 `QCoreApplication`。独立的 `nuclearboat-proxy-guard.exe` 只装配 M21 核查和归还所需能力，初始核查不依赖 Qt 事件循环，禁止链接界面库、M22 或初始化业务数据库。守护与桌面使用同一恢复规则，守护不持有内核控制权。M25 不自行决定归属或回写系统设置。

**协议装配**　经 B10 向 M12 注入写命令、单次查询和事件订阅三个窄接口，以及串行投递能力。`submitCommand` 和 `runQuery` 分别交付异步受理回复与单次查询结果，后者还返回受限的 `QueryHandle`，`subscribeToDesktopEvents` 和 `subscribeToTelemetry` 分别返回可释放的订阅。只在投递边界切换到界面线程，SDK 端口不引用窗口或 Qt 类型。

**关闭与解绑**　桌面入口禁用[最后窗口自动退出](https://doc.qt.io/qt-6/qguiapplication.html#quitOnLastWindowClosed-prop)。M25 只经 B10 向 M11 注入退出回调，由页面转交 M05。普通关窗先忽略关闭事件并异步转交退出意图，M25 按[退出完成条件](../../../docs/architecture/integration-protocols.md#desktop-shutdown)撤销未交付文件授权并向 M26 提交退出意图，M26 要求 M15 优先归还。重复意图合并，归还未明时保持反馈可用。窗口解绑独立释放 M12 订阅，不能当作退出批准。单独收到回收或守护退出消息不放行正常退出，禁止等到 [aboutToQuit](https://doc.qt.io/qt-6/qcoreapplication.html#aboutToQuit) 才启动异步归还。

[所属层及依赖](../../../docs/architecture/README.md) · [集成协议](../../../docs/architecture/integration-protocols.md) · [单测用例](../../../tests/bootstrap/desktop-lifecycle/desktop-lifecycle.unit-cases.md)
