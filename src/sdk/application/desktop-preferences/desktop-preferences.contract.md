# 桌面偏好管理 · M28

**D17.2**　沿用三项独立更新频率，M28 校验三列合法性及版本。请求只允许改动一个目标，提交须匹配完整回读。M22 复用同一行和短事务，B07-8 覆盖重开、过期与目录不变，不调用下载或调度。

**D17.1**　[PreferenceStore](preference-store.hpp) 使用非零独立版本。首次建表使用英文，已有偏好不改写。M28 校验三个语言枚举和整行其他值，拒绝过期、溢出及回读不符。只允许 M26 用当前值复制一份再替换语言，不能借请求改变目录、线路或测量方法。验证 U28、I6-6、B07-8。

`sdk/application/desktop-preferences` · SET-01 至 SET-04、HOME-05、DATA-01、E02 · 设计契约，已建立框架。实现范围见[构建与验证](../../../../docs/engineering/framework-build.md)

**职责**　管理语言、测量方法和基线允许的偏好。只读开关或未来能力不自动变成运行时动作。拒绝借偏好修改路由、节点或系统设置。

**状态与协作**　通过独立 PreferenceStore 按 preferenceRevision 校验和保存允许字段，读回后交给 M27 发布。M26 为新探测批次提取已确认的方法。

**日志保留偏好。** `logRetention` 只接受 `off / hours24 / days7 / days30`，对应关闭、24 小时、7 天和 30 天。只保存与回显，不创建计划、不清理日志。按类别确认清空属于 M29。

**约束与故障**　偏好写入与目录和计划版本独立。非法字段、版本冲突或持久化失败保留最后确认的设置。不读取用户凭据。

**类型与版本**　用封闭的 C++20 字段集合表达语言、测量方法、更新频率和允许保存的开关。校验整个变更集，再按 `preferenceRevision` 写入。UI 标签、翻译器、`QSettings` 和后台定时器不属于本模块。异步回读须匹配本次变更，迟到的旧版本不得重新发布为当前值。

[所属层及依赖](../../../../docs/architecture/README.md) · [集成协议](../../../../docs/architecture/integration-protocols.md) · [单测用例](../../../../tests/sdk/application/desktop-preferences/desktop-preferences.unit-cases.md)
