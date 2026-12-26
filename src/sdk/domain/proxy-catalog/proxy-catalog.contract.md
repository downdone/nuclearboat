# 节点身份与目录差异 · M18

**实核 HTTPS 订阅**　parseSubscriptionFeed 在原有大小和取消限制内提取唯一的顶层 proxies 段，跳过空行和整行注释，再交给严格的 parseSubscriptionNodes。其他顶层段不参与连接。段重复、成员不支持或字段不合法时整体失败。验证 U18 和 local_proxy。

**D16.2 · HOME-07**　[compareCatalog](proxy-catalog.hpp) 复用 Delete 差异判定。按原节点顺序给出保留与移除的稳定 ID，即使订阅成员与其他节点交错也不依赖位置推断范围。选择或实际出口属于移除项时要求先断开。组归属由调用方核对。见 U18-3、U18-4。

**D11.1 · HOME-08**　[retainedSubscriptionIds](subscription-nodes.hpp) 只接收同一来源的旧身份和已校验的新成员。受限格式没有可信来源 ID，按协议、主机、端口和账户归并，主机及 VLESS UUID 折叠 ASCII 大小写，用户名区分大小写。名称、显示位置和 HTTP、SOCKS5 密码变化不改变身份。原组或新组有重复身份、旧 ID 重复、空结果或本组失去已选及实际出口引用均拒绝。按输入次序交付原 ID 或代表新成员的零值，不保留借用视图和认证。见 U18-1、U18-2。

D19.6　显式域名为 2 个以上 ASCII 标签，每段至多 63 字节，总计至多 253，末段含字母。

D19.2　validPasswordField 独立校验单个认证字段的 UTF-8、前导 BOM、长度及分隔符。双字段协议继续校验用户名和成对性。

**D16.1 · HOME-07**　[renamedSubscriptionGroup](subscription-nodes.hpp) 对新名称复用订阅公开标签约束，首尾 Unicode 空格修剪后必须可见且与原名不同。仅改变 ASCII 大小写也视为原名。空输入不触发自动命名。由 M16 按同一规则检查其他已提交组，M18 不接收来源、保护包或存储句柄。见 U18-1、B06-1。

新建和改名均拒绝软连字符 U+00AD 与阿拉伯字母标记 U+061C，避免隐藏字符绕过原名或保留名检查。旧库用 `validStoredSubscriptionName` 回读，不改变其他目录字段的校验。`subscriptionNameConflicts` 去除旧名中的两种字符并修剪首尾空格，再与新名称按 ASCII 大小写规则比较。原组可主动改成有效名称。

**D10.3 · HOME-01、HOME-02**　[sameSubscriptionName](subscription-nodes.hpp) 按已规范化的公开组名判重，大小写仅折叠 ASCII 字母，与 SQLite 的 NOCASE 约束一致。保留内部空格及非 ASCII 字节。组名比较独立于节点名称、控制端成员名及认证信息。见 U18。

**D10.2 · HOME-01、HOME-02**　[validSubscriptionOptions](subscription-nodes.hpp) 接收组名、过滤子串与 1 至 500 的上限。两个文本各限 128 个 UTF-8 字节，拒绝畸形编码和控制字符。组名可省略，显式组名修剪首尾 Unicode 空格后必须可见，拒绝本地组保留名、链接、认证标记和 UUID。名称过滤保留大小写及内部空格。

[parseSubscriptionNodes](subscription-nodes.cpp) 在内存中校验完整输入，最多 1 MiB、1 至 500 项。只读单一 `proxies:` 列表，允许 LF 或 CRLF、首部 UTF-8 BOM、空行、一致空格缩进的块映射和单行花括号映射。键为小写固定拼写，冒号后有空格。值为普通标量或单、双引号文本。不接受注释、空值、重复键、别名、锚点、标签、嵌套结构、额外段或未知字段。遇到错误或取消整份丢弃，不对外读取、不产生令牌。

每项必填 `name`、`type`、`server`、`port`。主机与端口按手动节点约束，公开名拒绝纯空白、链接、UUID 和自身明文密码。`http`、`socks5` 可匿名或成对填写 `username`、`password`，不接受 TLS 开启。`vless` 仅允许非零规范 `uuid`、TCP、布尔 `tls` 和 `tfo`，仅开启 TLS 后可选 `flow: xtls-rprx-vision`。各类型均不允许开启 UDP。认证原文仅供 M16 筛选后立即保护，不进入公开投影。见 U18、U16-5。

