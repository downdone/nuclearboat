# 桌面架构框架的构建与验证

**实核测试包 · Windows x64**　先按下文配置正式 Qt 与 MinGW 构建树。在该套件的 PowerShell 7 环境执行以下命令，每次更换包名。保留旧预览及数据目录。测试要求 Python 3、pywin32、Pillow、OpenSSL 和空闲的回环 7890 端口。

```powershell
cmake --build out/build/windows-x64 --target nuclearboat nuclearboat-live-launcher nuclearboat-proxy-guard -j 5
./tools/export-portable-preview.ps1 -PackageName nuclearboat-live-test -Live
python tools/test-live-portable.py nuclearboat-live-test
```

根目录 nuclearboat.exe 启动 runtime/nuclearboat-desktop.exe，Data 在根目录旁随首次运行创建。整包复验只向独立副本的空库添加回环测试节点，从同包内核转发四次，再关闭并核对临时统计库。原压缩包不含测试节点。另用 `ctest --test-dir out/build/windows-x64 -R local_proxy --output-on-failure` 验证 HTTPS 订阅、更新、实际出口、双语窗口和流量。测试的临时证书只进入测试进程。虚拟机及系统代理接管另验。

**便携预览复验**　手工构建目标 `nuclearboat-portable-launcher`、`nuclearboat-preview`、`nuclearboat-proxy-guard`、`nuclearboat_desktop_portable_preview_tests`。在仓库根使用 PowerShell 7 执行 `./tools/build-portable-preview.ps1 -PackageName nuclearboat-local-preview`，每次使用新目录名。临时指定 `NUCLEARBOAT_PREVIEW_ROOT` 为 `out/nuclearboat-local-preview` 的绝对路径，按顺序在 Windows 平台执行便携测试的 `portableStartup` 和 `portableMaintenance`。测试会复制独立目录，所有故障只注入该副本。`./tools/test-portable-startup.ps1 -PackageName nuclearboat-local-preview -Report local-preview` 另验常规打开、正常关闭和重开。窗口验收时只处理该次启动的副本。预览不注册服务，不能据此签收净机接管。

**Windows x64 便携预览**　先按下文准备正式套件和桌面构建树，再在该套件命令行执行以下步骤。版本化目录必须新建，不允许直接覆盖。未缓存源码时打包命令只读导出本地锁定提交。包中 SQLite 和偏好数据只在首次交互启动后生成。

```powershell
cmake --build out/build/windows-x64 --target nuclearboat-portable-launcher nuclearboat-preview nuclearboat-proxy-guard nuclearboat_desktop_portable_preview_tests -j 5
./tools/export-portable-preview.ps1 -PackageName nuclearboat-local-review
$env:NUCLEARBOAT_PREVIEW_ROOT = (Resolve-Path out/nuclearboat-local-review-verify/nuclearboat-local-review).Path
$env:QT_QPA_PLATFORM = 'windows'
$test = './out/build/windows-x64/bin/nuclearboat_desktop_portable_preview_tests.exe'
foreach ($case in 'portableStartup','portableMaintenance','portablePerformance','portableRelease') {
    & $test $case -o "out/$case-windows.xml,xml"
    if ($LASTEXITCODE) {throw "Failed $case"}
}
./tools/test-portable-startup.ps1 -PackageName nuclearboat-local-review -Report local-review -FromArchive
```

验收进程把包复制到独立路径，剔除开发环境，校验插件缺失、等长修改和内核不匹配，再从完整副本生成两种语言的整窗。解压后运行根目录的 `nuclearboat.exe`。同级 Data 供交互预览独立使用。清单约束本地文件的一致性，发行签名和虚拟机故障演练独立验收。

