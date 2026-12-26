# nuclearboat 桌面技术选型复评

2026-12-25 · 第三阶段历史评审 · 面向 Windows x64 首版

> 后续决定　已正式采用方案 E，C++ + Qt Widgets。以下保留选型前的比较、证据与验证建议。工程约束以[正式技术选型](../decisions/desktop-technology-selection.md)和[当前架构](../architecture/README.md)为准。

**C++ + Qt 优先验证 Qt Widgets。** 用 C++20、Qt 6 Widgets 和 CMake，SDK 独立于窗口，mihomo 仍是受管外部进程。先把节点列表的三个动作、系统代理归还和窗口重建验证清楚。Go + Wails v3 保留为 V5 界面迁移成本的对照。若 Widgets 的行内交互需大量手写无障碍代码，再用 Qt Quick 对照同一列表。WPF 保留为 Windows 托管方案。

**为什么调整验证顺序。** 原选型与上一轮复评主要比较网页宿主与 WPF，把 C++ 的成本按直接使用 Win32 估算，漏掉了 Qt 已提供的树形模型、视图、控件和测试工具。正式桌面代码尚未开始，V5 最值得保留的是交互和视觉基线。Qt 允许界面和 SDK 直接交换强类型数据，也能避免引入浏览器运行时。代价是重做四页、维护 C++ 对象寿命和发行依赖。这个判断改变验证顺序，性能与可靠性仍待同机验证。

## 01　哪些条件决定去留

本次按[项目原则](../principles.md)、[28 项桌面功能](../product/desktop-feature-baseline.md)、[最新分层架构](../architecture/README.md)和 [DesktopControl v1 草案](../architecture/integration-protocols.md)复核。先保护用户网络与数据，再确保界面能说清结果，最后比较资源和长期改动成本。任一方案若需要破坏以下条件，直接退出候选，不靠加权分数补偿。

| 约束 | 必须能演示的结果 |
| --- | --- |
| P03、P04、E06、E07 | 归还失败仍可重试，外部修改不被覆盖。退出、取消、内核崩溃和宿主崩溃有不同处理。未确认的写入不能触发重复提交或恢复旧线路。 |
| E01–E04 | 四层 UI 能接协议替身。SDK 无窗口可测试。应用持有端口，适配器实现端口。维持 10 层、34 个模块和 14 条跨层依赖。 |
| P01、P02、E05 | 保留紧凑四页、节点协议与订阅更新时间。切页、返回、弹窗、键盘和读屏行为可复现，测速不能移动勾选或抢焦点。 |
| P05、P06、E08、E09 | 未连接时无常驻内核和守护。最后一个订阅释放后停止非必要高频工作。添加一项功能能按稳定名称找到协议、唯一写入者和镜像测试。 |

**本地证据的边界。** [版本锁](../../core/mihomo.lock.json)指定 `v1.19.32-halfclose.1`，本地 exe 实际为 61,121,536 字节，约 58.29 MiB。它是各方案共同的磁盘成本。V5 的入口 HTML、两份 CSS 和六份 JS 共 66,554 字节，未计图像等资源。两个数字都不能预测运行内存。[K00](../architecture/mihomo-integration.md)只验证了控制面。真实转发、系统接管、崩溃恢复和更严格的 E2E-18 均未据此验收。

**先分清三条路径。** UI 操作走 M12 和公开协议，M26 分派、M27 发布。运行变更由 M15 通过 M20 控制独立 mihomo。遵循系统代理的应用直接经回环 HTTP 入口访问 mihomo。更换 UI 框架会影响首屏、滚动和操作反馈。评估转发速度则要固定内核、配置、目标和网络条件。内核用 Go 编译，对宿主语言没有约束。

## 02　六种桌面方案对比

