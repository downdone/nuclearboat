// M34 · ui/containers/form-fields · HOME-01　仅当前表单短时持有敏感输入，离页或取消时清除。
// 验证　tests/ui/containers/form-fields/form-fields.unit-tests.cpp
#pragma once

#include <QScrollArea>
#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QAbstractButton;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QToolButton;

namespace nuclearboat::ui::containers {
// CONF-04 · 只核对输入边界。域名提取和规则预测由 SDK 一次完成。
class RuleTestFields final : public QWidget {
public:
    explicit RuleTestFields(QWidget* parent = nullptr);
    [[nodiscard]] std::optional<QString> takeDestination();
    void showError(const QString& message);

private:
    void hideEvent(QHideEvent* event) override;
    QLineEdit* editor_;
    QLabel* error_;
};

// HOME-07 · 只交换本次可公开显示的组名，不取得原始订阅资料。
class SubscriptionNameFields final : public QWidget {
public:
    SubscriptionNameFields(QString current, std::vector<QString> others, QWidget* parent = nullptr);
    void setValidityChanged(std::function<void(bool)> changed);
    void setSourceActions(bool canRename, std::function<void()> replace,
                          std::function<void()> remove);
    [[nodiscard]] std::optional<QString> name() const { return candidate_; }

private:
    void validate();
    QString current_;
    std::vector<QString> others_;
    std::optional<QString> candidate_;
    std::function<void(bool)> changed_;
    QLineEdit* editor_;
    QLabel* error_;
};

// CONF-01 · 仅本次弹窗持有规则原文。名称补全和内容校验由 SDK 完成。
class ProfileFields final : public QWidget {
public:
    enum class Source { Rules, Url };
    explicit ProfileFields(Source source = Source::Rules, QWidget* parent = nullptr);
    [[nodiscard]] QString name() const;
    [[nodiscard]] QString rules() const;
    // 只有明确预览才交付网址。失败允许更正，成功交付时立即清空网址及撤销记录。
    [[nodiscard]] std::optional<QString> beginPreview();
    void showError(const QString& message);

private:
    void hideEvent(QHideEvent* event) override;
    void clearError();
    QLineEdit* name_;
    QPlainTextEdit* rules_{};
    QLineEdit* url_{};
    QLabel* error_;
};

struct Field {
    QString label;
    bool sensitive = false;
};

struct VlessFormOptions {
    bool tls{true};
    bool vision{};
    bool multiplex{};
    bool tcpFastOpen{};
    bool xudp{};
    bool operator==(const VlessFormOptions&) const = default;
};

class VlessFields;
// 只滚动字段区，最小窗口也能保留标题栏的返回与保存。
class NodeEditorScrollArea : public QScrollArea {
public:
    explicit NodeEditorScrollArea(QWidget* parent = nullptr);
};

enum class PasswordFormProtocol { Http, Socks5, ShadowsocksAes128Gcm, TrojanTls };
// 空串由目录生成默认名，已存名称未经修改时不重写。
[[nodiscard]] bool validManualRemarkChange(const QString& value, const QString& original);
// 仅允许显式 ASCII DNS 名，空值表示校验连接地址。
[[nodiscard]] bool validCertificateName(const QString& value);

struct SubscriptionFields {
    QString name;
    QString url;
    QString userAgent;
    QString filter;
    unsigned limit = 500;
};

struct ManualNodeFields {
    QString server;
    int port;
    QString remark;
    QString username;
    QString password;
    bool favorite{};
    std::optional<VlessFormOptions> vless{};
    PasswordFormProtocol passwordProtocol{PasswordFormProtocol::Http};
    QString certificateName{};
    bool passwordTcpFastOpen{};
};

class FormFields final : public QWidget {
public:
    enum class Layout { Rows, Vertical };
    struct QuickSubscription {
        bool replacement{};
    };
    explicit FormFields(QuickSubscription, QWidget* parent = nullptr);
    FormFields(const std::vector<Field>& fields, Layout layout, QWidget* parent = nullptr);
    // 未接入的类型不能返回提交输入。格式错误保留已有文字并定位首个错误字段。
    FormFields(bool manual, std::function<void(bool)> typeChanged, QWidget* parent = nullptr);
    FormFields(bool manual, std::function<void(bool)> typeChanged, Layout layout,
               QWidget* parent = nullptr);
    void restrictToHttp();
    void restrictToSubscription(bool allowHttp);
    void populatePasswordEditor(PasswordFormProtocol protocol, const QString& address, int port,
                                bool authenticated, const QString& name, const QString& group,
                                const QString& latency, bool favorite,
                                const QString& certificateName = {}, bool passwordTcpFastOpen = false);
    void populateVlessEditor(const QString& address, int port, const QString& name,
                             const QString& group, const QString& latency, bool favorite,
                             VlessFormOptions options, const QString& certificateName = {});
    [[nodiscard]] bool acceptsVless() const;
    [[nodiscard]] bool acceptsNode() const { return passwordProtocol().has_value() || acceptsVless(); }
    [[nodiscard]] QString protocolName() const;
    // 成功后清空凭据。同一表单重试需重填，明确切换类型可重新选择免认证。
    [[nodiscard]] std::optional<ManualNodeFields> takeNode();
    // 快速订阅与添加页共享。有效性回调不携带地址，明确取值成功才清空输入。
    void setSubscriptionValidityChanged(std::function<void(bool)> changed);
    [[nodiscard]] bool validateSubscriptionAddress();
    [[nodiscard]] std::optional<QString> takeSubscriptionAddress();
    void setSubscriptionPreview(std::function<void()> preview);
    [[nodiscard]] std::optional<SubscriptionFields> takeSubscription();
    void showSubscriptionError(bool saving = false);
    void setTypeChanged(std::function<void(bool)> typeChanged);
    // 只在 Subscribe 的动作行绑定选取意图。改为手动类型时取消未完成的选择。
    void setImportDemoList(std::function<void()> pick, std::function<void()> cancel = {});
    // 添加页只交换普通备注，不把类型、订阅地址或服务器文本混入草稿。
    [[nodiscard]] QString remark() const;
    void setRemark(const QString& value);
    // 仅给空的 Subscribe 地址填入本地示例。清除与取消共用敏感字段清理。
    void fillScanSample();
    void clearSensitive();

private:
    void createSubscriptionAddress();
    void updateSubscriptionOptions();
    [[nodiscard]] bool validSubscriptionAddress() const;
    std::function<void(bool)> subscriptionValidity_;
    [[nodiscard]] std::optional<PasswordFormProtocol> passwordProtocol() const;
    void updateScanAction();
    void updateImportAction();
    void lockEditorType(const QString& protocol);
    void updatePasswordRows();
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    VlessFields* vless_ = nullptr;
    QAbstractButton* favorite_ = nullptr;
    QAbstractButton* passwordFastOpen_ = nullptr;
    bool passwordRows_{};
    QString savedHost_;
    QString savedCertificateName_;
    QString savedRemark_;
    int savedPort_{};
    std::optional<PasswordFormProtocol> lockedPasswordProtocol_;
    void hideEvent(QHideEvent* event) override;
    void reportError(QLineEdit* field, const QString& message, bool focus = true);
    std::function<void(bool)> typeChanged_;
    QComboBox* type_ = nullptr;
    QLineEdit* source_ = nullptr;
    QToolButton* scanSampleAction_{};
    bool scanSampleActive_{};
    bool onlineSubscription_{};
    bool allowOnlineHttp_{};
    QHBoxLayout* subscriptionActions_{};
    QToolButton* previewSubscriptionAction_{};
    std::function<void()> previewSubscription_;
    QLineEdit* subscriptionName_{};
    QLineEdit* filter_{};
    QLineEdit* userAgent_{};
    QLineEdit* limit_{};
    std::vector<QLabel*> subscriptionLabels_;
    QToolButton* importDemoListAction_{};
    std::function<void()> importDemoList_;
    std::function<void()> cancelDemoList_;
    QLineEdit* server_ = nullptr;
    QLineEdit* port_ = nullptr;
    bool authenticationConsumed_{};
    QLineEdit* username_ = nullptr;
    QLineEdit* certificateName_ = nullptr;
    QLineEdit* password_ = nullptr;
    QLineEdit* remark_ = nullptr;
    QLabel* error_ = nullptr;
    QLineEdit* invalidField_ = nullptr;
    std::vector<QLineEdit*> sensitiveEditors_;
};
} // namespace nuclearboat::ui::containers