**受控截图核验**　在仓库根目录用 PowerShell 7 执行 `./tools/export-controlled-acceptance.ps1`。从 D06.1 起仅纳入验收记录已签收的项目。每项必须有 `out/D编号-windows.xml`、成对的英文与中文 PNG 和逐文件匹配的 SHA-256。报告缺失或不一致时保留旧索引，成功后打开 `out/controlled-acceptance.html`。该索引不授予正式宿主运行权限。本里程碑齐备后用 `node tools/check-controlled-milestone.mjs` 生成 `out/controlled-milestone.md`，按编号核对前置、报告、截图与压缩包摘要。[跨步骤核对](../product/controlled-release-joint-checks.md)列出各组合的证据边界。复跑前保留原图与 XML，测试使用固定图片路径。

**受控连接验收**　nuclearboat_desktop_connection_cycle_tests 在临时目录注入运行端口，正式宿主不启用受控替身。运行 Qt Test 的 connectionCycle 数据行并将 QT_QPA_PLATFORM 设为 windows，可在测试结果目录的 desktop-visual/native-connection-cycle 下复核原生图片。使用 -o 记录 XML 及哈希。

**2026-12-26 · 联验**　桌面常规套件 110 个，无窗口常规套件 44 个。桌面快速打开用例运行 nuclearboat_desktop_tcp_fast_open_tests。无窗口 native-endpoint 另含控制与导入并发、HTTP 与 TCP 交叉取消。回环联验和虚拟机系统接管分开记录。

D19.7　桌面 smoke 的 tcpFastOpenPersists 使用临时库验证五种协议。非 VLESS 请求快速打开首次成功保存时升级到 v10，旧版回退使用升级前副本。managed_forwarding 的 explicitHttp 与 trojanTls 同验内核回读及收发。

D19.6　桌面 smoke 的 certificateNamePersists 覆盖双语和重开。原生 managed_forwarding 的 trojanTls 同时测试 VLESS 与 Trojan，使用临时 CA 和回环目标，仅测试进程隔离系统根。v9 仅在首次成功写入显式证书名时升级，回退旧版请使用升级前副本。

**D19.3**　首次保存手动 Trojan 时升级到 v8。旧版本须用旧库副本。CTest 在执行 managed_forwarding_tests 前用本机 Go 标准库离线编译独立 TLS 对端，仅写入构建树 tests/loopback-peer，私钥仅在该测试进程内存中生成。普通桌面、无窗口构建和发行目录不需要此对端。

**D19.2**　首次成功保存手动 Shadowsocks 时把本地库升级到 v7，旧程序回退须还原事先留存的旧库副本。日志与导出不写认证字段，备注作为公共名称参与导出，请勿填写密码。Windows CNG 只在受控 Shadowsocks 对端测试中处理回环样本，客户端协议由锁定内核提供。

**D10.3**　首次成功保存订阅会在一个事务内升级本地目录至 v6。启动前保留完整旧库副本，旧客户端回退时使用该副本。订阅地址等参数用当前用户 DPAPI 独立保护。测试仅用临时库和模拟 HTTPS 字节来源。

**D10.4、D24.1–2**　`nuclearboat_desktop_file_selection_tests` 在临时库用固定选择结果串联文件授权、清单导入和模拟条目确认。`scopedFileDelivery` 只核对两种文件授权，`demoListThroughDesktop` 验证三个入口、校验、同名策略及确认隔离。手工复验可在空目录、添加页或数据页选择[示例清单](../../tests/support/demo-node-list.json)，空白演示组中首次预览应为新增 2、跳过 1。未确认前取消可保留原清单。重启即清空演示组，真实节点不参与。

**D19.1**　启动当前版前保留旧库副本，v4 已显式存储节点协议。旧版须使用升级前副本。U22 仅在临时目录验证迁移。真实回环 SOCKS5 套件归入 native-core，受控上游只接受本次指定的回环地址。

**桌面语言 · D17.1**　新建偏好默认使用英文。中文界面进入「设置 → 语言」选择 English。切回时用 Settings → Language → Simplified Chinese。跟随系统按系统语言决定，中文环境使用简体中文，其他环境使用英文。启动前的独占检查若被阻止，提示按 Windows 显示语言给出。无窗口测试不调用平台语言 API。运行 `nuclearboat_desktop_smoke_tests.exe languageSwitchPersistsAcrossDesktopRestarts` 在同一临时库检查三次创建窗口及截图。

