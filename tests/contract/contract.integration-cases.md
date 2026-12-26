# 公开协议层 · 层内集成设计

**D27.2 · I5-2、I5-3**　[独立统计回复](contract.integration-tests.cpp) 用同一桌面快照的实例构造两个范围的查询。先构造七日回复，再构造今日回复，清除原分桶数据后仍可按各自查询标识与范围读取。核对今日起点、合计和缺口与七日最后一个桶一致。错误回复不带统计数据。

**D26.2 · I5-7**　[分页授权与终态](contract.integration-tests.cpp) 从合法 DNS 页取出同类清理授权，组装命令并独立核对受理、事件和查询。清理总数可以超过当前页数，成功必须附带，取消不能附带。无目录投影。

**D22.2 · I5-5**　[重建后的恢复请求](contract.integration-tests.cpp) 只从公开快照提取 SDK 实例与 pauseId，构造提前恢复命令。按新请求查询在途与成功，拒绝相同请求换实例以及原暂停请求的错配结果。

**D22.1 · I5-5**　[暂停与恢复事实](contract.integration-tests.cpp) 从在线快照提取代次，构造五分钟暂停。查询原请求在途及成功结果，从公开快照读回原所选、暂停标识和 UTC 毫秒截止时刻。关闭命令不依赖当前代次。自动恢复使用新代次和独立事件，查询暂停仍返回同一终态。提前恢复命令见 D22.2。

**[离线目录验证](../../docs/architecture/control-module-design.md)**　I5-6 的手动分支核对同一预览可用于构造提交或释放，两者身份彼此独立。文件、改址等授权仍待接入。

验收设计，框架测试覆盖部分分支。组合 [写命令与回执](desktop-commands/desktop-commands.unit-cases.md)、[事件与快照](desktop-events/desktop-events.unit-cases.md)、[单次查询](desktop-queries/desktop-queries.unit-cases.md)。使用固定消息序列检查各类结构能否配对。运行时分派、去重及恢复见 B04、B05。

以 CTest 运行 Qt Test 组合测试。另检查契约目标的头文件及链接依赖，M14 单独可用，M13 与 M30 分别只引入 M14 的公共值。三者均不要求 Qt 或平台适配器。Qt Test 只用于测试可执行目标。

**D00.1**　[独立编译检查](standalone-headers.cmake)为每个头生成仅引用该头的翻译单元。对应单测目标依赖这次编译，检查公开链接方向，禁用预编译头、合并编译和自动元对象生成。

[I5-2 断言](contract.integration-tests.cpp)核对 `RequestResult::validTerminal()`。终态必须绑定有效请求且不可再取消。成功和取消不能附错误，失败必须附带有效且绑定原请求的公开错误。结果若带 `operationId`，该标识必须有效，与失败所带标识一致。在途、过期、未知和实例变化不能作为终态。查询回复与回执的类型互斥在本层检查，M30 无需引用 M13。

- I5-1　同实例同请求的命令、受理与唯一终态可配对。受理不代表提交，新增可选字段不改变匹配。取消与原请求各有自己的标识。先交付终态再交付回执时，两者仍能按实例与请求定位到同一记录。
- I5-2　未知主版本不能形成有效消息。命令拒绝、查询出错与异步失败共用公开错误结构，包含 `operationId`，不含内部异常或密钥。检查各返回类型中成功与公开错误互斥，不使用异常作为跨层接口。
- I5-3　单次查询可直接返回完整快照或错误。以快照的实例与末序号构造订阅输入，返回句柄或 `resyncRequired`，不用写命令回执代替二者。将订阅结果移交新所有者后释放，旧对象析构无第二次释放。
- I5-4　同一请求在可靠事件、近期结果和按原实例查询的回复中，成功、失败或取消的含义一致。结果过期与执行失败可区分。
- I5-5　仅从公开快照提取活动 `pauseId` 与订阅组 `subscriptionId`，足以构造恢复和刷新命令，无需暴露订阅链接。对本地文件再检查一次预览令牌可进入 `CommitImport`，原文件令牌不可直接提交。
- I5-6　构造预览、释放、改址、提交及文件导出消息。按用途检查 `fileToken`、`previewToken`、`writeToken` 与日志 `clearToken` 不可替换。查询取消只关联查询，写入取消只关联写请求。
- I5-7　同一 `RefreshAllNodeSubscriptions` 以一份受理、逐源事实和一个终态配对。即使近期结果为空，仍能从快照取得各组可执行动作。对照九项分项写操作的合法和错范围载荷，结果均不含令牌或敏感来源。

[跨层测试索引](../../docs/architecture/module-test-matrix.md)

**D00.3 取证**　[协议组合](contract.integration-tests.cpp)包含终态先达、原写入和取消独立配对、移动订阅、文件授权用途隔离、混合结果与历史过期后的逐源动作。九项写入的输入范围见 [M13](desktop-commands/desktop-commands.unit-tests.cpp)，跨实例、过期状态等见 [M30](desktop-queries/desktop-queries.unit-tests.cpp)。实际单次回调与取消等待在 [B05](../boundaries/B05-sdk-application-to-contract.integration-tests.cpp) 验证。文件授权核销、改址提交、逐源实际执行仍按后续功能步骤联验。
