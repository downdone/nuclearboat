# 桌面写命令与回执 · M13

**D26.2 · DATA-01**　[清理命令](desktop-commands.hpp) 沿用 `ClearActivityLogs`，只接受代理或 DNS 类别及有效 `ClearToken`。文件令牌和预览令牌不可替代。类别与授权都参与重复请求比对。M29 在执行时核对实例、类别、期限与清理上界。受理不代表已删除。验证 U13-6、I5-7。

**D22.2 · HOME-11**　[ResumeConnection](desktop-commands.hpp) 只携带同实例快照中的非零 pauseId，按普通写命令受理。不能指定新目标、代次或截止时刻。M15 与 M26 核对尚未消费的当前计划。关闭开关沿用 SetConnectionEnabled(false)，可优先取消恢复。验证 U13-4、I5-5。

**D22.1 · HOME-11**　[PauseConnection](desktop-commands.hpp) 绑定非零 runtimeGeneration 与固定 300 秒 durationSeconds。载荷追加到 CommandPayload 末尾，不改变旧命令身份。受理后只凭同一请求的终态判断归还结果。暂停保留开启意图，不占用关闭队列。SetConnectionEnabled(false) 仍可优先撤销恢复。提前恢复见 D22.2。验证 U13-4、I5-5。

**D20.1**　SetRouteMode 在选择场景时必须指定合法 sceneId。SetSceneRouteMode 修改一项映射，只接受已有三种生效模式。

**D16.0**　NodeRemovalConfirmation 固定单组或全量、目录与运行版本、所选、出口及代次。清空只接受无组 ID 的确认。

D13.2　SetRouteMode 接受 direct，切回代理必须校验原所选节点。

D13.1　SetRouteMode 带模式和双版本，配置与全局代理可单独切换。场景使用独立命令。

D12.5　SetDefaultRoutingProfile 绑定目标与双版本，ActivateRoutingProfile.requireDefault 只用于恢复默认。

**D12.4**　ActivateRoutingProfile 携带目标 ID 和预期目录、运行版本，ID 从 1 开始。

**D11.4**　订阅令牌高三位 110 仅能新增，111 仅能改址，优先于下文历史两位规则。改址只绑定订阅 ID 大于 1 的失败组，命令只传令牌与双版本，地址仅可用于预览。

D06.3　RetryProxyRelease 只有命令标记，使用停止保留容量。没有系统值、端口或目标。与 SetConnectionEnabled(false) 的重复判定严格区分。

D16.1　改名拒绝保留 ID、非法名称、缺版本。名称最多 128 个 UTF-8 字节，目录内唯一性由应用在提交前核对。

D10.3　CommitImport.subscription 默认 false，只有 11 凭据和这一标记同时成立才允许写入。其余三种用途的编号、标记及已有调用保持兼容。

D10.2　CommitImport 将原来高位为 1 的演示令牌收紧到高两位 10，11 为订阅保留。仅预览期间拒绝 11 写入。令牌只对本次 SDK 会话有效，无法跨进程沿用。

**D12.1、D24.2 · CONF-01、DATA-02**　`CommitImport.demoList` 与 `routingProfile` 缺省均为假。非零预览令牌的高两位 00 对应手动节点，01 仅配置，10 和 11 仅演示清单。两个用途不可同时指定，须与令牌及双版本共同校验，订阅改址也拒绝配置与演示凭据。用途属于去重比较的命令值。三类候选共用 `ReleaseImportPreview`。M15 在执行时复核版本、用途和时效。验证 U13-4、U13-6。

**D18.3 · SET-02**　UpdateDesktopPreferences 接受 DesktopProbeMethod 的 Tcp、Http、Icmp 三种单项值，须附带已确认的非零偏好版本。TestNodeLatency 仍只接收节点集合、批次与目录版本，不能指定方法、外部地址或内部用途。

**D26.3 · DATA-01**　UpdateDesktopPreferences 单项 change 接受 DesktopLogRetention 的 Off、Hours24、Days7 与 Days30。要求非零偏好版本，写入偏好不授予 ClearActivityLogs 清空权限。

**D17.3**　SetPreferenceSwitch 限于 VPN 提醒、温和策略机制和排除路由三个目标。消息传目标布尔值，重复交付不反转原值。禁止以偏好命令请求运行时操作。

**D17.1、D17.2**　UpdateDesktopPreferences 只带 expectedPreferenceRevision 和单项 change。沿用语言构造方式，另接受 SetUpdateFrequency 的对象与频率。只允许配置、订阅和地区数据库，四档为手动、每 6 小时、每天、每周。拒绝零版本和枚举范围外的值，不能夹带运行字段或任意文本。应用与客户端同版重编，验证 U13。

