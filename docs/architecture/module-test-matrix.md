# C++ 工程目录与测试追踪表

**窗口与主题增补**　U05 覆盖窄窗、标题居中、双击还原、最小化及关闭门禁。U08 核对弹窗窗口标志。U04 核对分组、行高与入口。U13 验证开关枚举，U22 验旧库升级和回读。tests/e2e/desktop-preferences.e2e-tests.cpp 的 lightModeAfterReadbackAndRestart 验证双语界面、拒写、重试、切换与两次重开，截图使用临时样例节点。lightEditorAndPreview 独立验证浅色编辑器、预览弹窗和取消返回，释放预览命令不计入偏好测试。解压版用 tools/test-live-portable.py 在 150% 缩放下比对窗口与客户区，点击最大化和还原。

**实核集成补充**　U15、U18、U20、U33 分别覆盖会话受理、订阅边界、内核和端点。tests/e2e/local-proxy.e2e-tests.cpp 用临时 HTTPS 订阅、两个回环上游和独立目标验证 B07 转发、拒绝不可达候选、热切换、三种路由、更新、计量和停止。tests/e2e/desktop-local-proxy.e2e-tests.cpp 通过 M25、B04、B05 复核双语窗口在线测速、连接详情、路由、统计与退出。tools/test-live-portable.py 单独验证解压副本与进程归属。

**D28.2**　M25 整包更换与恢复覆盖 U25 和 portableMaintenance。M21、M15 在 B07、B12、B13 和隔离整包用例提供关停核查。M22 迁移回滚及重开覆盖 U22、I8。E2E-10、E2E-23 在替身下验证恢复顺序，真实账户与系统注销在虚拟机另验。

**D28.1**　M25 受控预览仅由显式目标生成，portableStartup 在独立 PATH 和临时用户环境验证启动、守护和双语。U20、U25、I10、B12、B13 复核服务所有权以及生产启动顺序。

**D27.2**　U29、U30、U26、I2 与双语 trafficCharts 核对跨午夜、总数溢出、部分缺口、取消查询、快速切换和离开后返回。

**D27.1**　U17、U20、U22、U29、I6-6、B07-8 与双语 trafficBuckets 检查共享流量源、时间边界、计数回退、重投去重和最后一个需求退订。

**D26.2**　U29-3/4、U30 与 B05-7 检查翻页沿用上界、错类、过期、重复请求回查、无权以及写失败不报告数量。U22 与 E2E-24 检查新增记录和另一类仍在。

**D26.1**　U03、U12、U20、U22、U29、U30、B07-8 与双语日志页。核对错误类别、非法内容、时长界限、未采集、重复打开与分页。

**D25.2**　U03、U13、U15、U16、U18、U22、U26、B04–07、E2E-17 验全量清空、重开、过期拒绝、失败和新节点身份隔离。

**D23.2**　U15、U26、U27、I6-7、E2E-06、E2E-12、E2E-14。联验重复通知、归还未明、等待中撤销、越过暂停截止、回退换线和已写未发布刷新。

**D23.1**　U15、U26、U31、B13、E2E-06 覆盖未知、迟报、队列中和执行中的远程任务、最后测速与双语投影。

**D22.2**　U15/U26/U27 检查实例、过期计划、单次恢复与取消。B10 检查宿主唤醒，desktop-pause-connection 的 resumeConnection 验窗口重建。

**D22.1**　U13/U14/I5 逐字段协议，U15 时钟，U26 抢占和单次终态，U27 快照，U01/U06/U11/U12 与 desktop-pause-connection 检查原位暂停、恢复和归还失败。

**D21.3**　U26 抢占，U27 保留选择，U20 编译临时出口及回读。D21.3 联合 E2E-17、E2E-20 的追加、刷新、删除及定位在 desktop-fallback-exit 核验。

**D21.2**　U13/U14/I5、U26/U27/B05 校验请求结果与快照一致。U15/U16/U22 验证授权、撤权、迁移和回执核查。U17/U19/B06 复核手测隔离与时效。双语桌面见 desktop-fallback-policy。

**D21.1**　M15/M17 双次独立核验，M26/M27 撤销与重试身份，M06/M12 原位重试。U15/U17/U26/U27 和 interruption-retry 验网络未知、单次失败、停止、重试、改选和归还未明。

**D20.1**　M13/M14 场景目标，M19 映射，M15/M16/M22 持久化和运行核对，M26/M27 收敛。U13/U14/U15/U19/U26/U27、I5、B05，桌面 scene-routing 双语九组合与重开。

**D16.2**　M15/M16/M22、M26/M27 的条件删除经 U15/U16/U22/U26/U27、B05 和桌面 delete-subscription 检验。对照已选/无关、撤销/确认、更新冲突及重开。

**D16.0**　M08/M12 固定确认快照，M13 校验范围，M15/M18 判定断开，M26 复核，M27 发布。U08/U13/U15/U18/U26/U27、I5、B05 和 E2E-17 分别覆盖授权、归还和保留目录。

**D14.1**　U15/U19/U26/U30、B06 与配置页双语端到端测试覆盖域名、网址、规则顺序与覆盖。未知目的地不提供复测写入。验证预测与受控请求计数分离。

**D13.2**　U13/U14/U15/U16/U20/U22/U26/U27/U30、I6、B07 和 desktop_direct_routing 验直连改选无代理命中、失败不切换、重开与双语状态。

