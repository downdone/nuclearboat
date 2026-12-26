# 内核适配 · M20

**LocalProxyRuntime**　输入 M15 的已确认成员、模式、凭据读取端和 M33 可达性核查端。独占临时目录、锁定进程和控制通道。回环入口固定或由隔离测试指定，禁止复用他人监听。准备、启动、核实、发布依次执行。热更新失败重装原计划，证据缺失时撤回可用状态。采集只返回代次、序号、单调时刻、累计收发量或缺口。回收前使旧读操作失效。验证 U20 和 local_proxy。

**D27.1 · DATA-04**　[受管流量来源](managed-traffic-source.hpp) 实现 M17 的 `TrafficSampleSource`。会话方串行登记已确认的控制身份，按 `requested` 判断本代是否需要采样，调用 `record` 交付同一份累计字节或断流标记。无需求时不采样，来源本身不启动轮询。每份样本只复核一次完整身份和控制端归属，拒绝无效、旧代、重复或迟到序号，跳号留给 M17 判定。明确断流将不可信字节置零。回调在锁外执行，统计和详情分别退订，最后一项释放才停止需求。换代、归属丢失或结束撤销本代需求，保留代次水位。已发出的回调由接收端再次判旧。验证 U20-5。

**D26.1 · DATA-01**　[受管活动来源](managed-activity-source.hpp) 实现 M29 的 `ActivityLogSource`，默认两类均不可用。按单调增长的运行代次登记代理和 DNS 的独立采集能力。登记和每次写入均核实活动服务、端口与当前受管归属。只接收已确认的 UTC 毫秒、结果与耗时，通过 `validActivity` 核对类别和值后交给 `ActivityStore`。不解析原始访问内容，不把选线、手动测速或诊断记录当作活动。结束时按代次关闭来源，保留代次上界。归属失效时关闭本代，写入失败向调用方返回失败，不重投。受控接入验证见 U20-5。无已确认的来源时不提供日志。

D21.3　编译候选及读回使用 selectorId()，始终检验原选择与临时出口均存在。仅全回环成员的受控计划可签发本代独立候选目标，纯控制计划仍拒绝手测。

**D21.1**　activeExitProbe 与 httpProbe 分别签发本代上游和手测权限。二者共享受管进程撤销与回环限制，任务目的和代次必须与签发时一致。

D13.2　受管计划支持 direct。仍核对端口和两级选择，已配置代理成员不能作为当前出口的证据。

D13.1　编译受管计划中的模式，逐一核实回读模式、有序规则、GLOBAL 到 NB-SELECT 的唯一绑定与成员、选中节点。

**D12.4**　M20 接收受限有序规则，重建内核动作并核查类型、匹配值、目标及顺序。不透传配置段。

**D19.7 · HOME-02**　[计划编制](controller-channel.cpp) 对 HTTP、SOCKS5、Shadowsocks 和 Trojan 启用 `passwordTcpFastOpen` 时只向该成员添加布尔 `tfo=true`，关闭时保留原候选结构。VLESS 始终按自己的 `tcpFastOpen` 写布尔值。若 VLESS 还启用密码协议的选项，整份计划在解包前拒绝。预检与启动使用同一份内存候选。

[受管启动](managed-control.cpp) 从计划保存选中 ID 及其请求值，验证本代监听归属、控制鉴权、规则与组选择后，仅对该成员发一次 `GET /proxies/nb-<ID>`。锁定内核的 `adapter/adapter.go` 会返回 `name` 和布尔 `tfo`。身份不符、值不符、类型错误、缺项或请求失败时拒绝就绪，沿用 M15 的归还与停止许可。控制回读仅验证内核已接收请求，实际协商取决于系统、网络与对端。验证 U20-2 和 [D19.7 回环](../../../../tests/e2e/managed-forwarding.e2e-tests.cpp)。

D08.1　控制请求的本机截止时间以稳态时钟为准。定时器只唤醒请求，提早唤醒需在原截止时间内继续等待。取消优先，关闭的响应不得读回。

