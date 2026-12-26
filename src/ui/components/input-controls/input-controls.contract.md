# 基础控件 · M10

`ui/components/input-controls` · SYS-02、SYS-03 · 设计契约与断开目录实现。实现范围见[构建与验证](../../../../docs/engineering/framework-build.md)

**交付范围**　[D01.1](../../../../docs/product/delivery-sequence.md#d01-1) 提供独立按钮、受控开关、文本框和只允许预设条目的选择框。长文字按钮按图标剩余宽度截断，保留完整可访问名称。程序回填选择不会生成业务提交。具体输入输出、时序、测试和余项见[界面模块设计](../../../../docs/architecture/ui-module-design.md)。

提供可访问的按钮、开关和输入控件，统一单个控件的鼠标及键盘行为。

**输入与输出**　可用性、可读名称、展示值、错误关联和回调 → 单一控件交互。

**允许依赖**　只使用视觉参数和传入回调。不得导入行布局、容器或业务类型。

**状态与边界**　仅保留交互所需的焦点、按下和输入状态，受控开关值取自上层。全局快捷键不在单个控件内注册。

**固定行图文**　[D01.2](../../../../docs/product/delivery-sequence.md#d01-2) 为 `button` 增加可选的 `PaintLabel` 回调。按钮先绘制背景和焦点，再将本次画笔及只读按钮交给容器绘制前景。回调与按钮同寿命，不能留存画笔。未提供时沿用原有按钮样式。

**Qt 控件**　`InputControls` 为独立按钮、受控开关和文本编辑提供 `QToolButton`、`QAbstractButton` 或 `QLineEdit` 封装。开关交付用户意图，确认值由外部设置。回填时隔离用户动作信号，避免本地先翻转再回滚。图标按钮保留独立的 `accessibleName` 和 2 逻辑像素焦点框。上层只给出错的输入框设置 `accessibleDescription`，错误解除时清空。受控值、禁用状态与可访问状态同步，文字提示不得泄露敏感输入。

**失败处理**　按钮和开关禁用时丢弃点击、回车及空格，恢复可用后不补发动作。下一次有效激活只回调一次。独立图标按钮必须具有可读名称和可辨焦点。

[所属层及依赖](../../../../docs/architecture/README.md) · [页面装配](../../../../docs/architecture/desktop-ui-composition.md) · [集成协议](../../../../docs/architecture/integration-protocols.md) · [单测用例](../../../../tests/ui/components/input-controls/input-controls.unit-cases.md)

D01.3　动作按钮仅在无修饰回车或小键盘回车时执行。Ctrl、Alt 等修饰组合不能在模态中退化成普通确认。窗口快捷键由 M05 分派，U10 验证组合键与普通回车。

**[D01.4](../../../../docs/product/delivery-sequence.md#d01-4)　辅助技术操作**　按钮、开关和 M07 的两类列表共用 `acceptsActivationKey`，仅无修饰且非自动重复的回车、空格可激活，保留小键盘回车。普通空格的按钮按压与释放仍由 Qt 处理。各控件按实例向 Qt 注册可访问接口，随控件销毁。按钮为 `Button`，受控开关为 `CheckBox`。可勾选控件的 `Toggle` 和普通 `Press` 都走 `click()`，只移焦的 `Set Focus` 不提交动作。受控开关只有 `setConfirmed` 能回填显示值和可读的勾选状态。

`InputControls::acceptsInput` 在 GUI 线程核对控件可见性、启用状态和所属窗口。窗口模态限制所属窗口层级，应用模态限制所有后台窗口。调用已经取得的可访问动作时重新检查，不能凭旧接口绕过禁用、隐藏或模态。验证见 [I4-3](../../../../tests/ui/components/components.integration-cases.md) 和 [B03-2](../../../../tests/boundaries/B03-ui-containers-to-ui-components.md)。
