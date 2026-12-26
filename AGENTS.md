# nuclearboat 项目协作指南

适用于整个仓库。先读本轮需求，确认用户要分析、设计、选型还是实现。以现有文件核实事实，保留用户已有改动。项目判断要能从仓库恢复，不依赖旧聊天或某个 Agent 的记忆。

## 先确认阶段和依据

先读[项目原则 P01–P06、E01–E11](docs/principles.md)。用户只要求分析时，交付证据、影响、备选方案和建议，保留现行设计与代码，不启动内核。

**E10　任何修改都遵循功能定义 → 架构设计 → 技术选型 → 模块设计 → 协议设计 → 功能设计。** 六步核对完再实施，已有结论可引用，无影响的阶段简述依据。后续发现冲突时回到最早受影响的阶段，依次复核。

1. **功能定义**　按本次需求和 [V5 功能基线](docs/product/desktop-feature-baseline.md) 确认场景、功能 ID、目标、范围和暂缓项。
2. **架构设计**　按[桌面软件架构](docs/architecture/desktop-software-architecture.md)和[分层架构](docs/architecture/README.md)确认执行位置、依赖方向、状态归属和恢复责任。
3. **技术选型**　核对[正式技术选型](docs/decisions/desktop-technology-selection.md)。首版为 Windows x64、C++20、Qt Widgets、CMake。[分层评审](docs/reviews/2026-12-25-desktop-architecture-review.md)和[候选方案对比](docs/reviews/2026-12-25-desktop-technology-selection-review.md)为历史依据。
4. **模块设计**　按[模块设计与实现范围](docs/architecture/module-design.md)和[模块与测试索引](docs/architecture/module-test-matrix.md)确认模块职责、目录、构建目标、生命周期与镜像测试。
5. **协议设计**　沿[集成协议](docs/architecture/integration-protocols.md)核对调用方、状态写入者、消息顺序、兼容性与失败处理。
6. **功能设计**　走通具体交互、状态转换、异常和恢复路径。按[开发顺序](docs/product/delivery-sequence.md)核对验收用例。D 编号稳定，按直接前置递归查依赖，再核对[跨步骤联验](docs/product/delivery-sequence.md#joint-tests)的开放条件和必跑组合。待联验项不能记为整条通过。

**E11　遇到问题先分析，找到根因并制定解决方案后再行动。** 对照预期与实际，用复现、日志或代码路径验证因果关系。根因未明时继续取证，禁止猜测性修改。根因确认后按 E10 明确修正位置、风险、回退和验证标准，再实施。复验原场景和相邻路径，结果不符时重新分析。

[桌面框架与无窗口 SDK](docs/engineering/framework-build.md)已接入 HTTP 和 VLESS 离线目录、SQLite 和当前用户 DPAPI 保护。测试使用独立临时库与虚构认证材料。切勿触碰用户目录。锁定内核已有独立回环转发证据，真实系统接管与虚拟机恢复仍待验收。常规构建不启动内核。D02、D04 的真实进程测试需显式使用 `-IncludeCoreInspection`，只用独立临时目录，需能读取进程监听归属并访问本次临时实例的回环控制和受控 HTTP 入口。守护与重启测试仅用临时设置替身。D05.3 强制注销只在明确指定的可还原专用虚拟机验收。界面改动按 D01.4 截图验收，保留键鼠、焦点和辅助接口断言。运行 `tools/export-desktop-screenshots.ps1` 从同轮通过报告导出原图，见构建说明。

## 按任务定位

| 工作 | 先看 | 必须保持 |
| --- | --- | --- |
| 桌面 UI | [页面和容器](docs/architecture/desktop-ui-composition.md)、M01–M12、M34 | 品牌小写 nuclearboat，仅桌面。首页、配置、数据、设置四页。保留协议、更新时间等事实副行。没有常驻解释、节点推荐或已移除入口。 |
| UI 与 SDK 集成 | M11–M14、M26–M27、M30、B04、B05 | UI 只有 `sdk-client` 引用公开协议。SDK 无窗口可验证。受理、选中、实际连接分别表达。不得让页面直接操作文件、系统代理或内核。 |
| 会话、订阅和路由 | M15–M19、M28–M29、B06、B07 | 领域做纯判定，应用拥有用例和端口，适配器实现端口。明确一次操作的提交点、取消、晚到响应和失败后谁恢复。手动测速不换线。 |
| 进程、网络、存储 | [内核契约](docs/architecture/mihomo-integration.md)、M20–M22、M31–M33 | 内核来源固定为 `E:\Code\mihomo-1.19.32`。按 [版本锁](core/mihomo.lock.json) 核验，保留外部工程原状。测试使用独立环境，不接管已有实例，不覆盖第三方系统设置。 |
| 错误、诊断和装配 | [质量与 DFX](docs/architecture/diagnostics-and-testing.md)、M23–M25 | 装配点只绑定和释放依赖。诊断按允许字段记录，禁止泄漏密钥、完整链接、原始配置和用户访问内容。 |

## 三条必须复查的运行规则

- **R1 归还**　M21 核实设置归属和端口引用，M15 只在确认可安全释放时签发一次性 `stopPermit`，移交前复核，状态变化即废弃。归还未明不能报告正常关闭，窗口销毁不能代替许可。查 B07、B12、B13。
- **R2 并发**　M15 独占运行提交，M16 按双版本条件持久化。未知提交先按 `changeId` 核查，已提交未发布时仅修复投影，不能重写目录或恢复旧连接。查 I6、B07。
- **R3 同步**　M26 分派，M27 发布一致快照和唯一终态，M12 按实例和可靠序号补同步。丢失结果先查原请求，禁止自动重放写操作。查 B04 与 B05 联合验证。

## C++ 与 Qt 的边界

- 首版采用 Qt 6 Widgets。V5 提供交互和视觉对照，不把根目录网页、JS 全局状态或模拟成功路径接入客户端。Qt 界面在 GUI 线程更新，公开协议、应用、领域和基础能力使用标准 C++20，不透传 Qt 类型、Win32 句柄或数据库对象。
- M25 注入公开命令、查询和订阅。守护入口 `nuclearboat-proxy-guard.exe` 只装配必要的 M21 恢复能力。M20 独占受管内核的 Win32 进程与 Job，控制请求禁代理、禁跳转，独立于导入。M22 用 SQLite C API。保护恢复记录不依赖业务数据库。
- 按目标检查头文件、链接和运行时依赖。新增模块必须通过 `nuclearboat_module` 声明必要依赖，并补镜像测试。按[框架构建说明](docs/engineering/framework-build.md)执行 `tools/build-framework.ps1`。涉及协议、SDK 或 M25 时另跑 `-Headless`。兼容套件仅用于本地开发，不据此通过发行验收。

## 设计和编码纪律

- 根目录 `index.html`、JS、CSS 是离线原型。`src/` 中的模块契约与 `tests/` 中的 Markdown 是正式工程的设计。不要把原型模拟或用例文件数量当作已交付能力。
- 执行 [命名规范](docs/engineering/naming-conventions.md) 和 [编码规范](docs/engineering/coding-style.md)。仅看路径和签名就应能识别对象、职责和方向。统一词根、单位和状态含义。手写文件头说明职责、关键约束和验证入口。注释解释原因、时序及失败条件。
- 每次围绕一个可验证结果。变更模块要同步输入输出、依赖、状态、禁止项、失败路径和测试索引。新增功能先核对场景，保留稳定 ID。改名同步检查所有引用、镜像路径及协议兼容性。
- 实现阶段每个模块至少有一个有效源文件和可运行单测。`src/<层>/<模块>/` 对应 `tests/<层>/<模块>/`，每层验证内部组合，跨层依赖对应 `tests/boundaries/`，关键用户路径查 `tests/e2e/`。隔离测试只验证本层能观察的结果。

## 按改动选择验证

在仓库根目录执行。根据任务选择相关检查，保留未执行项及原因。

| 范围 | 命令和证据边界 |
| --- | --- |
| 文档和映射 | `node tests/verify-design-mapping.mjs` 核对设计映射与本地引用。另查协议是否能走完场景。修改手册收录章节或模板后，用 PowerShell 7 执行 `./docs/build-handbook.ps1`，再核对映射。勿手改 `docs/index.html`。 |
| UI 原型 | `node tests/preview.mjs --metrics` 输出布局测量，核对 996 × 662 下首节点 y=262、行高 38、完整 10 行。`--scenarios` 验证场景。无参数回归会更新预览文件。 |
| 本地内核 | `node tests/mihomo-contract.mjs` 会启动锁定的独立子进程，只测试回环控制面。不能证明真实转发、系统接管或崩溃恢复。 |
| 交接 | 写明本轮阶段、相关 ID、改动入口、状态归属、实际执行结果和未决风险。涉及产品行为时注明用户能观察到的变化与回退办法。 |