**D18.1、D18.2、D08.1 本机端点**　标准测试新增 `native-endpoint`。限制回环的环境可对本次构建指定 `-SkipEndpointTests`，必须在允许本机临时 TCP 连接和回环 ICMP 回显的环境用同一工具链执行 `ctest --test-dir out/build/windows-x64-sdk -L native-endpoint --output-on-failure --no-tests=error` 补验。该组包含 U20 的本机控制响应分类，不启动内核，不连接外部地址。HTTP 经受管内核的 HEAD 实流另在 native-core 转发套件验证。

**桌面补充验收**　D19.4 已覆盖本地 HTTP 与 VLESS 的可编辑详情、当前用户凭据和锁定核心的受控回环收发。桌面标准报告与 Windows 实窗报告共同导出 212 张图，包含编辑、紧凑编辑及保存后的节点列表。D15 的状态切换另有焦点、定位及排序断言。D08.0 测量批次仅需可控端口，常规套件无外部目标。

2026-12-25 · Windows x64 · C++20、Qt Widgets、CMake、Ninja。适用于当前开发树。首开为空目录，已接入四页切换、添加节点子页、订阅弹窗和受控退出。[离线目录](../architecture/module-design.md)可保存 HTTP 节点。可选用户名和密码由当前用户 DPAPI 保护。首次打开会把旧库从版本 1 迁移到 2，回退旧客户端需先备份原库。**当前不能代理流量**。程序不启动 mihomo、不修改系统代理。测试仅打开私有临时数据库。

## 01　构建和查看

在仓库根目录使用 PowerShell 7。准备 CMake、CTest、Ninja 和一对匹配的 Qt 动态库与 MinGW-w64 工具链。M31 需要 Qt Network 和 `networkinformation/qnetworklistmanager.dll`，插件缺失时状态为未知。桌面还需要 Widgets、Svg 和 SVG 图像插件，测试需要 Qt Test。构建树位于 `out/build/`，与 V5 网页、外部内核和源文件分开。

D00.1 使用正式套件。若已有 `out/kits`，直接构建。新环境按[包锁](../../tools/windows-kit.lock.json)将三个官方包以对应键名保存到 `out/kit-cache`，执行 [展开脚本](../../tools/expand-windows-kit.ps1)。脚本仅创建新目录，参数 `-VerifyOnly` 只校验归档。两条构建命令均执行 CTest。

```powershell
$kit = @{
    QtRoot = 'out/kits/6.12.1/mingw_64'
    CompilerRoot = 'out/kits/mingw1510_64'
}
./tools/build-framework.ps1 @kit
./tools/build-framework.ps1 @kit -Headless
```

**D02、D04 的真实进程测试单独执行。** 普通脚本排除 `native-core`。使用 `./tools/build-framework.ps1 @kit -Headless -IncludeCoreInspection` 或在已配好套件 PATH 的环境中运行 `ctest --test-dir out/build/windows-x64-sdk -L "^native-core$" --output-on-failure`。直接运行全部 CTest 也会包含该项。需要能读取本机 TCP、UDP 的 IPv4 与 IPv6 归属表，以及版本锁指定的文件。读取被拒时测试失败，创建数应为零。D02.1 在临时目录启动版本检查、预检和禁用全部入口的短时进程。仅该套件最后一项限制测试程序自身的子进程额度。D02.2 另需访问本次测试的回环服务。测试用独立临时进程验证鉴权和停止，包含本地受控响应，禁用代理数据入口，系统设置无写入。D04.1 另验从临时库生成受管计划。D04.2 显式开放临时回环 HTTP 入口、受控上游和目标，只读对比 WinINet 默认连接。具体证据见[逐项验收](../product/acceptance.md)。

