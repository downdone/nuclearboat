# 桌面单次查询与回复 · M30

**连接详情**　ConnectionDetails.localHttpPort 为当前代次已核实的回环 HTTP 端口，缺省零代表无此事实。不同代次的回复不能覆盖当前连接，控制面端口与密钥不下发。验证 desktop_local_proxy。

**D27.2 · DATA-04**　[流量查询](desktop-queries.hpp) 的 `GetTrafficStats` 绑定查询标识、SDK 实例和今日或近七天。独立回复 `TrafficStatsReply` 同时交付上传、下载总字节数和按时间升序排列的桶。范围由 UTC 起始小时和整小时偏移表示，起点必须对应本地午夜，偏移限 −12 至 +14。今日返回 24 个小时，近七天返回含今日在内的 7 个日桶。无来源时只保留范围，旧查询端口默认返回此状态。存储失败由公开错误表达。

**分时事实**　`measured` 表示有实测值，`gap` 表示该桶存在缺口。两项可同时成立。无实测值时字节数必须为零，两个标志均关闭表示未采集。两方向总量分别核对，拒绝时间范围或求和溢出。验证 U30-3、I5-2、I5-3。

D26.2　空日志页不可附清空授权。未知、过期和已换实例的查询不能返回已清条数。

D26.1　ListProxyLogs、ListDnsLogs 只有查询标识、实例、页长、游标和协议版本。ActivityLogPage 不允许原始字符串，返回值不直接暴露库行号。

D14.1　PredictDomainRoute 绑定实例、配置、目录与运行版本，目的地最多 4096 字节。DomainRoutePrediction 只含规范化主机、规则行、命中、模式与有效策略。无法判定时规则行 0，主机留空。

D13.2　ConnectionDetails.activeNodeId 改为可空。仅直连没有实际代理，selectedNodeId 仍为目标。

**D12.4**　GetRoutingProfile 按目录版本和 ID 返回 RoutingProfileDetails，逐条交付只读规则。旧实现默认回报不支持。

**D11.4**　SubscriptionReplacement 预览与新增共用 HTTPS 检查。回复只有名称、节点数和专用令牌，M12 依请求用途检查令牌。

D07.2　ConnectionDetails 可携带同代且仍在目录中的 previousNodeId，切回走现有 SelectNode。

D06.1　GetConnectionDetails 关联查询、SDK 实例及运行代次，响应仅提供选中目标、实际出口、代次、路由和单调时长。

D19.7　密码协议新增默认关闭的 tcpFastOpen。匿名 HTTP 仅在请求该选项时允许使用显式匿名结构。

D19.6　预览和编辑新增默认空 certificateName，非 TLS 或超限输入无效。

D19.3　TrojanTls 是独立单密码协议，不接收用户名、证书豁免或扩展传输。

D19.2　ManualPasswordNode 的 ShadowsocksAes128Gcm 禁用用户名，密码 1–128 字节，编辑原目标才可传空以复用。未知方法不可受理。

**D10.2 · HOME-01、HOME-02**　`ImportSource` 末尾追加 `SubscriptionSource`，与手动字段互斥。地址沿用 D12.3 的 HTTPS 输入限制。备注和名称过滤各限 128 个 UTF-8 字节，可省略，用户代理限 256 个可打印 ASCII 字节。数量上限为 1–500，默认 500。M18 检查保留名和节点语义。回复只在 `subscription` 中给出组名、节点数和高两位为 11 的令牌。`validSubscription()` 要求组名非空、节点数为 1–500，拒绝混入手动、配置、演示字段。调用方只能释放该令牌。验证 U30-4、U30-5、B05-5。

**D12.3 · CONF-01**　`ImportSource` 末尾追加 `RemoteRoutingProfile`，只传本次预览使用的名称和 HTTPS 地址。输入与旧手动字段互斥。M30 检查名称非空、最多 128 字节且不含路径字符，地址限 4096 字节。拒绝畸形 UTF-8、空主机、用户信息、片段、明文协议、控制字符、错误转义和越界端口。名称规范化与重名判定由目录用例执行，完整目标与逐跳授权由读取端核实。回复沿用 `RoutingProfilePreview`，地址、请求头和规则原文都不进入摘要或公开错误。验证 U30-4、U26-6。

**D12.1 · CONF-01**　`NewRoutingProfile` 是独立来源，名称限 128 个 UTF-8 字节，规则原文限 32 KiB，不得混入节点字段。M18、M19 负责名称与规则语义。回复的 `routingProfile` 仅含专用预览令牌、规范名称、1–512 条规则的计数和实际字节数。`validRoutingProfile()` 要求令牌高两位为 01，普通令牌无效且没有手动名称或演示摘要。配置规则原文不进入回复。文件读取另验 D12.2。验证 U30-4、U30-5。

**D25.1 · DATA-03**　`validRequestResultReply` 按 M14 的规则校验导出终态，原请求成功才接受条数和字节数。拒绝在途、结果过期、请求未知或实例改变时夹带统计。补查不触发重新导出。验证 U30-2。

**D24.4 · DATA-05**　`ImportSource` 末尾追加独立的 `DemoListSample`。只接受同名策略，默认跳过，可选覆盖协议或自动改名。不能指定文件令牌、设备、地址或样例正文，混入手动字段也拒绝。`demoConflictPolicy()` 同时服务清单文件和内置样例，文件仍须非零读令牌。回复沿用 `validDemoNodeList()` 校验，确认只允许演示用途。验证 U30-4。