**D19.6 · HOME-02**　[compilePlan](controller-channel.cpp) 在解包前逐个检查 `ManagedProxyMember.certificateName`。空值沿用连接主机。显式值只允许 Trojan 或开启 TLS 的 VLESS，须为带点的 ASCII 域名，总长至多 253 字节，每段 1–63 字节，只含英文字母、数字和段内连字符，末段至少有一个字母。地址、空段、尾点和其他非法输入导致整批失败，包括未选中的成员。订阅归属由 M15 和存储端检查。

锁定内核 `adapter/outbound/trojan.go` 的 TCP 路径用 `sni`，`adapter/outbound/vless.go` 的 `streamTLSConn` 用 `servername`。两者将验证身份传给同一 TLS 客户端。默认 Trojan 取 `server`，默认 VLESS 省略该项，由内核拆分服务器地址得到主机。显式身份只写入对应成员的这个字段，保留 `server` 和 `port`，不改变信任来源、校验开关或其他成员。验证 U20-2 和 [D19.6 回环](../../../../tests/e2e/managed-forwarding.e2e-tests.cpp)。

**D19.3 · HOME-02**　[compilePlan](controller-channel.cpp) 将显式 `TrojanTls` 编制为 `type=trojan`、`network=tcp`、`udp=false`。锁定内核对 Trojan TCP 使用 TLS，默认 `sni` 与 `server` 完全一致，沿用内核证书链和主机校验。生产配置没有自定义信任、跳过校验、插件、扩展传输或 UDP 入口。禁止混用 VLESS 选项。解包要求同 Shadowsocks 的单口令约束，协议身份由 M25 与 M22 分别核对，失败不转为其他协议。

仅[受控回环夹具](../../../../tests/support/loopback-trojan.hpp)定义测试友元，复用 M20 私有预检、进程和端口核验。生产环境块严格限制为原六项，保留系统根和内核内置根。Windows 系统证书链构建在临时签发机构场景可能超过内核握手时限。仅上述友元能构造 `EmbeddedRootsOnly`，在[启动隔离回环实例](inspection-process.cpp)时固定附加 `DISABLE_SYSTEM_CA=1`。此实例仍校验证书和主机，使用内核内置根，独立测试对端的根只在特定测试候选中交给本次内核。禁止修改系统信任。

测试仅按本代已核实的控制通道读取受限警告，保留证书错误类别，禁止输出内核原文。所有停止均经 M15 核验归还并签发许可。验证 U20-2 和 [D19.3 原生回环](../../../../tests/e2e/managed-forwarding.e2e-tests.cpp)。

**D19.2 · HOME-02**　[compilePlan](controller-channel.cpp) 仅将显式 `ShadowsocksAes128Gcm` 成员编制为 `type=ss`、`cipher=aes-128-gcm`、`udp=false`。不传用户名、插件、多路复用或 UDP 封装，两个选择组继续禁用 UDP。所有成员先核对协议，拒绝未知方法、混用 VLESS 选项或缺失保护包。每个 Shadowsocks 成员仅接受一次成功的同步解包，用户名须为空，口令按 UTF-8 计 1 至 128 字节，拒绝前导 BOM、CR、LF、NUL 和无效编码。

沿用受管内存候选和匿名管道，口令不进入启动命令、配置文件、公开结果或日志，最终写入管道后清理候选。Windows CNG 测试上游仅链接到[受控回环用例](../../../../tests/e2e/managed-forwarding.e2e-tests.cpp)，实际转发由锁定内核承担。验证 U20-2 和 D19.2 回环正反例。此次不开放订阅导入、插件、UDP 或系统接管。

**D10.3、D11.1 · HOME-01、HOME-02、HOME-08**　[compilePlan](controller-channel.cpp) 编制目录时，允许一次订阅写入同一目录版本的多个成员。刷新可能移除前置节点，按历史可发出的编号上限 `1 + (目录版本 - 1) × 500` 检查，饱和至有符号 64 位上限。成员 ID 仍须为严格递增的正数。所有身份和选中引用在凭据解包前复核，保持稳定的成员名和顺序。此约束不触发进程启动、重载或连接。见 U20-2。

