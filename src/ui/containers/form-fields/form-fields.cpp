// M34 · ui/containers/form-fields · HOME-01　仅当前表单短时持有敏感输入，离页或取消时清除。
// 验证　tests/ui/containers/form-fields/form-fields.unit-tests.cpp
#include "form-fields.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "input-controls.hpp"
#include "vless-fields.hpp"

#include <QAction>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace nuclearboat::ui::containers {
namespace {
const auto scanSample = QStringLiteral("https://scan.example.invalid/sample");
constexpr int certificateRow = 4;
constexpr int fastOpenRow = 7;
constexpr int subscriptionRow = fastOpenRow + 1;
// 地址后的四行只在有订阅预览能力时显示，扫码和文件选择始终共用下方动作行。
constexpr int firstOptionRow = subscriptionRow + 1;
constexpr int scanRow = firstOptionRow + 4;
constexpr int factsRow = scanRow + 2;

QGridLayout* createFieldGrid(QWidget* parent, bool rows) {
    auto* grid = new QGridLayout(parent);
    grid->setContentsMargins(rows ? 13 : 0, 0, rows ? 13 : 0, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(rows ? 0 : 6);
    grid->setColumnStretch(rows ? 1 : 0, 1);
    return grid;
}

QLabel* placeField(QGridLayout* grid, bool rows, int index, const QString& name, QWidget* editor) {
    auto* label = new QLabel(name, grid->parentWidget());
    label->setTextFormat(Qt::PlainText);
    label->setStyleSheet(QStringLiteral("color:%1;").arg(theme::control()));
    label->setMinimumWidth(120);
    label->setBuddy(editor);
    editor->setFixedHeight(rows ? 30 : 34);
    if (rows) {
        grid->setRowMinimumHeight(index, 38);
        grid->addWidget(label, index, 0);
        grid->addWidget(editor, index, 1);
    } else {
        grid->addWidget(label, 2 * index, 0);
        grid->addWidget(editor, 2 * index + 1, 0);
    }
    return label;
}

bool isOrdinaryRemark(const QString& value) {
    static const QRegularExpression invalidRemark(R"([\p{Cc}]|://)");
    return !invalidRemark.match(value).hasMatch();
}

bool hasHiddenNameMark(const QString& value) {
    // 软连字符与阿拉伯字母标记不是 Cc，去掉首尾空白后仍可伪装为空名或已有名称。
    return value.contains(QChar(0x00ad)) || value.contains(QChar(0x061c));
}

// 名称比较沿用目录的 ASCII 大小写规则，其余 Unicode 字符保留原义。
QString subscriptionNameKey(QString text) {
    for (auto& ch : text)
        if (ch >= 'A' && ch <= 'Z')
            ch = ch.toLower();
    return text;
}

QLineEdit* httpsEditor(QWidget* parent, const QString& label, const QString& id) {
    auto* editor = components::InputControls::editor(parent, label, true);
    editor->setObjectName(id);
    editor->setPlaceholderText("https://");
    return editor;
}

bool validHttpsAddress(const QString& text) {
    // M34 只做字段检查。M16、M32 仍须复核每次实际读取及跳转。
    static const QRegularExpression forbidden(R"([\p{Cc}\\])");
    static const QRegularExpression boundary("[/?]");
    const auto bytes = text.toUtf8();
    if (!text.startsWith("https://", Qt::CaseInsensitive) || !text.isValidUtf16() ||
        bytes.size() > 4096 || text.contains(' ') || forbidden.match(text).hasMatch())
        return false;
    const auto authority = text.mid(8).section(boundary, 0, 0);
    if (authority.contains('@') || authority.endsWith(':'))
        return false;
    const auto url = QUrl::fromEncoded(bytes, QUrl::StrictMode);
    const auto encoded = url.toEncoded();
    return url.isValid() && !url.host().isEmpty() && url.port(443) > 0 && !url.hasFragment() &&
           !url.authority(QUrl::FullyEncoded).contains('@') &&
           url.host() != "scan.example.invalid" && encoded.size() <= 4096 &&
           !forbidden.match(QUrl::fromPercentEncoding(encoded)).hasMatch();
}
} // namespace

bool validManualRemarkChange(const QString& value, const QString& original) {
    return value.isEmpty() || value == original ||
           (value.isValidUtf16() && !value.trimmed().isEmpty() && !hasHiddenNameMark(value));
}

bool validCertificateName(const QString& value) {
    if (value.isEmpty())
        return true;
    if (value.size() > 253 || !value.isValidUtf16() || !value.contains('.'))
        return false;
    static const QRegularExpression label(R"(\A[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\z)");
    static const QRegularExpression letter("[A-Za-z]");
    const auto parts = value.split('.');
    for (const auto& part : parts)
        if (!label.match(part).hasMatch())
            return false;
    return letter.match(parts.back()).hasMatch();
}

SubscriptionNameFields::SubscriptionNameFields(QString current, std::vector<QString> others,
                                               QWidget* parent)
    : QWidget(parent), current_(subscriptionNameKey(current)), others_(std::move(others)) {
    for (auto& name : others_) {
        // 旧组名可能含有隐藏标记。只清理其他组的比较副本，允许用户更正本组原名。
        if (hasHiddenNameMark(name))
            name = name.remove(QChar(0x00ad)).remove(QChar(0x061c)).trimmed();
        name = subscriptionNameKey(name);
    }
    auto* grid = createFieldGrid(this, false);
    const QString label = uiText("订阅名称", "Subscription name");
    editor_ = components::InputControls::editor(this, label, false);
    editor_->setObjectName("subscriptionName");
    editor_->setText(current);
    editor_->selectAll();
    placeField(grid, false, 0, label, editor_);
    error_ = new QLabel(this);
    error_->setObjectName("fieldError");
    error_->setTextFormat(Qt::PlainText);
    error_->setStyleSheet(QStringLiteral("color:%1;").arg(theme::error()));
    // 空名和重名都只有一行。错误隐藏时也让网格明确计入它和上方间距。
    const int errorHeight = qMax(22, error_->fontMetrics().height() + 4);
    error_->setFixedHeight(errorHeight);
    grid->setRowMinimumHeight(2, errorHeight);
    auto policy = error_->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    error_->setSizePolicy(policy);
    error_->hide();
    grid->addWidget(error_, 2, 0);
    grid->setRowStretch(3, 1);
    connect(editor_, &QLineEdit::textChanged, this, &SubscriptionNameFields::validate);
    setFocusProxy(editor_);
}

void SubscriptionNameFields::setValidityChanged(std::function<void(bool)> changed) {
    changed_ = std::move(changed);
    validate();
}

void SubscriptionNameFields::setSourceActions(bool canRename, std::function<void()> replace,
                                              std::function<void()> remove) {
    editor_->setReadOnly(!canRename);
    auto* grid = static_cast<QGridLayout*>(layout());
    grid->setRowStretch(3, 0);
    int row = 3;
    if (replace) {
        auto* change = components::InputControls::button(
            this, uiText("修改订阅地址", "Change subscription URL"), std::move(replace));
        change->setObjectName("replaceSubscriptionSource");
        grid->addWidget(change, row++, 0, Qt::AlignLeft);
        if (!canRename)
            setFocusProxy(change);
    }
    if (remove) {
        auto* action = components::InputControls::button(
            this, uiText("删除订阅", "Delete subscription"), std::move(remove));
        action->setObjectName("deleteSubscription");
        grid->addWidget(action, row, 0, Qt::AlignLeft);
    }
    if (!canRename) {
        editor_->deselect();
        editor_->setCursorPosition(0);
        grid->setRowMinimumHeight(2, 0);
        error_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
}

void SubscriptionNameFields::validate() {
    static const QRegularExpression invalid(
        R"([\p{Cc}@\\<>:?=\x{200b}-\x{200f}\x{2028}-\x{202e}\x{2060}-\x{206f}\x{feff}])");
    static const QRegularExpression identity(
        R"([a-fA-F0-9]{8}(?:-[a-fA-F0-9]{4}){3}-[a-fA-F0-9]{12})");
    const auto text = editor_->text();
    const auto value = text.trimmed();
    const auto key = subscriptionNameKey(value);
    candidate_.reset();
    QString error;
    if (value.isEmpty() || !text.isValidUtf16() || text.toUtf8().size() > 128 ||
        hasHiddenNameMark(text) || invalid.match(text).hasMatch() ||
        identity.match(value).hasMatch() || key.startsWith("//") || key.startsWith("bearer ") ||
        key == "local" || key == "local nodes" || key == "本地" || key == "本地节点" ||
        key == "本地组") {
        error = uiText("请输入有效的订阅名称", "Enter a valid subscription name.");
    } else if (key != current_) {
        if (std::ranges::find(others_, key) != others_.end())
            error = uiText("订阅名称已存在", "Subscription name already exists.");
        else
            candidate_ = value;
    }
    error_->setText(error);
    error_->setVisible(!error.isEmpty());
    editor_->setAccessibleDescription(error);
    if (auto changed = changed_)
        changed(candidate_.has_value());
}

RuleTestFields::RuleTestFields(QWidget* parent) : QWidget(parent) {
    auto* grid = createFieldGrid(this, false);
    const QString label = uiText("域名或网址", "Domain or URL");
    editor_ = components::InputControls::editor(this, label, true);
    editor_->setObjectName("routeDestination");
    placeField(grid, false, 0, label, editor_);
    error_ = new QLabel(this);
    error_->setObjectName("fieldError");
    error_->setTextFormat(Qt::PlainText);
    error_->setStyleSheet(QStringLiteral("color:%1;").arg(theme::error()));
    error_->setFixedHeight(error_->fontMetrics().height() + 2);
    grid->addWidget(error_, 2, 0);
    grid->setRowStretch(3, 1);
    connect(editor_, &QLineEdit::textChanged, this, [this] {
        error_->clear();
        editor_->setAccessibleDescription({});
    });
    setFocusProxy(editor_);
}

std::optional<QString> RuleTestFields::takeDestination() {
    if (!isEnabled() || editor_->isReadOnly())
        return {};
    const auto input = editor_->text().trimmed();
    if (input.isEmpty() || !input.isValidUtf16() || input.toUtf8().size() > 4096 ||
        input.contains(QChar::Null)) {
        showError(uiText("请输入域名或网址", "Enter a domain or URL."));
        return {};
    }
    editor_->setReadOnly(true);
    editor_->setText({});
    return input;
}

void RuleTestFields::showError(const QString& message) {
    editor_->setReadOnly(false);
    error_->setText(message);
    editor_->setAccessibleDescription(message);
    editor_->setFocus(Qt::OtherFocusReason);
}

void RuleTestFields::hideEvent(QHideEvent* event) {
    editor_->setText({});
    QWidget::hideEvent(event);
}

ProfileFields::ProfileFields(Source source, QWidget* parent) : QWidget(parent) {
    auto* grid = createFieldGrid(this, false);
    const QString label = uiText("配置名称", "Profile name");
    name_ = components::InputControls::editor(this, label, false);
    name_->setObjectName("profileName");
    name_->setPlaceholderText("work.conf");
    placeField(grid, false, 0, label, name_);
    if (source == Source::Url) {
        url_ = httpsEditor(this, uiText("配置网址", "Profile URL"), "profileUrl");
        placeField(grid, false, 1, url_->accessibleName(), url_);
    } else {
        const QString rules = uiText("规则", "Rules");
        rules_ = new QPlainTextEdit("MATCH,PROXY", this);
        rules_->setObjectName("profileRules");
        rules_->setAccessibleName(rules);
        rules_->setTabChangesFocus(true);
        rules_->setLineWrapMode(QPlainTextEdit::NoWrap);
        rules_->setStyleSheet(
            QStringLiteral("QPlainTextEdit{background:%1;border:2px solid %2;"
                           "border-radius:6px;color:%3;padding:5px;font-family:Consolas;}"
                           "QPlainTextEdit:focus{border-color:%4;}")
                .arg(theme::canvas(), theme::border(), theme::text(), theme::accent()));
        placeField(grid, false, 1, rules, rules_);
        rules_->setFixedHeight(108);
    }
    error_ = new QLabel(this);
    error_->setObjectName(url_ ? "fieldError" : "profileError");
    error_->setTextFormat(Qt::PlainText);
    error_->setStyleSheet(QStringLiteral("color:%1;").arg(theme::error()));
    // 弹窗按第一次布局确定滚动视口。预留一行，避免错误出现后正文变高而被裁掉。
    error_->setFixedHeight(error_->fontMetrics().height() + 2);
    auto policy = error_->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    error_->setSizePolicy(policy);
    error_->hide();
    grid->addWidget(error_, 4, 0);
    grid->setRowStretch(5, 1);
    connect(name_, &QLineEdit::textChanged, this, &ProfileFields::clearError);
    if (url_)
        connect(url_, &QLineEdit::textChanged, this, &ProfileFields::clearError);
    else
        connect(rules_, &QPlainTextEdit::textChanged, this, &ProfileFields::clearError);
    setFocusProxy(name_);
}

QString ProfileFields::name() const {
    return name_->text();
}

QString ProfileFields::rules() const {
    return rules_ ? rules_->toPlainText() : QString{};
}

void ProfileFields::clearError() {
    error_->hide();
    name_->setAccessibleDescription({});
    if (url_)
        url_->setAccessibleDescription({});
}

std::optional<QString> ProfileFields::beginPreview() {
    if (!isEnabled() || name_->isReadOnly())
        return {};
    clearError();
    if (url_ && name().trimmed().isEmpty()) {
        showError(uiText("请输入配置名称", "Enter a profile name."));
        return {};
    }
    if (url_ && !validHttpsAddress(url_->text())) {
        showError(uiText("请输入有效的 HTTPS 网址", "Enter a valid HTTPS URL."));
        return {};
    }
    name_->setReadOnly(true);
    if (url_) {
        auto address = url_->text();
        url_->setReadOnly(true);
        url_->setText({});
        return address;
    }
    rules_->setReadOnly(true);
    return rules();
}

void ProfileFields::showError(const QString& message) {
    name_->setReadOnly(false);
    if (url_)
        url_->setReadOnly(false);
    else
        rules_->setReadOnly(false);
    error_->setText(message);
    error_->show();
    auto* field = url_ && !name().trimmed().isEmpty() ? url_ : name_;
    field->setAccessibleDescription(message);
    field->setFocus(Qt::OtherFocusReason);
}

void ProfileFields::hideEvent(QHideEvent* event) {
    if (url_)
        url_->setText({});
    QWidget::hideEvent(event);
}

NodeEditorScrollArea::NodeEditorScrollArea(QWidget* parent) : QScrollArea(parent) {
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    setStyleSheet(
        QStringLiteral(
            "#vlessFields,#vlessBody,#passwordFields,#editLocalNode{background:%1;border:0;}"
            "QScrollBar:vertical{background:transparent;width:7px;}QScrollBar::handle:"
            "vertical{background:%2;border-radius:3px;min-height:25px;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}QScrollBar::add-"
            "page:vertical,QScrollBar::sub-page:vertical{background:transparent;}")
            .arg(theme::canvas(), theme::track()));
}

FormFields::FormFields(const std::vector<Field>& fields, Layout layout, QWidget* parent)
    : QWidget(parent) {
    const bool rows = layout == Layout::Rows;
    auto* grid = createFieldGrid(this, rows);
    int line = 0;
    for (const auto& field : fields) {
        auto* edit = components::InputControls::editor(this, field.label, field.sensitive);
        placeField(grid, rows, line++, field.label, edit);
        if (field.sensitive) {
            sensitiveEditors_.push_back(edit);
        }
    }
    grid->setRowStretch(rows ? line : 2 * line, 1);
}

FormFields::FormFields(QuickSubscription options, QWidget* parent) : QWidget(parent) {
    auto* grid = createFieldGrid(this, false);
    createSubscriptionAddress();
    placeField(grid, false, 0, source_->accessibleName(), source_);
    // 错误只占一行。首帧预留空间，避免弹窗滚动区在失败时把文字裁掉。
    error_->setFixedHeight(error_->fontMetrics().height() + 2);
    auto policy = error_->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    error_->setSizePolicy(policy);
    grid->addWidget(error_, 2, 0);
    setFocusProxy(source_);
    if (options.replacement)
        return;
    const QString label = uiText("备注", "Remark");
    subscriptionName_ = components::InputControls::editor(this, label, false);
    subscriptionName_->setObjectName("subscriptionRemark");
    subscriptionName_->setPlaceholderText(uiText("可选", "Optional"));
    placeField(grid, false, 2, label, subscriptionName_);
    connect(subscriptionName_, &QLineEdit::textChanged, this, [this] {
        if (invalidField_ == subscriptionName_)
            reportError(nullptr, {});
    });
    grid->setRowStretch(6, 1);
}

void FormFields::createSubscriptionAddress() {
    error_ = new QLabel(this);
    error_->setObjectName("fieldError");
    error_->setStyleSheet(QStringLiteral("color:%1;").arg(theme::error()));
    error_->setTextFormat(Qt::PlainText);
    error_->setWordWrap(true);
    error_->hide();
    source_ = httpsEditor(this, uiText("订阅地址", "Subscription URL"), "subscriptionAddress");
    sensitiveEditors_.push_back(source_);
    connect(source_, &QLineEdit::textChanged, this, [this](const QString& text) {
        // 只允许清除本次由扫码动作填入的值。手动输入相同地址也属于用户草稿。
        if (text != scanSample)
            scanSampleActive_ = false;
        if (invalidField_ == source_)
            reportError(nullptr, {});
        updateScanAction();
        if (previewSubscriptionAction_)
            previewSubscriptionAction_->setEnabled(previewSubscription_ &&
                                                   validSubscriptionAddress());
        if (auto notify = subscriptionValidity_)
            notify(validSubscriptionAddress());
    });
    connect(source_, &QLineEdit::editingFinished, this, [this] {
        if (!scanSampleActive_ && !source_->text().isEmpty() && source_->isVisible())
            (void)validateSubscriptionAddress();
    });
}

bool FormFields::validSubscriptionAddress() const {
    return source_ && source_->isEnabled() && !scanSampleActive_ &&
           validHttpsAddress(source_->text());
}

void FormFields::setSubscriptionValidityChanged(std::function<void(bool)> changed) {
    subscriptionValidity_ = std::move(changed);
    if (auto notify = subscriptionValidity_)
        notify(validSubscriptionAddress());
}

bool FormFields::validateSubscriptionAddress() {
    if (!source_ || !source_->isEnabled())
        return false;
    if (validSubscriptionAddress()) {
        // 从地址框转焦到错误选项会同步发出 editingFinished，不能清掉选项错误。
        if (invalidField_ == source_)
            reportError(nullptr, {});
        return true;
    }
    reportError(source_,
                uiText("请输入有效的 HTTPS 订阅地址", "Enter a valid HTTPS subscription URL."),
                false);
    return false;
}

std::optional<QString> FormFields::takeSubscriptionAddress() {
    if (!validateSubscriptionAddress()) {
        if (source_ && source_->isEnabled())
            source_->setFocus(Qt::OtherFocusReason);
        return {};
    }
    auto address = source_->text();
    source_->setText({});
    return address;
}

void FormFields::setSubscriptionPreview(std::function<void()> preview) {
    previewSubscription_ = std::move(preview);
    updateSubscriptionOptions();
}

void FormFields::updateSubscriptionOptions() {
    if (!subscriptionActions_)
        return;
    auto* grid = static_cast<QGridLayout*>(layout());
    const bool visible = previewSubscription_ && !acceptsNode();
    if (visible && !previewSubscriptionAction_) {
        auto field = [this, grid](const QString& label, const QString& id, bool sensitive = false) {
            auto* edit = components::InputControls::editor(this, label, sensitive);
            edit->setObjectName(id);
            edit->setPlaceholderText(uiText("可选", "Optional"));
            connect(edit, &QLineEdit::textChanged, this, [this, edit] {
                if (invalidField_ == edit)
                    reportError(nullptr, {});
            });
            const int row = firstOptionRow + static_cast<int>(subscriptionLabels_.size());
            subscriptionLabels_.push_back(placeField(grid, true, row, label, edit));
            return edit;
        };
        subscriptionName_ = field(uiText("备注", "Remark"), "subscriptionRemark");
        filter_ = field(uiText("名称过滤", "Name filter"), "subscriptionFilter");
        userAgent_ = field(uiText("用户代理", "User agent"), "subscriptionUserAgent", true);
        sensitiveEditors_.push_back(userAgent_);
        limit_ = field(uiText("数量上限", "Node limit"), "subscriptionLimit");
        limit_->setInputMethodHints(Qt::ImhDigitsOnly);
        limit_->setPlaceholderText("1–500");
        limit_->setText("500");
        const QString preview = uiText("预览", "Preview");
        previewSubscriptionAction_ = components::InputControls::button(this, preview, [this] {
            if (auto request = previewSubscription_;
                request && !acceptsNode() && validSubscriptionAddress() &&
                components::InputControls::acceptsInput(previewSubscriptionAction_))
                request();
        });
        previewSubscriptionAction_->setObjectName("previewSubscription");
        previewSubscriptionAction_->setFixedHeight(scanSampleAction_->height());
        // 三项动作共用整行，窄窗英文布局不受左侧字段标签列限制。
        grid->removeItem(subscriptionActions_);
        grid->addLayout(subscriptionActions_, scanRow, 0, 1, 2, Qt::AlignRight);
        subscriptionActions_->addWidget(previewSubscriptionAction_);
        setTabOrder(source_, subscriptionName_);
        setTabOrder(limit_, onlineSubscription_ ? previewSubscriptionAction_ : scanSampleAction_);
    }
    if (!previewSubscriptionAction_)
        return;
    for (int row = firstOptionRow; row < scanRow; ++row)
        grid->setRowMinimumHeight(row, visible ? 38 : 0);
    for (auto* label : subscriptionLabels_) {
        label->setVisible(visible);
        label->buddy()->setVisible(visible);
        label->buddy()->setEnabled(visible);
    }
    previewSubscriptionAction_->setVisible(visible);
    previewSubscriptionAction_->setEnabled(visible && validSubscriptionAddress());
}

std::optional<SubscriptionFields> FormFields::takeSubscription() {
    if (!subscriptionName_ || !subscriptionName_->isEnabled() || !validateSubscriptionAddress())
        return {};
    auto ordinary = [](const QString& text) {
        return text.isValidUtf16() && text.toUtf8().size() <= 128 && isOrdinaryRemark(text);
    };
    if (!ordinary(subscriptionName_->text()) || hasHiddenNameMark(subscriptionName_->text())) {
        reportError(subscriptionName_,
                    uiText("请检查备注（最多 128 字节）", "Check the remark (up to 128 bytes)."));
        return {};
    }
    SubscriptionFields input{subscriptionName_->text(), source_->text(), {}, {}};
    if (limit_) {
        if (!ordinary(filter_->text())) {
            reportError(filter_, uiText("请检查名称过滤（最多 128 字节）",
                                        "Check the name filter (up to 128 bytes)."));
            return {};
        }
        static const QRegularExpression agent(R"(\A[ -~]{0,256}\z)");
        if (!agent.match(userAgent_->text()).hasMatch()) {
            reportError(userAgent_, uiText("用户代理限 256 个可打印 ASCII 字符",
                                           "Use up to 256 printable ASCII characters."));
            return {};
        }
        static const QRegularExpression count(R"(\A[0-9]{1,3}\z)");
        input.limit = limit_->text().toUInt();
        if (!count.match(limit_->text()).hasMatch() || !input.limit || input.limit > 500) {
            reportError(limit_,
                        uiText("数量上限须为 1–500 的整数", "Enter a limit from 1 to 500."));
            return {};
        }
        input.userAgent = userAgent_->text();
        input.filter = filter_->text();
    }
    clearSensitive();
    return input;
}

void FormFields::showSubscriptionError(bool saving) {
    if (source_ && source_->isEnabled())
        reportError(source_, saving ? uiText("无法保存订阅", "Unable to save subscription.")
                                    : uiText("无法预览订阅", "Unable to preview subscription."));
}

FormFields::FormFields(bool manual, std::function<void(bool)> typeChanged, QWidget* parent)
    : FormFields(manual, std::move(typeChanged), Layout::Rows, parent) {
}

FormFields::FormFields(bool manual, std::function<void(bool)> typeChanged, Layout layout,
                       QWidget* parent)
    : QWidget(parent), typeChanged_(std::move(typeChanged)) {
    const bool rows = layout == Layout::Rows;
    passwordRows_ = rows;
    auto* grid = createFieldGrid(this, rows);
    type_ = components::InputControls::choice(this, uiText("类型", "Type"),
                                              {uiText("Subscribe", "Subscription"), "HTTP"});
    if (rows)
        type_->addItem("VLESS");
    type_->addItem("SOCKS5");
    type_->addItem("Shadowsocks");
    type_->addItem("Trojan");
    type_->setObjectName("nodeType");
    placeField(grid, rows, 0, uiText("类型", "Type"), type_);
    auto makeEdit = [this](const QString& name, const QString& id, bool masked = false) {
        auto* edit = components::InputControls::editor(this, name, masked);
        edit->setObjectName(id);
        connect(edit, &QLineEdit::textChanged, this, [this, edit] {
            if (invalidField_ == edit) {
                reportError(nullptr, {});
            }
        });
        return edit;
    };
    server_ = makeEdit(uiText("服务器", "Server"), "httpServer");
    port_ = makeEdit(uiText("端口", "Port"), "httpPort");
    username_ = makeEdit(uiText("用户名", "Username"), "httpUsername");
    const auto certificateCaption = uiText("证书域名", "Certificate name");
    certificateName_ = makeEdit(certificateCaption, "trojanCertificateName");
    certificateName_->setPlaceholderText(uiText("默认", "Default"));
    password_ = makeEdit(uiText("密码", "Password"), "httpPassword", true);
    sensitiveEditors_ = {username_, password_};
    remark_ = makeEdit(uiText("备注", "Remark"), "httpRemark");
    remark_->setPlaceholderText(uiText("可选", "Optional"));
    port_->setPlaceholderText("1–65535");
    port_->setInputMethodHints(Qt::ImhDigitsOnly);
    auto* serverLabel = placeField(grid, rows, 1, uiText("服务器", "Server"), server_);
    auto* portLabel = placeField(grid, rows, 2, uiText("端口", "Port"), port_);
    auto* userLabel = placeField(grid, rows, 3, uiText("用户名", "Username"), username_);
    // 单密码协议用原用户名行显示固定事实，不提供跳过校验或切换加密方法的控件。
    auto fixedFact = [this](const QString& id, const QString& label, const QString& text) {
        auto* fact = new QLabel(text, this);
        fact->setObjectName(id);
        fact->setTextFormat(Qt::PlainText);
        fact->setAccessibleName(label);
        fact->setAccessibleDescription(text);
        fact->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        fact->setStyleSheet(QStringLiteral("color:%1;padding-right:8px;").arg(theme::control()));
        fact->setFixedHeight(username_->height());
        return fact;
    };
    auto* method = fixedFact("shadowsocksMethod", uiText("加密方法", "Cipher"), "aes-128-gcm");
    auto* tls =
        fixedFact("trojanTls", "TLS", uiText("强制校验证书", "Certificate verification required"));
    auto* certificateLabel =
        placeField(grid, rows, certificateRow, certificateCaption, certificateName_);
    auto* passwordLabel = placeField(grid, rows, 5, uiText("密码", "Password"), password_);
    auto* remarkLabel = placeField(grid, rows, 6, uiText("备注", "Remark"), remark_);
    auto* transport = new QWidget(this);
    auto* line = new QHBoxLayout(transport);
    line->setContentsMargins(0, 0, 0, 0);
    const auto fastOpenTitle = uiText("TCP 快速打开", "TCP Fast Open");
    auto* label = new QLabel(fastOpenTitle, transport);
    label->setStyleSheet(QStringLiteral("color:%1;").arg(theme::control()));
    auto* fastOpen = new components::ControlledSwitch(transport, fastOpenTitle);
    passwordFastOpen_ = fastOpen;
    fastOpen->setObjectName("passwordFastOpen");
    fastOpen->setAccessibleDescription(uiText("请求 TCP 快速打开", "Request TCP Fast Open"));
    connect(fastOpen, &QAbstractButton::clicked, this,
            [fastOpen] { fastOpen->setConfirmed(!fastOpen->isChecked()); });
    line->addWidget(label);
    line->addStretch();
    line->addWidget(fastOpen);
    grid->addWidget(transport, rows ? fastOpenRow : fastOpenRow * 2, 0, 1, rows ? 2 : 1);
    createSubscriptionAddress();
    // 各类型占独立行，隐藏的订阅控件与服务器共用格子会吞掉纵向标签间距。
    auto* sourceLabel =
        placeField(grid, rows, subscriptionRow, uiText("订阅地址", "Subscription URL"), source_);
    grid->addWidget(error_, rows ? scanRow + 1 : firstOptionRow * 2 + 1, rows ? 1 : 0);
    grid->setRowStretch(rows ? factsRow : firstOptionRow * 2 + 2, 1);

    auto applyType = [this, grid, rows, serverLabel, portLabel, userLabel, passwordLabel,
                      remarkLabel, sourceLabel, method, tls, certificateLabel, transport,
                      fastOpen] {
        const auto protocol = passwordProtocol();
        const bool passwordForm = protocol.has_value();
        QWidget* credential = username_;
        if (protocol == PasswordFormProtocol::ShadowsocksAes128Gcm)
            credential = method;
        else if (protocol == PasswordFormProtocol::TrojanTls)
            credential = tls;
        const bool passwordOnly = credential != username_;
        authenticationConsumed_ = false;
        username_->setPlaceholderText(uiText("可选", "Optional"));
        password_->setPlaceholderText(passwordOnly ? uiText("必填", "Required")
                                                   : uiText("可选", "Optional"));
        updatePasswordRows();
        // 类型切换创建新的协议草稿。编辑回填在类型锁定后单独进行。
        fastOpen->setConfirmed(false);
        transport->setEnabled(passwordForm);
        transport->setVisible(passwordForm);
        for (auto* label : {serverLabel, portLabel, userLabel, passwordLabel, remarkLabel}) {
            label->setVisible(passwordForm);
        }
        for (auto* edit : {server_, port_, password_, remark_}) {
            edit->setVisible(passwordForm);
            edit->setEnabled(passwordForm);
        }
        // 同格叠放隐藏项会吞掉纵向表单的标签间距，只将当前协议的控件放入网格。
        const int row = rows ? 3 : 7;
        const int column = rows ? 1 : 0;
        auto* previous = grid->itemAtPosition(row, column)->widget();
        if (previous != credential) {
            grid->removeWidget(previous);
            grid->addWidget(credential, row, column);
        }
        username_->setVisible(passwordForm && !passwordOnly);
        username_->setEnabled(passwordForm && !passwordOnly);
        method->setVisible(credential == method);
        tls->setVisible(credential == tls);
        // 校验身份只属于当前手动协议，不得随普通备注跨协议恢复。
        certificateName_->setText({});
        certificateName_->setEnabled(credential == tls);
        certificateName_->setVisible(credential == tls);
        certificateLabel->setVisible(credential == tls);
        userLabel->setText(credential->accessibleName());
        userLabel->setBuddy(credential);
        const bool vless = acceptsVless();
        if (vless && !vless_) {
            vless_ = new VlessFields(this);
            grid->addWidget(vless_, factsRow, 0, 1, 2);
        }
        if (vless_) {
            vless_->resetProtocolOptions();
            vless_->setVisible(vless);
        }
        const bool subscription = !passwordForm && !vless;
        if (subscription && !scanSampleAction_) {
            scanSampleAction_ = components::InputControls::button(this, {}, [this] {
                if (!components::InputControls::acceptsInput(scanSampleAction_) || acceptsNode())
                    return;
                if (scanSampleActive_) {
                    source_->setText({});
                    scanSampleAction_->setFocus(Qt::OtherFocusReason);
                } else {
                    fillScanSample();
                }
            });
            scanSampleAction_->setObjectName("scanSampleAction");
            scanSampleAction_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            scanSampleAction_->setFixedHeight(rows ? 30 : 34);
            subscriptionActions_ = new QHBoxLayout;
            subscriptionActions_->setSpacing(8);
            subscriptionActions_->addWidget(scanSampleAction_);
            grid->addLayout(subscriptionActions_, rows ? scanRow : firstOptionRow * 2, rows ? 1 : 0,
                            Qt::AlignLeft);
        }
        if (rows) {
            grid->setRowMinimumHeight(subscriptionRow, subscription ? 38 : 0);
            grid->setRowMinimumHeight(scanRow, subscription ? 38 : 0);
        }
        source_->setVisible(subscription);
        source_->setEnabled(subscription);
        sourceLabel->setVisible(subscription);
        if (scanSampleAction_)
            scanSampleAction_->setVisible(subscription && !onlineSubscription_);
        updateImportAction();
        if (rows)
            updateSubscriptionOptions();
        reportError(nullptr, {});
        clearSensitive();
        updateScanAction();
    };
    type_->setCurrentText(manual ? "HTTP" : uiText("Subscribe", "Subscription"));
    applyType();
    connect(type_, &QComboBox::currentIndexChanged, this, [this, applyType] {
        applyType();
        if (auto cancel = cancelDemoList_; cancel && acceptsNode())
            cancel();
        // 外壳先停用旧正文再延迟销毁。旧类型的回填不能改变下一页的保存动作。
        if (auto changed = typeChanged_; changed && isEnabled()) {
            changed(acceptsNode());
        }
    });
    setFocusProxy(manual ? static_cast<QWidget*>(server_) : type_);
}

bool FormFields::acceptsVless() const {
    return type_ && type_->currentText() == "VLESS";
}

void FormFields::updatePasswordRows() {
    if (!passwordRows_ || favorite_)
        return;
    auto* grid = static_cast<QGridLayout*>(layout());
    const auto protocol = passwordProtocol();
    const bool trojan = protocol == PasswordFormProtocol::TrojanTls;
    // 最小窗口正文仅 290 像素。Trojan 多一行证书域名，缩小行间距给双行错误留位。
    const int rowHeight = trojan && height() < 344 ? 32 : 38;
    grid->setRowMinimumHeight(0, rowHeight);
    for (int row = 1; row <= fastOpenRow; ++row) {
        const bool visible = protocol && (row != certificateRow || trojan);
        grid->setRowMinimumHeight(row, visible ? rowHeight : 0);
    }
}

void FormFields::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updatePasswordRows();
}

QString FormFields::protocolName() const {
    return acceptsNode() ? type_->currentText() : QString{};
}

void FormFields::restrictToHttp() {
    // 在线新增保留可见的类型行。移除其他选项，读取时也只接受 HTTP。
    type_->setCurrentText("HTTP");
    const QSignalBlocker block(type_);
    type_->clear();
    type_->addItem("HTTP");
    type_->setEnabled(false);
    lockedPasswordProtocol_ = PasswordFormProtocol::Http;
}

void FormFields::restrictToSubscription(bool allowHttp) {
    onlineSubscription_ = true;
    allowOnlineHttp_ = allowHttp;
    const QString subscription = uiText("Subscribe", "Subscription");
    type_->setCurrentText(subscription);
    const QSignalBlocker block(type_);
    type_->clear();
    type_->addItem(subscription);
    if (allowHttp)
        type_->addItem("HTTP");
    type_->setEnabled(allowHttp);
    scanSampleAction_->hide();
    scanSampleAction_->setEnabled(false);
    setFocusProxy(source_);
}

void FormFields::lockEditorType(const QString& protocol) {
    type_->setCurrentText(protocol);
    // 编辑现有节点只有一个协议。移除其他选项，避免隐藏控件仍能更改认证的归属。
    const QSignalBlocker block(type_);
    type_->clear();
    type_->addItem(protocol);
    type_->setEnabled(false);
    layout()->removeWidget(type_);
    type_->hide();
}

void FormFields::populateVlessEditor(const QString& address, int port, const QString& name,
                                     const QString& group, const QString& latency, bool favorite,
                                     VlessFormOptions options, const QString& certificateName) {
    if ((!options.tls && !certificateName.isEmpty()) || !validCertificateName(certificateName)) {
        lockEditorType({});
        setEnabled(false);
        return;
    }
    lockEditorType("VLESS");
    auto* grid = static_cast<QGridLayout*>(layout());
    grid->setContentsMargins(0, 0, 0, 0);
    grid->itemAtPosition(0, 0)->widget()->setContentsMargins(13, 0, 0, 0);
    auto* label = new QLabel("VLESS", this);
    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    label->setStyleSheet(QStringLiteral("color:%1;padding-right:29px;").arg(theme::control()));
    grid->addWidget(label, 0, 1);
    vless_->populate(address, port, name, group, latency, favorite, options, certificateName);
    setFocusProxy(vless_);
}

void FormFields::populatePasswordEditor(PasswordFormProtocol protocol, const QString& address,
                                        int port, bool authenticated, const QString& name,
                                        const QString& group, const QString& latency, bool favorite,
                                        const QString& certificateName, bool passwordTcpFastOpen) {
    Q_ASSERT(!favorite_);
    if ((!certificateName.isEmpty() && protocol != PasswordFormProtocol::TrojanTls) ||
        !validCertificateName(certificateName)) {
        lockEditorType({});
        setEnabled(false);
        return;
    }
    switch (protocol) {
    case PasswordFormProtocol::Http:
        lockEditorType("HTTP");
        break;
    case PasswordFormProtocol::Socks5:
        lockEditorType("SOCKS5");
        break;
    case PasswordFormProtocol::ShadowsocksAes128Gcm:
        lockEditorType("Shadowsocks");
        break;
    case PasswordFormProtocol::TrojanTls:
        lockEditorType("Trojan");
        break;
    default:
        lockEditorType({});
        setEnabled(false);
        return;
    }
    lockedPasswordProtocol_ = protocol;
    passwordFastOpen_->setChecked(passwordTcpFastOpen);
    auto* grid = static_cast<QGridLayout*>(layout());
    auto fact = [&](int row, const QString& text) {
        auto* label = new QLabel(text, this);
        label->setTextFormat(Qt::PlainText);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        label->setStyleSheet(QStringLiteral("color:%1;padding-right:8px;").arg(theme::control()));
        if (!row)
            label->setStyleSheet(
                QStringLiteral("color:%1;padding:0 8px 12px 0;").arg(theme::control()));
        grid->addWidget(label, row, 1);
        return label;
    };
    fact(0, protocolName());
    auto* caption = static_cast<QLabel*>(grid->itemAtPosition(1, 0)->widget());
    caption->setText(uiText("地址", "Address"));
    server_->setAccessibleName(uiText("地址", "Address"));
    server_->setText(address);
    port_->setText(QString::number(port));
    setRemark(name);
    savedRemark_ = name;
    savedCertificateName_ = certificateName;
    certificateName_->setText(certificateName);
    if (authenticated) {
        savedHost_ = address;
        savedPort_ = port;
        username_->setPlaceholderText(uiText("已保存", "Saved"));
        password_->setPlaceholderText(uiText("已保存", "Saved"));
    }
    for (auto* edit : {server_, port_, username_, certificateName_, password_, remark_}) {
        edit->setStyleSheet(
            QStringLiteral("QLineEdit{background:transparent;border:1px solid transparent;"
                           "border-radius:5px;color:%1;padding:0 "
                           "7px;}QLineEdit:focus{border-color:%2;background:%3;}")
                .arg(theme::text(), theme::accent(), theme::editorFocus()));
    }
    auto* reveal = password_->addAction(
        components::InputControls::icon(
            "M2 12Q12 -3 22 12Q12 27 2 12ZM15 12a3 3 0 1 1-6 0a3 3 0 1 1 6 0", theme::fieldIcon()),
        QLineEdit::TrailingPosition);
    reveal->setText(uiText("显示密码", "Show password"));
    connect(reveal, &QAction::triggered, this, [this, reveal] {
        bool show = password_->echoMode() == QLineEdit::Password;
        password_->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
        reveal->setText(show ? uiText("隐藏密码", "Hide password")
                             : uiText("显示密码", "Show password"));
    });
    grid->setRowStretch(factsRow, 0);
    grid->setRowStretch(factsRow + 4, 1);
    auto* toggle = new components::ControlledSwitch(this, uiText("收藏", "Favorite"));
    favorite_ = toggle;
    toggle->setObjectName("nodeFavorite");
    toggle->setConfirmed(favorite);
    connect(toggle, &QAbstractButton::clicked, this,
            [toggle] { toggle->setConfirmed(!toggle->isChecked()); });
    int row = factsRow;
    const auto udpCaption = uiText("UDP 转发", "UDP forwarding");
    for (auto text : {uiText("分组", "Group"), uiText("延迟", "Latency"), udpCaption,
                      uiText("收藏", "Favorite")}) {
        auto* label = new QLabel(text, this);
        label->setStyleSheet(QStringLiteral("color:%1;").arg(theme::control()));
        grid->setRowMinimumHeight(row, 38);
        grid->addWidget(label, row++, 0);
    }
    fact(factsRow, group);
    fact(factsRow + 1,
         latency.isEmpty() ? QString::fromUtf8(uiText("未测", "Not tested")) : latency);
    auto* udp = fact(factsRow + 2, uiText("不可用", "Unavailable"));
    udp->setObjectName("passwordUdp");
    udp->setAccessibleName(udpCaption);
    udp->setAccessibleDescription(udp->text());
    grid->addWidget(toggle, factsRow + 3, 1, Qt::AlignRight | Qt::AlignVCenter);
    grid->setRowMinimumHeight(subscriptionRow, 12);
    grid->setRowMinimumHeight(0, 50);
    grid->itemAtPosition(0, 0)->widget()->setContentsMargins(0, 0, 0, 12);
}

void FormFields::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    if (acceptsVless() && type_->isHidden()) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(theme::surface()));
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(QRect(0, 0, width() - 10, 38), 8, 8);
    }
    if (!favorite_)
        return;
    auto* grid = static_cast<QGridLayout*>(layout());
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // 可换行错误按宽度计高后，cellRect 仍可能给出未计入提示的旧行位置。
    // 以实际排版完成的行标题为准，避免分隔线穿过文字、收藏开关超出背景。
    auto rowTop = [grid](int row) {
        return grid->itemAtPosition(row, 0)->widget()->geometry().top();
    };
    auto group = [&](int start, int end) {
        const int top = rowTop(start);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(theme::surface()));
        painter.drawRoundedRect(QRect(0, top, width(), rowTop(end) - top + 38), 8, 8);
        painter.setPen(QColor(theme::border()));
        for (int line = start + 1; line <= end; ++line) {
            if (grid->itemAtPosition(line, 0)->widget()->isHidden())
                continue;
            const int y = rowTop(line);
            painter.drawLine(13, y, width() - 1, y);
        }
    };
    group(0, 0);
    group(1, subscriptionRow - 1);
    group(factsRow, factsRow + 3);
}