**D13.1**　U13/U14/U15/U16/U20/U22/U26/U27，I6、B05、B07 及 desktop_route_mode 检查双版本、两级选择、实际去向、失败不移勾、重开与返回。

**D12.5**　U13/U14/U26/U27 验证命令、目标和未知提交。I6 与 E2E 核验只改默认后正常重载、取消恢复、错误保留、重启与中英双语。

**D12.4**　U13/U14/U30 约束目标，U19/U20 验首条匹配与受管配置，U15/U16/U22 验运行回读和 SQLite 引用，U26/U27 验调度和发布。desktop-activate-profile 联验真实文件导入、详情、启用和重建。

**D11.4**　U13/U30/I5 区分新增与改址，U15/U16/U22 验保护写、过期及重载，U26/U27 验原组、错组、旧候选和恢复动作。E2E-21 由 desktop-replace-source 对照两个失败组，验证在线改址和下次刷新。

**D11.3**　U26/U27 验组间停止、冻结顺序和核查，U07/U11/U12 验逐组更新、重建与取消。E2E-21 由 desktop-refresh-batch 覆盖 A 成功、B 失败、C 未执行，重建后单组重试与整批再次成功。

**D11.2**　U26、I6、M12 和 nuclearboat_desktop_refresh_stop_tests 覆盖停止优先、刷新失败与查证、发布重建，检查同一变更身份和实际临时库结果。

**D11.1**　U14、U15、U16、U18、U20、U22、U26、U27、I6 与 nuclearboat_desktop_subscription_refresh_tests 核对稳定身份、旧组保留、受控服务恢复、条件持久化和组内失败反馈。

**D10.5**　M08、M11、M12 使用受理回执和取消终态。U15、U16、U26、U27、I6 与 nuclearboat_desktop_online_subscription_tests 核对重载回读、撤销、条件写、发布受阻、重开后的成员和时间。

**D07.5**　U14、U15、U16、U26、U27、I6 及 B05/B07 核对预览、重载、条件提交和发布。nuclearboat_desktop_online_append_tests 覆盖双语超时重试、发布中断、实际 SQLite 与重开。

**D07.4**　U14、U17、U26、U27、I6 与 B04 覆盖速率和订阅生命周期，nuclearboat_desktop_connection_rates_tests 记录双语窗口、采样唤醒与可靠断开。

**D07.3**　U15、U26、I6 验证准备凭证、并行上限和生效次序。U12、nuclearboat_desktop_selection_recovery_tests 核对原请求补同步、旧版本手动确认和截图。

**D07.2**　M14、M30、M15、M26、M27、M01、M11、M12 的镜像测试，I6 受控回读和丢回执，nuclearboat_desktop_online_selection_tests 覆盖鼠标、键盘、详情切回与停机失效。

**D06.3**　U13、U26、I6、B10 与核对窗口退出的 nuclearboat_desktop_release_retry_tests 区分重复提交、重复归还、恢复服务能力与窗口放行。真实设备退出及还原仍待 D05.3。

**D06.2**　U15、U26、U27 与 I6 对照写前、写后、回读前取消及同代退出先于启动回执，U06、U11、U12 和 nuclearboat_desktop_connection_interruptions_tests 验证双语状态、开关权限、归还和终态。

**D06.1**　M14、M15、M26、M27、M30 与 M11、M12 各有镜像测试。I6 复查失败重试后的租约与服务代次一致。D06.1 目标 nuclearboat_desktop_connection_cycle_tests 运行中英文窗口和临时 SQLite。

I8-1 / I8-4　M20＋M32 以及 M20＋M33 组合分别由 nuclearboat_controller_import_isolation_tests 和 nuclearboat_parallel_probe_tests 验证，见 [适配器层联验](../../tests/sdk/adapters/adapters.integration-cases.md)。同属 native-endpoint，使用隔离控制端和本地样本。

D19.7　U34/U01/U11 组合切换、布局与回填，U12/U30 验匿名及有认证请求，B05 核对详情。U16、U15、U22 验协议、计划和 v10 事务。U20 检查字段隔离。tcpFastOpenPersists 验双语三次启动，managed_forwarding 核对五种协议的开关回读和实际请求。

D19.6　U01/U34/U11 验证两语编辑和切换，U12/U30 与 U16/U18 检查适用性和重绑，U22 验迁移和回滚，U15/U20 追踪成员身份。certificateNamePersists 验两语重开与保存，managed_forwarding 验证 Trojan 和 VLESS 两种校验方式的真实收发和拒绝。

D19.3　U01、U11、U34 核对强制 TLS 与字段往返，U12/U30 覆盖预览，U16、U15 核对候选和计划，U22 核对 v8 与协议隔离。U20 与 managed_forwarding 验证受控 TLS，trojanEditorPersists 验证两语、保存及重开。

D19.2　U01/U34/U11/U12 对照中英文表单与协议映射，U30 验证字段组合。U18/U16/U15 覆盖密码、编辑和受管计划，U22 验证兼容迁移，U20 拒绝未知配置。桌面 shadowsocksEditorPersists 与受控回环 explicitHttp 分别验证编辑重开和实际收发。

D16.1　U01、U07、U11、U34 检查入口和表单，U12、U13 校验版本与请求，U15、U16、U18、U22 覆盖持久化与保护材料，U27 与 B05 核对唯一发布、测量保留和过期拒绝。desktop_subscriptions_tests 在两种界面语言下验证取消、保存和重开。