**D19.5 · HOME-02**　受管回环 HTTP 入口只承载 TCP。编译候选前核对所有成员，任一 VLESS 启用 XUDP 就拒绝整份计划，不解包任何凭据。HTTP 不传 UDP 字段，SOCKS5 与 VLESS 传 `udp=false`，不传分包编码。根据锁定内核 `adapter/outbound/singmux.go` 的 `SupportUDP`，多路复用还须指定 `only-tcp=true`。两个受管 `select` 组均传 `disable-udp=true`，独立控制夹具不变。认证回调只提供字符串，不能改写协议或入口。U20、I8-1 与[受控转发](../../../../tests/e2e/managed-forwarding.e2e-tests.cpp)分别验证候选、存量恢复和同代进程双栈监听。监听快照只证明检查时的状态，不构成 UDP 实流证据。

**D19.1**　受管成员声明 SOCKS5 时显式编译为 `socks5`。匿名不带凭据，有保护包时只接受一次完整解包。U20 验证配置，managed-forwarding 以受控上游分别核对匿名、认证与错密，错密不得进入目标。

**D08.1 · HTTP 单测**　`ManagedControl::httpProbe` 仅在启动者线程取得本代只读执行端，独占会话的状态保持原样。输入由装配授权回环探针端口，M17 提供手测身份、节点 ID、目录版本、截止与取消。工作者只持进程同步权，前后验证存活与监听归属。仅向已显式启用回环入口的单个回环成员签发，排除控制、入口和上游端口。停止先撤销、唤醒并等调用退出，再回收。调用方取消后不采纳结果，已经发出的目标请求可能持续到内核截止。对本代已载成员调用 delay，禁止跟随重定向或传递控制凭据到目标。失败无毫秒、无重新选线、无子进程启动。交叉验证见 U20、I8、B07 与受控转发套件。

**D19.4**　`ManagedProxyMember.vless` 要求有效 UUID、明确传输选项与绑定成功的凭据读取。Vision 不接受无 TLS 或额外多路复用。U20 校验结构，managed_forwarding 校验真实回环 TCP。

**D05.2**　bindLease 只绑定当前已验证服务的代次和实际双端口。绑定后拒绝空租约回收，必须核销同一 LeaseBinding 的 ReleasedLeasePermit。原生 managed_forwarding 以真实进程和设置替身验证许可移交前的端口重新引用。

**D04.2**　显式 HTTP 路径只接受单一 127.0.0.1 测试上游。读取同一份 IPv4 监听表，两个不同端口必须均为本进程独占回环，其他自有 TCP 和 UDP 监听一律拒绝。仅控制端成立且 HTTP 监听失败时交回仅含控制入口的身份，由 M15 决定回收和重试。U20、managed_forwarding。

**D04.1**　[forRouting](managed-control.cpp) 在同一工作线程构造受限计划。凭据只同步解包，预检与启动复用同一缓冲，写入后清理。未找到所选稳定 ID、认证材料失效或规则不支持即拒绝。不得调用控制夹具的重载与换线。U20、I8 和 managed_control。

**D02.3**　[控制实现](controller-channel.cpp)把类型化修改映射到内部固定路径，重载只使用本地构造的控制候选。验证规则末项、模式、关闭的数据入口、GLOBAL 的唯一成员、NB-SELECT 的成员顺序与实际选择。禁止外部调用方传入 URL、JSON 或控制密钥。

**D02.2**　[ManagedControl](managed-control.hpp) 只使用内部控制候选，专属 Job 与排空线程。控制入口仅允许本代进程唯一的 IPv4 回环监听。每次请求前后复核进程句柄和 IPv4、IPv6 TCP 与 UDP 归属。[控制通道](controller-channel.hpp) 只运行在独立工作线程，要求匿名访问被拒，带凭据版本与入口状态回读一致。故障不跳转、不推断连接。进程退出仍须确认资源回收。

**D02.1**　[IsolatedCore](isolated-core.hpp) 接受一个独立空目录，按任务分配唯一标识。版本、预检、无监听短时启动共用[进程实现](inspection-process.cpp)。只允许锁定映像和内置候选。端点查询权限不足时在创建前拒绝。自然退出记录状态，主动回收需核销对应身份与用途的许可，终止前复查自有进程监听。该对象由核查宿主持有，必须长于每次请求和失败后的复核。仅独立测试装配。

