// M34 · HOME-02、HOME-03。开关只改变未提交表单，错误定位到对应输入。验 U34。
#include "vless-fields.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"
#include "input-controls.hpp"
#include <QAction>
#include <QLabel>
#include <QRegularExpression>
#include <QUuid>
#include <QVBoxLayout>

namespace nuclearboat::ui::containers {
namespace {
using components::ControlledSwitch;
using components::InputControls;

QVBoxLayout* section(QWidget* body) {
    auto* card = new QWidget(body);
    card->setObjectName("vlessGroup");
    card->setStyleSheet(
        QStringLiteral("#vlessGroup{background:%1;border-radius:8px;}").arg(theme::surface()));
    body->layout()->addWidget(card);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(13, 0, 13, 0);
    layout->setSpacing(0);
    return layout;
}

void row(QVBoxLayout* section, const QString& title, QWidget* control, bool right = true) {
    auto* entry = new QWidget(section->parentWidget());
    if (section->count()) {
        entry->setObjectName("vlessRow");
        entry->setStyleSheet(
            QStringLiteral("#vlessRow{border-top:1px solid %1;}").arg(theme::border()));
    }
    entry->setFixedHeight(38);
    auto* line = new QHBoxLayout(entry);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(8);
    auto* label = new QLabel(title, entry);
    label->setStyleSheet(QStringLiteral("color:%1;").arg(theme::text()));
    label->setFixedWidth(usesEnglish() ? 128 : 110);
    label->setBuddy(control);
    control->setAccessibleName(title);
    line->addWidget(label);
    if (right)
        line->addStretch();
    line->addWidget(control, right ? 0 : 1);
    section->addWidget(entry);
}

QLabel* value(QVBoxLayout* section, const QString& title, const QString& text) {
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setStyleSheet(QStringLiteral("color:%1;padding-right:6px;").arg(theme::hint()));
    row(section, title, label);
    return label;
}

QAbstractButton* toggle(QVBoxLayout* section, const QString& title, const QString& id) {
    auto* control = new ControlledSwitch(section->parentWidget(), title);
    control->setObjectName(id);
    QObject::connect(control, &QAbstractButton::clicked, control,
                     [control] { control->setConfirmed(!control->isChecked()); });
    row(section, title, control);
    return control;
}
} // namespace

VlessFields::VlessFields(QWidget* parent) : NodeEditorScrollArea(parent) {
    setObjectName("vlessFields");
    auto* body = new QWidget;
    body->setObjectName("vlessBody");
    auto* page = new QVBoxLayout(body);
    page->setSpacing(12);
    page->setContentsMargins(0, 12, 3, 12);
    auto* fields = section(body);
    error_ = new QLabel(body);
    error_->setTextFormat(Qt::PlainText);
    error_->setWordWrap(true);
    error_->setStyleSheet(QStringLiteral("color:%1;padding:2px 13px;").arg(theme::error()));
    error_->hide();
    page->insertWidget(0, error_);
    auto text = [&](const QString& title, const QString& id, bool secret = false) {
        auto* edit = InputControls::editor(body, title, secret);
        edit->setObjectName(id);
        edit->setFixedHeight(30);
        edit->setStyleSheet(QStringLiteral("QLineEdit{background:transparent;border:1px solid "
                                           "transparent;border-radius:5px;color:%1;padding:0 6px;}"
                                           "QLineEdit:focus{border-color:%2;background:%3;}")
                                .arg(theme::text(), theme::accent(), theme::editorFocus()));
        row(fields, title, edit, false);
        connect(edit, &QLineEdit::textChanged, this, [this, edit] {
            error_->hide();
            edit->setAccessibleDescription({});
        });
        return edit;
    };
    auto choice = [&](const QString& title, const QString& id, const QStringList& values) {
        auto* field = InputControls::choice(body, title, values);
        field->setObjectName(id);
        field->setStyleSheet(
            QStringLiteral(
                "QComboBox{color:%1;background:transparent;border:1px solid "
                "transparent;border-radius:5px;padding:4px 8px;}"
                "QComboBox:focus{border-color:%2;}QComboBox::drop-down{border:none;}QComboBox::"
                "down-arrow{image:none;}"
                "QComboBox "
                "QAbstractItemView{color:%3;background:%4;selection-background-color:%5;"
                "}")
                .arg(theme::control(), theme::accent(), theme::text(), theme::surface(),
                     theme::selection()));
        auto* arrow = new QLabel(field);
        arrow->setPixmap(InputControls::icon("M8 5L15 12 8 19", theme::fieldIcon()).pixmap(14, 14));
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* arrowLayout = new QHBoxLayout(field);
        arrowLayout->setContentsMargins(0, 0, 4, 0);
        arrowLayout->addStretch();
        arrowLayout->addWidget(arrow);
        // Windows 样式会让下拉框占据半行。用当前值宽度把文字与右侧提示箭头排在一起。
        auto alignValue = [field, arrow] {
            arrow->setVisible(field->count() > 1);
            field->setFixedWidth(field->fontMetrics().horizontalAdvance(field->currentText()) + 41);
        };
        alignValue();
        connect(field, &QComboBox::currentTextChanged, field, alignValue);
        connect(field, &QComboBox::currentIndexChanged, field, alignValue);
        row(fields, title, field);
        connect(field, &QComboBox::currentIndexChanged, this, [this, field] {
            error_->hide();
            field->setAccessibleDescription({});
        });
        return field;
    };
    host_ = text(uiText("地址", "Address"), "vlessHost");
    port_ = text(uiText("端口", "Port"), "vlessPort");
    port_->setInputMethodHints(Qt::ImhDigitsOnly);
    port_->setPlaceholderText("1–65535");
    uuid_ = text("UUID", "vlessUuid", true);
    uuid_->setPlaceholderText(uiText("必填", "Required"));
    reveal_ = uuid_->addAction(
        InputControls::icon("M2 12Q12 -3 22 12Q12 27 2 12ZM15 12a3 3 0 1 1-6 0a3 3 0 1 1 6 0",
                            theme::fieldIcon()),
        QLineEdit::TrailingPosition);
    reveal_->setText(uiText("显示 UUID", "Show UUID"));
    connect(reveal_, &QAction::triggered, this, [this] {
        const bool show = uuid_->echoMode() == QLineEdit::Password;
        uuid_->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
        reveal_->setText(show ? uiText("隐藏 UUID", "Hide UUID")
                              : uiText("显示 UUID", "Show UUID"));
    });
    value(fields, uiText("加密", "Encryption"), "none");
    flow_ = choice(uiText("流控", "Flow"), "vlessFlow", {"none", "xtls-rprx-vision"});
    value(fields, uiText("传输方式", "Transport"), "none");
    tls_ = choice("TLS", "vlessTls", {uiText("开启", "On"), uiText("关闭", "Off")});
    certificateName_ = text(uiText("证书域名", "Certificate name"), "vlessCertificateName");
    certificateName_->setPlaceholderText(uiText("默认", "Default"));
    // 证书域名在滚动区中部，错误留在同一行下方，避免跳回顶部而看不到输入。
    certificateError_ = new QLabel(fields->parentWidget());
    certificateError_->setObjectName("vlessCertificateError");
    certificateError_->setTextFormat(Qt::PlainText);
    certificateError_->setStyleSheet(QStringLiteral("color:%1;padding:2px 0;").arg(theme::error()));
    certificateError_->hide();
    fields->addWidget(certificateError_);
    connect(certificateName_, &QLineEdit::textChanged, certificateError_, &QLabel::hide);
    connect(tls_, &QComboBox::currentIndexChanged, this, [this](int index) {
        clearCertificateName();
        certificateName_->setEnabled(index == 0);
        certificateName_->parentWidget()->setVisible(index == 0);
    });
    multiplex_ = toggle(fields, uiText("多路复用", "Multiplexing"), "vlessMultiplex");
    connect(multiplex_, &QAbstractButton::clicked, this, [this] { error_->hide(); });
    fastOpen_ = toggle(fields, uiText("TCP 快速打开", "TCP Fast Open"), "vlessFastOpen");
    udp_ =
        choice(uiText("UDP 转发", "UDP forwarding"), "vlessUdp", {uiText("不可用", "Unavailable")});
    udp_->setEnabled(false);
    connect(udp_, &QComboBox::currentIndexChanged, this, [this](int index) {
        // 旧记录的 xudp 只用于提示。键鼠明确关闭后移除旧选项，离页取消仍保留原记录。
        if (!legacyUdpPending_ || index != 1)
            return;
        legacyUdpPending_ = false;
        udp_->removeItem(0);
        udp_->setEnabled(false);
    });
    value(fields, uiText("代理通过", "Proxy via"), uiText("无", "None"));
    remark_ = text(uiText("备注", "Remark"), "vlessRemark");
    remark_->setPlaceholderText(uiText("可选", "Optional"));
    auto* facts = section(body);
    metadata_ = facts->parentWidget();
    group_ = value(facts, uiText("分组", "Group"), {});
    latency_ = value(facts, uiText("延迟", "Latency"), {});
    favorite_ = toggle(facts, uiText("收藏", "Favorite"), "vlessFavorite");
    metadata_->hide();
    page->addStretch();
    setWidget(body);
    setFocusProxy(host_);
}

void VlessFields::populate(const QString& host, int port, const QString& name, const QString& group,
                           const QString& latency, bool favorite, VlessFormOptions options,
                           const QString& certificateName) {
    savedHost_ = host;
    savedPort_ = port;
    host_->setText(host);
    port_->setText(QString::number(port));
    remark_->setText(name);
    savedRemark_ = name;
    uuid_->setPlaceholderText(uiText("已保存", "Saved"));
    flow_->setCurrentIndex(options.vision);
    savedTls_ = options.tls;
    tls_->setCurrentIndex(!options.tls);
    savedCertificateName_ = certificateName;
    certificateName_->setText(certificateName);
    multiplex_->setChecked(options.multiplex);
    fastOpen_->setChecked(options.tcpFastOpen);
    legacyUdpPending_ = options.xudp;
    if (legacyUdpPending_) {
        udp_->addItem(uiText("关闭", "Off"));
        udp_->setItemText(0, uiText("xudp · 不可用", "xudp · Unavailable"));
        udp_->setEnabled(true);
    }
    group_->setText(group);
    latency_->setText(latency.isEmpty() ? uiText("未测", "Not tested") : latency);
    favorite_->setChecked(favorite);
    metadata_->show();
}

void VlessFields::clearIdentity() {
    uuid_->setEchoMode(QLineEdit::Password);
    uuid_->setText({});
    reveal_->setText(uiText("显示 UUID", "Show UUID"));
}

void VlessFields::resetProtocolOptions() {
    clearCertificateName();
    fastOpen_->setChecked(false);
}

void VlessFields::clearCertificateName() {
    certificateName_->setText({});
    certificateName_->setAccessibleDescription({});
    certificateError_->hide();
}

std::optional<ManualNodeFields> VlessFields::take() {
    certificateError_->hide();
    certificateName_->setAccessibleDescription({});
    auto reject = [this](QWidget* field, const QString& message) {
        field->setAccessibleDescription(message);
        field->setFocus(Qt::OtherFocusReason);
        error_->setText(message);
        error_->show();
        ensureWidgetVisible(error_, 0, 0);
        return std::nullopt;
    };
    static const QRegularExpression address(R"(\A[A-Za-z0-9.:-]{1,253}\z)");
    static const QRegularExpression digits(R"(\A[0-9]{1,5}\z)");
    static const QRegularExpression invalidNote(R"([\p{Cc}@]|://)");
    const auto host = host_->text(), identity = uuid_->text(), name = remark_->text();
    const int port = port_->text().toInt();
    if (!address.match(host).hasMatch())
        return reject(host_, uiText("请输入主机名或 IP 地址", "Enter a host name or IP address."));
    if (!digits.match(port_->text()).hasMatch() || port < 1 || port > 65535)
        return reject(port_,
                      uiText("端口须为 1–65535 的整数", "Enter a port number from 1 to 65535."));
    const auto certificateName = certificateName_->text();
    if (tls_->currentIndex() != 0 && !certificateName.isEmpty()) {
        clearCertificateName();
        return reject(tls_, uiText("请检查 TLS 设置", "Check the TLS setting."));
    }
    if (!validCertificateName(certificateName)) {
        error_->hide();
        const QString message = uiText("请输入有效的证书域名", "Enter a valid certificate name.");
        certificateName_->setAccessibleDescription(message);
        certificateName_->setFocus(Qt::OtherFocusReason);
        certificateError_->setText(message);
        certificateError_->show();
        widget()->layout()->activate();
        ensureWidgetVisible(certificateError_, 0, 4);
        return {};
    }
    if (identity.isEmpty()) {
        // 默认以连接地址校验证书时域名为空，降级至明文也不能沿用已保存的 UUID。
        const bool tlsDisabled = savedTls_ && tls_->currentIndex() != 0;
        if (!savedHost_.isEmpty() && (tlsDisabled || certificateName != savedCertificateName_))
            return reject(uuid_, uiText("请重新填写 UUID", "Enter the UUID again."));
        if (consumed_ || savedHost_.isEmpty() || host != savedHost_ || port != savedPort_)
            return reject(uuid_, uiText("请输入 UUID", "Enter a UUID."));
    } else if (identity.size() != 36 || QUuid::fromString(identity).isNull())
        return reject(uuid_, uiText("UUID 格式不正确", "Enter a valid UUID."));
    if (legacyUdpPending_)
        return reject(udp_, uiText("请先关闭 UDP 转发", "Turn off UDP forwarding first."));
    VlessFormOptions options{tls_->currentIndex() == 0, flow_->currentIndex() == 1,
                             multiplex_->isChecked(), fastOpen_->isChecked(), false};
    if (options.vision && !options.tls)
        return reject(tls_, uiText("使用 Vision 时请开启 TLS", "Enable TLS to use Vision."));
    if (options.vision && options.multiplex)
        return reject(multiplex_, uiText("使用 Vision 时请关闭多路复用",
                                         "Disable multiplexing to use Vision."));
    if (!validManualRemarkChange(name, savedRemark_) || invalidNote.match(name).hasMatch() ||
        name.toUtf8().size() > 128 ||
        (!identity.isEmpty() && name.contains(identity, Qt::CaseInsensitive)))
        return reject(remark_, uiText("请检查备注", "Check the remark."));
    if (!identity.isEmpty()) {
        consumed_ = true;
        uuid_->setPlaceholderText(uiText("请重新填写", "Enter again"));
    }
    clearIdentity();
    return ManualNodeFields{host,           port,
                            name,           {},
                            identity,       favorite_->isChecked(),
                            options,        PasswordFormProtocol::Http,
                            certificateName};
}
} // namespace nuclearboat::ui::containers