桌面构建后双击 `out/build/windows-x64/run-desktop.cmd`。本地启动器只为本次运行配置 DLL 和插件路径。尚未制作发行安装包。编译链接记录见构建树的 `kit.txt`，实际载入记录见 `kit-runtime.txt`。

| 预设 | 使用范围 | 配置约束 |
| --- | --- | --- |
| `windows-x64` | 正式套件 | 省略 `-CompatibilityKit`，传入 Qt 6.12.1 与 MinGW-w64 15.1 x64 的实际根目录。见[逐步验收](../product/acceptance.md)。 |
| `framework-compat` | 独立开发验证 | 显式传入 `-CompatibilityKit`，Qt 6.10.2 与 MinGW-w64 13.1 x64。只用于框架开发。 |
| 同一预设加 `-Headless` | 无窗口 SDK 验证 | 单独写入带 `-sdk` 后缀的构建树，不构建 Widgets、页面或桌面宿主。测试仍使用 Qt Core 和 Qt Test。 |

[构建脚本](../../tools/build-framework.ps1)在结束时恢复当前进程的路径设置。[预设](../../CMakePresets.json)仅引用环境变量。[套件检查](../../cmake/windows-kit.cmake)核实编译器、目标平台、Qt Core DLL 与请求目录，记录到构建树的 `kit.txt`。切换同版本安装目录时也要重新配置干净构建树。构建需 SQLite C 声明，兼容套件取自编译器目录下的 `opt/include/sqlite3.h`。Windows 运行库仅从 `System32` 加载，版本与范围见[存储设计](../architecture/catalog-module-design.md)。

启动后点击加号，选择 HTTP，填写主机、端口和可选备注。保存先预览，确认才写入。数据库为 `%LOCALAPPDATA%\nuclearboat\catalog.sqlite3`，桌面和独立核查共用排他打开的 `desktop.lock`，遗留文件本身不代表占用。若检测到 `proxy-lease.record` 或核查不可用，保存原件并停止启动，不打开业务库。`--check-recovery` 仅做当前用户的锁内核查，不能修复系统设置。自动化测试只对临时目录调用同一核查入口。主机、端口和备注保存在本地明文列。请勿在备注中录入密码或密钥。数据页的删除动作需确认，范围为全部本地节点。

## 02　哪些路径已能运行

| 路径 | 已实现的边界 | 尚未接入 |
| --- | --- | --- |
| M11 → M01–M04 → M05 等容器 | 四页、手动 HTTP 预览与确认、按稳定 ID 选线与收藏、筛选、定位、全量删除确认。 | 远程订阅尚未开放。按截图、键盘与可访问性接口验收，见[逐步记录](../product/acceptance.md)。 |
| M12 ↔ M13、M14、M30 ↔ M26、M27 | 实例校验、完整快照、可靠补发、缺口重同步、结果补查和订阅释放。停止与目录写入独立等待。受理、成功、执行失败和无法确认分开表达。 | 未开放连接、在线换线和已派发写入撤销。没有遥测、真实文件授权或订阅刷新。 |
| M26 → M15、M27 | 一条决策队列和独占目录的工作线程。去重先于容量判断，停止有独立位置。安全停止依赖注入的会话。退出核查失败以独立操作发布 `fault / unknown`，保留恢复查询。 | 桌面尚未接管网络。服务停止许可与归还已在独立装配测试。 |
| M15–M19、M28、M29 | 双版本条件提交、未知结果只读核查。隔离验证内置最小规则、候选回退、指标、偏好和历史。 | 在线重载、用户流量和自动重连尚未接入。 |
| M20–M22、M31–M33 | SQLite v2、DPAPI、平台网络观察、独立受管内核回环转发。守护提供 `--self-check`、`--check-recovery` 与绑定监视 `--watch`。 | 桌面未接入真实代理开关。测试仅比较 WinINet 原值，守护的写入行为只在替身验证。 |
| M23–M25 | 稳定错误码、有界诊断与异步轮转、本地目录锁和关闭轮次。退出只发起一次，再次关窗可请求停止核查。 | D05.3 可用 `nuclearboat_previous_lease_tests` 验证 11 种受控中断。真实账户下的归还、强制注销与重新登录待联验。 |