D10.3　U13 对照全部用途位与标记组合，U14、U27 核对分组时间与不可变快照。U12 核对一次保存与用途隔离，B05 验证两节点追加、重复提交和释放，desktop_subscriptions_tests 连接双语实窗与 SQLite 临时库，U22 验证旧库共存、回滚及受保护来源。

D10.2　U18、U16 验证格式和过滤，U15 与 U26 覆盖取消。M30 查询与命令严格区分订阅和演示。U12 验证迟到结果只释放旧凭据。desktop_subscriptions_tests 在双语实窗覆盖快捷与普通预览、重试及只读退出。

D12.3　U30 校验输入形状，U15、U16、U26 校验读取前后边界。U12 核对取消后重开不串候选。desktop_routing_profiles_tests 的 importFromUrl 覆盖双语入口、晚到响应、拒绝以及重开数据库。

D10.1　U34、U01 与 B02 覆盖双语输入。U15、U16、U32 校验注入、输入与读取预算，B07-7 以受控网络回复核对跳转授权和取消，B13-4 覆盖宿主独立注入。

**D12.2　CONF-01**　U01、U02、U11、U12 和 U15、U16、U26、U32 验菜单、授权、候选及无效文件。B05、B13 和 [桌面本地导入](../../tests/e2e/desktop-routing-profiles.e2e-tests.cpp) 验证原有新建入口、取消选择、错误、预览、确认、文件替换与重开。

**D12.1　CONF-01**　U02、U07、U08、U11、U12、U34 验证页面与当前候选，U13、U14、U30 验用途与字段，U15、U16、U18、U19、U22、U26、U27 验规则、追加、回执和版本。B05、B06、B07 和 [桌面重开](../../tests/e2e/desktop-routing-profiles.e2e-tests.cpp) 联验取消、纠错、时间、大小、只追加、重启及默认和启用不变。实际分流另验。

**D25.1　DATA-03**　U03、U08、U11、U12 验入口、确认范围、选择器重入与结果归属。U14、U15、U16、U22、U26、U27 和 B05 验授权、公开投影、延迟撤销、写满和终态。B07、B13 的完整导出链路由 [E2E-22 导出回读](../../tests/e2e/desktop-node-export.e2e-tests.cpp) 验证，独立解析 JSON，复读进演示列表，关窗等待替换结束。

**D24.4**　U03、U11、U12、B02 验证入口和选择器隔离，U15、U16、U26、U30 验证固定输入、取消和核销。desktop-file-selection 记录两种语言下样例确认、重复、自动改名与取消动作，在关键步骤采样检查本进程 TCP 和 UDP 双栈监听。

**D24.2**　U16、U18 核对同名合并、改名、候选时效及整批回退，U13、U15、U26、U27、U30 验证用途、受理和隔离终态，U12 拒绝混合回复并清理晚到结果。desktop-file-selection 双语验证跳过、覆盖、改名、预览与结果。与导出的 E2E-22 联验另行记录。

**D24.1**　U16、U18 验证条数、字节、严格格式及协议名，U15、U26、U30 验证授权、并发、取消与无真实候选。desktop-file-selection 贯通临时库、三个入口、中英文预览、无效文件与取消。E2E-22 的导出回读和冲突确认仍需后续联验。

**D10.4**　U12 选择与撤销，U30 来源类别隔离，U16 拒绝超限和晚到内容，U32 核对临时文件身份、限次与并发。B13 验证宿主签发，desktop-file-selection 使用选择器夹具验证两类导入意图与原页面。格式预览仍属 D24.1、D12.2。

**D24.3**　M01 空目录行与添加页，M11 绑定、M34 本地按钮与输入，B02-2 验证切换类型与清除，实窗套件分别核对双语、本次 SDK 查询和命令数量。相机和网络均不参与。

**D19.5**　U34、U12 检查不可用与旧值恢复，U30、U16 拒绝启用，U15 拒绝包含旧值的整份计划，B05 区分公开事实和编辑数据，U20 和 I8 核对运行限制。Windows 实窗和回环监听验证分别留证。

**D19.1 增量**　U30、U18 校验输入，U16 核对编辑时协议和端点，U15 审核运行成员，U20 拒绝歧义编码，U22 验证升级与认证绑定。B05 核对追加、详情与选择，M34、M01、M11、M12 以双语实窗串验。I8 实流在 managed-forwarding 套件中单独执行。

**D08.1 增量**　M20 U20-4 控制响应与身份校验、I8-4 空通道与过期执行端、B07-7 实际回环批次，M01/M07 双语窗口结果见 desktop-connection-recovery。M20 仅向内依赖 M17 的任务与执行端契约。

Qt Widgets 正式选型 · 工程与测试设计 · 10 个层级，34 个模块，14 条跨层依赖。下列 164 条单测、45 条层内、58 条跨层和 24 条端到端及专项用例是**验收设计**，实际覆盖范围见[框架构建及验证](../engineering/framework-build.md)。结构检查、原型回归、K00 控制面记录各有独立证据范围。

参看[模块设计](module-design.md)及[桌面软件架构](desktop-software-architecture.md)中的装配、执行位置和状态转换。调用方通过窄接口接收结果，运行时的回调方向不增加源码依赖。

## 01　三项风险如何验证