`contract/desktop-commands` · E03、E09 · [D00.3](../../../docs/product/delivery-sequence.md#d00-3) 消息校验与离线目录子集。实现范围见[构建与验证](../../../docs/engineering/framework-build.md)

**[离线目录实现](../../../docs/architecture/control-module-design.md)**　离线目录写入已提供 `CommitImport`、`ReleaseImportPreview`、`SelectNode`、`SetNodeFavorite`、`ClearAllNodes` 和等待中写入的 `CancelRequest`。释放只需预览令牌，目录变更同时校验两个非零修订号。清空是用户确认当前目录后发出的专用请求。写载荷不接收服务器、端口和备注。后文保留完整协议目标。

定义会发起操作的命令、受理回执与取消目标。M12 依表构造请求，M26 按同一表校验并分派。

**C++20 边界**　`submitCommand` 接收拥有载荷的命令值和一次性回执接收方。以 `std::variant` 的具体分支确定 `commandName`，命令标识、节点标识和令牌不可互换。正常路径异步交付一次回执，拒绝附 `PublicError`。当通知额度也用尽时，只允许在锁外同步交付拒绝或已有回执。只依赖 M14 的公共类型，不引用查询模块、Qt、平台或 SDK 实现。

**输入与输出**　按 [DesktopControl](../../../docs/architecture/integration-protocols.md) 识别命令、版本、实例与请求标识。每个命令有明确的载荷及前置条件。引用目录对象的写入携带 `catalogRevision`，运行计划变更另带 `runtimeRevision`。原节点重试复用开启命令并重新核对目标，关闭同时撤销待恢复意图。主动关闭与归还核查不能因旧计划版本被拒。受理回执只表示接收，拒绝附公开错误，拒绝请求没有后续终态。

**D00.3 消息校验**　[公开头](desktop-commands.hpp)中命令与回执的 `validEnvelope()` 校验主版本、实例及请求。拒绝错误必须有效且指向本请求。只有信封有效且没有错误的回执才满足 `accepted()`。命令另用 `validPayload()` 检查下列字段。双版本指目录与运行修订号均非零。

| 请求 | 可由载荷独立核对的条件 |
| --- | --- |
| `TestNodeLatency` | 非空节点列表，逐个核验节点 ID，另带批次 ID 和目录版本。 |
| `RefreshNodeSubscription`、`RefreshAllNodeSubscriptions` | 都带双版本。单更指定订阅 ID，全部更新指定批次 ID。 |
| `RenameNodeSubscription`、`DeleteNodeSubscription`、`ReplaceNodeSubscriptionSource` | 都带订阅 ID 和双版本。改名排除空名、纯空格与 ASCII 控制字符。改址另带预览令牌。删组与全量清空分别构造。 |
| `SetSceneRouteMode`、`SetFallbackPolicy` | 都带双版本。三个场景只能选配置、代理或直连。回退开启时省略组 ID 限当前目标所在组，指定组须有有效 ID。关闭时不带组。 |
| `ClearActivityLogs`、`ExportNodeList` | 清理指定代理或 DNS 类别并附 `clearToken`。导出带目录版本与 `writeToken`，不接收路径或读取令牌。 |

这些新增命令尚未开放执行。M26 按能力拒绝未支持的写入。后续执行方按[授权范围和结果](../../../docs/architecture/integration-protocols.md)核实版本是否仍有效、目标是否存在、名称是否重名或保留、令牌的实际用途、对象和期限。预览已交付后可用 `ReleaseImportPreview` 释放。查询在途取消由 M30 处理。

**边界与状态**　仅定义结构与校验规则，不持有请求表或调用 SDK。查询由 M30 定义，可靠结果和公开错误由 M14 定义。M26 通过 M27 原子登记请求。相同实例内同 ID 同内容复用处理状态，异内容返回 `REQUEST.CONFLICT`。M27 在本实例存活期间保留已用请求标识，详细结果已过期时返回 `REQUEST.EXPIRED`，禁止按新写入执行。

**取消与失败**　`CancelRequest` 的 `requestId` 与 `targetRequestId` 分离。只允许取消本实例仍可取消的操作。若目标已提交，取消不能改写既有结果。取消与原请求各自独立完成。窗口销毁、回调释放及线程停止信号均不授权撤销已提交结果。未知主版本、未允许的命令、缺失标识及任意控制端地址均在执行前拒绝。

[所属层及依赖](../../../docs/architecture/README.md) · [集成协议](../../../docs/architecture/integration-protocols.md) · [单测用例](../../../tests/contract/desktop-commands/desktop-commands.unit-cases.md)
