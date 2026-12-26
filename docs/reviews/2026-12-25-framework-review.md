# 桌面架构框架独立复核与验证

2026-12-25 · 依据[项目原则](../principles.md)、[桌面软件架构](../architecture/desktop-software-architecture.md)与[开发计划](../product/delivery-sequence.md)。首轮构建和 CTest 完成后，由未参与开发的独立 Agent 只读检查代码、编译清单和链接图。主开发方修正并运行回归，同一复核方再核对修正及补测。

**结论**　复核方确认下列五项修正符合触发场景，当前离线框架范围内未发现新的阻塞项。D00 与 D01 为实现中，完整功能与系统接管未签收。

## 01　问题与修正

| 问题与影响 | 处理 | 回归证据 |
| --- | --- | --- |
| M26 在去重前按容量拒绝。重复的停止会挤掉新的停止请求。 | M27 先查身份和载荷，重复请求共享执行位置。读取、普通写、停止与通知分别限额，保留已有回执。 | [U26](../../tests/sdk/application/desktop-requests/desktop-requests.unit-tests.cpp) 同 ID 连投 65 次，再发新停止，仅执行两次。[B05](../../tests/boundaries/B05-sdk-application-to-contract.integration-tests.cpp) 核对满载冲突与重试。 |
| 退出核查失败，快照仍显示已断开且无租约。 | M27 发布独立核查事件与 `fault / unknown`，不虚构用户请求，不终止可靠流。应用收到成功核查后才能放行。 | [B12](../../tests/boundaries/B12-bootstrap-to-sdk-application.integration-tests.cpp) 核查失败、读取快照、原轮重试和唯一释放。[U27](../../tests/sdk/application/desktop-state-stream/desktop-state-stream.unit-tests.cpp) 验证事件延续。 |
| M12 将补查中的 `pending` 当作未知终态。 | 保留请求标识与计时器，按原请求等候后续终态，区分受理前拒绝、执行失败与未确认。 | [B04](../../tests/boundaries/B04-ui-presentation-to-contract.integration-tests.cpp) 重同步后收到执行中和最终成功，核对仅一次写入。 |
| M11 失去同步后仍开放依赖已断开事实的入口。 | M25 将确认和撤销都传给 M11，切页时读取最新状态。 | [I1](../../tests/ui/presentation/presentation.integration-tests.cpp) 观察入口启用、禁用和恢复。[B10](../../tests/boundaries/B10-bootstrap-to-ui-presentation.integration-tests.cpp) 注入订阅错误。 |
| 二审发现迟到的拒绝回执可能关掉补快照的超时保护。 | M12 结束写请求前检查是否仍有快照等待。迟到的过期快照不得恢复旧投影。 | B04 的 `lateRejectionDoesNotCancelSnapshotDeadline` 按缺口、拒绝、快照超时、过期回复的顺序核对。 |

另补充[真实协议往返](../../tests/e2e/desktop-connection-recovery.e2e-tests.cpp)，M12 向 M26 请求关闭，由 M27 发布可靠结果。注入首次失败、再次成功，确认 UI 线程接收、序号按 1 和 2 推进、重试由调用者发起。另一个分支使用真实 Qt 窗口和无资源会话，验证品牌资源、中文字体、初始快照、关闭意图与最终释放。两者都没有真实出口。

## 02　实际证据与边界

按[构建说明](../engineering/framework-build.md)在 Windows x64 使用 Qt 6.10.2 动态库、MinGW-w64 13.1.0、CMake 与 CTest 3.29.2、Ninja 1.12.0。兼容套件不能通过正式预设的版本校验，实测被拒绝。没有安装或切换系统工具链。

| 验证 | 结果 | 说明 |
| --- | --- | --- |
| 桌面 CTest | 63 项通过 | 34 个模块单测、10 个层内组合、15 个跨层组合覆盖 14 条边、2 个守护进程入口检查、1 个宿主冒烟、1 个二进制依赖检查。60 份 Qt Test XML 中的 96 个测试函数均通过。 |
| 无窗口 CTest | 40 项通过 | 独立构建树，不包含桌面和 UI。37 份 Qt Test XML 中的 65 个测试函数均通过。与桌面测试有交集，不合并计数。 |
| 并发与退出复跑 | 6 项各重复通过 12 次 | CTest 的 M26、M27、B05、B10、B12 和 smoke 标签。 |
| 分层与导入表 | 通过 | 复核方抽查编译命令和 Ninja 链接记录。自动检查守护无 Qt、SDK 层内与 B05 无 Qt Gui、Widgets、Network，桌面无 Qt Test、QML、Quick 直接导入。 |
| 格式 | 通过 | clang-format 21.1.2 检查 `src`、`tests` 的手写 C++ 文件。 |

**环境记录。** 本机 Qt 的 `moc` 报告授权服务不可达。工具返回成功，生成、编译和运行测试均完成。没有修改授权配置。离屏驱动初次截图出现中文缺字，CTest 已指定 Windows 字体目录并加入字形断言。离屏验证不等同于跨显示器、读屏、原生输入和发行环境验收。

**后续边界。** 仍需正式工具链、依赖与部署核验。SQLite、mihomo 转发、系统设置归还、守护握手、持久化、真实网络和性能基线均未测试。测试失败时保留构建树的 CTest 记录，停止使用相应入口。本轮没有安装系统服务、写入代理或迁移用户数据。
