# nuclearboat

**窗口与主题**　拖动标题空白处移动窗口，双击最大化或还原，拖动边角调整大小。在「设置 → 其他 → 浅色模式」或 Settings → Other → Light mode 切换主题。默认深色，保存成功后立即切换，重启保留。

**Windows x64 实核测试包**　[双语使用说明](tests/preview/LIVE.txt) · [构建与复验](docs/engineering/framework-build.md)。用 `-Live` 打包的常规桌面程序从空目录开始，支持 HTTPS 订阅、手动测速、真实 mihomo 连接、换线、路由和流量历史。打开连接后，将测试应用的 HTTP 和 HTTPS 代理都指向 HTTP 入口 `127.0.0.1:7890`。不修改 Windows 系统代理，不启用 TUN。退出前请先移除测试应用的代理。不要把预览包的 Data 复制到实核包。

**Windows x64 便携预览**　[打包与重验](docs/engineering/framework-build.md) · [双语使用说明](tests/preview/README.txt) · [逐项验收](docs/product/acceptance.md) · [15 组联验](docs/product/controlled-release-joint-checks.md)。独立预览默认中文，包含 20 个虚构节点，偏好与目录保存在随包 Data。连接、测速、订阅来源、流量均使用受控端口，不接管系统代理。以下为独立的常规桌面构建说明。

桌面代理客户端。已确定 **C++20 + Qt Widgets + CMake**，首版面向 Windows x64。桌面 UI 与无窗口 SDK 通过 DesktopControl 协议集成，mihomo 作为独立受管进程。当前可构建桌面程序和无窗口 SDK。首次打开使用英文，在 Settings → Language 中可选跟随系统、简体中文和 English，切换后自动保存。本地 HTTP 和 VLESS 节点可预览、保存、编辑、选线、收藏和清空。SQLite 恢复目录，已存凭据不回显。支持手动 TCP 测速、搜索、排序、折叠和列表批选。受控测试已验证独立回环转发，桌面程序尚未开放系统代理接管。

**[构建和运行桌面框架](docs/engineering/framework-build.md)**　[模块设计](docs/architecture/module-design.md)　[打开项目手册](docs/index.html)　[维护与交接](AGENTS.md)

[项目原则](docs/principles.md)适用于任何修改。按 E10 逐项核对下表六个阶段，再实施与验证。遇到问题执行 E11，先分析、查明根因、制定解决方案，再行动。

| 设计顺序 | 项目依据 |
| --- | --- |
| 01 功能定义 | [V5 功能基线及桌面增补](docs/product/desktop-feature-baseline.md) |
| 02 架构设计 | **[桌面软件架构](docs/architecture/desktop-software-architecture.md)** · [独立复核](docs/reviews/2026-12-25-desktop-software-architecture-review.md) · [分层和职责](docs/architecture/README.md) · [DFX](docs/architecture/diagnostics-and-testing.md) |
| 03 技术选型 | [正式技术决策](docs/decisions/desktop-technology-selection.md) · [历史方案对比](docs/reviews/2026-12-25-desktop-technology-selection-review.md) · [内核锁](core/mihomo.lock.json) |
| 04 模块设计 | [工程目录与测试](docs/architecture/module-test-matrix.md) · [命名规范](docs/engineering/naming-conventions.md) |
| 05 协议设计 | [集成协议](docs/architecture/integration-protocols.md) · [本地 mihomo 接入契约](docs/architecture/mihomo-integration.md) |
| 06 功能设计 | [UI 组合](docs/architecture/desktop-ui-composition.md) · [逐项开发与验收](docs/product/delivery-sequence.md) · [端到端场景](tests/e2e/desktop-connection-recovery.md) |

实现时遵循[编码与文件说明](docs/engineering/coding-style.md)。`src/` 包含 C++ 模块与设计契约，`tests/` 包含镜像测试、验收设计和独立验证脚本。运行 `node tests/verify-design-mapping.mjs` 核对设计映射与本地链接。在 Windows 上运行 `node tests/mihomo-contract.mjs` 核对选定构建。生成手册用 PowerShell 7 运行 `./docs/build-handbook.ps1`。

## 当前设计边界

[原评审](docs/reviews/2026-12-25-desktop-architecture-review.md) 的三项决策已写入 [分层架构](docs/architecture/README.md) 和 [协议](docs/architecture/integration-protocols.md)。系统代理归还、运行变更提交、窗口状态恢复分别按 R1、R2、R3 追踪。现有 10 个层级、34 个模块、14 条跨层依赖。按 [功能与测试矩阵](docs/architecture/module-test-matrix.md) 查找每一项的处理者、镜像测试和验收条件。从 [CMakeLists.txt](CMakeLists.txt) 进入分层构建，按 [CTest 清单](tests/CMakeLists.txt) 查可执行测试。

[开发计划](docs/product/delivery-sequence.md)保留原有 97 步，桌面新增 HOME-13 列表编辑布局。每步的验证范围与未决条件见[逐步验收](docs/product/acceptance.md)。首个连接场景包括认证失败后断开改选，验收到 [D06.3](docs/product/delivery-sequence.md#d06-3)。首次在线重载单独验收。按[跨步骤联验](docs/product/delivery-sequence.md#joint-tests)核对本批能力组合，再执行发行检查。设计用例不表示已跑通。

## V5 离线原型

解压后用 Chrome 或 Edge 打开 [index.html](index.html)，无需安装、编译或联网。

- [八个可操作的使用场景](design/scenarios.html) ・ 推荐从这里开始
- [三套桌面外观对比](design/compare.html)
- [九张截图的原型分析](design/reference.html)
- [原型评审路径](design/product.html)
- [品牌、图标与界面规范](design/index.html)
- [同尺寸首页截图](previews/home.png)

V5 以 A 潜航为默认外观。场景列表独立于软件界面。每个场景从单独的示例会话开始，刷新可重置。节点协议、订阅更新时间和配置文件信息直接显示在名称下方。

对比页的试用链接可指定方案与深浅配色。默认显示模拟连接，切勿输入真实凭据。点击右上角加号后使用“填入示例”。连接、测速、更新、远端下载和系统操作均为模拟。节点 JSON 导入导出只用于演示。刷新恢复示例会话，偏好尽量保存在浏览器中。

在 Windows 项目根目录执行 `node tests/preview.mjs --metrics` 输出布局测量，`node tests/preview.mjs --scenarios` 仅验证场景，`node tests/preview.mjs --design` 验证交互并导出预览和图标。测试使用独立的无界面 Chrome，可通过环境变量 CHROME_PATH 指定位置。
