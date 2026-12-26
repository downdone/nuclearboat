# 首页 · 单元测试设计

**D26.2 · U01-2**　`logConfirmationFreezesItsCategoryAndScopeUntilDismissed` 检查空授权拒绝、双语 DNS 确认、取消焦点、旧代理日志弹窗失效、重复打开不替换目标。

**D23.2 · U01-2**　`networkWaitIsCheckedWithoutGrantingActiveNodePrivileges` 检查等待时保持勾选、详情及换线不可用，撤销动作仅一次，收回权限后仍等待已确认状态。

**D23.1 · U01-1**　`offlineEmptyCatalogKeepsOnlyLocalImportActions` 核对仅撤下快捷订阅动作时仍保留四行，手动、演示扫码和本地文件可用，不触发自动导入。

**D22.2 · U01-2**　`pausedHomeActionsKeepTheSwitchCheckedWithoutGrantingOnlineSelection` 核对恢复和取消分别转交，撤权后两处禁用，复用控件时保持开关勾选且节点选择不可用。

**D22.1 · U01-2**　`pauseIsIndependentOfReturningToTheSelectedNodeAndClosing` 用 660 × 360 双语窗口验证暂停、切回与取消三个按钮同时完整可见、初始焦点、键鼠各一次交付和关闭回调。

**D21.3 · U01-2**　`fallbackDetailsReturnToTheSelectedNodeAndAllowRevocation` 用 660 × 360 双语窗口核对切回所选节点的按钮和完整可见区域。撤权后退出无提交，重新打开后仅向所选 ID 派发一次。

**D21.2 · U01-4**　`fallbackSettingsHaveTheirOwnRowsAndRestoreTheIntendedTable` 验证开关两态的中英文名称、回车与空格、范围行完整可见、四个模式索引和场景及范围各自的返回焦点。

**D21.1 · U01-2**　`interruptionOffersOneRetryAndOnlyOtherNodesAsAlternatives` 用 660 × 360 中英窗口检查原名、同名候选、分组协议、完整视口、取消焦点及回车改选。撤销后接受旧确认无效，单节点时只可重试原节点。

**D20.1 · U01-4**　`selectedSceneOpensItsEditorWithoutSubmittingTheSceneAgain` 验证已选场景首列禁用、编辑列可聚焦且有独立读屏名称，键盘编辑与鼠标选择各触发一次。非当前场景的映射没有生效标记。

**D16.2 · U01-2**　`removingOneSubscriptionNeverUsesAnUnsavedRename` 核对中英小窗中名称的可编辑状态、删除按钮、正文与确认键完整可见。名称内的占位符文本原样保留，不使用未保存的改名。取消零提交，确认一次。

**D16.0 · U01-2**　`clearConfirmationStatesItsScopeAndRequiresExplicitDeletion` 用中英两种语言核对空目录不弹窗、节点和分组范围完整可见、在线提示先断开及确认键文案。取消与撤销无意图，确认只交付一次。

**D14.1 · U01-2**　`predictionRetriesInPlaceAndOnlyConfirmsTheOfferedSwitch` 双语小窗核对在途禁用及输入清空、错误完整可见、摘要不回显链接、明确点击才交付切回确认。

**D13.2 · U01-1、U01-4**　`directDetailsKeepTheSelectedNameAndHaveNoProxyExit` 核对中英文四行事实，直连无代理出口，旧的上一节点值不能开启切回。小窗无横向或纵向滚动。

**D13.1 · U01-4**　`routingOffersOnlyTheOtherModeAndKeepsTheConfirmedMark` 检查两行内容、初始键盘位置、当前模式不可重复提交、键鼠切换只交付回调，等待快照时保留读屏状态。

**D12.5 · U01-2**　`defaultActionAndRestoreConfirmationHaveSeparateResults` 双语核对小窗中设为默认按钮完整可见，按回车只派发默认设置。恢复弹窗展示目标文件名，Esc 取消与点击确认分别验证。

**D12.4 · U01-2**　`orderedProfileRulesAreReadOnlyAndActivationIsOptional` 在 660 × 360 窗口检查双语配置详情。核对文件名、整块只读规则可见、顺序一致、启用按钮单次交付和无权限时仅能关闭。

**D11.4 · U01-2**　`subscriptionRecoveryReusesAMaskedAddressAndSanitizedSummary` 双语核对 660 × 360 窗口中的只读名称、可见改址按钮、错误行完整可见及重填。预览撤下原地址框，取消只回调一次。

**D11.3 · U01-2**　`batchActionChangesInPlaceAndDoesNotTriggerIndividualRefreshes` 在两个订阅组之间保留同一工具带按钮，核对全更、取消和取消中的状态转换，单组回调始终未调用。