| 决策 | 主要模块及观察对象 | 依次核查 |
| --- | --- | --- |
| R1 安全归还 | M21 的系统值和引用事实，M15 的停止许可，M20、M25 的实际回收，M06 的故障呈现 | U15-3、U06-3 → I6-7、I10-4 → B07-5、B07-6、B07-9、B12、B13 → E2E-04、05、08–10、23 |
| R2 串行提交 | M16、M18 的变更原因，M15 的写资格，M22 的提交结论，M27 的一致发布 | U15-4、U15-5、U16-4 → I6-2 至 I6-4、I6-8、I6-9 → B06、B07-1 至 B07-4、B08 → E2E-11、12、17、20、21 |
| R3 状态恢复 | M26 登记，M27 快照和结果，M12 的同步游标，M11 的等待状态 | U12-3、U12-4、U27-2 至 U27-5、U27-7 → I1、I5、I6-5、I6-8 → B04 与 B05 联合、B10 → E2E-13–15、20、21 |

**签收口径。** 按[开发计划的跨步骤联验](../product/delivery-sequence.md#joint-tests)记录用例分支、首验步骤与重跑条件。每个实现模块有单测，所在层有组合测试，跨越的每条依赖有边界测试。单侧替身用例不能代替双方联合或实窗验证。相同用例 ID 在多步引用，计数只算一次。

## 02　工程目录与单测镜像

**现状与规划。** 现有 `src/` 与 `tests/` 的 Markdown 分别是模块契约和用例设计。已建立 [CMake 工程](../../CMakeLists.txt)、模块目标、资源清单和[镜像测试](../../tests/CMakeLists.txt)。业务实现按 [D00 起的交付顺序](../product/delivery-sequence.md)逐模块增加，不生成空目录、空测试或空目标。

```text
nuclearboat/
  CMakeLists.txt                        工程入口，统一 C++20 与测试开关
  CMakePresets.json                     可复现配置，本机 Qt 路径留在用户配置
  core/mihomo.lock.json                 已有内核来源锁
  assets/                               既有图标与标志源
  src/
    ui/{presentation,pages,containers,components}/<模块>/
    contract/<模块>/
    sdk/{application,domain,adapters}/<模块>/
    foundation/<模块>/
    bootstrap/desktop-lifecycle/
      desktop-main.cpp                  桌面入口
      proxy-guard-main.cpp              独立恢复入口
  tests/
    <同层>/<同模块>/                     模块单测
    <同层>/                             层内组合
    boundaries/                         B01–B14
    e2e/                                E2E-01–24
  docs/                                 决策、契约总览和验收依据
```

花括号展开为同级目录。`ui` 与 `sdk` 只是路径前缀。构建树与部署目录独立于源码树，V5 的 HTML、JS、CSS 与原型脚本不进入应用构建。图标按来源清单嵌入 UI 资源，守护不链接该资源。现有 `tests/*.mjs` 继续独立验证设计、原型和 K00。

| 所有者 | 目录与文件规则 | 示例，业务专用文件随功能增加 |
| --- | --- | --- |
| 生产模块 | `src/<层>/<模块>/` 保留契约，增加同词根的 `.hpp` 与按职责拆分的 `.cpp`。有实现的模块至少一个有效实现文件。纯值契约可由有效头文件独立定义。 | `src/sdk/application/connection-session/connection-session.hpp`、`connection-session.cpp`，同目录 `proxy-core-port.hpp` 由消费者定义。 |
| UI 资源 | 资源清单归桌面装配，局部样式和尺寸归各自组件或容器。 | `src/bootstrap/desktop-lifecycle/desktop-resources.qrc`、`src/ui/containers/grouped-list/node-tree-model.cpp` |
| 模块单测 | `tests/<层>/<模块>/<模块>.unit-tests.cpp`，同目录保留 `.unit-cases.md`。 | `tests/sdk/application/connection-session/connection-session.unit-tests.cpp` |
| 层内集成 | `tests/<层>/<层末段>.integration-tests.cpp` 与现有 `.integration-cases.md` 配对。 | `tests/ui/containers/containers.integration-tests.cpp` |
| 跨层集成 | `tests/boundaries/` 下沿用表中完整方向词根，加 `.integration-tests.cpp`。 | `B07-sdk-adapters-to-sdk-application.integration-tests.cpp` |
| 端到端与专项 | `tests/e2e/` 中按用户场景分文件，保持 E2E 编号与证据关联。 | `desktop-connection-recovery.e2e-tests.cpp` |

### 目标与依赖

- 根清单只管理工具链、依赖版本、目录顺序与测试开关。各层的 `CMakeLists.txt` 声明本层模块目标与可见性。每个目标以 `nuclearboat_` 加相对 `src/` 的完整模块路径命名，将斜线、连字符转成下划线。例如 `nuclearboat_ui_containers_grouped_list`。编号只用于追踪。
- 每个实现模块独立编译，纯声明可用接口目标。端口声明与实现需要分离时，用所属模块目标加 `_ports` 表示只含受限端口的接口目标，仍由原模块及同一组测试负责。B07 只连接这部分。禁止把全部 `src/` 暴露为公共头搜索路径、全局链接 Qt 或用聚合库使所有模块互相可见。头文件依赖、目标依赖和最终链接分别核验。
- M25 的桌面入口产出 `nuclearboat.exe`，守护入口产出 `nuclearboat-proxy-guard.exe`。入口分别选择装配文件。M21 的同一份恢复判定供二者使用。无窗口 SDK 验证目标只装配所需依赖，另有 UI 加协议替身的验证目标。禁止守护、无窗口测试经 M25 间接加载 Widgets，禁止 UI 替身测试链接真实适配器。
- 单测目标用模块目标加 `_unit_tests`。层内与跨层集成目标按完整层路径或完整方向词根加 `_integration_tests`。测试可见性仅限各自目标，生产目标不链接测试替身。各目标由 CTest 收集并关联下方稳定编号，见[测试配置与隔离](diagnostics-and-testing.md)。

### 34 个模块的唯一目录

下表契约链接所在目录就是该模块的生产位置，最后一列链接所在目录就是其单测位置。实现文件和测试文件遵循上面的同名规则。

| 编号 | src 下的模块 | 功能或原则 | 镜像单测 |
| --- | --- | --- | --- |
| M01 | [ui/pages/home](../../src/ui/pages/home/home.contract.md) | HOME-01 至 HOME-13 | [首页](../../tests/ui/pages/home/home.unit-cases.md) |
| M02 | [ui/pages/config](../../src/ui/pages/config/config.contract.md) | CONF-01 至 CONF-04 | [配置](../../tests/ui/pages/config/config.unit-cases.md) |
| M03 | [ui/pages/data](../../src/ui/pages/data/data.contract.md) | DATA-01 至 DATA-05 | [数据](../../tests/ui/pages/data/data.unit-cases.md) |
| M04 | [ui/pages/settings](../../src/ui/pages/settings/settings.contract.md) | SET-01 至 SET-04 | [设置](../../tests/ui/pages/settings/settings.unit-cases.md) |
| M05 | [ui/containers/desktop-shell](../../src/ui/containers/desktop-shell/desktop-shell.contract.md) | SYS-01、SYS-02、SYS-03、HOME-13 | [桌面框架](../../tests/ui/containers/desktop-shell/desktop-shell.unit-cases.md) |
| M06 | [ui/containers/connection-controls](../../src/ui/containers/connection-controls/connection-controls.contract.md) | HOME-04、HOME-05、HOME-09 至 HOME-12、SET-02 | [连接控制区](../../tests/ui/containers/connection-controls/connection-controls.unit-cases.md) |
| M07 | [ui/containers/grouped-list](../../src/ui/containers/grouped-list/grouped-list.contract.md) | SYS-02、HOME-03、HOME-05 至 HOME-08、CONF-01 至 CONF-04、DATA-01 至 DATA-05、SET-01 至 SET-04、HOME-13 | [分组列表与工具带](../../tests/ui/containers/grouped-list/grouped-list.unit-cases.md) |
| M08 | [ui/containers/form-dialog](../../src/ui/containers/form-dialog/form-dialog.contract.md) | SYS-03、HOME-01 至 HOME-04、HOME-07、HOME-08、CONF-01 至 CONF-04、DATA-01 至 DATA-03、DATA-05、SET-01 至 SET-04 | [模态外壳](../../tests/ui/containers/form-dialog/form-dialog.unit-cases.md) |
| M09 | [ui/components/list-row](../../src/ui/components/list-row/list-row.contract.md) | SYS-02 | [行布局](../../tests/ui/components/list-row/list-row.unit-cases.md) |
| M10 | [ui/components/input-controls](../../src/ui/components/input-controls/input-controls.contract.md) | SYS-02、SYS-03 | [基础控件](../../tests/ui/components/input-controls/input-controls.unit-cases.md) |
| M11 | [ui/presentation/view-state](../../src/ui/presentation/view-state/view-state.contract.md) | SYS-01、SYS-03、HOME-03、HOME-04、HOME-06、HOME-08、HOME-11、HOME-12、CONF-04、DATA-01 至 DATA-05、SET-02、HOME-13 | [视图状态](../../tests/ui/presentation/view-state/view-state.unit-cases.md) |
| M12 | [ui/presentation/sdk-client](../../src/ui/presentation/sdk-client/sdk-client.contract.md) | E01、E03、E06、E07 | [界面协议客户端](../../tests/ui/presentation/sdk-client/sdk-client.unit-cases.md) |
| M13 | [contract/desktop-commands](../../src/contract/desktop-commands/desktop-commands.contract.md) | E03、E09 | [桌面写命令与回执](../../tests/contract/desktop-commands/desktop-commands.unit-cases.md) |
| M14 | [contract/desktop-events](../../src/contract/desktop-events/desktop-events.contract.md) | E03、E06、E07 | [桌面事件、快照与公开错误](../../tests/contract/desktop-events/desktop-events.unit-cases.md) |
| M15 | [sdk/application/connection-session](../../src/sdk/application/connection-session/connection-session.contract.md) | HOME-01 至 HOME-04、HOME-07 至 HOME-12、CONF-01 至 CONF-04、DATA-03、E02、E06 | [连接会话与运行提交](../../tests/sdk/application/connection-session/connection-session.unit-cases.md) |
| M16 | [sdk/application/catalog-changes](../../src/sdk/application/catalog-changes/catalog-changes.contract.md) | HOME-01 至 HOME-04、HOME-07、HOME-08、CONF-01 至 CONF-04、DATA-02、DATA-03、DATA-05、E07 | [目录变更与条件提交](../../tests/sdk/application/catalog-changes/catalog-changes.unit-cases.md) |
| M17 | [sdk/application/network-metrics](../../src/sdk/application/network-metrics/network-metrics.contract.md) | HOME-04、HOME-05、HOME-10、HOME-12、DATA-04、SET-02 | [节点探测与流量采样](../../tests/sdk/application/network-metrics/network-metrics.unit-cases.md) |
| M18 | [sdk/domain/proxy-catalog](../../src/sdk/domain/proxy-catalog/proxy-catalog.contract.md) | HOME-01 至 HOME-03、HOME-07、HOME-08、CONF-01 至 CONF-03、DATA-02、DATA-03 | [节点身份与目录差异](../../tests/sdk/domain/proxy-catalog/proxy-catalog.unit-cases.md) |
| M19 | [sdk/domain/route-policy](../../src/sdk/domain/route-policy/route-policy.contract.md) | HOME-04、HOME-09、HOME-10、CONF-02、CONF-04 | [路由判定与回退选择](../../tests/sdk/domain/route-policy/route-policy.unit-cases.md) |
| M20 | [sdk/adapters/proxy-core](../../src/sdk/adapters/proxy-core/proxy-core.contract.md) | HOME-03、HOME-04、HOME-05、HOME-08、HOME-09、CONF-02、DATA-01、DATA-04 | [内核适配](../../tests/sdk/adapters/proxy-core/proxy-core.unit-cases.md) |
| M21 | [sdk/adapters/system-proxy-lease](../../src/sdk/adapters/system-proxy-lease/system-proxy-lease.contract.md) | HOME-04、HOME-11、HOME-12、E06、E07 | [系统代理租约](../../tests/sdk/adapters/system-proxy-lease/system-proxy-lease.unit-cases.md) |
| M22 | [sdk/adapters/local-storage](../../src/sdk/adapters/local-storage/local-storage.contract.md) | E06、E07、HOME-01、HOME-02、HOME-03、HOME-07、HOME-08、CONF-02、DATA-01、DATA-03、DATA-04、SET-01 至 SET-04 | [本地持久化](../../tests/sdk/adapters/local-storage/local-storage.unit-cases.md) |
| M23 | [foundation/error-codes](../../src/foundation/error-codes/error-codes.contract.md) | E06、E09 | [内部错误分类](../../tests/foundation/error-codes/error-codes.unit-cases.md) |
| M24 | [foundation/diagnostics](../../src/foundation/diagnostics/diagnostics.contract.md) | E06、E07 | [诊断记录与脱敏](../../tests/foundation/diagnostics/diagnostics.unit-cases.md) |
| M25 | [bootstrap/desktop-lifecycle](../../src/bootstrap/desktop-lifecycle/desktop-lifecycle.contract.md) | SYS-01、E01、E02、E06、E07 | [桌面生命周期](../../tests/bootstrap/desktop-lifecycle/desktop-lifecycle.unit-cases.md) |
| M26 | [sdk/application/desktop-requests](../../src/sdk/application/desktop-requests/desktop-requests.contract.md) | SYS-01、HOME-04、HOME-08、CONF-04、DATA-01、DATA-04、E01、E03 | [桌面请求校验与分派](../../tests/sdk/application/desktop-requests/desktop-requests.unit-cases.md) |
| M27 | [sdk/application/desktop-state-stream](../../src/sdk/application/desktop-state-stream/desktop-state-stream.contract.md) | SYS-01、HOME-03、HOME-04、HOME-05、HOME-08、HOME-11、E02、E03、E06 | [请求结果与桌面状态发布](../../tests/sdk/application/desktop-state-stream/desktop-state-stream.unit-cases.md) |
| M28 | [sdk/application/desktop-preferences](../../src/sdk/application/desktop-preferences/desktop-preferences.contract.md) | SET-01 至 SET-04、HOME-05、DATA-01、E02 | [桌面偏好管理](../../tests/sdk/application/desktop-preferences/desktop-preferences.unit-cases.md) |
| M29 | [sdk/application/activity-history](../../src/sdk/application/activity-history/activity-history.contract.md) | DATA-01、DATA-04、E06、E07 | [活动日志与统计历史](../../tests/sdk/application/activity-history/activity-history.unit-cases.md) |
| M30 | [contract/desktop-queries](../../src/contract/desktop-queries/desktop-queries.contract.md) | E01、E03、E06 | [桌面单次查询与回复](../../tests/contract/desktop-queries/desktop-queries.unit-cases.md) |
| M31 | [sdk/adapters/network-status](../../src/sdk/adapters/network-status/network-status.contract.md) | HOME-12、E07 | [网络状态观察](../../tests/sdk/adapters/network-status/network-status.unit-cases.md) |
| M32 | [sdk/adapters/import-source-reader](../../src/sdk/adapters/import-source-reader/import-source-reader.contract.md) | HOME-01、HOME-02、HOME-08、CONF-01、DATA-02、E07 | [导入来源读取](../../tests/sdk/adapters/import-source-reader/import-source-reader.unit-cases.md) |
| M33 | [sdk/adapters/endpoint-probe](../../src/sdk/adapters/endpoint-probe/endpoint-probe.contract.md) | HOME-05、SET-02、E07 | [端点探测](../../tests/sdk/adapters/endpoint-probe/endpoint-probe.unit-cases.md) |
| M34 | [ui/containers/form-fields](../../src/ui/containers/form-fields/form-fields.contract.md) | HOME-01、HOME-02、HOME-07、HOME-08、CONF-01、CONF-04 | [表单字段区](../../tests/ui/containers/form-fields/form-fields.unit-cases.md) |

M22 在 `sdk/adapters/local-storage/` 内以 `node-list-export-writer.cpp` 实现 M16 的限用途写出端口。沿用同目录模块测试 U22-6，文件写出与数据库连接隔离。U22-7 验迁移失败和回退，不另增模块或反向依赖。

## 03　层内集成

| tests 下的层 | 责任 | 组合检查 |
| --- | --- | --- |
| [ui/presentation](../../tests/ui/presentation/presentation.integration-cases.md) | 呈现层 | I1　选线受理与确认、单次补同步、切页停采样、恢复暂停。 |
| [ui/pages](../../tests/ui/pages/pages.integration-cases.md) | 页面层 | I2　根视图、子页标题和跨页共享的展示输入。 |
| [ui/containers](../../tests/ui/containers/containers.integration-cases.md) | 容器层 | I3　局部内距、表单插槽、单组错误与混合批次。 |
| [ui/components](../../tests/ui/components/components.integration-cases.md) | 组件层 | I4　独立操作区、截断和键盘焦点。 |
| [contract](../../tests/contract/contract.integration-cases.md) | 公开协议层 | I5　命令与查询分离，预览取消与释放、专用写入、兼容、重放及快照字段。 |
| [sdk/application](../../tests/sdk/application/application.integration-cases.md) | 应用层 | I6　更新与断开竞争、独占资格、偏好、终态、提交后发布失败与批更。 |
| [sdk/domain](../../tests/sdk/domain/domain.integration-cases.md) | 领域层 | I7　身份变更、主动删除和刷新差异、预测与实际计划。 |
| [sdk/adapters](../../tests/sdk/adapters/adapters.integration-cases.md) | 适配层 | I8　租约恢复、存储、采样、来源读取与目标写出权限互不影响。 |
| [foundation](../../tests/foundation/foundation.integration-cases.md) | 基础层 | I9　分类、关联、脱敏、诊断失败与恢复独立。 |
| [bootstrap](../../tests/bootstrap/bootstrap.integration-cases.md) | 装配层 | I10　无窗口、仅 UI 和完整装配，按许可释放。 |

## 04　跨层依赖与集成

| 用例 | 允许依赖 | 验收重点 |
| --- | --- | --- |
| [B01](../../tests/boundaries/B01-ui-presentation-to-ui-pages.md) | ui/presentation → ui/pages | 导航与选择意图，页面不得改业务真值。 |
| [B02](../../tests/boundaries/B02-ui-pages-to-ui-containers.md) | ui/pages → ui/containers | 子页标题、模态外壳、表单与局部故障。 |
| [B03](../../tests/boundaries/B03-ui-containers-to-ui-components.md) | ui/containers → ui/components | 独立点击区域、键盘和敏感输入清理。 |
| [B04](../../tests/boundaries/B04-ui-presentation-to-contract.md) | ui/presentation → contract | 实例变化、结果补同步、预览释放与按组恢复。 |
| [B05](../../tests/boundaries/B05-sdk-application-to-contract.md) | sdk/application → contract | 直接查询、原子登记、过期与取消、专用写入和批次结果，联合 B04 核对同一协议。 |
| [B06](../../tests/boundaries/B06-sdk-application-to-sdk-domain.md) | sdk/application → sdk/domain | 按变更原因判定、授权回退和纯规则预测。 |
| [B07](../../tests/boundaries/B07-sdk-adapters-to-sdk-application.md) | sdk/adapters → sdk/application | 写后超时、存储结论、旧补偿、许可移交前复核与能力隔离。 |
| [B08](../../tests/boundaries/B08-sdk-application-to-foundation.md) | sdk/application → foundation | 用户和自发操作的错误投影与唯一终态。 |
| [B09](../../tests/boundaries/B09-sdk-adapters-to-foundation.md) | sdk/adapters → foundation | 代理冲突、受限错误、敏感哨兵和诊断失效。 |
| [B10](../../tests/boundaries/B10-bootstrap-to-ui-presentation.md) | bootstrap → ui/presentation | 替身装配、窗口关闭与重建。 |
| [B11](../../tests/boundaries/B11-bootstrap-to-contract.md) | bootstrap → contract | 协商、允许调用范围与订阅生命周期。 |
| [B12](../../tests/boundaries/B12-bootstrap-to-sdk-application.md) | bootstrap → sdk/application | 无窗口关停、遗留恢复及旧回调。 |
| [B13](../../tests/boundaries/B13-bootstrap-to-sdk-adapters.md) | bootstrap → sdk/adapters | 守护就绪与结束握手、受限文件授权、进程代次与回收许可。 |
| [B14](../../tests/boundaries/B14-bootstrap-to-foundation.md) | bootstrap → foundation | 装配中的诊断失败与获准释放。 |

[端到端与专项验证设计](../../tests/e2e/desktop-connection-recovery.md) 从用户操作核对 UI、运行状态及外部事实。B04 和 B05 共用同一组真实协议样例，既查独立替身又查实际衔接，不增加 UI 对 SDK 实现的依赖。

## 05　从功能到处理者

UI 业务入口统一经 M11、M12 和公开协议进入 M26。表中省略这段公共路径，写入结果统一由 M27 发布。只读、写入、偏好和演示分别按[协议](integration-protocols.md)核对。覆盖编号不等于行为已实现。具体入口仍以 [V5 基线](../product/desktop-feature-baseline.md) 为准。

| 功能 | UI 入口与调用 | 处理者、结果及验收锚点 |
| --- | --- | --- |
| SYS-01 | M05 桌面窗口，GetDesktopSnapshot | M27 只读快照，M11 恢复导航。I2-1、B10 |
| SYS-02 | M07、M09 列表几何，纯 UI | M05 分配留白，不重复计算。U09-1、E2E-16 |
| SYS-03 | M10、M05 快捷键，M08 管模态焦点 | M11 处理 Esc 顺序，添加、全测和连接复用对应入口。U05-3、B03、E2E-16 |
| HOME-01 | M01 空列表，PreviewImport、CommitImport | M16 校验，M15 首次只选中。读取中取消查询，交付后 ReleaseImportPreview。扫码限演示。I5-6、B04-5、B05-5、E2E-01 |
| HOME-02 | M34 手动或订阅表单，M08 预览 | M16 核验后 M15 授权提交，首次在线追加按 D07.5 核对提交与发布。U34-3、B07-7、E2E-20 |
| HOME-03 | M07 的 SelectNode、GetNodeDetails、SetNodeFavorite | M15 提交选择，M16 返回详情并按授权更新收藏。断开选线先于接管。B03、B05-7、E2E-02、19 |
| HOME-04 | M06 连接行，SetConnectionEnabled、CancelRequest、GetConnectionDetails | M15 决定开关与归还。原位重试、查看与切回分别核验。E2E-02、04、08、19、23 |
| HOME-05 | M06 全测、M07 单测，TestNodeLatency | M26 传确认方法，M17 冻结批次。手测不切线，M27 发布可靠结果。U26-7、B07-7、E2E-15 |
| HOME-06 | M07 搜索与定位，纯 UI | M11 用稳定 ID 过滤和排序。U11-1、B01 |
| HOME-07 | M07 折叠、RenameNodeSubscription，M08 确认 DeleteNodeSubscription | 折叠属 M11。M18 核对涉及目标，M15 对在用组先断开。I5-7、B05-7、E2E-17 |
| HOME-08 | M07 单更与全更，RefreshNodeSubscription、RefreshAllNodeSubscriptions。M34 改址 | M16 冻结来源，M15 逐组提交，M27 按组保留状态。ReplaceNodeSubscriptionSource 只消费改址候选。I6-9、E2E-11、21 |
| HOME-09 | M06 路由子页，SetRouteMode、SetSceneRouteMode | M19 判定，M15 核对实际模式。模拟场景不增加权限。B05-7、B06、E2E-07 |
| HOME-10 | M06 重试与 SetFallbackPolicy | M31 观察，M17 按需核验，M15 经 M19 仅在授权组内选择。U15-10、U17-6、B06-2、E2E-06 |
| HOME-11 | M06 暂停，PauseConnection、ResumeConnection | M15 校验当前暂停标识，M12 从快照重建。I1-4、E2E-14 |
| HOME-12 | M06 离线，M31 观察网络 | M15 判断取消和单次重连，M17 暂停测速。I6-7、E2E-06 |
| HOME-13 | M01、M05 编辑标题栏，M07 临时批选 | M11 按稳定 ID 持有选择，离页清除。无目录写入、无换线。U01、U05、U07、U11、B01、E2E-16 |
| CONF-01 | M02、M34 预览与提交规则 | M16 校验，M15 只提交目录。U16-1 |
| CONF-02 | M02 启用，ActivateRoutingProfile | M15 核验运行结果后才更新勾选。U02-1、B07-4 |
| CONF-03 | M02 默认，SetDefaultRoutingProfile | M16 区分默认与启用，恢复经 M15 单独确认。U02-2、U16-1 |
| CONF-04 | M02 测试规则，PredictDomainRoute | M15 读取一致版本，M19 判定，返回命中与覆盖，无网络访问。B06-3、E2E-07 |
| DATA-01 | M03 日志，UpdateDesktopPreferences、ListProxyLogs、ListDnsLogs、ClearActivityLogs | M29 按类别和上界清理。M28 独立保存 logRetention，不调度。U03-2、U12、U26、U28-4、I8-5、B07-8、U29-4、E2E-24 |
| DATA-02 | M03 清单，PreviewImport、CommitImport | M32 只读，M18 判同名，M16 仅改演示清单。U18-5、U32-5、E2E-22 |
| DATA-03 | M03、M08 导出与全清，ExportNodeList、ClearAllNodes | M16 经 M22 授权写出。M15 先断开再授权全清。U22-6、B05-7、E2E-17、22 |
| DATA-04 | M03 统计子页，GetTrafficStats | M17 差分，M29 聚合与标记缺口。U17-2、U29-1 |
| DATA-05 | M03 设备传输演示 | 只用样例演示导入路径，复用 DATA-02 的验证，不注册监听。 |
| SET-01 | M04 语言偏好，UpdateDesktopPreferences | M28 保存独立版本，不影响目录。U04-3、U11、U12、U22-5、U28-1、I6-6、B07-8 及桌面三次重建截图。 |
| SET-02 | M04 与 M06 共用延迟测试方法，UpdateDesktopPreferences | M28 确认，M17 从下一批应用。U04、U06、U11、U12、U17、U26、U28、I6-6、B07-7 |
| SET-03 | M04 更新频率，仅偏好 | M28 持久化允许值，无后台调度。U04-3、U12、U13、U26、U27、U28-1、B07-8 及三项频率实窗重开。 |
| SET-04 | M04 其他选项与关于页 | M28 限定偏好字段，关于页为本地导航。U04-2、U10-1、U12、U28-2、I2-1、B07-8、双语实窗失败与重试 |
