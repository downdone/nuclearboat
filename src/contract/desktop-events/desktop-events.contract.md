# 桌面事件、快照与公开错误 · M14

**在线手测**　DesktopSnapshot 末尾的 onlineMeasurementAvailable 缺省为 false。M27 在首次载入时基于显式宿主能力、可测量和可连接三项联合发布。消费者仍须核对当前连接、代次和网络状态，不能借换线或回退推断。验证 U11、U12、双语 desktop_local_proxy。

**D26.2 · DATA-01**　[请求结果](desktop-events.hpp) 末尾可选字段 `clearedLogCount` 只在 `clearActivityLogs` 成功终态存在，零条也须显式给出。待处理、取消、失败和其他操作不得附带该值。日志清理不携带节点、订阅、批次、路由或回退目标，不公开清理令牌和内部活动编号。验证 U14-2、U14-3、I5-7。

**D23.1 · HOME-12**　[DesktopSnapshot](desktop-events.hpp) 末尾的 networkStatus 默认为空，表示尚无观测。接入后分别报告 unknown、online、offline。未知和单个节点失败均不能推断电脑离线。网络状态独立于连接代次、暂停意图与测速值。验证 U14、U27。

**D22.2 · HOME-11**　[resumeConnection](desktop-events.hpp) 用独立请求标识关联提前恢复，在途与终态均不含节点或策略目标。恢复成功、失败或取消都清空暂停标识与时刻。失败阶段为 resume。提前恢复不再附加一条到期恢复事件。验证 U14-4、I5-5。

**D22.1 · HOME-11**　[DesktopSnapshot](desktop-events.hpp) 尾部增加 pauseId 和 resumeAtUtc，缺省均为零。validPause 只允许在 paused 状态同时提供非零暂停标识和 UTC 毫秒截止时刻。此时保留开关开启意图和所选，租约为 none，代次、实际出口、中断标记和连接起始时刻均为空或零。pauseConnection 的在途及终态不携带节点、策略或批次目标。到期结果通过 RuntimeStateReconciled 独立发布。验证 U14-4、I5-5。

D21.2　授权独立于连接状态，结果绑定开关及可选分组。

**D21.1**　interruptedNodeId 对应可重试的原选择，仅在核验中断且已归还后出现。上游核验使用 upstream 事件，不混入内核退出。

**D20.1**　selectedScene 与三个 sceneModes 是用户策略，routeMode 保持生效值。targetSceneId 与 targetRouteMode 由动作类型共同限定。

**D16.2**　删除单组结果以 deleteNodeSubscription 和 targetSubscriptionId 标明对象。其它现存组可处于无所选状态。

D13.2　已启用且路由直连时，activeNodeId 留空。目标、运行代次、租约分别表达。

D13.1　setRouteMode 单独返回 targetRouteMode。模式与配置 ID、节点、订阅等互斥。

D12.5　默认变更的终态以 setDefaultRoutingProfile 和目标 ID 标识，禁止包含源规则或路径。

**D12.4**　activateRoutingProfile 结果仅绑定 targetProfileId，快照以 onlineProfileActivationAvailable 控制在线能力。

D11.1　单组刷新请求必须绑定一个目标 ID。终态只带一个同源结果，明确区分已完成、失败、核查与取消，不能混入批次 ID。

D10.5　onlineSubscriptionAvailable 取决于同时装配的订阅来源和在线重载端口，不从已有订阅组推断。

D07.5　onlineAppendAvailable 只说明宿主支持在线追加。与换线能力独立，缺省关闭，既有端口不隐式获得权限。

D07.4　SubscribeToTelemetry 限定 SDK 实例与运行代次。独立的 ConnectionRateSample 不带可靠事件序号，rates 为空表示基线不足，零速率只来自有效的连续样本。

D07.2　onlineSelectionAvailable 只表示已注入在线选线端口。还需目录可用、已核实连接且持有租约。

D06.1　快照提供 connectionAvailable、connectedAtUnixMs 与 routeMode。可启动取决于装配，实际连接依赖已核验的运行代次、出口与租约。

D10.3　NodeGroup.updatedAtUtc 只随已提交订阅发布。缺省 0，不得以当前时间补齐旧快照。

**D12.1 · CONF-01**　`DesktopSnapshot.routingProfiles` 为按值冻结的摘要，单项只含 ID、显示名称、UTC 秒及字节数。内置配置 ID 为 1，更新时间为 0。默认和启用分别使用 `defaultRoutingProfileId`、`activeRoutingProfileId`，本阶段载入后都指向内置配置。旧快照可省略这三项，缺省为空列表和两个 0。快照不包含规则、原始输入或预览令牌。验证 U14-2、U27-1。

**D25.1 · DATA-03**　`RequestResult.nodeListExport` 仅在 `exportNodeList` 成功时存在，包含条数 `count`（1–500）与实际字节数 `bytes`（1–1 MiB）。不带目标节点、批次、授权、路径或清单。进行中、取消、失败以及其他操作不能附带统计。验证 U14-2、U30-2、B05-7。

**D18.3 · SET-02**　DesktopPreferences 的 probeMethod 表示已确认的下批手测方法，初始化为 Tcp。偏好缺失时不能据缺省值授权。非法方法使整份偏好无效。measurementAvailable 单独表示可提交测量，所选方法尚未就绪时按目标返回 unavailable。

**D26.3 · DATA-01**　DesktopPreferences 的 logRetention 随完整偏好一起发布。Off 表示已确认关闭，缺少 preferences 表示尚未确认。期限枚举越界使整份偏好无效。