| 路线 | 轻量与交付 | 性能重点 | 稳定性与恢复 | 维护成本与适用条件 |
| --- | --- | --- | --- | --- |
| **A　Go + Wails v3 + TS** | 复用系统 WebView2，另计浏览器、渲染和 GPU 等进程。检测运行时缺失。 | 复用 V5 排版。主要验证启动、快照序列化、列表更新和隐藏后唤醒。 | 可分别拦截窗口关闭与应用退出。要实测浏览器故障后重建、重新绑定和 R3 补同步。 | Go 与 TS 两端，靠生成绑定及契约测试维持一致。作为 V5 迁移成本对照。 |
| **B　C# + WPF** | 不加载 WebView2。分别算已装 .NET Desktop Runtime、补装和自包含三种成本。 | 测 CLR 冷启动、模板、布局、滚动回收和 UI 线程阻塞。同进程强类型消息减少一次跨语言转换。 | 可显式控制进程退出。UI 与 SDK 共用宿主，进程级故障仍依赖独立守护。 | 一套语言与类型系统，用 XAML 重做四页、列表、焦点和无障碍。适合长期聚焦 Windows 和降低常驻成本。 |
| **C　Rust + Tauri 2 + TS** | Windows 同样依赖 WebView2，不能只比主程序大小。 | Channel 适合有序推送。需量化高频数据合并后实际剩余流量。 | 权限可细分。需验证命令授权、退出路径及窗口丢失后的重放。 | 独立 Rust SDK 可免第三种语言。多窗口权限或持续流式负载成为明确需求时上调。 |
| **D　C++ + Win32** | 可脱离 WebView2 和托管运行时，仍统计本机库与守护。 | 原生按需取行可控制分配。测自绘、缩放、大列表和读屏开销。 | 进程、消息循环及句柄控制直接，生命周期、内存安全与无障碍主要由项目负责。 | 重写四页和控件行为。只有 Qt 等候选均无法达到明确的资源要求时再投入。 |
| **E　C++ + Qt Widgets** | 无浏览器运行时。分列 Qt DLL、平台插件和编译器运行库。 | 树形模型表达分组，按需绘制行。测批量更新、首屏布局和重绘范围。 | 可拦截普通关闭。必须隔离对象析构与内核停机，防止旧队列消息污染新窗口。 | C++ 统一协议和业务。V5 控件需重建，行内操作与读屏能否低成本共存是首要验证点。 |
| **F　C++ + Qt Quick** | 同样无浏览器运行时，增加 QML 模块、样式和场景图。 | 按需实例化委托，测回收、缩放、GPU、首帧与隐藏后的活动。 | 与 E 共用 SDK 和进程控制。复用行时需验证状态、焦点和旧回调。 | 可用独立按钮还原定制界面，增加 QML 与 C++ 数据边界。作为 E 的针对性备选。 |

### E、F　用一行节点区分两种 Qt 方案

