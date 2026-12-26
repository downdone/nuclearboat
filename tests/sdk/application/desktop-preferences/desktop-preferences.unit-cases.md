# 桌面偏好管理 · 单元测试设计

**D18.3**　`staleProbeConfirmationCannotChangeTheNextMethod` 核对旧版本和迟到的上一项回读都不能改变下一批方法。

[模块 M28](../../../../src/sdk/application/desktop-preferences/desktop-preferences.contract.md) · SET-01 至 SET-04、HOME-05、DATA-01、E02 · 验收设计，框架测试覆盖部分分支

Qt Test 用固定偏好版本和可延迟回读的存储替身记录提交字段及发布值。只检查 M28 可见的结果，不读取页面。

- U28-1　修改语言只推进偏好版本，节点预览仍有效。模拟回读在提交后延迟，读回确认前不发布新值。配置、订阅和 GeoLite2 逐项改频率，四档合法值均需核对整行，错误回读和非法枚举不改变已确认值。
- U28-2　三开关分别切换，回执若篡改更新频率则整行拒绝。请求混入系统代理地址时整次拒绝，不部分写入。分别注入未知字段和不支持的枚举值，存储调用次数保持为零。
- U28-3　写入失败时保留原测试方法。再投递旧版本的成功回读，检查已确认偏好与对外发布次数均不变。
- U28-4　依次保存并回读 `off / hours24 / days7 / days30`，每次只推进偏好版本。未知枚举值或旧版本不写入。观察调用范围只有偏好存取与发布，不调用日志清空。

[层内集成](../application.integration-cases.md) · [质量要求](../../../../docs/architecture/diagnostics-and-testing.md)