**D17.3**　偏好快照追加 vpnReminder、gentlePolicy 和 excludeRoute，仅代表持久化设置。无偏好投影时不可推测三个开关的状态，协议内不包含通知权限或系统设置。

**D17.1、D17.2**　DesktopSnapshot 尾部的可选 preferences 承载已确认版本、语言、配置与订阅及地区数据库的更新频率。三项频率按对象各自独立，非法枚举使整份偏好无效。缺省 preferences 表示尚未确认。偏好更新沿用请求唯一终态，后续回读核实只作为独立同步事实。验证 U14、U27。

**D18.1**　DesktopSnapshot 末尾的 measurementAvailable 只表示宿主已装配测量执行者，默认为假。结果不包含端点或认证字段。

**D08.0**　NodeSummary 测量成功只带正整数 latencyMilliseconds，失败只带 measurementFailure（timeout、failed、unavailable），都空表示未测。TestNodeLatency 的在途结果和唯一终态以批次、目标和原请求关联。取消保留上一次结论，整批完成与每个端点都成功分开判断。字段为末尾可选扩展，同版重编。

**D07.1**　节点摘要附带可选延迟毫秒值，空值表示未测。节点无端点、认证内容和可写授权。当前离线宿主没有探测能力。验证见 U14、U27。

`contract/desktop-events` · E03、E06、E07 · 设计契约，已实现离线目录子集。实现范围见[构建与验证](../../../docs/engineering/framework-build.md)

**[离线目录实现](../../../docs/architecture/control-module-design.md)**　`catalogAvailable` 分开表示已确认的空目录和当前不可写的目录。`catalogVerification` 保留最近一次未明目录提交的原请求标识和只读核查状态，不生成第二个请求终态。`NodeSummary.favorite` 表示已提交收藏。可靠事件按需附 `catalogSnapshot`，以共享只读值保留本次发布后的完整状态。`RequestResult.targetNodeId` 仅附适用的节点 ID，令牌、服务器和端口不进入公开结果。后文保留完整协议目标。

定义公开快照、可靠事件、可合并采样、订阅句柄语义和错误结构。M27 发布，M12 验证与恢复订阅。协议层不维护运行状态、分配序号或保存结果。

**C++20 边界**　本模块定义共同标识、版本、`PublicError`、公开快照、结果和两类订阅值。M13 和 M30 引用这些类型，本模块不反向引用两者，也不依赖 Qt、操作系统、基础层或 SDK。快照和事件拥有全部载荷，跨线程不传借用引用。仅活动的接收上下文可以应用消息。

**框架增量**　`RuntimeStateReconciled` 发布宿主退出核查事实，与用户请求结果共享可靠序号。它不携带用户请求标识，不释放订阅。读取和通知额度同时耗尽时可在锁外同步报告订阅建立失败。

**输入与输出**　`subscribeToDesktopEvents` 绑定 `SubscribeToDesktopEvents`，接收实例和 `afterEventSequence`。同实例从该序号之后补发并继续接收，历史不足或实例改变时返回 `resyncRequired`。`subscribeToTelemetry` 绑定 `SubscribeToTelemetry`。速率和进度可停、可合并，不占可靠 `eventSequence`。每次订阅独立持有仅可移动的释放对象，释放幂等，释放后停止新投递。旧队列中的通知按订阅代次和接收上下文失效。

**快照与结果**　快照以 `sdkInstanceId` 和已包含的最后 `eventSequence` 标记一致范围。区分 `catalogRevision`、`runtimeGeneration`、`runtimeRevision`。保留 `pendingRequestIds`、`recentRequestResults`、独立的 `proxyLeaseState`、暂停期间的 `pauseId`，以及 `groupKind` 和适用于订阅组的 `subscriptionId`。受理后的命令只有一个终态，同一结果可重复投递，补查结果由 M30 定义。`RuntimeStateReconciled` 只更新核实后的事实和版本，不作为原请求的第二个终态。

**订阅组事实。** `RefreshAllNodeSubscriptions` 以一个请求关联 `batchId` 和逐源结论。各源提交独立可靠发布，不能作为批次的第二个终态。快照按 `subscriptionId` 提供 `refreshStatus` 与 `recoveryAction`，同实例保留失败与允许动作至该源更新成功或删除。改名、重排、重试在途和明细过期均不抹除。受限错误不含原始来源。回读清单结果不混入可连接的 `nodeGroups`。

**代理归还**　`proxyLeaseState` 取 `none / acquiring / held / releasing / restored / externalChange / stillOwned / unknown`，与内核运行状态分别表达。归还未确认时不能通过 `off` 暗示已恢复。

**公开错误**　`code, stage, retryable, action, operationId` 必填，`requestId` 只关联用户请求。禁止携带内部租约或变更凭证、原始异常、配置正文和控制地址。旧实例消息不得合入新快照。允许新增可选字段，未知主版本停止解码。

**集成约束。** 在途记录保留操作种类、适用的对象 ID、批次和当前可取消性，供 M30 按 ID 读取。快照无需携带原始命令或敏感授权。

[所属层及依赖](../../../docs/architecture/README.md) · [集成协议](../../../docs/architecture/integration-protocols.md) · [单测用例](../../../tests/contract/desktop-events/desktop-events.unit-cases.md)

**D00.3**　RequestResult 为测量和更新追加批次、脱敏目标与逐源结论。SubscriptionRefreshFact 绑定原请求和批次，按来源提供可靠增量。NodeGroup 以 subscriptionId 区分订阅组和本地组，用 lastRefresh 保留最近一次来源结论与允许动作。批次终态汇总来源，单条事实不能充当整个批次终态。没有文件、预览、清理、写出授权。
