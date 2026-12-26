# 界面协议客户端 · 单元测试设计

**D27.2 · U12-1、U12-4**　`trafficStatisticsFollowTheLatestRangeInstanceAndReportedOffset` 检查切换释放、错范围、错合计、桶数错误、正负偏移、无来源与迟报。`clearingLogsNeverCancelsALaterStatisticsOrDnsQuery` 检查清空终态晚于新统计或 DNS 请求，以及补同步时撤销旧等待。

**D26.2 · U12-1、U12-4**　`clearActivityConsumesOnlyTheCurrentPageGrantAndVerifiesTheOriginalRequest` 验证未授权、跨类、旧页、拒绝和重复提交，以及两类日志的零条成功、缺口按请求查回。`activityPagesRemainReadOnlyAndBoundToTheirSource` 验证回读缓存首页也轮换本页标识。

**D26.1 · U12-1、U12-4**　`activityPagesRemainReadOnlyAndBoundToTheirSource` 验证按需查询和三页往返，拒绝跨类别翻页与错误回包，区分空、未采集，迟报、重复及跨实例输出不进入当前页，写入次数为零。

**D25.2 · U12-1、U12-4、U12-6**　`clearingAllNodesWaitsForAnEmptyCatalogAndKeepsProfilesAndPreferences` 验在线回退和已断开两种状态下，归还确认后仍等待清空，确认后不可重放，配置和偏好保留。`clearingAllNodesRejectsResidualReferencesAndAnUnchangedCatalog` 验残留空订阅组、运行与回退引用、未推进目录版本的双语未确认反馈。

**D23.2 · U12-1、U12-4**　`waitingNetworkNeedsAnIntactSelectionAndCanOnlyBeCancelled` 验证异常快照拒绝、开关撤销与迟报不重连。`onlyNewRuntimeFactsCanEndNetworkWaitAndFailureUsesTheInterruptionRow` 验证联网通知不代替新代次，恢复与失败分别投影为确认连接、中断行、直连失败或归还待查。

**D23.1 · U12-1、U12-4**　`offlineRevokesRemoteWorkButKeepsLocalSelectionAndConfirmedStop` 核对两种连接态下网络变动、测速保留、远程请求阻断与停止授权。`networkLossRevokesRemoteReadsAndTokensButNotLocalProfileWork` 验证迟回令牌、已预览令牌的撤销，以及本地配置预览保留。`offlinePausedConnectionCanOnlyCancelItsSchedule` 验证暂停计划只能取消。

**D22.2 · U12-1、U12-4**　`restoredPauseOnlyAcceptsTheCurrentInstanceAndPlan` 验证旧计划和同号跨实例均不提交。提前恢复及取消分别查回原请求，确认后拒绝重放。`manualResumeNeedsBothTheCorrectTerminalAndTheConfirmedExit` 验证错终态、无运行事实、取消拒绝和恢复失败的双语反馈。

**D22.1 · U12-1、U12-4**　`pauseUsesOneGenerationAndRestoresOnlyFromVerifiedRuntimeFacts` 覆盖代次错误、重复暂停、回执查回、本地时刻、暂停中禁止写入、恢复后拒绝旧代次。`malformedOrFailedPauseNeverGrantsReconnectOrStartsATimer` 覆盖归还未明、残留出口、空计划和恢复失败，验证双语反馈且无自动写入。

**D21.3 · U12-1、U12-4**　`fallbackKeepsTheSelectedIdAndAllowsAnExplicitReturnOnlyWhileDifferent` 验证同名出口、迟到详情、历史目标、出口组删除授权、手测隔离、切回失败、重试及重复提交防护。`singleRefreshIsGrantedSeparatelyAndCanRetryOnlyTheOriginalSource` 在线改用不同组的回退出口，核对无关组刷新失败和成功补同步时两个身份均不变。

**D21.2 · U12-1、U12-4**　`fallbackPolicyNeedsASelectedNodeAndAConfirmedGroupWithinTheSameRevision` 覆盖离线无选择、在线未授权、旧版本、重复写、当前组、本地组、指定组失效和撤权。`fallbackPolicyRecoversOnlyTheOriginalRequestAndRejectsMismatchedTargets` 检查拒绝、回执目标不符及失步查回，未确认不移动标记，不重发写入。

**D21.1 · U12-1、U12-4**　`interruptedTargetRequiresAnExplicitFactAndConfirmedRelease` 覆盖无标记、目标不符、直连、遗留代次和归还未明。`interruptedRetryAndReselectionUseIndependentCommands` 从重建快照恢复原节点，核对两种单独命令、重复交付隔离、重试成功新代次及改选后仍断开。