`sdk/adapters/proxy-core` · HOME-03、HOME-04、HOME-05、HOME-08、HOME-09、CONF-02、DATA-01、DATA-04 · 设计契约，已建立框架。实现范围见[构建与验证](../../../../docs/engineering/framework-build.md)

将应用层的受限运行计划转换为指定内核的操作，并读回真实状态。实现 M15 的 `ProxyCorePort`、M17 的 `NodeLatencyProbe`（仅 HTTP）和 `TrafficSampleSource`、M29 的 `ActivityLogSource`。各调用方只得到对应能力。

**输入与输出**　接收受管节点、模式、规则、预期版本和本次变更标识。返回进程代次、监听归属、选择组成员与模式等回读事实。原始控制响应、密钥、完整配置和进程句柄留在适配器中。只使用应用端口的数据类型，不导入 UI、领域模型或公开协议。

**持有状态**　只持有本次自有进程、受限控制通道和采样流。按 `runtimeGeneration` 隔离进程，按 `changeId` 关联运行变更。HTTP 测量仅对已就绪且含目标节点的内核执行，能力缺失时明确返回不可用。流量返回带代次和时间的累计样本。活动数据按允许字段过滤，标记来源不可用和缺失区间，不能推断完整 DNS 记录。

**失败与停止**　控制请求返回成功后仍要核对实际结果。回读不符或写后超时返回未确认及已知事实，由 M15 决定重查或补偿。取消不能证明写入未发生。禁止自行重载旧计划、切线、启动测速专用代理或修改系统设置。M20 是唯一停机许可消费者，完成后经装配回调报告本代回收结果。未接管分支仅在确认从未写入时允许空租约。仅接收 M15 经 M21 最终复核后移交的一次性 `stopPermit`，对服务验证 `leaseId`、`runtimeGeneration` 与 `endpointReference=absent`，过期或重复许可不能终止新进程。M20 不调用 M21 或自行推断系统归属。进程意外退出时上报事实供 M15 核查租约。

**Windows 进程所有权**　M20 独占每代进程与专属 Job，禁止把常驻内核托管给窗口子对象或 `QProcess`。预检与启动按[内核契约](../../../../docs/architecture/mihomo-integration.md)核验锁定副本，通过 `CreateProcessW` 显式指定绝对程序路径、独立工作目录、受限环境和按 Windows 规则编码的参数。显式构造最小环境，不继承 `CLASH_*`、脚本或代理变量。用[创建属性](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-updateprocthreadattribute)在创建时绑定 Job，继承列表仅列子进程端的标准管道。无法建立受管关系则启动失败。配置通过标准输入写完并关写端，异步排空两路输出。句柄由代次内的 C++20 RAII 对象持有，Job 的最后句柄不能在正常路径上先于许可关闭。

**本地控制通道**　只连接本代进程已核验归属的回环控制端口。标准输出的地址只作线索，核对本代进程句柄和监听归属后才发送首个带密钥的请求。伪造地址、进程退出、归属不符或无法确认均拒绝，不探测其他端口。使用 M20 专属 Qt Network 管理器，显式设置 [NoProxy](https://doc.qt.io/qt-6/qnetworkproxy.html#ProxyType-enum) 和 [ManualRedirectPolicy](https://doc.qt.io/qt-6/qnetworkrequest.html#RedirectPolicy-enum)，任何重定向均失败。鉴权仅用于本代控制请求。管理器与回复在所属事件循环操作，应用侧只收到带原关联标识的 C++20 完成值，禁止共享 M32 的请求状态。

**集成约束。** 短时 `-v`、`-t` 分配独立 `inspectionProcessId` 和 Job，不能替换常驻服务代次。正常退出只回收本任务，主动停止仅接受 M15 签发的本任务空租约许可。监听归属按实际进程核实，不按候选端口推断。未明保留资源并返回事实。

[所属层及依赖](../../../../docs/architecture/README.md) · [集成协议](../../../../docs/architecture/integration-protocols.md) · [单测用例](../../../../tests/sdk/adapters/proxy-core/proxy-core.unit-cases.md)
