// M34 · VLESS 输入与滚动区域，原 UUID 只记录是否已保存。验 U34、E2E-19。
#pragma once
#include "form-fields.hpp"

namespace nuclearboat::ui::containers {
class VlessFields final : public NodeEditorScrollArea {
public:
    explicit VlessFields(QWidget* parent);
    void populate(const QString& host, int port, const QString& name, const QString& group,
                  const QString& latency, bool favorite, VlessFormOptions options,
                  const QString& certificateName);
    [[nodiscard]] std::optional<ManualNodeFields> take();
    void clearIdentity();
    void resetProtocolOptions();

private:
    void clearCertificateName();
    QLineEdit *host_, *port_, *uuid_, *remark_, *certificateName_;
    QComboBox *flow_, *tls_, *udp_;
    QAbstractButton *multiplex_, *fastOpen_, *favorite_;
    QLabel *error_, *group_, *latency_, *certificateError_;
    QWidget* metadata_;
    QAction* reveal_;
    QString savedHost_;
    QString savedCertificateName_;
    QString savedRemark_;
    int savedPort_{};
    bool savedTls_{};
    bool consumed_{};
    bool legacyUdpPending_{};
};
} // namespace nuclearboat::ui::containers