void FormFields::setTypeChanged(std::function<void(bool)> typeChanged) {
    typeChanged_ = std::move(typeChanged);
}

void FormFields::setImportDemoList(std::function<void()> pick, std::function<void()> cancel) {
    importDemoList_ = std::move(pick);
    cancelDemoList_ = std::move(cancel);
    updateImportAction();
}

void FormFields::updateImportAction() {
    if (!subscriptionActions_)
        return;
    const bool enabled = !onlineSubscription_ && importDemoList_ && !acceptsNode();
    if (enabled && !importDemoListAction_) {
        const QString name = uiText("从文件导入", "Import from file");
        importDemoListAction_ = components::InputControls::button(this, name, [this] {
            if (auto pick = importDemoList_;
                pick && !acceptsNode() &&
                components::InputControls::acceptsInput(importDemoListAction_))
                pick();
        });
        importDemoListAction_->setObjectName("importDemoListAction");
        importDemoListAction_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        importDemoListAction_->setIcon(components::InputControls::icon(
            "M12 3v12m-5-5 5 5 5-5M4 15v4q0 2 2 2h12q2 0 2-2v-4", theme::fieldIcon()));
        importDemoListAction_->setFixedHeight(scanSampleAction_->height());
        importDemoListAction_->setFixedWidth(
            importDemoListAction_->fontMetrics().horizontalAdvance(name) +
            importDemoListAction_->iconSize().width() + 28);
        subscriptionActions_->addWidget(importDemoListAction_);
    }
    if (importDemoListAction_) {
        importDemoListAction_->setEnabled(enabled);
        importDemoListAction_->setVisible(enabled);
    }
}