**先验证 E。** 首页是两层结构。订阅行需要展开、更新和详情，节点行需要选线、测速和详情。建议 M07 采用 [QTreeView](https://doc.qt.io/qt-6/qtreeview.html) 和只读树模型，隐藏表头，三列分别承载名称与副行、测速或更新、详情。把 Tab 和反向 Tab 的[单元格导航](https://doc.qt.io/qt-6/qabstractitemview.html#tabKeyNavigation-prop)与方向键展开、折叠一起验证。焦点随浏览移动，勾选只跟随 `selectedNodeId`，实际出口只看 `activeNodeId`。按 Enter 或空格执行当前动作，点测速不能顺带换线。

- **布局。** M05 负责主窗口与导航，M06 保持连接区高度。M07 提供展示值和操作回调，M09 控制 38 逻辑像素行内排版，M10 单独定义控件反馈。按[页面规范](../architecture/desktop-ui-composition.md)保留协议、更新时间及 13 像素组间距。若间距导致各项高度不同，不能开启 [uniformRowHeights](https://doc.qt.io/qt-6/qtreeview.html#uniformRowHeights-prop)。以统一尺寸与色彩参数驱动局部样式，避免依赖全局样式覆盖。
- **长列表。** 用 [QStyledItemDelegate](https://doc.qt.io/qt-6/qstyleditemdelegate.html) 按需绘制可见内容，按稳定 ID 找到变化行。Qt 将 [setIndexWidget](https://doc.qt.io/qt-6/qabstractitemview.html#setIndexWidget) 定位为静态内容工具。避免给每个节点常驻一排子控件，也不要为一条延迟更新重建整棵树。独立表单和确认框仍用真实控件，M08 用异步 [QDialog::open](https://doc.qt.io/qt-6/qdialog.html) 避免嵌套事件循环。
- **淘汰条件。** 把三个动作画出来还不足以让读屏区分它们。核对[可访问名称、角色与动作](https://doc.qt.io/qt-6/accessible.html)，用 Windows 讲述人实际完成选择、测速、查看详情和返回。若为通过这一步需要维护两套焦点与命中逻辑，改测 F。

**F 的同题对照。** 仅替换 UI，把展示模型投影为组头与展开的节点，使用 [ListView](https://doc.qt.io/qt-6/qml-qtquick-listview.html#reusing-items) 和独立按钮。采用 [Basic 或 Fusion](https://doc.qt.io/qt-6/qtquickcontrols-customize.html) 做深色样式起点。显式比较 `reuseItems` 开关，回收时停止动画与计时，复用后不能保留旧勾选和延迟。QML 只消费展示值与动作，不接触应用端口。首版不混用两套 UI。

### 本机 Qt 依赖有多大

本机为 `D:\Qt6\6.10.2\mingw_64`，配套 `mingw1310_64`。只读检查本机 DLL 导入表，从 `qwindows.dll` 和下列模块出发，递归统计同一 Qt 套件 bin 内匹配的非系统 DLL，按文件名去重。包括 MinGW 的三份运行库，单位为 MiB。没有构建客户端。

| 入口模块，均含 Windows 平台插件 | 文件数 | 未压缩总字节 | 折合 MiB |
| --- | ---: | ---: | ---: |
| Widgets | 7 | 33,312,120 | 31.77 |
| Widgets + Network | 8 | 35,355,344 | 33.72 |
| Qml + Quick + QuickControls2，递归包含 Network | 15 | 45,998,136 | 43.87 |

同含 Network 时，两组文件差约 10.15 MiB。这里没有计入主程序、内核、守护、SQLite、额外图像与 TLS 插件、动态加载的 QML 模块和样式。不能把差值当成最终安装差或内存节省。正式发行应基于实际程序用 [windeployqt](https://doc.qt.io/qt-6/windows-deployment.html) 核对部署目录，Quick 另扫 QML 导入。再用干净镜像检查缺失依赖。

**版本与授权。** 本机组合符合 [Qt 6.10 的 Windows 工具链表](https://doc.qt.io/qt-6.10/windows.html)，但 [6.10 标准商业支持已结束](https://doc.qt.io/qt-6/qt-releases.html)。正式候选建议以 [Qt 6.12 LTS](https://www.qt.io/blog/qt-6.12-released) 的可用补丁版为基线，评审样本为 [6.12.1](https://www.qt.io/blog/qt-6.12.1-released)。CMake 固定同一套编译器、库和部署工具，Windows x64 优先验证 [MinGW-w64 15.1 或匹配的 MSVC 套件](https://doc.qt.io/qt-6.12/windows.html)。不可直接混用现有 13.1 库。LTS 补丁获取和支持周期按实际授权核对。优先评估动态链接，逐模块核查 [Qt 许可](https://doc.qt.io/qt-6/licensing.html)、分发材料与替换条件，另审 mihomo 的发布义务。

### A　为什么重新评估 Wails

- **旧建议有具体风险。** [v2.17.4 的 Windows 实现第 493–519 行](https://raw.githubusercontent.com/wailsapp/wails/v2.17.4/v2/internal/frontend/desktop/windows/frontend.go)在浏览器进程退出分支显示错误后直接调用 `os.Exit(-1)`。同进程 SDK 随之退出，不能依靠 [OnBeforeClose](https://v2.wails.io/docs/reference/options/#onbeforeclose) 完成正常归还。渲染进程退出走另一分支。该结论限于核查的版本与路径。
- **v3 单独评估。** 以 [v3.2.0 发布版](https://github.com/wailsapp/wails/releases/tag/v3.2.0)作为评审样本。[变更记录](https://v3.wails.io/changelog/)在 beta.26、beta.28 记载 WebView2 故障恢复与资源清理改进。窗口 [WindowClosing](https://v3.wails.io/features/windows/options/) 可拦截，应用 [ShouldQuit](https://v3.wails.io/concepts/lifecycle/) 返回 false 可阻止普通退出。v2 的 OnBeforeClose 返回 true 才阻止退出。版本迁移照搬布尔值可能直接放行。
- **剩下的风险决定是否保留 A。** [WebView2 的故障类型](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/process-related-events)决定恢复方式。分别验证前端刷新、渲染器退出、浏览器退出、恢复反复失败和宿主被终止。前三者在宿主存活时须能恢复原实例并核对在途结果。持续白屏时仍要能请求安全关闭、看到归还失败并重试。不能只依赖已经失效的网页按钮。若必须长期维护框架分支才能做到，优先考虑无需 WebView2 的 E 或 B。

### B、C、D　各自能解决什么

**B** 可用独立契约类库、只读视图模型和 [WPF 数据绑定](https://learn.microsoft.com/en-us/dotnet/desktop/wpf/data/)。M12 仍独占协议引用，禁止把 SDK 可变对象直接绑定到控件。选 [OnExplicitShutdown](https://learn.microsoft.com/en-us/dotnet/api/system.windows.application.shutdownmode?view=windowsdesktop-10.0)，把主动 Shutdown 推迟到回收确认后。[Closing](https://learn.microsoft.com/en-us/dotnet/api/system.windows.window.closing?view=windowsdesktop-10.0) 对主动 Shutdown 的取消无效，注销和关机也不能只靠它。部署按 [.NET 10 LTS 支持周期](https://dotnet.microsoft.com/en-us/platform/support/policy/dotnet-core)和[发布模式](https://learn.microsoft.com/en-us/dotnet/core/deploying/)计算，不能预支 [WPF 裁剪收益](https://learn.microsoft.com/en-us/dotnet/core/deploying/trimming/incompatibilities)。

**C** 的 [Channel](https://v2.tauri.app/develop/calling-frontend/)有序发送解决传输顺序，跨窗口恢复仍由 M27 负责。[自定义命令默认授权范围](https://v2.tauri.app/security/capabilities/)需显式收窄。Windows 开发还要维护 [C++ Build Tools 与 WebView2](https://v2.tauri.app/start/prerequisites/)。若 A 的瓶颈来自 WebView2，切到 C 仍会遇到它。若瓶颈来自宿主绑定、权限或消息积压，才值得对照 C。

**D** 的[虚拟 ListView 不支持内置分组](https://learn.microsoft.com/en-us/windows/win32/controls/lvm-enablegroupview)。M07 要扁平化订阅头与节点，另做展开、命中区域、三个行内动作、读屏及[高 DPI](https://learn.microsoft.com/en-us/windows/win32/hidpi/high-dpi-desktop-application-development-on-windows)验证。要把这些长期维护项算入收益。

**暂不并行投入的路线。** 若保留网页且唯一障碍是框架缺少恢复控制，可直接用 [WPF 托管 WebView2](https://learn.microsoft.com/en-us/microsoft-edge/webview2/get-started/wpf)，代价是自管消息桥、来源验证与 [UI 线程调度](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/threading-model)。[WinUI 3](https://learn.microsoft.com/en-us/windows/apps/develop/performance/optimize-gridview-and-listview)也可做虚拟化列表，仍需重做页面并管理 [Windows App SDK 部署](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/deploy-overview)。[Electron](https://www.electronjs.org/docs/latest/tutorial/process-model)可控制随包浏览器版本，需承担 Chromium 与 Node 的分发及更新。当前四页没有足以抵消这几项成本的专属需求。

## 03　沿分层架构选择各项技术

**建议的进程布局**采用一个用户态宿主进程，内含独立的 SDK 库和桌面装配入口。仅网页方案另计 WebView2 或浏览器进程组。用户开启代理时才需要常驻内核，系统接管期间增加一个无窗口恢复守护。SDK 可脱离 UI 运行测试，主进程仍是共同故障边界。

**Qt 的依赖边界。** CMake 按现有目录组织目标，公开协议、领域与应用核心优先使用标准 C++20。公开 DTO 不传 `QObject*`、`QModelIndex` 或窗口句柄，领域不启动事件循环。Qt Core、Network 的具体依赖留在需要它们的适配器与装配边界，Qt Gui、Widgets 或 Quick 留在 UI 与桌面装配目标。给 UI 替身、无窗口 SDK 和完整宿主分别验证链接依赖。M25 注入受限接口，M12 是 UI 中唯一的公开协议消费者。同进程不强制 JSON 序列化，仍保留版本、取消、幂等、结果关联和重同步。

| 选择点 | 优先方案和责任人 | 备选与改选条件 |
| --- | --- | --- |
| 宿主与 SDK | M25 装配同进程库。E、F 共用 C++ SDK。A 的 Go 按 [Wails 工具链要求](https://v3.wails.io/getting-started/installation/)及 [Go 支持周期](https://go.dev/doc/devel/release)选受支持补丁版，建议先验证 1.27 系列。CLI 与运行库配套锁定。 | 独立用户态 SDK 进程可以隔离宿主故障，但需另做本地身份校验、IPC 版本、断线重连和进程监管。仅在明确要求宿主崩溃后连接仍持续，或宿主可靠性验证失败时重评。首版无常驻系统服务。 |
| UI 四层 | M11 管视图意图，M12 投影。M01–M04 编排，M05–M08、M34 容纳区域和字段，M09–M10 只处理控件。E 用 Widgets 和视图委托，F 用 Quick 和 QML。A 用严格 TS、DOM、CSS 变量、SVG 与 Vite 构建，包内加载。 | 若多个页面重复处理焦点、局部更新和退订，先用一个容器评估 Vue 3 单文件组件能否减少手工维护。避免再建一份全局业务状态。 |
| 协议和绑定 | M13、M30、M14 分别定义命令、查询、状态与事件。M25 仅注册专用窄接口，M12 仅依赖公开类型和受限传输。A 用[生成绑定和类型化事件](https://v3.wails.io/guides/events-reference/)减少手抄，保留运行时校验。 | E、F 共享只读 C++ 契约，B 共享不可变契约程序集。若以后有外部 SDK 消费者，再比较独立模式定义与生成器。当前无需本地 HTTP 服务或 gRPC 来满足分层。 |
| 应用与领域 | M26 验证分派，M27 串行发布。M15 持有运行提交资格，M16 办理目录变更，M17 计量，M28 管偏好，M29 管历史。M18、M19 只做纯判定。 | E、F 让 M15 串行处理意图，耗时工作交给有界后台任务。A 可用 Go 队列，B 用受控后台任务。不能用一个全局大锁跨网络等待，也不能为每条消息创建无界任务。 |
| 内核和网络 | M20 按[既有契约](../architecture/mihomo-integration.md)校验外部 exe，标准输入传配置，受鉴权的回环控制端与数据端分离。M31 只观察网络，M32 只读受限来源，M33 按能力做端点测量。 | 直接链接内核会引入同进程生命周期耦合。首版沿用当前用户系统代理范围。手动 HTTP 测量走已就绪的 M20，不能用 TCP 可达性冒充整条链路通畅。 |
| 业务存储 | M22 用 SQLite、单写队列、短事务和版本化迁移。目录与运行计划同事务，偏好独立版本，历史限量。 | 单文件 JSON 易读，但需自行处理多版本条件提交、结果查证和历史索引。先用回滚日志建立基线。测出读写竞争再评估 [WAL](https://sqlite.org/wal.html)，同时测长读、检查点和备份。 |
| 凭据与恢复 | 敏感字段在持久化前使用[当前用户 DPAPI](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)保护，目录限当前用户。M21 拥有独立受保护恢复记录，不依赖 M22 打开或迁移成功。 | 普通设置、业务历史、诊断和恢复记录分开清理。DPAPI 无法隔离同一凭据下的其他进程。跨设备迁移需要单独评审，不能把本机密文当便携备份。 |
| DFX | M23 分类，M24 只接收允许字段。E、F 将系统码和 Qt 错误映射为稳定分类，禁止直接转储原始异常。结构化日志使用有界缓冲、本地轮转。M29 的产品历史单独保存。 | 首版不引入常驻采集器。诊断积压可丢弃并计数。M27 的可靠结果、M21 的恢复证据不能经此通道传递。 |

**Qt 网络适配。** M20 的回环控制与 M32 的外部来源读取使用独立的 [QNetworkAccessManager](https://doc.qt.io/qt-6/qnetworkaccessmanager.html)，各在所属线程使用。控制请求显式[禁用系统代理](https://doc.qt.io/qt-6/qnetworkproxy.html)，采用[手动重定向策略](https://doc.qt.io/qt-6/qnetworkrequest.html)并拒绝跳转。外部导入不继承控制凭据。M21 保留 WinINet、恢复锁与独立记录，不能用应用内代理选项代表系统已归还。

**网页方案 A 为什么先用原生 DOM。** 四页能共用一批行、字段和对话框，业务状态由 SDK 发布，筛选与导航集中在 M11。先验证局部更新能否保持焦点和滚动。若组件间开始反复手工同步状态，优先重看视图模型和组件边界，再评估视图框架。

**V5 复用到哪一层。** 保留品牌、[布局参数](../architecture/desktop-ui-composition.md)、键盘路径和视觉样例。[views.js](../../views.js) 的 `renderRows` 逐组过滤并整体替换列表，`current===n` 依赖对象身份。重同步会重建对象，不能拿它恢复勾选。建议按稳定 ID 分组和局部更新，外部文本用安全文本节点。只有长列表实测不达标才引入窗口化。B 用数据绑定列表和[容器回收](https://learn.microsoft.com/en-us/dotnet/desktop/wpf/advanced/optimizing-performance-controls)，分别测量分组、模板切换和折叠后实际创建行数，不能把 UI 虚拟化当作数据分页。

**网页方案的绑定生成不改变依赖方向。** M25 可使用框架绑定，M12 通过 B04 使用协议侧的类型和注入的传输能力。含宿主依赖的生成胶水留在装配边界。UI 不导入 M25 或 SDK 实现。禁止把 SDK 服务直接暴露给网页。限制为受信包内页面，[核验来源、导航和消息](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/security)，只接受已声明的操作和文件令牌。正式绑定前应核对序号、版本与字节计数的[安全整数范围](https://developer.mozilla.org/en-US/docs/Web/JavaScript/Reference/Global_Objects/Number/MAX_SAFE_INTEGER)，用边界样例验证往返。若需更宽整数，先在协议评审中统一传输格式。

## 04　三条运行规则如何检验技术选择

### R1　窗口关闭时，谁能停内核

**正常路径。** M25 先拦截本次退出，异步请求关闭，保持界面可查询与重试。M21 经 [WinINet 默认连接选项](https://learn.microsoft.com/en-us/windows/win32/api/wininet/ns-wininet-internet_per_conn_option_listw)核验标志、代理、绕过、PAC 和自动检测。接管前先保护原值、计划值、租约、代次和阶段，确认守护就绪，持锁复读。归还按同一租约核查并[通知刷新](https://learn.microsoft.com/en-us/windows/win32/wininet/option-flags)。外改不覆盖，部分写入不猜测，`stillOwned` 和 `unknown` 均保留恢复能力。只有确认 `endpointReference=absent` 且记录结清或已交接，M15 才能签发一次性 `stopPermit`，M20 核验并消费，M25 等待本代回收确认再放行。未接管的预检走空租约分支。

**Qt 的退出顺序。** M25 禁用[最后一个窗口关闭即退出](https://doc.qt.io/qt-6/qguiapplication.html#quitOnLastWindowClosed-prop)。主窗口先[忽略普通关闭请求](https://doc.qt.io/qt-6/qcloseevent.html)，合并重复退出意图并异步请求归还。不能等到 [aboutToQuit](https://doc.qt.io/qt-6/qcoreapplication.html#aboutToQuit) 才启动恢复。M20 独立持有进程资源。若采用 [QProcess](https://doc.qt.io/qt-6/qprocess.html)，析构和 `close()` 都会终止子进程，禁止挂在窗口对象树下。写完配置只调用 `closeWriteChannel()` 并继续排空输出。Windows 的 `terminate()` 发送 WM_CLOSE，不能推定无窗口内核已退出。选型验证须覆盖创建时加入 Job、标准管道和句柄继承。如果 Qt 包装无法可靠满足，M20 内改用 Win32 管理自有进程，端口不变。

**其他容易绕过许可的默认行为。** Go 的 [CommandContext](https://pkg.go.dev/os/exec#CommandContext) 默认可在取消时杀子进程，长期运行的内核不能借用页面或一次命令的上下文。[Windows Job](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects) 启用 `KILL_ON_JOB_CLOSE` 后，关闭最后一个句柄会终止关联进程。正常路径必须把这个动作也纳入许可，禁止窗口析构、超时清理或句柄终结器提前触发。A 可用 [x/sys/windows](https://pkg.go.dev/golang.org/x/sys/windows#CreateJobObject)，B 用 [SafeHandle](https://learn.microsoft.com/en-us/dotnet/standard/native-interop/best-practices)并明确持有期，规则相同。

**异常路径。** 内核专属 Job 与恢复守护分开，守护不继承该 Job 句柄，不持有控制密钥。宿主意外终止时，最后一个句柄可能先关闭，造成恢复前的短暂中断。守护按原租约和共用恢复锁核查，不能充当第二个 M15。双进程均退出则下次启动先查遗留租约。守护不可用时禁止接管。不能把自动回收当作“先归还再停机”的保证。若要保证宿主崩溃时入口继续服务，需要重审进程所有权。

### R2　写入超时，怎样避免回滚掉用户的新选择

- M15 可并发准备，只允许一次外部写入。保留资格直至写入、回读、条件提交与发布收敛。内核 I/O 放在 SQLite 事务之外。等待期间仍可记录优先关闭，必要时先按 R1 归还。
- M16 经 M22 在同一事务比较 `catalogRevision` 和 `runtimeRevision`，保存计划、引用、新版本及 `changeId` 结论。**一次查不到记录不能证明未提交。** [COMMIT 遇忙时事务可能仍然有效](https://www.sqlite.org/lang_transaction.html)，[已有读事务还可能看到旧快照](https://www.sqlite.org/isolation.html)。先排除迟到写，再用新读事务核查。
- 已提交按新事实恢复。明确未提交且仍有资格、代次未变、无优先断开才可补偿。未明时阻止普通写入，核查超预算只终结原请求一次。之后查实用 `RuntimeStateReconciled` 发布，不重放原操作。
- A 先评估 [modernc.org/sqlite](https://pkg.go.dev/modernc.org/sqlite)，支持 Windows amd64，免 CGO，需配套锁定 libc。若包体或批量写入明显不合要求，对照 [go-sqlite3](https://github.com/mattn/go-sqlite3) 的 CGO 与编译器成本。B 的 [Microsoft.Data.Sqlite 异步接口仍同步执行](https://learn.microsoft.com/en-us/dotnet/standard/data/sqlite/async)，也应隔离 UI 线程。三者均需验证取消后底层事务是否已经结束。
- E、F 优先在 M22 用 C++ RAII 封装 SQLite C API，单写线程管理连接与语句。用[扩展错误码](https://www.sqlite.org/c3ref/errcode.html)和[事务状态](https://www.sqlite.org/c3ref/get_autocommit.html)辅助核查，不能由事务结束推出提交成功。备选 Qt SQL 的 QSQLITE 驱动，连接须在[所属线程](https://doc.qt.io/qt-6/threads-modules.html)使用。两者都不让数据库等待阻塞关闭意图。

### R3　重建窗口，怎样避免再次换线

M12 直接 `GetDesktopSnapshot`，以 `sdkInstanceId` 和快照末序号订阅。可靠消息补发或要求重同步，旧订阅释放后不能推进游标。`accepted` 仅表明受理。漏掉第 40 条失败终态后收到 41，先做一次补同步，必要时用 `GetRequestResult` 查原请求。若 40 是最后一条，靠在途请求的有界复查发现，不能无限等待下一条消息。实例已换则明确旧结果不可确认，绝不自动重发 `SelectNode`。

M27 负责一致发布、已用 ID 和有界结果明细。可靠队列溢出需显式重同步。速率和进度单独合并，最终测速结果可靠。停发无人订阅的高频流，保留必要的归还、暂停和请求跟踪。Wails 事件、Tauri Channel、WPF 进程内回调都只承担传输。

**Qt 的迟到回调。** [断开信号后已入队的通知仍可能抵达](https://doc.qt.io/qt-6/qobject.html#disconnect)。跨线程只交付不可变值，M12 校验订阅代次、实例与序号，M11 按稳定 ID 恢复筛选、滚动和焦点。连接到视图的 [QAbstractItemModel](https://doc.qt.io/qt-6/qabstractitemmodel.html#thread-safety) 只在 GUI 线程更新。覆盖窗口销毁后重建、原订阅迟到和新实例序号碰巧相同三个条件。

## 05　怎样验证轻量、性能、稳定性和维护成本

以下为建议实验，未执行。按[逐项开发顺序](../product/delivery-sequence.md)推进。D01 先用固定协议替身验证 E 的首页、分组列表和一个弹窗。若行内交互不达标，用同一份模型数据对照 F。A 是迁移成本对照，只有实际构建同条件宿主才参与性能排名。若 Qt 的维护与部署成本不合适，再对照 B。只推进一条正式路线。这个对照实验不计作 D01 验收。故障优先用受控替身，实际系统写入只在隔离 Windows 用户环境验证。

| 阶段 | 同条件负载 | 观察值与淘汰条件 |
| --- | --- | --- |
| 安装与启动 · D01 | 相同 Windows x64 镜像、硬件、电源模式、DPI、发行构建。空白环境和已装运行时环境分开。冷启动与热启动各建议 30 次，交替次序。 | 分列安装包、首次额外下载、安装后磁盘和运行时共享部分。记录进程启动至首屏可操作、至快照可用的中位数及 P95，列失败数。空白窗口不能算可用。 |
| 空闲 · D01、D06 | 未连接前台、最小化、连接后无流量、最后一个观察者退订，各稳定观察 30 分钟。 | 主程序、适用时的 [WebView2 关联进程组](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/process-model)、守护、内核分列，再算整套私有提交和私有工作集。共享页不重复相加。看 CPU 时间、唤醒、I/O、GPU 活动、句柄与日志增长。非必要轮询不停止须整改。 |
| 列表 · D01、D09 | 生产首开 0 节点。替身用 V5 样例、500 和 5,000 节点，多组、长名、折叠、搜索、连续测速。后两组仅为压力样本。 | 记录输入至绘制 P95、帧间隔、丢帧、快照大小、实际创建行数和内存峰值。996 × 662 首行 y=262、行高 38、完整 10 条。660 × 480 不挤出操作。跨 DPI 检查焦点、读屏、返回锚点和截断。 |
| 连接与切换 · D02–D07 | 同版内核、相同受控上游和目标。分别测无接管预检、回环转发、接管和换线。 | 分段记录受理、内核回读、持久提交、界面确认、首个新请求成功和断开归还。吞吐和 CPU 与同参数独立内核对照，保留超时、取消和失败样本。不得出现假在线或误报关闭。 |
| 故障与耐久 · D05–D11 | 建议 50 轮开关、切线、窗口重建和退订，加 8 小时空闲。按写前、写后、回读、提交和发布位置注入失败。 | 查残留进程、句柄、订阅、任务和私有内存趋势。覆盖外部仍引用、守护先退、双方同时恢复、磁盘满、提交迟到、最后一条终态丢失。任何覆盖外部设置、无许可主动停核或重复写均阻止进入下一阶段。 |
| 维护演练 · D01 后 | 同一份协议新增一个可选输出字段，再模拟一次仅改 M07 行间距和一次更换 M22 驱动。 | 统计手改文件、重复字段、跨层改动、原生补丁、生成漂移和干净构建耗时。样式变化不得改 SDK，驱动变化不得改页面。评估每次依赖更新要重跑哪些证据。 |

**如何读结果。** 报告每轮版本、样本数、冷暖定义、设备和失败原因。先对同一候选重复测量，确定机器波动。若差异处于波动内，按迁移与长期维护成本选择。若排序会随样本或设备变化，保留结论范围。E、F 可复用同一 C++ SDK 比较 UI。跨到 A 或 B 则同时改变语言和渲染器，整体差异只能归于整套方案。再分开测无窗口 SDK、固定快照 UI 与完整宿主，定位耗时后才决定更换哪一层。

## 06　测试、发行与最终决策

- **测试架构不随工具变化。** [测试矩阵](../architecture/module-test-matrix.md)已有 143 条单测、41 条层内、52 条层间及 18 条端到端与专项设计。A 建议用 Go testing、Vitest 和 [Playwright 驱动的浏览器模式](https://vitest.dev/guide/browser/)。B 可用 [MSTest](https://learn.microsoft.com/en-us/dotnet/core/testing/unit-testing-mstest-intro)，控件测试单独安排 STA 线程和消息循环。均按 `tests/<层>/<模块>/` 镜像，Go 以导入公开边界的外部测试包验证。构建时按 B01–B14 检查导入图，包括生成文件。实窗用 Windows UI Automation 与受控故障注入，网页回归不能替代整窗证据。
- **Qt 路线。** CTest 统一收集镜像用例。纯 C++ 领域测试不依赖窗口，有事件循环的 SDK 测试用 [QTEST_GUILESS_MAIN](https://doc.qt.io/qt-6/qtest.html#QTEST_GUILESS_MAIN)。用 [QAbstractItemModelTester](https://doc.qt.io/qt-6/qabstractitemmodeltester.html) 核查模型在折叠、移除和变更后的索引一致性，[QSignalSpy](https://doc.qt.io/qt-6/qsignalspy.html) 检查重复或迟到通知。结合真实键盘和讲述人验证三个动作。信号次数不能代替终态与实际出口证据。
- **优先核对交叉风险。** R1 对应 B07、B12、B13 与 E2E-08–10，R2 对应 I6、B07 与 E2E-11、12、17，R3 联合 B04、B05 与 E2E-13–15。E2E-16 验界面，E2E-18 验真实内核选择链。见[端到端设计](../../tests/e2e/desktop-connection-recovery.md)。增加的性能和维护演练只属选型建议，未改用例或验收状态。
- **交付成本要含运行时更新。** A 推荐 [WebView2 Evergreen](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution)，安装时预检，缺失时提供补装或离线方案。Fixed Version 会增加超过 250 MB 的运行时二进制并转移更新责任。B 若自包含需随应用发布运行时修复。各路线均建议做签名、版本锁、干净环境安装与升级回退验证。先归还系统代理，再升级或卸载。当前用户数据、恢复记录和内核临时目录分开。发行前复核内核摘要、许可证、对应源码与补丁来源，保留兼容数据快照及上一版完整包。

| 后续取得的证据 | 决策 |
| --- | --- |
| E 通过独立操作、读屏、退出恢复与长期资源验证，部署和升级成本可接受 | 采用 C++ + Qt Widgets。保持单一 UI 技术栈，复用 SDK 和 V5 视觉基线。 |
| E 的主要成本在自绘交互，F 在相同 SDK 上通过可访问性和资源验证 | 改选 C++ + Qt Quick，保留 C++ 契约和应用层。 |
| Qt 两条路线的维护成本过高，A 的资源和故障恢复达标 | 优先 A，复用 V5 的界面资产。 |
| 需要 Windows 原生桌面交互，Qt 的工具链或维护成本不可接受，且不采用 WebView2 | 对照 B，重新验证视觉、可访问性、代理归还和 .NET 部署成本。 |
| A 的主要问题只在消息桥或权限边界，WebView2 的资源占用合格 | 优先隔离瓶颈，再对照 C 或直接托管 WebView2。 |
| 同进程方案无法在宿主崩溃场景满足明确的连续服务要求 | 重审 SDK 进程归属和恢复责任。单纯更换控件或语言无法消除共同故障边界。 |

**当时的评审范围。** 比较阶段没有改变架构、协议、工程目录和测试设计。待验证项包括目标设备预算、Qt 行内动作与读屏、内核句柄寿命、候选版本的部署清单和同机性能。
