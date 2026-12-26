# 桌面技术选型决策

**实核测试包**　沿用 Windows x64、C++20、Qt Widgets、SQLite、锁定的 mihomo 独立进程。便携版使用包内同目录内核、Qt Schannel 与 Windows 网络状态插件。QTemporaryDir 隔离会话目录。M20 复用认证回环控制面完成切换、重载与流量读取。本机 HTTP 入口固定 127.0.0.1:7890，端口冲突阻止启动。测试进程单独使用临时 CA 和 OpenSSL，无需安装根证书。

D10.3　M22 复用 Windows DPAPI，独立封装每个订阅的来源、用户代理、名称过滤和上限，绑定稳定订阅 ID。SQLite v6 通过外键维护组关系，组、节点、已保护认证和提交回执在同一事务生效。

D10.2　M18 对既定 YAML 子集做单遍逐行读取，只允许 proxies 列表的扁平字段，支持块式与单行映射，不求值标签、引用、外部加载或任意配置。M16 委托既有认证保护端口。未引入通用脚本或 YAML 运行时。

D10.1　M32 私有链接现有 Qt Network，在工作线程内独占一次读取的管理器和事件循环。M16 端口使用 C++20，M20 与 M32 不共享网络对象、身份或重定向策略。

**已采纳 · 2026-12-25 · C++ + Qt Widgets**　用于 nuclearboat 桌面客户端。已进入[框架实现](../engineering/framework-build.md)。依据[项目原则](../principles.md)、[分层架构](../architecture/README.md)、[集成协议](../architecture/integration-protocols.md)和[六种方案复评](../reviews/2026-12-25-desktop-technology-selection-review.md)。

## 01　决定与适用范围

用户确定桌面范围、C++、Qt Widgets 和 `E:\Code\mihomo-1.19.32` 中的指定内核。下表把这些决定细化为首版工程基线。更换 UI 技术、公开协议或进程所有权须先评估受影响的模块、兼容性、恢复行为和测试。补丁升级通过依赖与回归记录管理。

| 范围 | 正式选择 | 选择理由与约束 |
| --- | --- | --- |
| 平台与构建 | Windows x64 普通用户，C++20、CMake、Qt 6.12 LTS 动态库 | 桌面、无窗口 SDK 验证、恢复守护分别装配。同一套件编译和部署。 |
| UI | Qt Widgets、Qt Gui、Qt Core，内置资源，QTreeView 与委托 | 订阅、节点与三项行内动作有明确层次。沿用 V5 布局、图标、颜色与焦点顺序，重建原生控件，不打包原型网页。 |
| 集成 | 同进程独立 C++ 库，DesktopControl v1 类型化命令、查询和订阅 | M12 只接受注入的公开接口。SDK 无窗口可运行。协议保持版本、去重、取消和重同步语义，不承诺跨编译器二进制兼容。 |
| 核心业务 | 应用、领域、公开协议与基础能力用标准 C++20 | 应用声明端口，领域做纯判定。Qt 事件循环、Win32 与数据库只由相应边界管理。 |
| 端点探测 | M33 私有 Qt Network 与 Windows IP Helper | TCP 只建立连接，ICMP 仅向已授权的单个端点回显。共用既有工作者与单调期限。系统能力不可用时不请求管理员权限。 |
| 网络与内核 | Qt Network、Win32 受管进程、[锁定的 mihomo](../../core/mihomo.lock.json) | 只用自有进程与鉴权回环控制。用户流量由内核处理，SDK 不转发数据包。 |
| 系统接管 | 当前用户默认连接的 WinINet 设置，独立无窗口恢复守护 | 只覆盖遵循该设置的应用。首版不安装服务或驱动，不启用 TUN，不替换系统 DNS。 |
| 持久化 | SQLite C API、C++ RAII、当前用户 DPAPI | 单写队列、短事务、条件提交、迁移与版本恢复。恢复记录独立于业务库。 |
| 验证 | CTest 组织，Qt Test 执行，隔离 Windows 用户下验证系统行为 | [模块、目录与测试](../architecture/module-test-matrix.md)逐一对应。框架测试已接入，系统接管和发行测试尚未执行。 |

