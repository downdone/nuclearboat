# 行布局 · M09

`ui/components/list-row` · SYS-02 · [D01.1](../../../../docs/product/delivery-sequence.md#d01-1) 交付单行与双行布局及纯文本绘制。实现范围见[构建与验证](../../../../docs/engineering/framework-build.md)

按照给定样式排列前导图标、主行、数据副行和尾部插槽。

**输入与输出**　纯文本、可见标记、插槽和宽度约束 → 单行或双行的几何布局与独立命中区域。

**允许依赖**　只使用视觉参数和注入的插槽。尾部控件由容器装入，不导入 M10 或业务模型。

**状态与边界**　无持久状态。标准行高 38 px。带图标的行正文和分隔线起点为 41 px，主副行行高分别为 17 和 14 px。容器按事实副行是否存在传入 `hasSubtitle`。整块文字按实际行高之和垂直居中，余下的单个像素留在下方。

**几何与绘制**　[D01.2](../../../../docs/product/delivery-sequence.md#d01-2) 的 `ListRowLayout` 先按逻辑像素保留尾部矩形，再计算前导区、文字区和焦点框。静态行装入独立尾部控件时，`leadingArea()` 覆盖从行首到尾部前一像素的区域，`trailing` 从下一像素起算。委托绘制时只消费单元格展示值和可用宽度，分隔线与主行共用横坐标。两行文字按当前画布各自的字体度量截断。组件不持有模型索引、业务 ID 或事件分派权。

**失败处理**　名称和副行分别截断，保留独立可点击的尾部区域。没有数据副行时不补解释文字。外部文本中的尖括号和与号按字面绘制，禁止解析富文本或助记键。

[所属层及依赖](../../../../docs/architecture/README.md) · [页面装配](../../../../docs/architecture/desktop-ui-composition.md) · [集成协议](../../../../docs/architecture/integration-protocols.md) · [单测用例](../../../../tests/ui/components/list-row/list-row.unit-cases.md)
