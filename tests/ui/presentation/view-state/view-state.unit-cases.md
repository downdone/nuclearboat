# 视图状态 · 单元测试设计

**D27.2 · U11-1、U11-4**　`statisticsReplaceChartAndTotalsTogetherAndIgnoreSupersededRanges` 双语验证按需读取、快速切换、等待撤下旧值、未采集、失败重试、退出后旧回包与换实例，以及返回行焦点。

**D26.2 · U11-1、U11-4**　`logClearKeepsRowsUntilSuccessThenReadsTheSameCategoryAgain` 双语核对取消零命令、在途及失败保留记录、重开后成功回读新行、旧回调和换实例确认失效。

**D26.1 · U11-1、U11-4**　`logQueriesAreScopedToTheCategoryCurrentPageAndInstance` 检查打开才读、独立翻页、重复投递、离页撤销、换实例、跨类别迟报、双语失败重试和焦点恢复。

**D25.2 · U11-4**　`clearingAllNodesRevokesDataActionsAndResetsTheEmptyHomePage` 双语核对删除只交付一次，等待及清空后删除和导出均不可用，旧弹窗失效，回首页显示四行入口，新目录不沿用旧搜索及删除焦点。

**D23.2 · U11-1、U11-4**　`waitingNetworkKeepsTheSelectedNameAndOffersOnlyCancellation` 双语核对等待行、取消开关、撤权及原中断行，只有联网通知时不自动发起连接。

**D23.1 · U11-1、U11-4**　`networkObservationUpdatesOnlyTheOriginalHeaderAndRemoteActions` 两语切换在线、未知、明确离线及未装配，检查原行、全测、组更、全部更新、开关和快捷键，保留本地选择和原测速值。已连接仍可停止。

**D22.1、D22.2 · U11-1、U11-4**　`pauseIsBoundToTheDisplayedGenerationAndRequiresASchedule` 从回退出口打开详情，更换代次并触发旧按钮，确认仅新一代可暂停。双语核对原行空格提前恢复、实例与计划、在途进度、重复点击和快捷键拦截、恢复原选择的展示。

**D21.3 · U11-1、U11-4**　`fallbackUsesTheExitForTheHeaderButTheSelectionForSearchAndReturn` 双语核对顶部回退、详情原名、搜索、定位、点击已选行和详情切回。变更为同名新出口时旧弹窗失效。确认前不提前恢复，恢复后禁止重复换线。

**D21.2 · U11-1、U11-4**　`fallbackScopeKeepsTheConfirmedChoiceAndRestoresTheOriginalFocus` 双语核对开关与范围、空组过滤、本地组名称、组 ID 与双版本、在途禁用、失败保留和重试。场景与范围返回时分别检查模式列表和范围行焦点。

**D21.1 · U11-1、U11-4**　`interruptedActionsExpireOnInstanceVersionOrSelectionChange` 以中英双语和同名节点验证打开、旧实例、目录与运行版本、重绑、选择变化及后台开关隔离。弹窗和开关可各自重试，另选不重连，未确认离线时无入口。

**D20.1 · U11-1、U11-4**　`sceneSelectionAndPolicyEditingKeepSeparateFocusAndConfirmedMarkers` 中英核对两种动作、双版本、在途禁用、勾选与生效分离及三次返回焦点。`predictionRequiresConfirmationAndRetestsOnlyTheHostAfterSuccess` 分别从普通代理及场景代理切回配置。

**D16.2 · U11-4**　`deletingSubscriptionKeepsTheOriginalSourceThroughBothDialogs` 让同名所选和实际分属两组，仅命中实际出口仍提示断开。变更来源或运行代次、重绑及取消均零命令。最后确认一次，首页保留等待和失败重试。

**D16.0 · U11-4**　`onlineDeletionFreezesIdsEvenWhenDisplayNamesAreIdentical` 检查同名节点身份、实例、双版本、代次或授权变化后旧确认无效。仅延迟变化保留弹窗，确认交付一次，等待与可重试状态在数据页反馈。

**D14.1 · U11-4**　`predictionRequiresConfirmationAndRetestsOnlyTheHostAfterSuccess` 检查撤销查询、旧回复隔离、取消覆盖、明确确认切换、等待真实版本、以主机名复测及新结果过期关闭。

**D13.2 · U11-2、U11-4**　`directSelectionKeepsTheConfirmedEntryWithoutAnActiveProxy` 从代理用回车进入直连，确认后返回首页原焦点。改选仅派发目标，回填后详情同时展示新选择、无出口和直连。