std::optional<PasswordFormProtocol> FormFields::passwordProtocol() const {
    if (type_ && type_->currentText() == "HTTP")
        return PasswordFormProtocol::Http;
    if (type_ && type_->currentText() == "SOCKS5")
        return PasswordFormProtocol::Socks5;
    if (type_ && type_->currentText() == "Shadowsocks")
        return PasswordFormProtocol::ShadowsocksAes128Gcm;
    if (type_ && type_->currentText() == "Trojan")
        return PasswordFormProtocol::TrojanTls;
    return {};
}

QString FormFields::remark() const {
    auto* field = remark_ ? remark_ : subscriptionName_;
    return field && isOrdinaryRemark(field->text()) ? field->text() : QString{};
}

void FormFields::setRemark(const QString& value) {
    auto* field = remark_ ? remark_ : subscriptionName_;
    if (field && isOrdinaryRemark(value))
        field->setText(value);
}

void FormFields::fillScanSample() {
    if (!onlineSubscription_ && scanSampleAction_ && source_->isEnabled() && !acceptsNode() &&
        source_->text().isEmpty()) {
        scanSampleActive_ = true;
        source_->setText(scanSample);
        scanSampleAction_->setFocus(Qt::OtherFocusReason);
    }
}

void FormFields::updateScanAction() {
    if (!scanSampleAction_)
        return;
    scanSampleAction_->setEnabled(!onlineSubscription_ && !acceptsNode() &&
                                  (source_->text().isEmpty() || scanSampleActive_));
    const QString name = scanSampleActive_ ? uiText("清除样例", "Clear sample")
                                           : uiText("扫描二维码（演示）", "Scan QR code (demo)");
    if (scanSampleAction_->text() == name)
        return;
    scanSampleAction_->setText(name);
    scanSampleAction_->setAccessibleName(name);
    scanSampleAction_->setFixedWidth(scanSampleAction_->fontMetrics().horizontalAdvance(name) +
                                     scanSampleAction_->iconSize().width() + 28);
    scanSampleAction_->setIcon(components::InputControls::icon(
        scanSampleActive_ ? "M6 6l12 12M6 18L18 6"
                          : "M3 8V5q0-2 2-2h3m8 0h3q2 0 2 2v3m0 8v3q0 2-2 2h-3"
                            "m-8 0H5q-2 0-2-2v-3M4 12h16",
        theme::fieldIcon()));
}