**D11.1 · U01-1**　`refreshStatusOnlyChangesTheTargetSubscriptionHeader` 从更新中转为失败，验证组头时间、重试名称、空格键派发原组 ID、其他订阅副行不变，未装配的全部更新保持隐藏。

**D10.5 · U01-1**　在同一份列表上撤回 HTTP 后只授予在线订阅。确认在线才能触发加号，撤销连接后按钮禁用，未开放其他目录操作。

**D07.5 · U01-1**　首次挂载和复用列表时分别撤回已连接事实、追加权限。两者齐备才接受鼠标新增，核对没有额外授予名称列切换权限。

**D07.4 · U01-1**　在 660 × 360 窗口下，中英文逐项检查初始隐藏、下载 2.48 MB/s、上传 128 KB/s、合法空闲和未知清空。核对辅助名称、完整可见区域、无滚动条和关闭按钮。

**D07.2 · U01-1**　切换连接事实和在线选择权限时复用原列表。名称列回车仅交付一次选择，勾选不提前移动，测速与添加不随选线开放。详情按钮撤销继续由 B02 核对。

**D06.3 · HOME-04**　U01 验证从首页关窗后可显示重试，点击一次仅请求重试，确认后才隐藏窗口。

**D06.2 · HOME-04**　U01-1 在同一开关上把连接动作替换为取消，Ctrl+Enter 只调用当前动作。核对模态不穿透、等待取消时提示移除且开关保持关闭。

**D06.1 · HOME-04**　U01 双语核对只读连接详情唯一可见按钮文字、辅助名称与关闭一次回调。带上一节点的确认与撤销继续由 B02 验证。

**D19.7 · HOME-02**　U01-3 检查两种语言下订阅页隐藏开关、切换为密码节点默认关，按空格选择请求后预览携带新值。660 × 360、996 × 662 来回调整窗口，核对提示与开关可见区域、常规行高、编辑滚动后已选值与 UDP 状态。

**D19.6 · HOME-02**　U01-3 在 660 × 360 的两种语言中检查 Trojan 和 VLESS 的证书域名标题、默认占位、无效输入时可见区域与错误关联。更正后按空格，域名和地址独立交付，预览不出现域名。

**D19.3 · HOME-02**　U01-3 双语检查 660 × 360 下 TLS 固定值与错误行完整可见、只读文字宽度足够、用户名不可用。按空格提交后类型为 Trojan，确认不含端点或凭据。小窗编辑滚动保留 UDP 与收藏，普通尺寸回到无滚动。

**D19.2 · HOME-02**　U01-3 在 660 × 360 双语窗口从订阅切到 Shadowsocks，验证只读方法、密码和缺填提示的完整可见区域。用空格提交后检查确认框只含名称、协议和本地分组。编辑页滚动可见 UDP 与收藏，996 × 662 无纵向滚动，密码框只有已保存占位。

**D16.1 · HOME-07**　`renameDialogChecksTheCurrentNameAndReturnsOnlyOneResult` 在中英文最小窗口下检查原名、禁用保存、取消无交付和确认一次且去掉首尾空白。打开、报错和更正后，输入与错误控件须完整位于真实视口且两轴滚动范围为零，错误宽度能容纳完整文字。

**D10.2、D10.3 · HOME-01、HOME-02**　`bothSubscriptionFormsFitAndReturnToTheCurrentDraft` 检查中英文最小窗口的双入口、输入与动作可见范围、受限失败后重试、摘要两行和无滚动范围。取消不提交，保存期间双键禁用，排队确认与 Esc 不重复交付。

**D12.3 · CONF-01**　`profileUrlFailureKeepsOnlyTheNameAndAllowsRetry` 检查双语错误全文可见、本地错误不读取、受限读取失败后原位重填、编辑区替换为摘要后才可保存。

**D10.1 · U01-3**　`httpsSubscriptionFields` 在快速订阅、普通添加页分别检查空白占位、非 HTTPS 错误全文可见、合法地址掩码及取消后清空。截图前后都检查字段完整可见。快速订阅的两个输入框必须全部落在滚动视口内，横竖滚动条均隐藏且滚动范围为零。两个入口都不能发起远程保存。使用虚构域名，按中英两种语言各记录六张截图，原生窗口目录为 `native-https-fields`。

**D12.2 · CONF-01**　`profileFileErrorAndPreviewNeverShowAnEditor` 核对双语只读错误全文可见、不能确认、已有模态时拒绝覆盖。文件预览只含名称和计数，无输入框，保存仅交付一次。

**D12.1 · CONF-01**　`profilePreviewReplacesTheEditorOnlyAfterValidation` 检查两种语言，鼠标发起预览，失败后键盘重试。错误标签的可见区域必须等于完整矩形，位于外层视口内且尺寸能容纳实际文字，外层滚动条无滚动范围。预览中原编辑框已销毁，名称、规则数、字节数来自传入值。空格保存仅交付一次结果。