**D12.1 · CONF-01**　[newProfileName](proxy-catalog.hpp) 校验 UTF-8 公开名称。输入和补齐小写 `.conf` 后的名称各限 128 字节，修剪首尾及扩展名前的 Unicode 空格。拒绝空主名、末尾点、控制字符、路径分隔与非法文件名字符。名称仅作标签，绝不按路径读取。保留主名大小写，`sameProfileName` 仅折叠 ASCII 大小写，内置 `default.conf` 保留。M16 用同一判定检查重名。为 M19 提供 `validRoutingDomain`，复用主机标签约束并排除数字地址及 IPv6。见 U18、U19。

**D24.2 · DATA-02**　[mergeDemoList](demo-list-merge.hpp) 只接收隔离清单、待导入项和单一策略。逐条复验字段，修剪名称两端的 Unicode 空格，清空来源分组。按名称精确区分大小写，同批后续项看到此前结果。默认跳过，覆盖仅替换协议。自动改名从 ` (2)` 起按顺序找首个空缺，必要时仅在完整 UTF-8 字符边界缩短名称，最终不超过 128 字节。改名同时记为新增。输入及合并后的清单各限 500 项，字段或策略无效、合并超量时整体失败，调用方原清单不变。无时钟、令牌或存储能力。见 U18-5。

**D24.1 · HOME-01、DATA-02**　[validDemoNodeFields](demo-node-fields.hpp) 接收 M16 已解码的字段。名称与来源各限 128 个 UTF-8 字节，拒绝畸形编码、控制字符与双向控制。名称必须含非空白字符，来源允许省略或为空。协议只接受大小写完全一致的 HTTP、SOCKS5、Trojan、Shadowsocks 和 VLESS。这些标签仅用于演示清单，不表示内核或实际节点可用。判定无状态，不解析文件、不分配真实节点 ID。验证见 U18-5。

**D19.1**　`validPasswordPair` 为 HTTP 和 SOCKS5 判定双空或完整成对输入。M16 区分匿名新增与编辑保留，领域无保护、读取或网络能力。验证 U18。

**D19.4**　`validVlessIdentity` 只接受非零的 8-4-4-4-12 十六进制格式。无网络和文件访问，验 U18。

**[离线目录实现](../../../../docs/architecture/catalog-module-design.md)**　[validHttpNode](proxy-catalog.hpp) 判定 HOME-02 的手动无认证 HTTP 字段。仅接受 ASCII DNS、标准 IPv4 或裸 IPv6，拒绝内嵌链接、认证样式、畸形 UTF-8 和超限输入。仅检查格式，不发网络请求或确认端点可用性。

`sdk/domain/proxy-catalog` · HOME-01 至 HOME-03、HOME-07、HOME-08、CONF-01 至 CONF-03、DATA-02、DATA-03 · 设计契约，已建立框架。实现范围见[构建与验证](../../../../docs/engineering/framework-build.md)

**职责**　按稳定身份、变更原因和显式确认生成目录差异与约束。输入旧目录、候选、已选与实际出口，输出无副作用的差异、冲突或断开前置条件。

**状态与协作**　无运行状态。根据来源内可信 ID 或无歧义身份判定关联，不用可变显示名作身份。区分默认配置和启用配置。仅返回判定，不调用应用、存储或系统。

**约束与故障**　刷新丢失已选或生效节点、身份冲突、空来源均保留旧目录。主动删除需按范围确认，命中已选或实际出口先断开。删除实际出口不隐式切回另一条路线。

**脱敏清单。** M16 提取 `name, protocol` 和可选的来源 `group` 并拒绝额外字段，M18 校验解码后的字段值。D24.2 仅在隔离清单的本地组内按名称判断冲突，按输入顺序处理同批重复。默认跳过，覆盖协议与自动改名互斥。覆盖不新增条目，改名计入新增。预览与确认使用同一策略，禁止借名称查找真实节点或凭据。

**值与身份**　标准 C++20 纯函数只在本次调用中借用输入，结果用稳定 ID 与独立差异值表达。禁止返回指向候选容器的迭代器、字符串视图或对象地址。身份判定不依赖指针、界面行号、排序位置、当前系统语言或 Qt 的显示名称比较。

[所属层及依赖](../../../../docs/architecture/README.md) · [集成协议](../../../../docs/architecture/integration-protocols.md) · [单测用例](../../../../tests/sdk/domain/proxy-catalog/proxy-catalog.unit-cases.md)