**D24.1、D24.2 · HOME-01、DATA-02**　`NodeListFile` 预览保留 `ImportPreview.demoNodeCount`（1–500），增加 `demoList` 摘要。手动字段 `token` 无效且 `name` 为空。接收者用 `validDemoNodeList()` 核对摘要令牌高两位为 10，新增、覆盖和跳过合计等于总数，改名数不超过新增数。缺摘要的旧回复不能用于确认。回复不带文件名、节点名、读授权或原文。手动候选沿用既有字段，新增可选值留空。未注入读取端口时仍拒绝文件查询。验证 U30-4、U26-6。

**D19.1**　手动密码节点使用显式 `PasswordProtocol`。SOCKS5 允许双空匿名，编辑留空须由目录确认是否可复用，`EditableEndpoint` 只返回协议和认证存在性。未知类型、半填、混用旧字段均无效。

**D19.4**　手动 VLESS 使用独立输入，旧版 HTTP 字段留空，不能混入手动 HTTP 预览。仅编辑资料可含 VLESS 非秘密选项。验 U30 和 E2E-19。

**HOME-03 补充**　`forEditing` 默认关闭。打开时才附带本地端点与认证存在标记，公开摘要不变。`EditHttpNode` 不能沿用旧版新增命令的明文字段，见 U30、B05。

**D07.1**　`GetNodeDetails` 按本次实例、目录版本与节点标识查询。回复只含分组、摘要和两项可选传输能力。查询句柄不兼作选择命令。U30、B05 和 E2E-19 检验。

**D03.2**　`AuthenticatedHttp` 作为新来源，只在本次输入携带主机、端口、备注、用户名和密码。旧字段留空，禁止混合。校验见 U30 与 B05，回复结构不变。

`contract/desktop-queries` · E01、E03、E06 · 设计契约，已实现离线目录子集。实现范围见[构建与验证](../../../docs/engineering/framework-build.md)

**[离线目录实现](../../../docs/architecture/control-module-design.md)**　手动 HTTP、SOCKS5、VLESS 可以生成真实候选。`PreviewReply` 的手动候选只含 `PreviewToken` 和显示名称，限当前实例、当前目录及五分钟内一次性使用。清单查询单独分派。未装配的规则文件与改址请求由 M26 拒绝。后文保留完整协议目标。

定义一次读取的请求和类型化回复。M12 发起，M26 分派给相应读取者。正常读取异步交付一次结果或 M14 定义的公开错误。读取和通知额度同时耗尽时可在锁外同步拒绝。查询不依赖已建立的订阅，不产生写命令回执和异步终态。

**C++20 边界**　`runQuery` 接收具有独立 `queryId` 的查询值和类型匹配的完成回调。通过具体查询分支确定 `queryName`。回复带协议版本、同一 `queryId` 与实际 `sdkInstanceId`，类型化结果和 `PublicError` 互斥。仅依赖 M14 的公共类型，不引用命令模块、Qt、系统资源或应用实现。跨线程投递拥有数据的值，接收者失效后丢弃迟到回复。

**输入与输出**　`GetDesktopSnapshot` 返回 M14 规定的完整快照。`GetRequestResult` 用原 `sdkInstanceId` 和原 `requestId` 查询一条操作记录，区分 `pending / succeeded / failed / cancelled / expired / unknown / instanceChanged`。结果超出保留期、未找到和实例已变化分别表达，不推测成功或失败。

**D00.3 补查校验**　`validEnvelope()` 校验主版本及必需标识。`validRequestResultReply` 按原查询核对版本、查询 ID、实际实例和请求 ID。查询自身失败的公开错误只通过查询 ID 关联。请求结果中，换实例只允许 `instanceChanged`，同实例不能报告该状态。过期、未知和实例变化均不带执行数据或取消权限。在途和终态分别复用 M14 的 `validPending()` 与 `validTerminal()`。全测携带批次和目标节点集合，全部更新携带批次，单源更新携带来源 ID。M27 保留事实，M30 不创建新请求。

**D00.3 预览输入**　`PreviewImport.source` 缺省时按原手动 HTTP 字段校验。指定来源时手动字段必须保持默认，`RoutingProfileFile` 与 `NodeListFile` 仅使用读授权 `FileToken`，清单另带互斥的同名策略，默认跳过。`SubscriptionReplacement` 必须提供原订阅 ID 与 HTTP 或 HTTPS 地址。这里只核对输入形状。文件授权核销与远程读取范围由后续用例核验，地址和读授权不进入回复。

**导入预览**　`PreviewImport` 不提交目录或启动连接。文件来源只接受宿主签发的 `fileToken`。可提交候选的完整回复含摘要、冲突、有效期和 `previewToken`。改址候选绑定原 `subscriptionId`，隔离清单绑定冲突策略。已交付的候选可显式释放。

**边界与状态**　日志、统计和规则预测分别定义输入范围与回复。数据不可得、有效空集与数值零要可区分。规则预测不访问目标。日志仅返回授权的产品记录，允许清空时另附绑定类别和上界的 `clearToken`。统计查询无清空权限。协议层不存状态，不读诊断缓冲、文件或内核。

**取消与失败**　`runQuery` 返回仅关联该 `queryId` 的 `QueryHandle`。`cancel()` 幂等，普通查询仅停止等待，预览另通知 M16 中止准备并销毁未交付候选。取消与交付只裁定一次，已排队的旧回复须检查接收代次。查询取消不接受 `requestId`，不能撤销已提交的写入。

**集成约束。** `GetRequestResult` 的 `pending` 结果含 `requestId, operationKind, cancellable`，适用时含脱敏目标 ID 与 `batchId`。不得返回原命令体、路径、授权或端点。

[所属层及依赖](../../../docs/architecture/README.md) · [集成协议](../../../docs/architecture/integration-protocols.md) · [单测用例](../../../tests/contract/desktop-queries/desktop-queries.unit-cases.md)
