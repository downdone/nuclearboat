# 路由判定与回退选择 · M19

D21.2　零代次或零目标均无权参与回退。

**D20.1**　模拟场景取固定三项中的一项，映射仅返回已有策略，越界无结果。

**D14.1**　routingHost 对 ASCII 域名与 HTTP(S) 网址只取主机名，拒绝地址、用户信息和歧义输入。evaluateProfile 返回首个命中及规则行。effectiveRoute 仅按已确认的策略覆盖。验证 U19、I7、B06。

**D12.4**　evaluateProfile 校验全文件后按域名或标签后缀匹配，返回首条行号和动作。无网络调用。

**D12.1 · CONF-01**　[parseRoutingRules](route-policy.hpp) 对完整规则文本做纯校验。含换行在内最多 32 KiB，最多 512 条。逐行只接受 `DOMAIN,域名,动作`、`DOMAIN-SUFFIX,域名,动作` 和唯一末条 `MATCH,动作`，由 M18 验证 ASCII 域名。动作严格限 DIRECT、REJECT、PROXY。支持 LF、CRLF 和省略最后换行，拒绝空行、多余字段及未支持的语法。成功仅返回条数，失败不保留部分结果，不查询域名、执行规则或修改路由。内置模板为 `MATCH,PROXY` 加一个 LF。见 U19。

**D04.1**　[builtinFinalRoute](route-policy.hpp) 只认启用引用 builtin 与第一版规则，返回按当前目标代理。默认引用只用于恢复。未知或过期版本无判定，不发送请求。U19、B06。

`sdk/domain/route-policy` · HOME-04、HOME-09、HOME-10、CONF-02、CONF-04 · 设计契约，已建立框架。实现范围见[构建与验证](../../../../docs/engineering/framework-build.md)

**职责**　根据已验证的有序规则、配置、选择模式、场景和样本生成受限执行计划或本地预测。未知条件显式返回无法判定。

**状态与协作**　无外部读取。采样时刻、允许的组与策略由 M15 提供。运行编译和本地预测共享支持的规则语义。区分命中规则与模式覆盖，不发起解析或外部请求。

**约束与故障**　只接受 M15 已确认中断且已授权的回退判定。样本须对应有效节点身份、授权组、同一方法与目标且未过期。手测失败、旧代样本和未经确认的路径异常不赋予回退资格。相同延迟按原顺序稳定选择。无可用候选时禁止扩大分组或静默直连。

**确定性**　用标准 C++20 有序值保留规则和候选的原始次序。计算使用显式传入的采样时刻、时效与延迟单位，不读取系统时钟、界面排序或网络状态。先排除无效样本，再按延迟及原序判定。不可判定使用独立结果，禁止用空目标或零延迟代替。

[所属层及依赖](../../../../docs/architecture/README.md) · [集成协议](../../../../docs/architecture/integration-protocols.md) · [单测用例](../../../../tests/sdk/domain/route-policy/route-policy.unit-cases.md)