**D20.1 · U12-1、U12-4**　`eachSceneCanUseEveryConcretePolicyWithoutChangingTheOtherScenes` 在离线与受控在线分别走完九种映射，核对无权限、过期、重复提交与同策略退出场景。`sceneMappingWaitsForTheMatchingTargetAndReconciledSnapshot` 验证拒绝、目标错误、非当前策略补查和无效快照。

**D16.2 · U12-1、U12-4、U12-6**　`subscriptionDeletionUsesTheWholeSourceAndOnlyStopsWhenAffected` 核对只命中所选、只命中出口、无关组、直连、离线及无所选，篡改范围拒绝。`deletingOneSourceDoesNotAcceptAnotherReceiptOrReplayAnUncertainWrite` 验证回执来源不符及独立核查。单组刷新期间其他组事实仍须相等。

**D16.0 · U12-1、U12-4、U12-6**　`nodeRemovalRetainsTheDirectoryUntilReleaseAndStorageAreConfirmed` 检查过期确认零写入，归还失败、已离线但存储失败及未明后查明未提交均保留旧节点。核对双语错误、禁用状态及重新授权。

**D14.1 · U12-1、U12-5**　`predictionUsesTheActiveProfileAndRejectsMismatchedOrLeakingReplies` 拒绝未启用文件和过长输入，核查查询双版本、取消、版本变化、目标错配、非法模式结果、含链接的主机名与未知目标，写命令计数为零。

**D13.2 · U12-1、U12-4**　`directKeepsTheEntryAndChangesOnlyTheSelectedTarget` 验证直连切换的补查顺序、改选防重与详情。错误出口回读不展示，直连带代理出口或代理缺出口均不确认连接，切回失败保留原值，明确重试成功才恢复所选出口。

**D13.1 · U12-1、U12-4、U12-6**　`routingRequiresTheCurrentVersionsAndAConfirmedModeSnapshot` 覆盖离线、在线无权及授权，拒绝无效模式、同值、过期版本和重复请求。故障后手动重试，补快照先到时入口和详情仍用原模式，查回匹配结果后才移动勾选。错误目标回执不能确认切换。

**D12.5 · U12-1、U12-4、U12-6**　`defaultAndRestoreChangeOnlyTheirOwnMarkAndVersion` 在线与离线验证无效来源、过期双版本、重复点击和默认已启用时拒绝提交。设置默认只移橙点，恢复明确携带 `requireDefault`，失败保留旧勾，重试成功只移蓝勾。

**D12.4 · U12-1、U12-4、U12-6**　`profileDetailsKeepTheRuleOrderAndRejectExpiredQueries` 验证旧回调、错 ID 和原规则顺序。`profileActivationRequiresPermissionAndVerifiedRuntimeProjection` 检查在线能力独立、旧版本与重复输入无效、失败不移勾、离线成功，以及在线新快照先到时只查原请求，原默认和选中节点不变。

**D11.4 · U12-1、U12-4、U12-6**　`replacementRequiresAFailedSourceAndItsOwnPreviewPurpose` 在线和离线分别核对来源授权、用途错误、取消、代次或版本失效、旧候选过期及确认成功，普通订阅动作不能消费改址令牌。`replacementSurvivesSameGenerationEventsAndKeepsANewerFailure` 验证同代轻量事件不撤销预览，较早成功补查不抹去同组新失败。

**D11.3 · U12-1、U12-4、U12-6**　`refreshAllFreezesSourcesAndPreservesEachResultThroughCancellationAndExpiry` 核对全更仅提交一条命令，排除本地组和并发单更。逐源发布成功、失败和未执行，分别送达整批及取消结果，或模拟两者过期。同实例重建后仍只需重试失败组。`restoredBatchUsesOnlyItsVerifiedRequestForCancellationAndStop` 先核验在途批次再取消，独立停止不挤掉原请求。

**D11.2 · U12-1、U12-4、U12-6**　在线刷新时断开，交换两份结果到达顺序，验证不会触发重连、换线、重复更新或重复停止。提交核查时保留已确认的出口，停止受理被拒后可重试，断开不影响未提交时的旧组和时间。普通窗口与关窗两路分别丢弃两份终态，按原请求各查一次，恢复取消的组与已确认断开，关闭中仍保留操作锁。