**运行次序。** [桌面入口](../../src/bootstrap/desktop-lifecycle/desktop-main.cpp)创建 Qt 投递上下文和无外部资源的会话。M25 绑定三项协议能力，M12 先取快照再订阅。窗口只在 GUI 线程渲染，关闭意图经 M25 转交 M26。宿主等到会话确认且关闭前的队列收尾后才释放窗口。解除订阅、SDK 工作者退出、释放会话和应用上下文依次进行。失败注入与重试通过测试端口触发，当前窗口没有实际接管入口。

**容量与交付。** 普通写、优先停止、读取各限 64 个排队任务，订阅占读取额度。回执通知另限 256 个位置，单个排队请求最多收集 256 份回执等待。限流后新请求不会占用持久登记位置。通知也满时，调用线程只在锁外交付拒绝或已有回执。界面始终先转投 GUI 队列。可靠历史保留 32 条，近期结果保留 16 条。请求登记总量有界，普通请求达 4096 条后另保留 128 个清理和 256 个停止位置。长时运行与容量耗尽后的正式策略仍需 D01.5 联验。

## 03　测试与变更

[CTest 清单](../../tests/CMakeLists.txt)按模块契约的 M 编号、层内编号 I、跨层编号 B 建立标签。`*.unit-tests.cpp`、`*.integration-tests.cpp` 是可执行测试，旁边的 Markdown 是目标用例。CMake 逐层核验直接依赖、缺失模块和不允许的相对引用。端口头单独复制到构建树，不导出整个应用目录。跨层 B07 分别验证仅端口链接和实际应用与适配器的组合。

按需在同一 PowerShell 会话中筛选测试。Qt 的离屏驱动与 Windows 字体目录已在 CTest 中设置。以下命令使用预设提供工具链环境，复用上面的 `$kit`。

```powershell
$env:NUCLEARBOAT_QT_ROOT = (Resolve-Path $kit.QtRoot).Path
$env:NUCLEARBOAT_MINGW_ROOT = (Resolve-Path $kit.CompilerRoot).Path
ctest --preset windows-x64 -L '^(M12|M26|M27|B04|B05|B10|B12)$'
ctest --preset windows-x64 -L '^(architecture|smoke|toolchain)$'
```

设置 `NUCLEARBOAT_CAPTURE_SHELL=1` 后运行冒烟测试，可在桌面构建树的 `tests/desktop-shell.png` 和 `tests/desktop-catalog.png` 检查空目录和重启后的两节点窗口。测试只截取自己创建的窗口。CTest 汇总保存在各自构建树的 `Testing/Temporary/LastTest.log`。Qt Test 每个目标的用例、诊断和耗时写入 `tests/results/<目标名>.xml`。只跑部分测试时，其他报告保留上次结果。`architecture` 读取实际 PE 导入表，检查守护、SDK 测试和桌面程序的直接依赖。动态插件仍需在发行目标机器验证。

[模块独立复核](../reviews/2026-12-25-module-review.md) · [初轮复核与回归记录](../reviews/2026-12-25-framework-review.md) · [开发顺序与验收](../product/delivery-sequence.md) · [模块与测试矩阵](../architecture/module-test-matrix.md) · [正式技术选型](../decisions/desktop-technology-selection.md)

## D01.1　独立窗口测量

正式桌面构建后在根目录运行 `./tools/measure-desktop-startup.ps1 -Samples 30 -IdleMs 15000`。测试进程只链接窗口绑定、公开协议、基础能力、Qt Test 和系统计数器，输入为固定的断开空目录。首个进程单列，不假定系统缓存为空。另起 30 个进程计算中位数和 P95。每次核对快照、绘制、点击后标题和正文、零写入以及关闭后的订阅释放。仅最后一份样本抓取四页并观测前台与最小化，按秒级区间记录进程 CPU、内存、句柄、读写与 GUI 事件循环唤醒数。私有工作集取驻留页中不可共享的部分，-1 表示系统查询失败。