**D13.1 · U11-4**　`routingKeepsThePriorChoiceUntilTheCurrentSnapshotConfirmsIt` 在两种语言下验证版本、非当前行回车、在途防重、错误原位重试、成功移勾、断开撤回生效及解除绑定。

**D12.5 · U11-4**　`restoringRequiresConfirmationOfTheCurrentDefaultAndBothVersions` 核对设置默认只派发一次，等待事实时不开恢复。确认框打开后运行版本变化，旧确认无效。取消不提交，重新确认只交付当前双版本和目标，成功后不再允许恢复。

**D12.4 · U11-4**　`activationUsesTheDisplayedVersionsAndWaitsForTheNewMark` 双语覆盖在线授权关闭、切页后忽略已撤销的规则、从详情激活、等待期间不移勾和重复输入无效，收到运行版本及新状态后才更新。详情列禁用后键盘仍定位原文件。

**D11.4 · U11-2**　`replacementOnlyOpensForFailedGroupsAndCancelsStalePreviews` 双语验证在线失败组可从键盘进入详情，相邻组禁用。按来源交付新址，旧版本回调无效，取消与确认各自只派发一次，成功后撤回详情权限。

**D11.3 · U11-2**　`refreshAllCanCancelOnlyTheCurrentBatchAndRetryOnlyTheFailedSource` 双语注入 A 已更新、B 失败、C 待更新。工具带在原位切换至取消，重复点击无效。取消后保留 A 新时间，B 可按原来源重试，C 显示原时间和未执行。

**D11.2 · U11-1、U11-2**　`priorityStopRemainsAvailableWhileTheSubscriptionIsChecked` 双语验证普通忙碌时禁用开关，单组更新和核查期间用鼠标、Ctrl+Enter 分别断开。按下后保持亮灯并显示断开进度，重复输入无效。实际断开后恢复原选中名和熄灯状态，保留组内核查及原成功时间。

**D11.1 · U11-2**　`subscriptionRefreshUsesTheSourceAndKeepsFeedbackOnThatGroup` 用不同的组 ID 和来源 ID 验证在线授权、键盘派发、重复按键、核查、失败和原位重试。中英文均观察到更新状态仅在目标组副行，其他组及全局反馈不变。成功后只显示新时间，撤权后禁用入口。

**D10.5 · U11-1、U11-4**　中英两轮只授权在线订阅，依次模拟失败、受理后单次 Esc 取消及保存。检查进度颜色、原草稿、清空敏感字段、摘要等待、新旧更新时间与原选中。目录先发布时仍等保存终态。

**D07.5 · U11-1、U11-4**　中英文逐次授予追加权限，核对 Alt+N、固定类型和 Esc 释放。双击保存只预览一次，在途有反馈、不开放再次保存。失败重试保留普通字段，新增事实到达后才回首页，原节点保持选中。

**D07.4 · U11-4**　其他模态占用时不订阅。反复打开连接详情，依次关闭、撤销连接、销毁窗口，每次恰好释放一次。旧窗口迟到的未知值不能清空新读数，当前窗口收到未知则立即隐藏。销毁后再送样本不得访问窗口。

**D07.3 · U11-1、U11-2**　双语验证外部选中先到、旧版本提示、人工重新选择、核查和恢复五个状态，分别核对可操作列、勾选、提示及提交次数。

**D07.2 · U11-1**　双语检查名称列授权与等待状态、确认前原勾选不动。上一节点缺失不显示切回，移除时立即撤权，旧确认零写入。重新打开后切回只发送正常选线意图，代次变化关闭详情。

**D06.3 · U11-2**　关闭期间注入更新版本与迟到的结果。普通开关、快捷键及弹窗继续失效，重试不会放行窗口。

**D06.2 · U11-1、U11-2**　中英两轮核对启动前、可取消、取消等待三态。鼠标与 Ctrl+Enter 都只提交一次取消，提交前和撤权后无法重复。确认开关未勾选及取消辅助描述按状态更新。

**D06.1 · U11-1、U11-2**　连接中目录只读，点击顶部等待异步查询。换代、切页取消且拒绝迟到回复，返回首页后新查询分别呈现目标和出口，重复同代快照保留详情，断开后自动撤下。开关和快捷键继续覆盖独立授权、失败及忙碌状态。

**D19.7 · HOME-02**　U11-4 核对密码协议开启值回读和再提交。HTTP 同时更改收藏与快速打开须携带两项完整编辑，保留原节点 ID 和目录版本。VLESS 夹带密码节点开关只读，正常 VLESS 输入只交付其自身开关值。