**D11.1 · U12-1、U12-4、U12-6**　分别在离线与在线投影验证来源授权、双版本、目标、排除本地及重复派发。失败保留时间、选择与收藏，仅原组可见失败。重试成功丢末条事件后，分别以同实例快照历史和原请求查询补齐。补查期间同组有更新的失败事实时，旧成功不得覆盖。窗口重建后按近期结果或组内核查事实恢复等待，覆盖已提交和未提交两种结论，不重复写入。

**D10.5 · U12-1、U12-4、U12-6**　分授 HTTP 和订阅，验证同代预览授权、换代迟到、撤权、禁止以普通节点或配置核销。受理前不能取消，受理后两次点击只发一次取消，目标为原请求。分别以原提交取消及核查中断开后确认已提交收尾，核对新增组时间，迟到取消冲突不覆盖保存结果。

**D07.5 · U12-1、U12-4、U12-6**　核对未授权、租约未明、其他协议与已有节点编辑均不能在线追加。换代迟到和预览后断开仅释放候选。同代确认使用原双版本，受理不增行，双语失败后由用户重试。认证追加核查中断开，按同一请求恢复四行，保留目标且不重连，迟到回执不触发第二写。

**D07.4 · U12-2、U12-3**　检查错误实例、旧代、零号、乱序、重复和跳号样本，区分未知与合法零值。先入队再退订，同代重开只接收新回调，重复释放旧订阅不会关闭新订阅。换代和断开主动释放，未增加目录投影、写入和补同步。

**D07.3 · U12-3、U12-4**　双语模拟外部先选 B、C 收到旧版本拒绝或失败。手动重选 C 才提交新版本，丢末条时分别从快照与 GetRequestResult 找回，旧回执不能修改新状态。快照仍列原请求时用未知回复、未明终态、迟到回复、独立事实逐步检查，已提交与未提交都只写一次。补同步再读原失败不得覆盖核查结论。

**D07.2 · U12-1**　无权限、连接未启用、当前和未知目标均不发在线选择。许可不授权测速、收藏和清空。受理保持原勾选与出口，失败可重试。成功后详情剔除当前及失效的上一节点，切回使用更新后的版本，过期拒绝不预写。

**D06.3 · U12-2～4**　等待时用旧动作尝试普通写入，必须全部失效。归还重试始终为 RetryProxyRelease。模拟故障、断流、跳号及原结果补查，重试在途和恢复期间无重复写入，确认断开仍不恢复写权限。

**D06.2 · U12-1～4**　启动受理前拒绝取消，受理后独立追踪取消和原启动。验证双终态、归还未明、重复激活、原流迟到、重建窗口接回、缺口后按快照结清。内核与守护分开模拟退出，分别检查双语恢复中、未知和可重试状态，旧代详情不能重开。

**D06.1 · U12-1～4**　使用双语端口替身检查无能力、目标失效、受理不点亮、重复触发、失败换选与双版本重试。缺代次、未知租约、出口不在目录均不可点亮。核实连接后仅允许断开，断开命令不带目标或旧版本。跳号后只查询原请求。所选与出口不同、跨日时长、旧代次、路由不符、取消后迟到逐一核对。

D19.7　Trojan 同时传证书域名和传输选项，匿名 HTTP 开启和关闭走各自路径。

D19.6　Trojan 预览含指定域名，随后 SOCKS5 不带域名。

D19.3　相同的单密码输入指定 TrojanTls 后发出独立类型，不能沿用上次的 Shadowsocks 枚举。

D19.2　空密码不发预览，合法单密码不进入扁平 HTTP 分支，读取保持协议值。

D16.1　排除本地组和两种过期版本。仅发送一次带原 ID 的 RenameNodeSubscription，期间仍显示原名。

D10.3　subscriptionConfirmationUsesOnlyTheBoundTokenAndVersions 验证时间与分组身份映射、两次确认只发一条命令以及保存中不预写组。

D10.2　subscriptionSummaryCannotCommitAsNodeOrProfile 验证订阅请求原样交付、取消与迟到后释放、不借手动及配置入口提交、放弃幂等。

D12.3　U12 沿用 profilePreviewCannotBeReusedAsANodeOrByTheNextDialog，分别输入手写和远程来源，取消后再预览，核对旧凭据释放、用户可见字段和真实双版本。

**U12 · D12.2**　取消选择不提交。选择期间撤销则不查询，查询中撤销则释放未核销的授权，迟到摘要仅释放，不能交付 UI 或提交。

**U12 · D12.1**　先取消查询，另开同名输入。交错返回旧、新摘要，旧令牌只释放，节点确认不能消费新令牌。两次配置确认只提交一次并携带原目录与运行版本。

