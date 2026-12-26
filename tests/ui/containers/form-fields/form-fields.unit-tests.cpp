// U34-1–4 · form-fields　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 form-fields.unit-tests.cpp 对应目标。
#include "form-fields.hpp"
#include "desktop-text.hpp"

#include <QAbstractButton>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QToolButton>
#include <QtTest/QTest>

#include <memory>

using namespace nuclearboat::ui::containers;
Q_DECLARE_METATYPE(PasswordFormProtocol)

class FormFieldsTests final : public QObject {
    Q_OBJECT

private slots:
    void subscriptionActionsKeepRenameAddressAndDeletionIndependent() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int replacements = 0, deletions = 0;
            SubscriptionNameFields fields("Pacific", {});
            fields.setSourceActions(false, [&] { ++replacements; }, [&] { ++deletions; });
            fields.show();
            auto* name = fields.findChild<QLineEdit*>("subscriptionName");
            auto* replace = fields.findChild<QToolButton*>("replaceSubscriptionSource");
            auto* remove = fields.findChild<QToolButton*>("deleteSubscription");
            QVERIFY(name && name->isReadOnly() && replace && remove);
            QCOMPARE(fields.focusProxy(), replace);
            QCOMPARE(remove->accessibleName(), english ? "Delete subscription" : "删除订阅");
            QVERIFY(remove->geometry().top() > replace->geometry().bottom());
            QTest::keyClick(remove, Qt::Key_Space);
            QCOMPARE(deletions, 1);
            QCOMPARE(replacements, 0);
            replace->click();
            QCOMPARE(deletions, 1);
            QCOMPARE(replacements, 1);
        }
    }

    void ruleTestMasksAndReleasesTheInputWithoutParsingIt() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            RuleTestFields fields;
            fields.show();
            auto* input = fields.findChild<QLineEdit*>("routeDestination");
            auto* error = fields.findChild<QLabel*>("fieldError");
            QVERIFY(input && error && input->echoMode() == QLineEdit::Password);
            QCOMPARE(input->accessibleName(), english ? "Domain or URL" : "域名或网址");
            input->setText("  ");
            QVERIFY(!fields.takeDestination());
            QCOMPARE(error->text(), english ? "Enter a domain or URL." : "请输入域名或网址");
            QCOMPARE(input->accessibleDescription(), error->text());
            input->setText(QString(1366, QChar(0x4e00)));
            QVERIFY(!fields.takeDestination());
            for (const auto* value :
                 {"device.local", "https://test.invalid/a?x=private", "192.0.2.1"}) {
                input->setText(value);
                QVERIFY(error->text().isEmpty());
                const auto destination = fields.takeDestination();
                QVERIFY(destination && *destination == value && !fields.takeDestination());
                QVERIFY(input->text().isEmpty() && input->isReadOnly() &&
                        !input->isUndoAvailable());
                fields.showError("Retry");
                QVERIFY(!input->isReadOnly());
            }
            input->setText("https://test.invalid/?x=private");
            fields.hide();
            QVERIFY(input->text().isEmpty() && !input->isUndoAvailable());
        }
    }

    void replacementOnlyCollectsANewMaskedHttpsAddress() {
        FormFields fields(FormFields::QuickSubscription{true});
        fields.show();
        auto* address = fields.findChild<QLineEdit*>("subscriptionAddress");
        QVERIFY(address && address->echoMode() == QLineEdit::Password && address->text().isEmpty());
        QVERIFY(!fields.findChild<QLineEdit*>("subscriptionRemark"));
        address->setText("http://source.invalid/new");
        QVERIFY(!fields.takeSubscriptionAddress());
        address->setText("https://source.invalid/new");
        QVERIFY(!fields.takeSubscription());
        const auto value = fields.takeSubscriptionAddress();
        QVERIFY(value && *value == "https://source.invalid/new");
        QVERIFY(address->text().isEmpty() && !address->isUndoAvailable());
        address->setText("https://source.invalid/change");
        fields.hide();
        QVERIFY(address->text().isEmpty());
    }

    void onlineSubscriptionNeverInheritsScanOrFileAndRequiresASeparateHttpGrant() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            for (bool allowHttp : {false, true}) {
                FormFields form(false, {});
                form.restrictToSubscription(allowHttp);
                form.setImportDemoList([] { QFAIL("Online file import"); }, {});
                form.setSubscriptionPreview([] {});
                form.show();
                auto* type = form.findChild<QComboBox*>("nodeType");
                auto* scan = form.findChild<QToolButton*>("scanSampleAction");
                auto* url = form.findChild<QLineEdit*>("subscriptionAddress");
                auto* agent = form.findChild<QLineEdit*>("subscriptionUserAgent");
                QVERIFY(type && scan && url && agent);
                QCOMPARE(type->count(), allowHttp ? 2 : 1);
                QCOMPARE(type->isEnabled(), allowHttp);
                QCOMPARE(type->currentText(), english ? "Subscription" : "Subscribe");
                QVERIFY(!scan->isVisible() && !scan->isEnabled());
                QVERIFY(!form.findChild<QToolButton*>("importDemoListAction"));
                form.fillScanSample();
                QVERIFY(url->text().isEmpty());
                url->setText("https://source.invalid/list");
                agent->setText("Fixture");
                type->setCurrentText("HTTP");
                if (allowHttp) {
                    QVERIFY(form.acceptsNode() && !form.takeSubscription());
                    type->setCurrentIndex(0);
                    QVERIFY(url->text().isEmpty() && agent->text().isEmpty());
                    QVERIFY(!scan->isVisible() && !scan->isEnabled());
                } else {
                    QVERIFY(!form.acceptsNode() && form.takeSubscription());
                }
            }
        }
    }

    void onlineHttpKeepsOnlyOneProtocolAndConsumesCredentialsOnce() {
        FormFields form(true, {});
        form.restrictToHttp();
        form.show();
        auto* type = form.findChild<QComboBox*>("nodeType");
        QVERIFY(type && type->isVisible() && !type->isEnabled());
        QCOMPARE(type->count(), 1);
        QCOMPARE(type->currentText(), "HTTP");
        QVERIFY(!form.findChild<QLineEdit*>("subscriptionAddress")->isVisible());
        form.findChild<QLineEdit*>("httpServer")->setText("other.invalid");
        form.findChild<QLineEdit*>("httpPort")->setText("83");
        auto* user = form.findChild<QLineEdit*>("httpUsername");
        auto* password = form.findChild<QLineEdit*>("httpPassword");
        user->setText("test");
        password->setText("fixture");
        const auto node = form.takeNode();
        QVERIFY(node && node->passwordProtocol == PasswordFormProtocol::Http && !node->vless);
        QVERIFY(user->text().isEmpty() && password->text().isEmpty());
        QVERIFY(!form.takeNode());
        type->addItem("SOCKS5");
        type->setCurrentText("SOCKS5");
        QVERIFY(!form.takeNode());
    }

    void passwordFastOpenIsAnIndependentDraftForEachManualProtocol() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            FormFields form(false, {});
            form.resize(500, 560);
            form.show();
            auto* type = form.findChild<QComboBox*>("nodeType");
            auto* request = form.findChild<QAbstractButton*>("passwordFastOpen");
            QVERIFY(type && request && !request->isVisible() && !request->isEnabled());
            QCOMPARE(request->accessibleName(), english ? "TCP Fast Open" : "TCP 快速打开");
            for (const auto* name : {"HTTP", "SOCKS5", "Shadowsocks", "Trojan"}) {
                type->setCurrentText(name);
                QVERIFY(request->isVisible() && request->isEnabled() && !request->isChecked());
                form.findChild<QLineEdit*>("httpServer")->setText("edge.invalid");
                form.findChild<QLineEdit*>("httpPort")->setText("443");
                request->setFocus();
                QTest::keyClick(request, Qt::Key_Space);
                QVERIFY(request->isChecked());
                QTest::mouseClick(request, Qt::LeftButton);
                QVERIFY(!request->isChecked());
                QTest::keyClick(request, Qt::Key_Return);
                if (type->currentText() == "Shadowsocks" || type->currentText() == "Trojan")
                    form.findChild<QLineEdit*>("httpPassword")->setText("fixture");
                const auto value = form.takeNode();
                QVERIFY(value && value->passwordTcpFastOpen && !value->vless);
            }
            type->setCurrentText("VLESS");
            auto* vless = form.findChild<QAbstractButton*>("vlessFastOpen");
            QVERIFY(!request->isVisible() && !request->isEnabled() && !request->isChecked());
            QVERIFY(vless && vless->isVisible() && !vless->isChecked());
            vless->click();
            form.findChild<QLineEdit*>("vlessHost")->setText("edge.invalid");
            form.findChild<QLineEdit*>("vlessPort")->setText("443");
            form.findChild<QLineEdit*>("vlessUuid")->setText("e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
            const auto value = form.takeNode();
            QVERIFY(value && value->vless && value->vless->tcpFastOpen && !value->passwordTcpFastOpen);
            type->setCurrentText("HTTP");
            QVERIFY(!request->isChecked() && !vless->isChecked());
            request->click();
            type->setCurrentIndex(0);
            QVERIFY(!request->isVisible() && !request->isEnabled() && !request->isChecked());
        }
    }

    void passwordFastOpenEditCanDisableTheSavedPreferenceWithoutNewCredentials() {
        using Protocol = PasswordFormProtocol;
        for (const auto protocol : {Protocol::Http, Protocol::Socks5, Protocol::ShadowsocksAes128Gcm,
                                    Protocol::TrojanTls}) {
            FormFields form(true, {});
            form.populatePasswordEditor(protocol, "edge.invalid", 443, true, "Office", "Local", {},
                                        false, {}, true);
            auto* request = form.findChild<QAbstractButton*>("passwordFastOpen");
            QVERIFY(request && request->isChecked());
            const auto current = form.takeNode();
            QVERIFY(current && current->passwordTcpFastOpen && current->passwordProtocol == protocol);
            request->click();
            const auto changed = form.takeNode();
            QVERIFY(changed && !changed->passwordTcpFastOpen && changed->passwordProtocol == protocol &&
                    changed->username.isEmpty() && changed->password.isEmpty());
        }
    }

    void disablingVlessTlsWithDefaultCertificateNameRequiresAnotherUuidEntry() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            FormFields form(true, {});
            form.populateVlessEditor("edge.invalid", 443, "Office", "Local", {}, false, {});
            auto* tls = form.findChild<QComboBox*>("vlessTls");
            auto* uuid = form.findChild<QLineEdit*>("vlessUuid");
            auto* name = form.findChild<QLineEdit*>("vlessCertificateName");
            QVERIFY(tls && uuid && name && name->text().isEmpty() && uuid->text().isEmpty());
            const auto original = form.takeNode();
            QVERIFY(original && original->vless && original->vless->tls && original->password.isEmpty());
            tls->setCurrentIndex(1);
            QVERIFY(!form.takeNode() && name->text().isEmpty() && uuid->text().isEmpty());
            QCOMPARE(uuid->accessibleDescription(), english ? "Enter the UUID again." : "请重新填写 UUID");
            tls->setCurrentIndex(0);
            const auto unchanged = form.takeNode();
            QVERIFY(unchanged && unchanged->vless && unchanged->vless->tls &&
                    unchanged->password.isEmpty());
            tls->setCurrentIndex(1);
            QVERIFY(!form.takeNode());
            uuid->setText("e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
            const auto plain = form.takeNode();
            QVERIFY(plain && plain->vless && !plain->vless->tls && plain->certificateName.isEmpty() &&
                    !plain->password.isEmpty() && uuid->text().isEmpty() && !uuid->isUndoAvailable());
            QVERIFY(!form.takeNode());
            FormFields previouslyPlain(true, {});
            previouslyPlain.populateVlessEditor("edge.invalid", 443, "Office", "Local", {}, false,
                                                VlessFormOptions{false});
            const auto retained = previouslyPlain.takeNode();
            QVERIFY(retained && retained->vless && !retained->vless->tls && retained->password.isEmpty());
        }
    }

    void certificateNameIsOptionalAndLimitedToAsciiDnsNames() {
        const auto label = QString(63, 'x');
        const auto maximum = label + '.' + label + '.' + label + '.' + QString(61, 'a');
        QCOMPARE(maximum.size(), 253);
        for (const auto& value : QStringList{"", "x.Y", "9.example", "1-a.c9", maximum})
            QVERIFY(validCertificateName(value));
        for (const auto& value : QStringList{" ", "a", " a.b", "a.b ", ".x", "a.", "a.b.",
                                               "a..b", "a.-b", "a-.b", "-a.b", "a.b-", "a.b_c",
                                               "a.123", "192.0.2.1", "test:443", "test.invalid:443",
                                               "https://test.invalid", "*.invalid", "测试.invalid",
                                               "a.b\n", label + "x.net", maximum + 'x'})
            QVERIFY(!validCertificateName(value));
    }

    void certificateNameCannotBeInheritedByAnotherProtocolOrPlainVless() {
        FormFields form(true, {});
        form.show();
        auto* type = form.findChild<QComboBox*>("nodeType");
        auto* trojan = form.findChild<QLineEdit*>("trojanCertificateName");
        QVERIFY(type && trojan && !trojan->isVisible() && !trojan->isEnabled());
        type->setCurrentText("Trojan");
        trojan->setText("service.invalid");
        type->setCurrentText("VLESS");
        auto* vless = form.findChild<QLineEdit*>("vlessCertificateName");
        auto* tls = form.findChild<QComboBox*>("vlessTls");
        QVERIFY(vless && tls && vless->isVisible() && vless->text().isEmpty());
        QVERIFY(trojan->text().isEmpty() && !trojan->isUndoAvailable());
        form.findChild<QLineEdit*>("vlessHost")->setText("192.0.2.8");
        form.findChild<QLineEdit*>("vlessPort")->setText("443");
        form.findChild<QLineEdit*>("vlessUuid")->setText("e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
        vless->setText("vless.invalid");
        tls->setCurrentIndex(1);
        QVERIFY(!vless->isVisible() && !vless->isEnabled() && vless->text().isEmpty() &&
                !vless->isUndoAvailable());
        vless->setText("stale.invalid");
        QVERIFY(!form.takeNode() && vless->text().isEmpty());
        const auto plain = form.takeNode();
        QVERIFY(plain && plain->vless && !plain->vless->tls && plain->certificateName.isEmpty());
        tls->setCurrentIndex(0);
        QVERIFY(vless->isVisible() && vless->isEnabled() && vless->text().isEmpty());
        vless->setText("vless.invalid");
        type->setCurrentText("Trojan");
        QVERIFY(vless->text().isEmpty() && !vless->isUndoAvailable() && trojan->text().isEmpty());
        for (const auto* next : {"Subscribe", "Shadowsocks", "SOCKS5", "HTTP"}) {
            trojan->setText("service.invalid");
            type->setCurrentText(next);
            QVERIFY(!trojan->isVisible() && !trojan->isEnabled() && trojan->text().isEmpty());
            type->setCurrentText("Trojan");
            QVERIFY(trojan->isVisible() && trojan->text().isEmpty());
        }
    }

    void changingCertificateNameIncludingResetRequiresFreshCredentials() {
        for (bool vless : {false, true}) {
            FormFields form(true, {});
            if (vless)
                form.populateVlessEditor("192.0.2.8", 443, "Office", "Local", {}, false, {},
                                         "old.invalid");
            else
                form.populatePasswordEditor(PasswordFormProtocol::TrojanTls, "192.0.2.8", 443, true,
                                            "Office", "Local", {}, false, "old.invalid");
            auto* name = form.findChild<QLineEdit*>(
                vless ? "vlessCertificateName" : "trojanCertificateName");
            auto* secret = form.findChild<QLineEdit*>(vless ? "vlessUuid" : "httpPassword");
            QVERIFY(name && secret && name->text() == "old.invalid" && secret->text().isEmpty());
            const auto original = form.takeNode();
            QVERIFY(original && original->certificateName == "old.invalid" &&
                    original->password.isEmpty());
            for (const auto* next : {"other.invalid", ""}) {
                name->setText(next);
                QVERIFY(!form.takeNode() && !secret->accessibleDescription().isEmpty());
                secret->setText(vless ? "e3ad4f94-d093-4f09-a89f-4a6ac2526ede" : "fixture");
                const auto revised = form.takeNode();
                QVERIFY(revised && revised->certificateName == next && !revised->password.isEmpty() &&
                        revised->server == "192.0.2.8" && secret->text().isEmpty());
            }
        }
    }

    void manualRemarkRejectsInvisibleChangesButKeepsEmptyAndOriginalValues() {
        FormFields added(true, {});
        added.findChild<QLineEdit*>("httpServer")->setText("edge.invalid");
        added.findChild<QLineEdit*>("httpPort")->setText("443");
        FormFields edited(true, {});
        const QString original = QString("Existing") + QChar(0x00ad);
        edited.populateVlessEditor("edge.invalid", 443, original, "Local", {}, false, {});
        auto old = edited.takeNode();
        QVERIFY(old && old->remark == original);
        for (auto* form : {&added, &edited}) {
            auto* field = form->findChild<QLineEdit*>(form == &added ? "httpRemark" : "vlessRemark");
            QVERIFY(field);
            for (const auto& invalid : {QString(QChar(0x202f)), QString("A") + QChar(0x061c),
                                        QString("B") + QChar(0x00ad)}) {
                field->setText(invalid);
                QVERIFY(!form->takeNode() && !field->accessibleDescription().isEmpty());
            }
            field->setText({});
            const auto automatic = form->takeNode();
            QVERIFY(automatic && automatic->remark.isEmpty());
            field->setText("Pacific");
            const auto visible = form->takeNode();
            QVERIFY(visible && visible->remark == "Pacific");
        }
    }

    void passwordOnlyProtocolsRequireOnePasswordAndShowAFixedFact_data() {
        QTest::addColumn<PasswordFormProtocol>("protocol");
        QTest::newRow("Shadowsocks") << PasswordFormProtocol::ShadowsocksAes128Gcm;
        QTest::newRow("Trojan") << PasswordFormProtocol::TrojanTls;
    }

    void passwordOnlyProtocolsRequireOnePasswordAndShowAFixedFact() {
        QFETCH(PasswordFormProtocol, protocol);
        const bool trojan = protocol == PasswordFormProtocol::TrojanTls;
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            FormFields fields(true, {});
            fields.show();
            auto* type = fields.findChild<QComboBox*>("nodeType");
            auto* user = fields.findChild<QLineEdit*>("httpUsername");
            auto* password = fields.findChild<QLineEdit*>("httpPassword");
            auto* method = fields.findChild<QLabel*>(trojan ? "trojanTls" : "shadowsocksMethod");
            auto* other = fields.findChild<QLabel*>(trojan ? "shadowsocksMethod" : "trojanTls");
            QVERIFY(type && user && password && method && other);
            user->setText("fixture");
            password->setText("old");
            type->setCurrentText(QTest::currentDataTag());
            QCOMPARE(fields.protocolName(), QTest::currentDataTag());
            QVERIFY(method->isVisible() && method->focusPolicy() == Qt::NoFocus);
            QVERIFY(!other->isVisible());
            QCOMPARE(method->accessibleDescription(), method->text());
            if (trojan) {
                QCOMPARE(method->text(), english ? "Certificate verification required" : "强制校验证书");
                QCOMPARE(method->accessibleName(), "TLS");
            } else {
                QCOMPARE(method->text(), "aes-128-gcm");
                QCOMPARE(method->accessibleName(), english ? "Cipher" : "加密方法");
            }
            QVERIFY(!user->isVisible() && !user->isEnabled() && user->text().isEmpty());
            QVERIFY(password->text().isEmpty() && !password->isUndoAvailable());
            QCOMPARE(password->echoMode(), QLineEdit::Password);
            QCOMPARE(password->placeholderText(), english ? "Required" : "必填");
            fields.findChild<QLineEdit*>("httpServer")->setText("edge.invalid");
            fields.findChild<QLineEdit*>("httpPort")->setText("8388");
            QVERIFY(!fields.takeNode());
            QCOMPARE(password->accessibleDescription(), english ? "Enter a password." : "请输入密码");
            for (auto invalid : {QString("abc\n"), QString("a\rb"), QString(QChar::Null),
                                 QString(129, 'x')}) {
                password->setText(invalid);
                QVERIFY(!fields.takeNode());
            }
            password->setText(QString(128, 'x'));
            user->setText("unexpected");
            QVERIFY(!fields.takeNode() && user->text().isEmpty());
            auto value = fields.takeNode();
            QVERIFY(value && value->passwordProtocol == protocol &&
                    !value->vless && value->username.isEmpty() && value->password.size() == 128);
            QVERIFY(password->text().isEmpty() && !password->isUndoAvailable());
            QVERIFY(!fields.takeNode());
            password->setText("fixture");
            type->setCurrentText(trojan ? "Shadowsocks" : "Trojan");
            QVERIFY(!method->isVisible() && other->isVisible());
            QVERIFY(password->text().isEmpty() && !password->isUndoAvailable() && !fields.takeNode());
            password->setText("fixture");
            type->setCurrentText("SOCKS5");
            QVERIFY(!method->isVisible() && !other->isVisible() && user->isVisible() && user->isEnabled());
            QVERIFY(password->text().isEmpty() && !password->isUndoAvailable());
        }
    }

    void passwordOnlyRetainsOnlyAuthenticatedUnchangedEndpoints_data() {
        passwordOnlyProtocolsRequireOnePasswordAndShowAFixedFact_data();
    }

    void passwordOnlyRetainsOnlyAuthenticatedUnchangedEndpoints() {
        QFETCH(PasswordFormProtocol, protocol);
        using Protocol = PasswordFormProtocol;
        FormFields fields(true, {});
        fields.populatePasswordEditor(protocol, "edge.invalid", 8388, true, "Office", "Local",
                                      "9 ms", true);
        auto* type = fields.findChild<QComboBox*>("nodeType");
        QVERIFY(type && type->isHidden() && !type->isEnabled());
        type->setCurrentText(protocol == Protocol::TrojanTls ? "Shadowsocks" : "Trojan");
        QCOMPARE(fields.protocolName(), QTest::currentDataTag());
        auto* password = fields.findChild<QLineEdit*>("httpPassword");
        QVERIFY(password && password->text().isEmpty() && !password->isUndoAvailable());
        QCOMPARE(password->placeholderText(), "已保存");
        auto original = fields.takeNode();
        QVERIFY(original && original->passwordProtocol == protocol &&
                original->password.isEmpty() && original->username.isEmpty() && original->favorite);
        fields.findChild<QLineEdit*>("httpPort")->setText("8389");
        QVERIFY(!fields.takeNode());
        fields.findChild<QLineEdit*>("httpPort")->setText("8388");
        fields.findChild<QLineEdit*>("httpServer")->setText("other.invalid");
        QVERIFY(!fields.takeNode() && !password->accessibleDescription().isEmpty());
        password->setText("fixture");
        auto changed = fields.takeNode();
        QVERIFY(changed && changed->username.isEmpty() && !changed->password.isEmpty());
        fields.findChild<QLineEdit*>("httpServer")->setText("edge.invalid");
        QVERIFY(!fields.takeNode());
        FormFields unknown(true, {});
        unknown.populatePasswordEditor(static_cast<Protocol>(255), "a.invalid", 80, true,
                                       "Office", "Local", {}, false);
        QVERIFY(!unknown.acceptsNode() && !unknown.takeNode());
    }

    void endpointErrorKeepsTheFavoriteInsideItsPaintedGroup_data() {
        passwordOnlyProtocolsRequireOnePasswordAndShowAFixedFact_data();
    }

    void endpointErrorKeepsTheFavoriteInsideItsPaintedGroup() {
        QFETCH(PasswordFormProtocol, protocol);
        FormFields fields(true, {});
        fields.populatePasswordEditor(protocol, "edge.invalid", 8388, true, "Office", "Local",
                                      {}, false);
        fields.resize(560, 520);
        fields.show();
        auto* favorite = fields.findChild<QAbstractButton*>("nodeFavorite");
        auto* port = fields.findChild<QLineEdit*>("httpPort");
        auto* error = fields.findChild<QLabel*>("fieldError");
        QVERIFY(favorite && port && error);
        const auto sample = [&] {
            // 在开关下边缘同一高度取分组中央的底色，避开文字和开关。
            const QRect pixel(fields.width() / 2, favorite->geometry().bottom(), 1, 1);
            return fields.grab(pixel).toImage().pixelColor(0, 0);
        };
        const auto before = sample();
        const int top = favorite->y();
        port->setText("8389");
        QVERIFY(!fields.takeNode() && error->isVisible());
        QTRY_VERIFY(favorite->y() > top);
        QCOMPARE(sample(), before);
        fields.findChild<QLineEdit*>("httpPassword")->setText("fixture");
        QTRY_COMPARE(favorite->y(), top);
        QCOMPARE(sample(), before);
    }

    void subscriptionRenameRejectsReservedOrDuplicatePublicNames() {
        SubscriptionNameFields fields("Pacific", {"North", "节点", "Ä"});
        bool valid = true;
        fields.setValidityChanged([&](bool enabled) { valid = enabled; });
        fields.show();
        auto* editor = fields.findChild<QLineEdit*>("subscriptionName");
        auto* error = fields.findChild<QLabel*>("fieldError");
        QVERIFY(editor && error && !valid && !error->isVisible());
        QCOMPARE(editor->text(), "Pacific");
        editor->setText(" PACIFIC ");
        QVERIFY(!fields.name() && !valid && !error->isVisible());
        for (auto text : {"", "　 ", " Local ", "LOCAL NODES", "本地节点", "本地组", "本地",
                          "https://example.invalid/list", "a@b", "a=b", "a?b", "Bearer test",
                          "test\nname", "00000000-1111-2222-3333-444444444444"}) {
            editor->setText(text);
            QVERIFY(!valid && !fields.name() && error->isVisible());
            QCOMPARE(error->text(), "请输入有效的订阅名称");
            QCOMPARE(editor->accessibleDescription(), error->text());
        }
        for (const auto invisible : {QChar(0x00ad), QChar(0x061c), QChar(0x202e)}) {
            for (const auto& text : {QString(invisible), QString("NORTH") + invisible,
                                     QString("Pac") + invisible + "ific"}) {
                editor->setText(text);
                QVERIFY(!valid && !fields.name() && error->isVisible());
                QCOMPARE(error->text(), "请输入有效的订阅名称");
            }
        }
        for (auto text : {" NORTH ", " 节点 "}) {
            editor->setText(text);
            QVERIFY(!valid && !fields.name());
            QCOMPARE(error->text(), "订阅名称已存在");
        }
        editor->setText(" ä ");
        QVERIFY(valid && fields.name() == QString("ä"));
        editor->setText(QString(42, QChar(0x4e2d)) + "ab");
        QVERIFY(valid && fields.name() == editor->text() && !error->isVisible());
        editor->setText(editor->text() + " ");
        QVERIFY(!valid && !fields.name());
        SubscriptionNameFields legacy("Pa\u00adcific", {"\u061c　Of\u00adfice \u061c"});
        auto* legacyName = legacy.findChild<QLineEdit*>("subscriptionName");
        legacyName->setText("OFFICE");
        QVERIFY(!legacy.name());
        QCOMPARE(legacyName->accessibleDescription(), "订阅名称已存在");
        legacyName->setText("Pacific");
        QVERIFY(legacy.name() == QString("Pacific"));
    }

    void failedQuickSaveRestoresOnlyTheNonSensitiveRemark() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            FormFields fields(FormFields::QuickSubscription{});
            fields.show();
            fields.setRemark("Pacific");
            fields.setRemark("https://example.invalid/never-restore");
            fields.showSubscriptionError(true);
            auto* address = fields.findChild<QLineEdit*>("subscriptionAddress");
            auto* error = fields.findChild<QLabel*>("fieldError");
            QVERIFY(address && error && error->isVisible());
            QVERIFY(address->text().isEmpty() && !address->isUndoAvailable());
            QCOMPARE(fields.remark(), "Pacific");
            QCOMPARE(error->text(), english ? "Unable to save subscription." : "无法保存订阅");
            QCOMPARE(address->accessibleDescription(), error->text());
            address->setText("https://example.invalid/list");
            QVERIFY(!error->isVisible());
            auto retry = fields.takeSubscription();
            QVERIFY(retry && retry->name == "Pacific");
        }
    }

    void subscriptionPreviewChecksOptionsAndConsumesOnlySecrets() {
        FormFields fields(false, {});
        fields.setSubscriptionPreview([] {});
        fields.show();
        auto edit = [&](const char* name) { return fields.findChild<QLineEdit*>(name); };
        auto* address = edit("subscriptionAddress");
        auto* remark = edit("subscriptionRemark");
        auto* filter = edit("subscriptionFilter");
        auto* agent = edit("subscriptionUserAgent");
        auto* limit = edit("subscriptionLimit");
        auto* preview = fields.findChild<QToolButton*>("previewSubscription");
        auto* error = fields.findChild<QLabel*>("fieldError");
        QVERIFY(address && remark && filter && agent && limit && preview && error);
        QCOMPARE(limit->text(), "500");
        QCOMPARE(agent->echoMode(), QLineEdit::Password);
        fields.fillScanSample();
        QVERIFY(!preview->isEnabled() && !fields.takeSubscription());
        address->setText("https://example.invalid/list");
        QVERIFY(preview->isEnabled());
        for (const auto invisible : {QChar(0x00ad), QChar(0x061c)}) {
            remark->setText(QString("Pacific") + invisible);
            QVERIFY(!fields.takeSubscription());
            QVERIFY(error->isVisible() && !remark->accessibleDescription().isEmpty());
            QVERIFY(!address->text().isEmpty());
        }
        address->setFocus();
        remark->setText(QString(43, QChar(0x4e2d)));
        QVERIFY(!fields.takeSubscription());
        QVERIFY(error->isVisible() && !remark->accessibleDescription().isEmpty());
        remark->setText(QString(42, QChar(0x4e2d)) + "AB");
        filter->setText(QString(129, 'x'));
        QVERIFY(!fields.takeSubscription());
        filter->setText(QString(128, 'x'));
        for (const QString& invalid : {QString(257, 'x'), QString("test\nagent"), QString("示例")}) {
            agent->setText(invalid);
            QVERIFY(!fields.takeSubscription());
            QVERIFY(!agent->accessibleDescription().isEmpty());
        }
        agent->setText(QString(256, '~'));
        for (const auto* invalid : {"", "0", "-1", "501", "3.5", "1  "}) {
            limit->setText(invalid);
            QVERIFY(!fields.takeSubscription());
            QVERIFY(!limit->accessibleDescription().isEmpty());
        }
        limit->setText("1");
        auto value = fields.takeSubscription();
        QVERIFY(value && value->url == "https://example.invalid/list");
        QCOMPARE(value->limit, 1u);
        QCOMPARE(value->name, remark->text());
        QCOMPARE(value->filter, filter->text());
        QVERIFY(value->userAgent == QString(256, '~'));
        QVERIFY(!preview->isEnabled() && !fields.takeSubscription());
        for (auto* sensitive : {address, agent})
            QVERIFY(sensitive->text().isEmpty() && !sensitive->isUndoAvailable());
        agent->setText("test");
        fields.findChild<QComboBox*>("nodeType")->setCurrentText("HTTP");
        QVERIFY(!preview->isVisible() && !fields.takeSubscription() && agent->text().isEmpty());
        QVERIFY(edit("httpRemark")->text().isEmpty());
        fields.findChild<QComboBox*>("nodeType")->setCurrentIndex(0);
        QVERIFY(remark->text() == value->name && filter->text() == value->filter);
        limit->setText("500");
        address->setText("https://example.invalid/retry");
        value = fields.takeSubscription();
        QVERIFY(value && value->limit == 500 && value->userAgent.isEmpty());
    }

    void profileSourceSharesHttpsChecksAndClearsAddressOnHandoffOrHide() {
        ProfileFields fields(ProfileFields::Source::Url);
        fields.show();
        auto* name = fields.findChild<QLineEdit*>("profileName");
        auto* url = fields.findChild<QLineEdit*>("profileUrl");
        auto* error = fields.findChild<QLabel*>("fieldError");
        QVERIFY(name && url && error && !fields.findChild<QPlainTextEdit*>());
        QCOMPARE(url->echoMode(), QLineEdit::Password);
        QCOMPARE(url->placeholderText(), "https://");
        QVERIFY(!fields.beginPreview());
        QCOMPARE(name->accessibleDescription(), "请输入配置名称");
        name->setText("work");
        for (auto* invalid : {"http://feed.example.invalid/", "https://user@feed.example.invalid/",
                              "https://feed.example.invalid/%0d", "https://feed.example.invalid/#"}) {
            url->setText(invalid);
            QVERIFY(!fields.beginPreview());
            QVERIFY(error->isVisible());
            QCOMPARE(url->accessibleDescription(), "请输入有效的 HTTPS 网址");
            QVERIFY(!error->text().contains("feed"));
        }
        const QString valid = "https://feed.example.invalid/test.conf?key=demo";
        url->setText(valid);
        QVERIFY(!error->isVisible() && url->accessibleDescription().isEmpty());
        const auto input = fields.beginPreview();
        QVERIFY(input && *input == valid);
        QVERIFY(name->isReadOnly() && url->isReadOnly());
        QVERIFY(url->text().isEmpty() && !url->isUndoAvailable());
        QVERIFY(!fields.beginPreview());
        fields.showError("无法导入配置，请检查名称和网址");
        QCOMPARE(fields.name(), "work");
        QVERIFY(!name->isReadOnly() && !url->isReadOnly() && url->text().isEmpty());
        url->setText(valid);
        fields.hide();
        url->undo();
        QVERIFY(url->text().isEmpty() && !url->isUndoAvailable());
    }

    void onlyExplicitHttpsSourcesCanBeTakenOnce() {
        for (bool quick : {true, false}) {
            auto form = quick ? std::make_unique<FormFields>(FormFields::QuickSubscription{})
                              : std::make_unique<FormFields>(false, std::function<void(bool)>{});
            form->show();
            auto* input = form->findChild<QLineEdit*>("subscriptionAddress");
            auto* error = form->findChild<QLabel*>("fieldError");
            QVERIFY(input && input->isEnabled() && error);
            QCOMPARE(input->echoMode(), QLineEdit::Password);
            QCOMPARE(input->placeholderText(), "https://");
            bool ready = true;
            form->setSubscriptionValidityChanged([&](bool value) { ready = value; });
            QVERIFY(!ready);
            const QString prefix = "https://feed.example.invalid/";
            const auto limit = prefix + QString(4096 - prefix.size(), 'a');
            const QStringList invalid{
                "", "https://", "http://feed.example.invalid/list", "file:///local",
                "https://name:secret@feed.example.invalid/list", "https://@feed.example.invalid/",
                "https://feed.example.invalid:/list", "https://feed.example.invalid:0/list",
                "https://feed.example.invalid:65536/list", "https://scan.example.invalid/sample",
                prefix + "one#part", prefix + "#", prefix + "a b", prefix + "\\name",
                prefix + QChar(0x85), prefix + QChar::Null, prefix + "%0D%0A", prefix + "%5c",
                prefix + "%ZZ", limit + "a", prefix + QString(500, QChar(0x4e2d))};
            for (const auto& text : invalid) {
                input->setText(text);
                QVERIFY(!ready);
                QVERIFY(!form->takeSubscriptionAddress());
                QVERIFY(input->text() == text);
                QVERIFY(error->isVisible() && !error->text().contains("secret"));
                QCOMPARE(input->accessibleDescription(), error->text());
            }
            const QStringList accepted{prefix + "list?key=example", limit,
                                       "HTTPS://feed.example.invalid:8443/path%20one?user=a@b"};
            for (const auto& text : accepted) {
                input->setText(text);
                QVERIFY(ready && form->validateSubscriptionAddress());
                QVERIFY(!error->isVisible() && input->accessibleDescription().isEmpty());
                QVERIFY(!form->takeNode());
                const auto value = form->takeSubscriptionAddress();
                QVERIFY(value && *value == text);
                QVERIFY(!ready && input->text().isEmpty() && !input->isUndoAvailable());
                QVERIFY(!form->takeSubscriptionAddress());
            }
            input->setText(prefix);
            form->hide();
            input->undo();
            QVERIFY(input->text().isEmpty() && !ready && !input->isUndoAvailable());
        }
    }

    void profileEditorKeepsInvalidInputForCorrection() {
        ProfileFields fields;
        fields.show();
        auto* name = fields.findChild<QLineEdit*>("profileName");
        auto* rules = fields.findChild<QPlainTextEdit*>("profileRules");
        auto* error = fields.findChild<QLabel*>("profileError");
        QVERIFY(name && rules && error);
        QVERIFY(fields.name().isEmpty() && rules->tabChangesFocus());
        QCOMPARE(fields.rules(), "MATCH,PROXY");
        QCOMPARE(name->accessibleName(), "配置名称");
        QCOMPARE(rules->accessibleName(), "规则");
        name->setText("work");
        rules->setPlainText("DOMAIN,example.test,DIRECT\nMATCH,UNKNOWN");
        QVERIFY(fields.beginPreview());
        QVERIFY(name->isReadOnly() && rules->isReadOnly());
        fields.showError("请检查配置名称和规则");
        QVERIFY(!name->isReadOnly() && !rules->isReadOnly() && error->isVisible());
        QCOMPARE(fields.name(), "work");
        QCOMPARE(fields.rules(), "DOMAIN,example.test,DIRECT\nMATCH,UNKNOWN");
        rules->setPlainText("MATCH,DIRECT");
        QVERIFY(!error->isVisible());
    }

    void fileSelectionSharesTheScanRowWithoutTouchingTheSubscription() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            FormFields form(false, {});
            int picks = 0;
            int cancellations = 0;
            form.setImportDemoList([&] { ++picks; }, [&] { ++cancellations; });
            form.resize(600, 360);
            form.show();
            auto* type = form.findChild<QComboBox*>("nodeType");
            auto* address = form.findChild<QLineEdit*>("subscriptionAddress");
            auto* scan = form.findChild<QToolButton*>("scanSampleAction");
            auto* pick = form.findChild<QToolButton*>("importDemoListAction");
            QVERIFY(type && address && scan && pick && pick->isVisible() && pick->isEnabled());
            QCOMPARE(pick->accessibleName(), english ? "Import from file" : "从文件导入");
            QCOMPARE(pick->y(), scan->y());
            QVERIFY(scan->geometry().right() < pick->x() && pick->geometry().right() < form.width());
            address->setText("https://manual.invalid/list");
            QTest::keyClick(pick, Qt::Key_Space);
            QCOMPARE(picks, 1);
            QCOMPARE(address->text(), "https://manual.invalid/list");
            QVERIFY(!form.takeNode());
            type->setCurrentText("HTTP");
            QCOMPARE(cancellations, 1);
            QVERIFY(!pick->isVisible() && !pick->isEnabled());
            pick->click();
            type->setCurrentIndex(0);
            QVERIFY(pick->isVisible() && pick->isEnabled());
            form.setImportDemoList({});
            QVERIFY(!pick->isVisible() && !pick->isEnabled());
            pick->click();
            QCOMPARE(picks, 1);
        }
    }

    void udpIsReadOnlyAndOnlyLegacyVlessCanExplicitlyTurnItOff() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            const QString unavailable = english ? "Unavailable" : "不可用";
            const QString caption = english ? "UDP forwarding" : "UDP 转发";
            for (auto protocol : {PasswordFormProtocol::Http, PasswordFormProtocol::Socks5}) {
                FormFields form(true, {});
                form.populatePasswordEditor(protocol, "a.invalid", 1080, false, "A", "Local",
                                            {}, false);
                auto* fact = form.findChild<QLabel*>("passwordUdp");
                QVERIFY(fact && fact->focusPolicy() == Qt::NoFocus);
                QCOMPARE(fact->accessibleName(), caption);
                QCOMPARE(fact->text(), unavailable);
                QVERIFY(form.takeNode());
            }
            FormFields create(true, {});
            create.findChild<QComboBox*>("nodeType")->setCurrentText("VLESS");
            auto* add = create.findChild<QComboBox*>("vlessUdp");
            QVERIFY(add && !add->isEnabled() && add->count() == 1);
            QCOMPARE(add->currentText(), unavailable);
            for (bool legacy : {false, true}) {
                FormFields form(true, {});
                VlessFormOptions options;
                options.xudp = legacy;
                form.populateVlessEditor("a.invalid", 443, "A", "Local", {}, true, options);
                auto* field = form.findChild<QComboBox*>("vlessUdp");
                QVERIFY(field);
                QCOMPARE(field->accessibleName(), caption);
                if (legacy) {
                    QVERIFY(field->isEnabled() && field->count() == 2 && !form.takeNode());
                    QCOMPARE(field->currentText(), "xudp · " + unavailable);
                    QCOMPARE(field->accessibleDescription(),
                             english ? "Turn off UDP forwarding first." : "请先关闭 UDP 转发");
                    field->setCurrentIndex(1);
                    QVERIFY(field->accessibleDescription().isEmpty());
                    QCOMPARE(field->currentText(), english ? "Off" : "关闭");
                } else {
                    QCOMPARE(field->currentText(), unavailable);
                }
                form.setEnabled(false);
                form.setEnabled(true);
                QVERIFY(!field->isEnabled() && field->count() == 1);
                const auto saved = form.takeNode();
                QVERIFY(saved && saved->favorite && saved->vless && !saved->vless->xudp);
            }
        }
    }

    void socks5AllowsAnonymousOrPairedCredentialsButNeverCarriesThemAcrossTypes() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            FormFields form(false, {});
            auto* type = form.findChild<QComboBox*>("nodeType");
            auto* user = form.findChild<QLineEdit*>("httpUsername");
            auto* secret = form.findChild<QLineEdit*>("httpPassword");
            QVERIFY(type && user && secret);
            type->setCurrentText("SOCKS5");
            form.findChild<QLineEdit*>("httpServer")->setText("edge.invalid");
            form.findChild<QLineEdit*>("httpPort")->setText("1080");
            auto node = form.takeNode();
            QVERIFY(node && node->passwordProtocol == PasswordFormProtocol::Socks5 &&
                    !node->vless && node->username.isEmpty() && node->password.isEmpty());
            secret->setText("example");
            QVERIFY(!form.takeNode());
            const QString paired =
                english ? "Enter both a username and a password." : "请同时填写用户名和密码";
            QCOMPARE(user->accessibleDescription(), paired);
            secret->clear();
            user->setText("demo");
            QVERIFY(!form.takeNode());
            QCOMPARE(secret->accessibleDescription(), paired);
            secret->setText("example");
            type->setCurrentText("HTTP");
            user->undo();
            secret->undo();
            QVERIFY(user->text().isEmpty() && secret->text().isEmpty());
            node = form.takeNode();
            QVERIFY(node && node->passwordProtocol == PasswordFormProtocol::Http);
            type->setCurrentText("SOCKS5");
            user->setText("demo");
            secret->setText("example");
            node = form.takeNode();
            QVERIFY(node && node->passwordProtocol == PasswordFormProtocol::Socks5 &&
                    !node->username.isEmpty() && !node->password.isEmpty());
            QVERIFY(!form.takeNode() && user->text().isEmpty() && secret->text().isEmpty());
        }
    }

    void socks5EditorKeepsTheSavedProtocolAndRequiresReauthenticationOnAddressChange() {
        FormFields form(true, {});
        form.populatePasswordEditor(PasswordFormProtocol::Socks5, "a.invalid", 1080, true,
                                    "A", "本地", {}, false);
        auto* type = form.findChild<QComboBox*>("nodeType");
        QVERIFY(type && type->isHidden() && !type->isEnabled());
        type->setCurrentText("HTTP");
        QCOMPARE(form.protocolName(), "SOCKS5");
        const auto saved = form.takeNode();
        QVERIFY(saved && saved->passwordProtocol == PasswordFormProtocol::Socks5 &&
                saved->username.isEmpty() && saved->password.isEmpty());
        form.findChild<QLineEdit*>("httpServer")->setText("b.invalid");
        QVERIFY(!form.takeNode());
        QVERIFY(!form.findChild<QLineEdit*>("httpUsername")->accessibleDescription().isEmpty());
    }

    void englishValidationPreservesUserTextAndProtocolValues() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        nuclearboat::ui::setEnglish(true);
        FormFields form(false, {});
        auto* type = form.findChild<QComboBox*>("nodeType");
        QVERIFY(type);
        QCOMPARE(type->currentText(), "Subscription");
        type->setCurrentText("HTTP");
        form.setRemark("工作线路");
        auto* server = form.findChild<QLineEdit*>("httpServer");
        auto* port = form.findChild<QLineEdit*>("httpPort");
        QVERIFY(server && port && !form.takeNode());
        QCOMPARE(server->accessibleDescription(), "Enter a host name or IP address.");
        server->setText("example.invalid");
        port->setText("70000");
        QVERIFY(!form.takeNode());
        QCOMPARE(port->accessibleDescription(), "Enter a port number from 1 to 65535.");
        port->setText("8080");
        auto node = form.takeNode();
        QVERIFY(node);
        QCOMPARE(node->remark, "工作线路");
        type->setCurrentText("VLESS");
        auto* tls = form.findChild<QComboBox*>("vlessTls");
        auto* host = form.findChild<QLineEdit*>("vlessHost");
        QVERIFY(tls && host && form.acceptsVless());
        QCOMPARE(tls->currentText(), "On");
        QCOMPARE(host->accessibleName(), "Address");
        QVERIFY(!form.takeNode());
        QCOMPARE(host->accessibleDescription(), "Enter a host name or IP address.");
    }

    void vlessRejectsIncompatibleFlowAndClearsTheUuid() {
        FormFields form(true, {});
        form.show();
        auto* type = form.findChild<QComboBox*>("nodeType");
        type->setCurrentText("VLESS");
        QVERIFY(form.acceptsVless() && !form.takeNode());
        form.findChild<QLineEdit*>("vlessHost")->setText("example.invalid");
        form.findChild<QLineEdit*>("vlessPort")->setText("443");
        auto* secret = form.findChild<QLineEdit*>("vlessUuid");
        secret->setText("e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
        auto* tls = form.findChild<QComboBox*>("vlessTls");
        form.findChild<QComboBox*>("vlessFlow")->setCurrentIndex(1);
        tls->setCurrentIndex(1);
        QVERIFY(!form.takeNode() && !tls->accessibleDescription().isEmpty());
        tls->setCurrentIndex(0);
        auto* mux = form.findChild<QAbstractButton*>("vlessMultiplex");
        mux->click();
        QVERIFY(!form.takeNode());
        mux->click();
        auto saved = form.takeNode();
        QVERIFY(saved && saved->vless && saved->vless->vision && saved->vless->tls &&
                secret->text().isEmpty());
        secret->setText("private");
        type->setCurrentText("HTTP");
        secret->undo();
        QVERIFY(secret->text().isEmpty() && form.protocolName() == "HTTP");
    }

    void editOnlyReusesTheOriginalBindingAndNeverPrepopulatesSecrets() {
        FormFields form(true, {});
        form.populatePasswordEditor(PasswordFormProtocol::Http, "example.test", 80, true,
                                    "A", "本地", "", true);
        form.show();
        auto* user = form.findChild<QLineEdit*>("httpUsername");
        auto* secret = form.findChild<QLineEdit*>("httpPassword");
        QVERIFY(user && secret && user->text().isEmpty() && secret->text().isEmpty());
        auto update = form.takeNode();
        QVERIFY(update && update->favorite && update->remark == "A");
        form.findChild<QLineEdit*>("httpPort")->setText("81");
        QVERIFY(!form.takeNode());
        QCOMPARE(form.focusWidget(), user);
        user->setText("test");
        secret->setText("test");
        update = form.takeNode();
        QVERIFY(update && update->port == 81 && update->username == "test");
        QVERIFY(user->text().isEmpty() && secret->text().isEmpty());
    }

    void credentialsArePairedMaskedAndConsumedOnce() {
        FormFields form(true, {});
        auto* account = form.findChild<QLineEdit*>("httpUsername");
        auto* secret = form.findChild<QLineEdit*>("httpPassword");
        QVERIFY(account && secret);
        form.show();
        form.findChild<QLineEdit*>("httpServer")->setText("demo.invalid");
        form.findChild<QLineEdit*>("httpPort")->setText("1");
        form.setRemark("本地");
        QCOMPARE(secret->echoMode(), QLineEdit::Password);
        account->setText("demo");
        QVERIFY(!form.takeNode());
        QCOMPARE(form.focusWidget(), secret);
        secret->setText(QString(43, QChar(0x754c)));
        QVERIFY(!form.takeNode());
        QVERIFY(!secret->accessibleDescription().contains(secret->text()));
        secret->setText("example");
        account->setText("demo:other");
        QVERIFY(!form.takeNode());
        QCOMPARE(form.focusWidget(), account);
        account->clear();
        QVERIFY(!form.takeNode());
        account->setText("demo");
        QVERIFY(!secret->displayText().contains("example"));
        auto input = form.takeNode();
        QVERIFY(input && input->username == "demo" && input->password == "example");
        QVERIFY(!form.takeNode());
        QCOMPARE(form.focusWidget(), account);
        for (auto* edit : {account, secret}) {
            edit->undo();
            QVERIFY(edit->text().isEmpty());
            edit->setText("example");
        }
        auto* type = form.findChild<QComboBox*>("nodeType");
        type->setCurrentText("Subscribe");
        QVERIFY(!account->isVisible() && !secret->isVisible());
        type->setCurrentText("HTTP");
        QVERIFY(account->text().isEmpty() && secret->text().isEmpty());
        QCOMPARE(form.remark(), "本地");
        QVERIFY(form.takeNode());
    }

    void sameHttpModel_keepsRulesAndDraftAcrossLayouts() {
        for (auto layout : {FormFields::Layout::Rows, FormFields::Layout::Vertical}) {
            QWidget owner;
            FormFields form(true, {}, layout, &owner);
            form.resize(420, 360);
            owner.show();
            QVERIFY(!form.isWindow());
            QVERIFY(!form.findChild<QDialog*>());
            QVERIFY(!form.findChild<QToolButton*>());
            auto* host = form.findChild<QLineEdit*>("httpServer");
            auto* port = form.findChild<QLineEdit*>("httpPort");
            auto* remark = form.findChild<QLineEdit*>("httpRemark");
            QVERIFY(host && port && remark);
            int matched = 0;
            for (auto* label : form.findChildren<QLabel*>()) {
                if (!label->isVisible() || !label->buddy()) {
                    continue;
                }
                ++matched;
                auto* control = label->buddy();
                if (layout == FormFields::Layout::Rows) {
                    QCOMPARE(label->x(), 13);
                    QVERIFY(label->width() >= 120);
                    QCOMPARE(control->height(), 30);
                    QCOMPARE(form.width() - control->geometry().right() - 1, 13);
                } else {
                    QCOMPARE(control->height(), 34);
                    QCOMPARE(control->x(), label->x());
                    QCOMPARE(control->y() - label->geometry().bottom() - 1, 6);
                }
            }
            QCOMPARE(matched, 6);
            if (layout == FormFields::Layout::Rows) {
                QCOMPARE(port->y() - host->y(), 38);
            } else {
                auto* type = form.findChild<QComboBox*>("nodeType");
                auto* user = form.findChild<QLineEdit*>("httpUsername");
                auto* method = form.findChild<QLabel*>("shadowsocksMethod");
                auto* tls = form.findChild<QLabel*>("trojanTls");
                QLabel* caption{};
                for (auto* label : form.findChildren<QLabel*>())
                    if (label->buddy() == user)
                        caption = label;
                QVERIFY(type && user && method && tls && caption);
                for (const auto& name : QStringList{"Shadowsocks", "Trojan", "HTTP", "Trojan",
                                                    "Shadowsocks", "HTTP"}) {
                    type->setCurrentText(name);
                    QWidget* active = user;
                    if (name == "Shadowsocks")
                        active = method;
                    else if (name == "Trojan")
                        active = tls;
                    QCOMPARE(caption->buddy(), active);
                    QVERIFY(active->isVisible());
                    QTRY_COMPARE(active->y() - caption->geometry().bottom() - 1, 6);
                    QCOMPARE(active->height(), 34);
                }
            }
            QSignalSpy changes(remark, &QLineEdit::textEdited);
            form.setRemark("保留备注");
            QCOMPARE(changes.size(), 0);
            QCOMPARE(form.remark(), "保留备注");
            host->setText("proxy.example");
            port->setText("65536");
            QVERIFY(!form.takeNode());
            QCOMPARE(owner.focusWidget(), port);
            port->setText("8080");
            const auto input = form.takeNode();
            QVERIFY(input);
            QCOMPARE(input->server, "proxy.example");
            QCOMPARE(input->port, 8080);
            QCOMPARE(input->remark, "保留备注");
            remark->setText("https://private.example.invalid");
            QVERIFY(form.remark().isEmpty());
            QVERIFY(!form.takeNode());
            form.setRemark("普通");
            form.setRemark("链接://不回填");
            QCOMPARE(remark->text(), "普通");
        }
    }

    void scanActionOnlyReplacesItsOwnSampleAndRetainsKeyboardFocus() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            const QString fill = english ? "Scan QR code (demo)" : "扫描二维码（演示）";
            const QString clear = english ? "Clear sample" : "清除样例";
            const QString sample = "https://scan.example.invalid/sample";
            FormFields form(false, {});
            form.resize(420, 360);
            form.show();
            auto* type = form.findChild<QComboBox*>("nodeType");
            auto* source = form.findChild<QLineEdit*>("subscriptionAddress");
            auto* action = form.findChild<QToolButton*>("scanSampleAction");
            QVERIFY(type && source && action && action->isVisible() && action->isEnabled());
            QVERIFY(source->isEnabled() && source->echoMode() == QLineEdit::Password);
            QCOMPARE(action->accessibleName(), fill);
            QCOMPARE(action->text(), fill);
            QCOMPARE(action->y() - source->y(), 38);
            QTest::mouseClick(action, Qt::LeftButton);
            QCOMPARE(source->text(), sample);
            QCOMPARE(action->accessibleName(), clear);
            QCOMPARE(action->text(), clear);
            QCOMPARE(form.focusWidget(), action);
            QVERIFY(!form.takeNode());
            QVERIFY(!form.takeSubscriptionAddress());
            QCOMPARE(source->text(), sample);
            QTest::keyClick(action, Qt::Key_Return);
            QVERIFY(source->text().isEmpty() && !source->isUndoAvailable());
            QCOMPARE(action->accessibleName(), fill);
            QCOMPARE(form.focusWidget(), action);
            // 草稿即便碰巧等于样例，也没有授权按钮清除。
            source->setText(sample);
            QVERIFY(!action->isEnabled());
            form.fillScanSample();
            QCOMPARE(source->text(), sample);
            source->clear();
            QVERIFY(action->isEnabled());
            QTest::keyClick(action, Qt::Key_Space);
            QCOMPARE(action->accessibleName(), clear);
            source->setText("my draft");
            QVERIFY(!action->isEnabled());
            QCOMPARE(action->text(), fill);
            form.fillScanSample();
            QCOMPARE(source->text(), "my draft");
            type->setCurrentText("HTTP");
            QVERIFY(!action->isVisible() && !action->isEnabled() && !source->isVisible());
            QVERIFY(source->text().isEmpty() && !source->isUndoAvailable());
            type->setCurrentIndex(0);
            QVERIFY(action->isVisible() && action->isEnabled() && source->text().isEmpty());
            QCOMPARE(action->accessibleName(), fill);
        }
    }

    void scanSample_clearsOnCancelWithoutSubmissionOrTypeChange() {
        for (auto layout : {FormFields::Layout::Rows, FormFields::Layout::Vertical}) {
            FormFields form(false, {}, layout);
            form.show();
            int changes = 0;
            form.setTypeChanged([&](bool) { ++changes; });
            auto* type = form.findChild<QComboBox*>("nodeType");
            auto* source = form.findChild<QLineEdit*>("subscriptionAddress");
            QVERIFY(type && source);
            for (bool cancel : {false, true}) {
                form.fillScanSample();
                QVERIFY(!source->text().isEmpty());
                QCOMPARE(source->echoMode(), QLineEdit::Password);
                QVERIFY(!form.takeNode());
                if (cancel) {
                    form.hide();
                } else {
                    form.clearSensitive();
                }
                source->undo();
                QVERIFY(source->text().isEmpty());
                QVERIFY(!source->isUndoAvailable());
                QVERIFY(!form.takeNode());
                QCOMPARE(changes, 0);
            }
            form.show();
            form.fillScanSample();
            type->setCurrentText("HTTP");
            QCOMPARE(changes, 1);
            QVERIFY(source->text().isEmpty());
            form.fillScanSample();
            QVERIFY(source->text().isEmpty());
            form.setTypeChanged({});
            type->setCurrentText("Subscribe");
            QCOMPARE(changes, 1);
        }
    }

    void http_requiresCompletePortAndKeepsDraft() {
        bool http = false;
        FormFields form(false, [&](bool value) { http = value; });
        auto* type = form.findChild<QComboBox*>("nodeType");
        auto* host = form.findChild<QLineEdit*>("httpServer");
        auto* port = form.findChild<QLineEdit*>("httpPort");
        auto* remark = form.findChild<QLineEdit*>("httpRemark");
        QVERIFY(type && host && port && remark);
        QCOMPARE(type->currentText(), "Subscribe");
        QVERIFY(!form.takeNode());
        type->setCurrentText("HTTP");
        QVERIFY(http);
        port->setText("1");
        for (const auto* value : {"", "proxy server", "http://proxy", "user@host", "host "}) {
            host->setText(value);
            QVERIFY(!form.takeNode());
            QVERIFY(!host->accessibleDescription().isEmpty());
        }
        host->setText("proxy.example");
        for (const auto* value : {"", "0", "-1", "65536", " 12", "12e3", "12.5", "12a"}) {
            port->setText(value);
            QVERIFY(!form.takeNode());
            QVERIFY(!port->accessibleDescription().isEmpty());
        }
        for (const auto* value : {"1", "65535"}) {
            port->setText(value);
            QVERIFY(form.takeNode());
            QCOMPARE(form.takeNode()->port, QString(value).toInt());
        }
        remark->setText(QString(129, 'n'));
        QVERIFY(!form.takeNode());
        remark->setText("上海");
        type->setCurrentText("Subscribe");
        QVERIFY(!http);
        QVERIFY(!form.takeNode());
        type->setCurrentText("HTTP");
        QVERIFY(form.takeNode());
        QCOMPARE(form.takeNode()->remark, "上海");
        QCOMPARE(form.takeNode()->server, "proxy.example");
        form.setDisabled(true);
        QVERIFY(!form.takeNode());
    }

    void discardSensitive_preservesOrdinaryFields() {
        for (auto layout : {FormFields::Layout::Rows, FormFields::Layout::Vertical}) {
            FormFields form({{"备注"}, {"密码", true}}, layout);
            const auto fields = form.findChildren<QLineEdit*>();
            QCOMPARE(fields.size(), 2);
            fields[0]->setText("note");
            fields[1]->insert("sample");
            QCOMPARE(fields[1]->echoMode(), QLineEdit::Password);
            form.clearSensitive();
            fields[1]->undo();
            QVERIFY(fields[1]->text().isEmpty());
            QCOMPARE(fields[0]->text(), "note");
            form.show();
            fields[1]->insert("sample");
            form.hide();
            fields[1]->undo();
            QVERIFY(fields[1]->text().isEmpty());
            QCOMPARE(fields[0]->text(), "note");
        }
    }
};

QTEST_MAIN(FormFieldsTests)
#include "form-fields.unit-tests.moc"