**D19.6 · HOME-02**　U11-4 验证 Trojan 同域名修改备注不带旧凭据，其他密码协议混入域名时只读。VLESS 只有本地启用 TLS 时可编辑域名，订阅和关闭 TLS 的异常详情无法进入编辑。修改域名重填 UUID 后原连接地址、节点与目录版本不变。

**D19.3 · HOME-02**　U11-4 在 Trojan 行回传 Shadowsocks 单密码协议、混入 VLESS 的详情时只读。匹配 Trojan 时允许编辑，保留原节点身份及版本，修改备注不携带旧密码或用户名，不自动选择。

**D19.2 · HOME-02**　U11-4 以 SOCKS5 和 Shadowsocks 两组数据核验 `passwordEditingRequiresMatchingProtocolAndKeepsTheExistingNodeBinding`。未知类型不得落到 HTTP 编辑器，详情协议冲突或混入 VLESS 选项只读。匹配时修改备注保留原 ID、目录版本和协议，用户名、密码为空，选中节点不变。

**D16.1 · HOME-07**　`subscriptionRenameUsesTheCapturedIdentityAndNeverPrewritesTheHeader` 区分组和订阅 ID，检查两个版本分别失效、动作重绑、连接中禁用、重复确认、失败无预写及成功投影保留时间、选择和测量。

**D10.3 · HOME-01、HOME-02**　`subscriptionSaveRequiresANewGroupAndPreservesTheSelectionOnAppend` 核对首次和追加各一次保存、先到的忙碌快照、无关目录变化、失败恢复、组头时间和折叠、协议副行、无刷新权限、追加后仍显示原选择且不发选择或连接命令。

**D10.2 · HOME-01、HOME-02**　`bothSubscriptionEntriesRejectCancelledAndStalePreviews` 检查快速与普通参数隔离、同版忙碌、重复点击、失败重试、过期版本、动作重绑和销毁后的迟到结果。每次有效取消只交付一次放弃。

**D12.3 · CONF-01**　`profileUrlCancellationAndRetryRejectOldReplies` 用独立网址动作核对同版本忙碌投影、读取中取消、晚到回复、重试、预览后版本变化、有效确认、重绑及销毁。手工新建和本地文件替身不能被触发。

**D12.2 · CONF-01**　`profileFileSelectionCannotOutliveThePageOrReplaceANewerAttempt` 核对选择器重入、取消选择、受限错误、切页后重新选择、旧回复、查询忙碌、版本变化、重绑、重复确认与销毁后回复。文件预览不借用手工编辑动作。

**D12.1 · CONF-01**　`profileValidationRetainsTheEditorAndCommitsOnlyTheCurrentPreview` 检查忙碌时保留表单、更正后拒绝上次回复、取消、运行版本变化、重绑、重复确认与目录回读。检查无动作或 64 份自建配置时加号禁用。`abandonedProfileQueryCannotReopenTheWindow` 验证窗口释放仅取消一次，迟到回复不能重开。

**D25.1 · U11-4**　`exportRequiresTheSameRealCatalogAndOneConfirmedResult` 以导出替身验证演示统计和空组不能授权，1、500、501 条的可用性，取消、目录及运行版本变化、同数量替换、组名变化、重绑和过期确认。选择器重入不再打开新确认，错误、重复回读及离开数据页后的成功均不弹窗。未实际选择文件。

**D24.4 · U11-4**　`sampleReceptionSharesOnlyPolicyAndConfirmationWithFileImport` 分别绑定样例、两种来源和仅文件三种组合。检查默认跳过、改名、切页迟到、在途去重、Esc 取消及重复接收。两次确认分别取得新增与改名结果，未调用文件读取、真实目录确认或选线动作。

**D24.2 · U11-4**　`demoImportPolicyInvalidatesCandidatesAndEachCommitOwnsItsReceipt` 核对新旧动作的分派、默认跳过、切换覆盖与改名、恢复跳过和旧策略回调失效。文件取消与失败无候选，Esc 只释放一次，目录变化后旧确认无效。每次提交只按 SDK 成功结果显示一次，两个连续提交有相同统计时应分别显示。初始快照和重复投影不得弹窗。

**D24.1 · U11-4**　`demoPreviewBelongsToOneSelectionOnTheOriginalPage` 在运行中绑定和撤销文件动作，按空目录、添加页、数据页逐项激活，核对在途去重、用户取消、切换类型、切页、重绑和关闭。使取消回调同步返回，并在新请求开始、弹窗关闭和窗口析构后补发旧结果，均不能再弹窗或提交。

