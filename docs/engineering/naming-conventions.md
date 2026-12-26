# 命名规范

[项目原则 E09](../principles.md) 适用于目录、文件、模块、协议、类型、函数、字段、样式和测试。**名称要让第一次进入仓库的人能准确定位职责。** 接手者不需要从编号、注释或旧对话推断业务含义。

## 01　先定词，再定名

先找现有术语，再写一句职责，最后确定名称。读者应能从名称判断这是哪个对象、负责哪件事、表达意图还是事实。能省略的只有在当前位置已经明确、且省略后不会误解的词。模块名用业务对象和角色，命令用动词和对象，事件用发生过的事实。

| 需要区分 | 采用 | 避免 |
| --- | --- | --- |
| 用户选中与实际出口 | `selectedNodeId`、`activeNodeId` | `currentNode` 同时表示两者 |
| 启用意图与真实状态 | `connectionEnabled`、`connectionState` | 看到 `enabled` 就显示连接成功 |
| 节点订阅与桌面事件 | `RefreshNodeSubscription`、`SubscribeToDesktopEvents` | `Subscribe` 同时处理两类订阅 |
| 默认配置与正在使用的配置 | `defaultRoutingProfileId`、`activeRoutingProfileId` | `profileId` 代指两种配置 |
| 目录版本、计划版本、进程代次、事件序号 | `catalogRevision`、`runtimeRevision`、`runtimeGeneration`、`eventSequence` | 用 `version` 表示所有变化 |
| 载入中、成功、超时 | `latencyStatus` 与成功时的 `latencyMs` | 约定 `-1` 表示超时、`0` 表示待测 |

请求标识 `requestId` 在 `sdkInstanceId` 内去重。`operationId` 关联用户操作及系统自发故障。`changeId` 核查一次写入，`leaseId` 标识系统设置所有权。后两者只在内部使用。完整语义见 [集成协议](../architecture/integration-protocols.md)。

同一个概念沿界面模型、集成协议、SDK、日志和测试使用相同词根。例如节点都用 `node`，路由配置都用 `routingProfile`。第三方协议和平台 API 保留原名，在适配边界翻译。原型已有的 Subscribe 仍是节点类型。

## 02　路径与文件

| 对象 | 规则 | 项目中的例子 |
| --- | --- | --- |
| 目录与模块 | 目录表示稳定职责。普通路径用小写英文，复合词用连字符。页面可直接用与导航一一对应的名词。 | `ui/containers/connection-controls` 组织三行连接控件。`sdk/application/connection-session` 串行提交连接状态。 |
| 职责文件 | 文件名包含模块名与用途，在编辑器按名称就能定位。 | [connection-session.contract.md](../../src/sdk/application/connection-session/connection-session.contract.md) |
| 单测和层内集成设计 | 镜像模块路径，文件名包含被测对象与测试级别。 | [connection-session.unit-cases.md](../../tests/sdk/application/connection-session/connection-session.unit-cases.md) · [application.integration-cases.md](../../tests/sdk/application/application.integration-cases.md) |
| 跨层测试设计 | `编号-依赖方-to-被依赖方.md`，方向按源码依赖定义。 | [B07-sdk-adapters-to-sdk-application.md](../../tests/boundaries/B07-sdk-adapters-to-sdk-application.md) |
| 源码和脚本 | 文件表明主要动作或模型。遵循语言工具链的惯例，保留业务词根。 | `connection-session.hpp` 与 `connection-session.cpp`，测试用 `connection-session.unit-tests.cpp`。`build-handbook.ps1` 构建手册。 |
| UI 容器与样式 | 用用途和状态命名，避免布局位置、主题颜色或创建顺序。 | `connection-controls`、`node-latency`、`is-selected`，避免 `box2`、`green-text`。 |

`README.md`、`AGENTS.md`、`index.html`、构建清单等遵循工具和仓库入口惯例。`UI`、`SDK`、`DNS` 等通用缩写可保留。不得以 `tmp`、`common`、`utils`、`manager`、`misc`、`new2` 等笼统名称掩盖业务边界。添加形容词前先检查能否换用更准确的名词或动词。

## 03　协议和行为

- 协议名指出控制对象，版本独立。例如 `DesktopControl` 的 `protocolVersion` 决定兼容性。端口指明能力，例如 `SystemProxyLease` 体现申请、持有和归还，`NodeLatencyProbe` 只负责延迟探测。
- 命令和事件采用大驼峰，字段采用小驼峰。`SelectNode` 表达选择意图，`NodeSelectionConfirmed` 表达选择已提交，`NodeSelectionFailed` 表达失败。`accepted` 只代表受理。
- 查询显式说明对象和返回范围。用 `ListProxyLogs`、`ListDnsLogs`、`GetTrafficStats`。拒绝 `GetData(type)`、`Execute(action)` 这类只能查实现才能知道行为的入口。
- 值的含义和单位写进名称。用 `latencyMs`、`sizeBytes`、`resumeAtUtc`。布尔名读起来应是一句可判真假的陈述，避免双重否定。条件测试名应含动作、场景和预期，例如 `selectNode_keepsActiveNode_whenProbeTimesOut`。

## 04　C++、Qt 与构建目标

| 对象 | 规则与例子 |
| --- | --- |
| 命名空间与类型 | 命名空间使用小写英文，复合词用下划线，例如 `nuclearboat::sdk::application`。类型按对象和角色用 PascalCase，如 `ConnectionSession`、`ProxyCorePort`、`NodeTreeModel`。不重复把层号写入类型。 |
| 函数、字段、枚举 | 函数与变量用 lowerCamelCase。方法名以动作起始，如 `submitCommand`、`runQuery`。公开字段与枚举的协议拼写不变，内部枚举值采用 PascalCase 并显式映射。私有数据成员用末尾下划线消歧，宏仅用于必要的编译控制。 |
| Qt 信号与槽 | 用 `nodeSelectionRequested` 表达意图，`nodeSelectionConfirmed` 表达事实，处理方法如 `showNodeDetails`。区分选中、激活、展开和焦点。禁止 `button1Clicked`、`dataChanged2` 代替业务语义。Qt 的重写和既定信号保留框架原名。 |
| 文件与目标 | 按[工程目录](../architecture/module-test-matrix.md)用小写连字符命名 C++ 文件。目标从完整路径派生，如 `nuclearboat_sdk_application_connection_session`。端口、实现、单测、层内与层间集成目标名称必须可分辨。 |
| 设计与执行 | `connection-session.unit-cases.md` 指向设计，`connection-session.unit-tests.cpp` 承载未来可执行测试。`B07-sdk-adapters-to-sdk-application.integration-tests.cpp` 保留边界编号和方向。测试方法记录条件与结果，禁止仅用编号。 |

## 05　评审和改名

1. 关掉实现，只看树和签名。要改连接开关间距、查断线恢复或查换线回执，分别应能找到 `connection-controls`、`connection-session` 和 `desktop-events`。
2. 核对同义词与近义词。一个新名字若能同时解释两个不同职责，先消除歧义。注释解释原因、时序和不变量。
3. 改名保留功能与测试编号，同步更改契约、路径、导入、镜像测试和手册。已发布协议、持久化键、错误码要有兼容读取或版本迁移方案，不能直接替换。当前 v1 为未发布草案。
4. 运行 `node tests/verify-design-mapping.mjs` 校验路径、追踪关系与引用。语义准确度由评审人结合业务场景判断。