每轮的 `out/measure-startup-*/summary.json` 记录样本程序摘要和条件，同目录保存各次 JSON、截图及最后一次测试报告。默认 offscreen 平台使用真实 Widgets 和离屏绘制，适合重复对比。交互时间取进程创建至首屏绘制后首次点击配置并收到标题变化，包含测试装配和导航成本。模拟最小化和短时空闲仅作基线。发行前另按 D28 使用实际桌面、受控系统环境与完整工作负载。

## D01.2　列表渲染基线

在正式桌面测试环境设置 `NUCLEARBOAT_LIST_REPORT` 为独立输出目录，依次用独立进程运行 `out/build/windows-x64/bin/nuclearboat_node_list_rendering_tests.exe updateVisibleCell:sample`，再将参数末段换成 `medium`、`large`。用 `-o <路径>,xml` 存各自报告，保留 `list-*.json` 及样例截图。三档分别为 18、500、5,000 个样例节点。单元格变化数与整模重置数只统计装载后 30 次回填。峰值是进程工作集。离屏与 Windows 平台分别记录，原生复验前切换 `QT_QPA_PLATFORM=windows`。样例状态只供测量，禁止写入用户目录。

## D01.4　整窗截图和 Windows 辅助操作

正式桌面构建后，按 [E2E-16](../../tests/e2e/desktop-connection-recovery.md) 执行四档 Qt Test 与原生跨屏。根目录下用 PowerShell 7 执行 `./tools/check-desktop-accessibility.ps1`。脚本仅在独立样例进程指定 Qt、MinGW 和 Windows 平台，默认取项目正式套件，也可传 `-QtRoot`、`-CompilerRoot`、`-BuildDirectory`。每轮新建 `out/D01.4-uia-<时间>/`，以进程窗口为范围，保留控件、焦点和动作。样例不装载业务数据。输出目录存在不代表通过，须核对退出码和具体证据。

`-InspectOnly` 只查询界面。桌面构建完成后，运行 `ctest --test-dir out/build/windows-x64 -R "desktop_interaction|desktop_smoke_tests" --output-on-failure`，打开 `out/build/windows-x64/tests/results/desktop-visual/index.html` 对照两种尺寸的四档 PNG。「窗口恢复」页查看 E2E-13 的三张 996 × 662 离屏截图。「保存与重开」对照临时库的保存首条、关闭重开与追加三张原图。「选线与详情」可看选中、查看另一节点、收藏重开。用同轮 XML 核对结果，界面仅展示本地文件。Windows 平台执行 `protocolRejection visualStates pageStates` 会另写原生目录，点击任意截图可查看原始尺寸。只截取样例自己的 Qt 控件。验收不需要讲述人、录音或人工保持前台。

[导出脚本](../../tools/export-desktop-screenshots.ps1)从 Qt Test XML 读取成功事件和同轮原图 SHA-256。两种尺寸每档各有 20 个状态，四档离屏加恢复、离线目录、选线和 VLESS 编辑四组各三张共 172 张。原生补测后可加入本次 Windows 缩放下的 40 张。脚本拒绝缺图、旧格式、失败用例和内容不符的原图。输出在独立的 `out/desktop-review-<时间>/` 与同名 ZIP。解压后打开 `index.html`，点击图片看原始像素。离屏时只需第一条命令。

```powershell
./tools/export-desktop-screenshots.ps1
# 已准备正式工具链 PATH 的独立 PowerShell 进程中可选执行
$env:QT_QPA_PLATFORM = 'windows'
& ./out/build/windows-x64/bin/nuclearboat_desktop_interaction_tests.exe protocolRejection visualStates pageStates -o 'out/desktop-native.xml,xml'
if ($LASTEXITCODE) { throw 'Windows Qt Test failed' }
./tools/export-desktop-screenshots.ps1 -WindowsReport out/desktop-native.xml
```