**D19.1**　U11-4 在 SOCKS5 行先返回不匹配的 HTTP 编辑资料，保持只读。再返回匹配资料，编辑备注时保留原节点身份与目录版本，不选线、不带旧凭据。

**D18.3**　`probeMethodSharesOneConfirmationButKeepsTheTwoOriginsSeparate` 在存在测试批次时从首页发起方法更改，拒写不移动勾选，返回恢复图标焦点。从设置进入时无旧错误，确认新值后原行及首页同步，不开始或取消测量。

**D26.3**　`logRetentionSurvivesCatalogRefreshAndDoesNotLeakFailuresToSettings` 检查目录变更不关闭保留期单选页、待确认时重复按键无效、失败保留原勾选、重试确认才换值、返回数据页首行聚焦和设置语言页不显示保留期错误。

**D17.3**　`preferenceSwitchRetainsTheConfirmedValueAndRestoresTheRowForRetry` 核对温和策略机制的提交目标和新值、保存时连按无效、失败焦点留在原行、确认重试后再更改读屏值。双语操作与重启另见桌面联验。

**D17.2**　`updateFrequencyFailureIsScopedToItsOriginalSetting` 验证只提交订阅单项、忙时不移动勾选、失败保留旧值、恢复原入口焦点与切至其他更新项后不残留错误。正式持久化和重开由桌面联合验收覆盖。

**HOME-13**　菜单进入、组内部分选择和全选、折叠展开、完成和取消、版本变化均不发选线或刷新。U11 用固定订阅和正式 qrc 截图。

[模块 M11](../../../../src/ui/presentation/view-state/view-state.contract.md) · SYS-01、SYS-03、HOME-03、HOME-04、HOME-06、HOME-11、CONF-04、SET-02 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `view-state.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

**本轮可执行分支**　U11-1 以同名节点检查详情和收藏，重排不按位置选线，受理不移勾。U11-3 检查搜索、收藏筛选、定位和切页。U11-4 检查取消、晚到候选、失败草稿与目录变化撤销清空确认。

已转译的只读结果、用户意图、当前视图位置 → 页面输入、局部反馈、给 M12 的语义调用。

- U11-1　按名称排序后点击 B，按稳定 ID 交给客户端。只收到受理时勾选不变，确认后再按模型更新。将焦点移到 C 的详情并让回退出口为 D，确认勾选、焦点和实际出口三者独立。分测断开选 B 与在线切回 A，前者仅改变确认目标，后者只用当前可切回 ID。撤回可用性后旧回调无效。
- U11-2　给待核对或归还不明模型，显示原位状态，不自行重试、触发同步或显示正常断开。退出请求只回传给注入回调，未收到完成信号时不生成窗口放行结果。同实例重建给出批次结果过期与一个来源仍失败，保留该组恢复入口，不重发批次。发布待核查时不得根据新目录猜测写入成功。
- U11-3　首页搜索后进入路由再进入分组，连续返回两次分别产生路由与首页模型，保留原搜索、滚动和焦点锚点。更换排序和窗口缩放后，交付原条目 ID、动作与逻辑偏移，不沿用旧行号。
- U11-4　弹窗打开时 Esc 只处理弹窗，再按才处理子页或搜索。切页后保留未结束请求的反馈目标，撤销无用速率展示。重复切入同一页后激活一次快捷键，确保仅一个有效回调。关闭预览只转交本轮放弃意图，过期候选不启用确认，旧回复不重开窗口。

[层内集成](../presentation.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)

D01.2　补充 U11-1 的分组场景。用不同组、来源与节点 ID，检查组刷新交付对应来源，单行测量交付节点，切换折叠后保留其他组，并分别核对更新事实与协议。

D01.3　U11-3 由 B01 实窗验证排序后组、列与逻辑偏移。U11-4 逐次 Esc 验证预览 → 添加 → 搜索，已提交后切至数据页，失败回到首页显示。当前连接样例按关闭、状态撤回、窗口析构分别回收速率观察。

D01.4　U11-1 将焦点置于列表详情，逐项撤回连接和全测能力。覆盖无有效目标、忙碌、目录不可用、解绑、失去断开确认及实际连接回填。禁用时 Ctrl+Enter 不打开详情。U11-2 在一次连接意图内同步回填忙碌，切至数据页后注入失败，核对仅首页显示故障且不自动重发。

U11-4 用回车触发保存，预览时保存禁用。按 Esc 取消后复核实际焦点回到保存，确认进入提交后复核焦点留在可用的返回按钮。