**U12 · D25.1**　用选择期间的序号缺口验证撤权和重同步。核对导出命令绑定目录版本与单次授权，失效不提交，结果不得跨请求。

**D24.4**　`sampleReceptionNeverRequestsFileAccess` 核对模拟来源及覆盖策略，取消只释放预览，不访问文件选择和授权。

**D24.2**　旧窗口撤销后收到有效清单令牌须释放，混合回复既不能冒充清单也不能触发真实写入。确认和释放不得混用，条数 500 的有效回复可达。

**D10.4 · U12-5、U12-6**　[文件选择单测](sdk-client.unit-tests.cpp) 以选择器替身检查两种读取用途、实例、查询号、默认同名跳过和一次交付。非法实例、查询号、用途和过期窗口不启动选择。取消或选择异常不发查询。选择器重入销毁窗口、令牌无效、复核异常、交付拒绝或抛错时仅撤销本次令牌一次，撤销异常不越过界面边界。成功接手后不撤销。双语窗口及实际核销另见[桌面文件选择](../../../e2e/desktop-file-selection.e2e-tests.cpp)。

**D19.5**　U12-5 在双语测试替身中返回历史 xudp 编辑资料。重复以启用值申请新增和编辑预览时，拒绝并回报错误，查询和写入次数不增加。关闭后仅发送原节点编辑预览。

**D19.1**　U12-5 检查匿名和认证 SOCKS5 预览、编辑与详情转译。半填输入、未知枚举、混合 VLESS 不产生请求。无效编辑资料不得带出端点。

**D18.3**　[方法写入](sdk-client.unit-tests.cpp) 断言无效、重复、在途重选均不另写；收到 ICMP 的成功回读后，补同步到旧 TCP 版本不回滚。测量时更换语言和方法，核对行内语言、取消目标，并在补同步中按两个请求身份分别恢复。

**D26.3**　[保留期](sdk-client.unit-tests.cpp) 从 30 天切换至 24 小时，非法枚举、同值、在途多次选择只有一次写，不提前移动勾选。

**D17.2、D17.3**　[频率与开关](sdk-client.unit-tests.cpp) 分别核对单项、偏好版本、非法枚举、禁止乐观回显与重复提交。新窗口继承失败时不产生目录错误。

**D13.0**　在 U12 已有跳号复同步中观察路由入口。补快照期间先撤回查看权限，确认后恢复。见 `coalescesGapAndDropsStaleDelivery`。

**D01.6 · U12-2～4**　[实测入口](sdk-client.unit-tests.cpp) 重建后接回两项等待，倒序回查并插入先到终态。换实例保留相同水位，旧回查和可靠消息均不改变新投影。截止与真实选线联合验证见 E2E-13。

[模块 M12](../../../../src/ui/presentation/sdk-client/sdk-client.contract.md) · E01、E03、E06、E07 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `sdk-client.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

语义调用和短时提交输入 → 受限请求。公开快照、终态与可停的采样 → 脱敏、可供 M11 使用的只读结果。

- U12-1　选线只提交节点 ID、目录版本、运行修订号与请求信封。外部样例中的凭据或控制地址不传入展示结果。使用无 Qt 的接口替身检查请求按值交付，提交与一次性查询分开计数。
- U12-2　未知主版本不调用写命令。断流后更换实例，旧实例的迟到成功不得覆盖新快照。旧窗口已有回调排队时释放订阅，新窗口复用相同序号，旧任务仍被拒收。
- U12-3　可靠序号由 39 跳到 41，重复消息只触发一次同步。速率或进度采样丢失不触发同步。补同步期间交付旧流回调，确认不能推进新游标。可靠流和遥测分别释放。新窗口面对两项待处理请求时逐一补查，不按返回次序绑定取消动作。
- U12-4　遗漏的终态先核对快照，再按需查询请求结果。结果仍未知时结束等待并报告不可确认，不重复发起原命令。令缺失终态为最后一条消息，推进受控时钟验证仍能按原请求核查。另让终态早于受理，等待不得重开。
- U12-5　提交预览后不保留密码、完整链接或绝对路径。确认携带预览令牌，不重发敏感内容。检查串行队列与待处理关联只存非敏感标识，窗口解绑后旧令牌不能提交。
- U12-6　分别在准备中、已见预览与确认提交后关闭。依次只调用查询句柄取消、释放原候选或跟踪已受理的写入。窗口重建后的迟到预览不进入新表单，不产生提交。一次写结果未明后，仅匹配同一请求的核查事实。已提交退出原表单，未提交才允许再次确认。

[层内集成](../presentation.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