**取舍。** 节点列表和表单是高频界面。Widgets 可以在同一 C++ 工程中表达分组、按需绘制、键盘与可访问动作，无需分发浏览器或维护另一套前端协议。代价是重做四页、显式管理对象和句柄寿命、按套件部署插件。Wails、WPF、Qt Quick 等保留为历史比较，停止并行方案排期。控件适配与可访问性问题先在 Widgets 内解决。性能结论以实际发行构建为准。

## 02　工具链与发布基线

- 工程基线为 [Qt 6.12 LTS](https://www.qt.io/blog/qt-6.12-released)，首次复现以 [6.12.1](https://www.qt.io/blog/qt-6.12.1-released) 与 [MinGW-w64 15.1 x64](https://doc.qt.io/qt-6.12/windows.html) 为参照。本机现有 `D:\Qt6\6.10.2\mingw_64` 配 13.1，只用于独立开发预设 `framework-compat` 和历史体积核对。正式预设 `windows-x64` 仍按选定版本配置，禁止混链。发行前按[维护渠道](https://doc.qt.io/qt-6/qt-releases.html)核对可获取的补丁，不能假定所有 LTS 补丁都可用。
- 实现阶段锁定 CMake、编译器、Qt、SQLite 和测试工具的具体版本、架构与来源。按 [Qt 的 CMake 目标](https://doc.qt.io/qt-6/cmake-get-started.html)声明依赖，区分构建与部署。使用匹配的 [windeployqt](https://doc.qt.io/qt-6/windows-deployment.html) 核对发行目录，单独盘点平台插件、图标与 TLS 支持、编译器运行库、SQLite、守护和内核。测试库不进入产品包。
- V5 的 `index.html`、JS、CSS 及浏览器回归工具保留作离线对照。交付机器无需源码目录、Node.js 或 Qt 开发环境。按[页面装配规范](../architecture/desktop-ui-composition.md)核对样例，首次正式启动仍为空目录和断开状态。

## 03　进程与运行边界

| 运行单元 | 何时存在 | 依赖与退出条件 |
| --- | --- | --- |
| `nuclearboat.exe` | 桌面会话，当前用户单实例 | M25 装配 QApplication、四层 UI、SDK 和适配器。窗口重建不重建 SDK。关闭请求保留可靠订阅及归还重试，正常释放必须等本代回收确认。 |
| `nuclearboat-proxy-guard.exe` | 仅在接管准备、持有和必要恢复期间 | M25 的独立入口只装配 M21 恢复所需能力。与主程序共用恢复判定和锁，不加载 GUI、业务数据库或内核控制凭据。无权重连、切换、签发停机许可。 |
| `mihomo-windows-amd64-v1.19.32-halfclose.1.exe` | 短时预检或用户启用后的受管运行 | M20 用 [CreateProcessW](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw) 创建并持有进程。内核退出立即撤销未获确认的在线事实，租约另行处理。 |

**切换节点。** M12 补齐请求身份和预期版本，M26 校验分派，M15 独占本次运行变更，经 M20 应用并回读，授权 M16 经 M22 条件提交，M27 发布终态。M11 收到确认后才改变勾选。断开时选择仅改变目标。窗口丢失终态时用快照和原请求核查。

**转发流量。** 遵循系统代理的应用连接 mihomo 的回环 HTTP 入口。M20 的回环控制请求显式禁用代理、拒绝重定向，不与 M32 共享凭据或会话。用户选择直连时，已启用的内核继续处理该入口的流量。具体构建、端口、规则、控制与转发验证见[内核契约](../architecture/mihomo-integration.md)。

## 04　Windows 系统代理的所有权

1. **接管前**读取目标连接的代理标志、代理地址、绕过列表、自动配置 URL 和自动检测状态。使用 [WinINet 每连接选项](https://learn.microsoft.com/en-us/windows/win32/api/wininet/ns-wininet-internet_per_conn_optionw)。只针对当前用户的默认网络连接，不改 WinHTTP、浏览器扩展或其他 VPN 配置。已有手动代理或 PAC 时先明确提示冲突，默认保留现状。
2. **持有期间**单实例锁防止自身重入。按用户保护恢复记录，记录 `leaseId`、运行代次、目标连接、原值、计划写入值和阶段。先原子落盘再复读原值，确认无变化才写系统设置，按 [WinINet 选项](https://learn.microsoft.com/en-us/windows/win32/wininet/option-flags) 发送变更与刷新通知并回读。若只写入一部分且归属不明，进入人工恢复，禁止循环覆盖。
3. **异常退出**　接管前确认独立守护就绪。M20 管理内核专属 [Job Object](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects)，守护不加入该作业、不继承其句柄。正常关闭最后一个带 `KILL_ON_JOB_CLOSE` 的作业句柄也受 R1 约束。宿主意外退出时可能先停核，守护按租约恢复。两者都退出时，下次启动先取得当前用户单实例锁，再核查旧租约，早于业务库加载、迁移和窗口初始化。不能承诺崩溃期间流量不中断。
4. **释放时**　主程序与守护持同一恢复锁，核对最新记录和完整值。第三方变更不覆盖，部分写入或仍指向本入口时不宣告关闭。守护异常退出触发主程序主动归还。M21 分别返回归属和入口引用事实，M15 仅在确认无引用且记录已结清或明确交接时签发一次性 `stopPermit`。移交前 M15 经 M21 再核对租约、入口引用和记录，变化或不明即作废。M20 是唯一消费者。仅确认从未写入且入口无引用的预检进程可使用空租约分支。见[归还规则 R1](../architecture/README.md)。

## 05　存储、隐私与升级

| 对象 | 归属和约束 |
| --- | --- |
| 来源、节点、配置 | M16 按稳定 ID 管理来源、成功更新时间、收藏、协议摘要、有序规则与默认引用。M15 持有选择、模式、生效引用和回退授权，不借 M28 偏好变更它们。 |
| 提交与恢复 | M22 在同一事务比较目录和运行版本，提交计划、引用、新版本与 `changeId`。外部 I/O 不占用数据库事务。结果未明时等原写入收敛，再从新读事务核查。上次成功版本可重新编译，不保存明文运行 YAML。 |
| 偏好和历史 | M28 仅写白名单偏好及其版本，日志保留期限只存值。M17 按代次交付流量增量，M29 保存小时聚合和受限活动历史。M24 诊断单独限量轮转。 |
| 清单交换 | M32 只接受限用途读授权。M16 向 M22 内独立的 `NodeListExportWriter` 交付脱敏投影与单次目标授权，按确认目标原子替换，不共享数据库事务。回读限隔离演示清单。 |
| 恢复记录 | M21 单独保护原值、目标值、阶段、代次和租约标识，禁止被业务迁移、清空节点或日志清理删除。 |

用户数据根为 `%LOCALAPPDATA%\nuclearboat\`，分开存放业务库、受限运行目录、恢复记录和诊断。先对订阅链接、密码、UUID、节点密钥和敏感恢复值做[当前用户 DPAPI 保护](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)，再交给持久化边界。禁止明文进入 SQLite 日志、命令行、诊断或导出清单。不把 DPAPI 当成同一用户下的进程隔离。

升级或卸载先完成 R1，未知时保留恢复入口。升级前保存兼容的数据快照和上一版整包。主程序、守护与内核按同一发行清单校验，禁止在线单换内核。迁移失败按整包和匹配快照回退，不还原旧在线状态。发行前逐项核对 [Qt 模块许可](https://doc.qt.io/qt-6/licensing.html)、第三方库、内核 GPL v3 文本、对应源码、修改记录和交付材料。

**验收边界。** 现有 K00 只证明锁定构建的部分控制行为。D00 核对工具链与依赖，D01 起逐项记录实窗、无界面 SDK、实际转发、系统归还、异常退出和安装回退证据。尚未测出本客户端的首屏、内存或稳定性结果。参见[测试与 DFX](../architecture/diagnostics-and-testing.md)及[交付顺序](../product/delivery-sequence.md)。