**D25.1 · U01-3**　`exportConfirmsFieldsAndShowsOnlyTheFinalCountAndBytes` 检查双语确认字段和数量、0 与 501 拒绝、500 条导出、结果零字节与超限拒绝、1 MiB 成功统计及辅助名称。鼠标确认只发一次意图，键盘关闭结果不再触发写出。

**D24.2 · U01-3**　`demoImportPreviewAndReceiptKeepTheSameFourCounts` 在双语窄窗核对标题、四项计数、改名包含关系和读屏名称。已有模态不能被替换。仅预览可以确认，结果界面关闭不增加提交次数。

**D24.1 · U01-1、U01-3**　`demoListWithoutCommitShowsOnlyTheCountOrAnError` 检查中英文窗口的单数、复数、上限 500、取消与错误。确认操作隐藏并且禁用，按 Esc 关闭。三处入口的取消、回调与弹窗复用另见 U11-4。

**D19.5**　U01-3 验中英文 660 × 360 窗口中可滚动至 UDP 与收藏行，两行中心相距 38 像素。恢复 996 × 662 后滚动范围归零。

**D19.1**　U01-3 以 SOCKS5 发起预览，核对提交中的协议与表单一致。确认框只显示名称、协议与本地分组，排除地址和认证。

**D18.3**　`U01_1_homeShortcutsAndButtonsUseOnlyCurrentActions` 检查已确认方法传至图标，键盘聚焦和点击只触发方法动作。模态和撤回授权时屏蔽该动作。

**D13.0**　离线布局可显示回退、四种模式和两个设置项。未确认状态不显示勾，未绑定的动作不激活。见 `readOnlyRouteDoesNotClaimAnyUnknownPolicy`。

[模块 M01](../../../../src/ui/pages/home/home.contract.md) · HOME-01 至 HOME-12 · 验收设计，框架测试覆盖部分分支

同目录测试文件 `home.unit-tests.cpp`。隔离被测模块，用固定样本和可控替身核对以下输入与输出。

**本轮可执行分支**　D01.1 的 U01-1 核对空目录四行顺序、可用性及鼠标命中，订阅、手动和标题加号意图独立，未绑定时扫码和文件行禁用。已有回归另查 996 × 662 客户区首节点 y=262、完整十行和 660 × 480 尾部位置，U01-3 检查旧类型回调失效和外部名称按纯文本展示。

导航位置、标题动作、连接和节点展示模型 → 标题与内容插槽、带稳定 ID 的选择或导航意图。

D01.3 覆盖 U01-3 添加标题和旧字段失效、U01-4 路由与分组逐层返回。未装配的策略均禁用。场景设置与真实路由留待业务联验。

D01.4 的 U01-1 分别点击连接开关和全测按钮，再按 Ctrl+Enter 与 Alt+T，逐次核对意图。打开模态后从后台按钮及前台按键触发都应为零。原列表重绑后撤回连接、替换全测，切至子页后旧意图全部失效。详情与开关互换可用性时，焦点留在连接行，不触发新的意图。

D01.4 的 U01-3 在预览结束回调中替换编辑器。标题保存按钮虽被复用，旧预览不得将焦点移至新表单的保存。

- U01-1　无未决故障的空目录只装入导入入口。正常目录按连接区、工具带与列表顺序分发插槽，工具带不重复。检查窗口正文插槽仅挂载一份，连续交付同一页也只注册一次列表动作。节点详情与首行连接状态使用不同正文。前者列分组、协议、延迟状态、UDP 与 TCP，后者区分所选、实际出口、路由和时长。均未选线，切回只转交可用的上一节点 ID。
- U01-2　给离线或恢复故障模型，连接区收到对应状态，列表仍收到旧延迟和选择。未自行重连或清空。空目录但仍需归还核查时也保留连接故障插槽。单节点超时时不套用离线展示，认证失败后仍能添加和选择其他节点。多个订阅使用一个全部更新回调，失败恢复只传该组来源。
- U01-3　给添加页模型，标题含返回与保存，M34 进入内容区，不挂载模态。快速订阅时将 M34 放入 M08 正文插槽。切出添加页后模拟旧字段有效性回调，不能启用新页的标题动作。分别从空目录和加号进入，验证手动与订阅字段组独立，文件入口只转交一次选取意图。填入扫码样例后可清空或取消，不触发保存。
- U01-4　分别给全局路由、分组和场景模型，输出对应标题和返回意图。侧栏仍指向首页。连续切换后原根页与子页的返回回调不叠加。

[层内集成](../pages.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