void FormFields::reportError(QLineEdit* field, const QString& message, bool focus) {
    if (invalidField_) {
        invalidField_->setAccessibleDescription({});
    }
    error_->setText(message);
    error_->setVisible(field != nullptr);
    invalidField_ = field;
    if (field) {
        field->setAccessibleDescription(message);
        if (focus)
            field->setFocus(Qt::OtherFocusReason);
    }
}

std::optional<ManualNodeFields> FormFields::takeNode() {
    if (onlineSubscription_ &&
        (!allowOnlineHttp_ || passwordProtocol() != PasswordFormProtocol::Http))
        return {};
    if (!isEnabled() || (lockedPasswordProtocol_ && passwordProtocol() != lockedPasswordProtocol_))
        return {};
    if (acceptsVless() && vless_)
        return vless_->take();
    const auto protocol = passwordProtocol();
    if (!protocol) {
        return std::nullopt;
    }
    // 仅做字段级检查，禁止将带凭据的 URL 当作服务器。地址语义由 SDK 最终校验。
    static const QRegularExpression hostPattern(R"(\A[A-Za-z0-9.:-]{1,253}\z)");
    static const QRegularExpression portPattern(R"(\A[0-9]{1,5}\z)");
    if (!hostPattern.match(server_->text()).hasMatch()) {
        reportError(server_, uiText("请输入主机名或 IP 地址", "Enter a host name or IP address."));
        return std::nullopt;
    }
    const auto port = port_->text().toInt();
    if (!portPattern.match(port_->text()).hasMatch() || port < 1 || port > 65535) {
        reportError(port_,
                    uiText("端口须为 1–65535 的整数", "Enter a port number from 1 to 65535."));
        return std::nullopt;
    }
    const auto certificateName = certificateName_->text();
    if (*protocol != PasswordFormProtocol::TrojanTls && !certificateName.isEmpty()) {
        certificateName_->setText({});
        reportError(server_, uiText("请检查节点类型", "Check the node type."));
        return {};
    }
    if (!validCertificateName(certificateName)) {
        reportError(certificateName_,
                    uiText("请输入有效的证书域名", "Enter a valid certificate name."));
        return {};
    }
    const auto username = username_->text();
    const auto password = password_->text();
    const bool passwordOnly = *protocol == PasswordFormProtocol::ShadowsocksAes128Gcm ||
                              *protocol == PasswordFormProtocol::TrojanTls;
    if (passwordOnly && !username.isEmpty()) {
        // 不可见字段若被旧回调回填，不能静默丢弃后继续提交。
        username_->setText({});
        reportError(password_, uiText("此类型不支持用户名", "Usernames are not supported."));
        return {};
    }
    if (!savedHost_.isEmpty() && password.isEmpty() && savedCertificateName_ != certificateName) {
        reportError(password_, uiText("请重新填写密码", "Enter the password again."));
        return {};
    }
    if (!savedHost_.isEmpty() && username.isEmpty() && password.isEmpty() &&
        (server_->text() != savedHost_ || port != savedPort_)) {
        if (passwordOnly) {
            reportError(password_,
                        uiText("修改地址或端口后，请重新填写密码",
                               "Enter the password again after changing the server or port."));
            return {};
        }
        reportError(
            username_,
            uiText("修改地址或端口后，请重新填写用户名和密码",
                   "Enter the username and password again after changing the address or port."));
        return std::nullopt;
    }
    if (passwordOnly && password.isEmpty() && (authenticationConsumed_ || savedHost_.isEmpty())) {
        reportError(password_, uiText("请输入密码", "Enter a password."));
        return {};
    }
    if (authenticationConsumed_ && username.isEmpty() && password.isEmpty()) {
        reportError(username_,
                    uiText("请重新填写用户名和密码", "Enter the username and password again."));
        return std::nullopt;
    }
    if (!passwordOnly && username.isEmpty() != password.isEmpty()) {
        reportError(username.isEmpty() ? username_ : password_,
                    uiText("请同时填写用户名和密码", "Enter both a username and a password."));
        return std::nullopt;
    }
    const auto invalid = [](const QString& value) {
        return !value.isValidUtf16() || value.toUtf8().size() > 128 || value.contains('\r') ||
               value.contains('\n') || value.contains(QChar::Null);
    };
    if (invalid(username) || username.contains(':')) {
        reportError(username_,
                    uiText("用户名限 128 字节，不能包含冒号或换行",
                           "Use up to 128 bytes for the username. Omit colons and line breaks."));
        return std::nullopt;
    }
    if (invalid(password)) {
        reportError(password_, uiText("密码限 128 字节，不能包含换行",
                                      "Use up to 128 bytes for the password. Omit line breaks."));
        return std::nullopt;
    }
    if (!validManualRemarkChange(remark_->text(), savedRemark_)) {
        reportError(remark_, uiText("请检查备注", "Check the remark."));
        return {};
    }
    if (remark_->text().toUtf8().size() > 128 || !isOrdinaryRemark(remark_->text())) {
        reportError(
            remark_,
            uiText("备注限 128 字节，不能包含链接或控制字符",
                   "Use up to 128 bytes for the remark. Omit links and control characters."));
        return std::nullopt;
    }
    reportError(nullptr, {});
    // 一次交付后不从窗口草稿重新取凭据，退回表单时需重填。
    if (!password.isEmpty()) {
        authenticationConsumed_ = true;
        username_->setPlaceholderText(uiText("请重新填写", "Enter again"));
        password_->setPlaceholderText(uiText("请重新填写", "Enter again"));
    }
    clearSensitive();
    return ManualNodeFields{server_->text(),
                            port,
                            remark_->text(),
                            username,
                            password,
                            favorite_ && favorite_->isChecked(),
                            {},
                            *protocol,
                            certificateName,
                            passwordFastOpen_->isChecked()};
}

void FormFields::clearSensitive() {
    if (vless_)
        vless_->clearIdentity();
    if (password_)
        password_->setEchoMode(QLineEdit::Password);
    for (auto* edit : sensitiveEditors_) {
        // setText 同时重置撤销历史，不能只删除可见字符。
        edit->setText({});
    }
}

void FormFields::hideEvent(QHideEvent* event) {
    clearSensitive();
    QWidget::hideEvent(event);
}
} // namespace nuclearboat::ui::containers
