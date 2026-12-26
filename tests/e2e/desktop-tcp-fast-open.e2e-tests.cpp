// D19.7 · 桌面传输开关跨三次启动，独立计时，避免拖慢其他整窗恢复用例。
// 验证 nuclearboat_desktop_tcp_fast_open_tests。仅用临时库，无系统代理或外网。
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"
#include <QApplication>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest/QTest>
#include <filesystem>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;
namespace session = nuclearboat::tests::session;
using nuclearboat::tests::nodeEditor::action;
using nuclearboat::tests::nodeEditor::endpointPreferences;
using nuclearboat::tests::nodeEditor::node;

class DesktopTcpFastOpenTests final : public QObject {
    Q_OBJECT
private slots:
    void tcpFastOpenPersists_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    // D19.7 · 真实临时库重建三次。每个协议独立提交，除请求值和目录版本外不动其他内容。
    void tcpFastOpenPersists() {
        using namespace sdk::application;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("transport.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        LocalCatalog expected{};
        const QStringList keys{"http", "socks5", "shadowsocks", "trojan", "vless"};
        const LocalPasswordProtocol protocols[]{
            LocalPasswordProtocol::Http, LocalPasswordProtocol::Socks5,
            LocalPasswordProtocol::ShadowsocksAes128Gcm, LocalPasswordProtocol::TrojanTls,
            LocalPasswordProtocol::Http};
        for (int i = 0; i < keys.size(); ++i) {
            const auto before = expected.versions;
            const auto id = ++expected.versions.catalogRevision;
            LocalNode item{id, "de.example", 443,
                           (english ? "Frankfurt 0" : "法兰克福 0") + std::to_string(i + 1)};
            item.passwordProtocol = protocols[i];
            if (i == 4)
                item.vless = LocalVlessOptions{true, true};
            if (i >= 2) {
                if (i == 3)
                    item.certificateName = "edge.example";
                auto auth = store.protectAuthentication(
                    item, {}, QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString());
                QVERIFY(auth);
                item.authentication = *auth;
            }
            if (!i) {
                expected.selected = id;
                expected.versions.runtimeRevision++;
            }
            expected.nodes.push_back(item);
            QCOMPARE(
                store.saveCatalog({keys[i].toStdString(), before, expected.versions}, expected),
                CommitState::Committed);
        }
        const QString saveName = english ? "Save" : "保存";
        const QString backName = english ? "Back" : "返回";
        for (int round = 0; round < 3; ++round) {
            foundation::DiagnosticBuffer log(4);
            DesktopRequests sdk([] { return true; },
                                std::make_unique<OfflineCatalog>(
                                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
                                {}, {}, {}, endpointPreferences(english, ProbeMethod::Tcp));
            bool released = false;
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            auto capture = [&](const QString& phase) {
                QCoreApplication::processEvents();
                const QString folder = QApplication::platformName() == "windows"
                                           ? "native-fast-open/"
                                           : "offscreen-fast-open/";
                return tests::recordScreenshot(
                    folder + (english ? "en-" : "zh-") + phase + ".png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
            };
            QTRY_VERIFY(binding.synchronized() && node(window, 4).isValid());
            for (int i = 0; i < keys.size(); ++i) {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree && tree->isVisible());
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  tree->visualRect(node(window, i, 2)).center());
                QTRY_VERIFY(action(window, saveName));
                auto* editor = window->findChild<QWidget*>("editLocalNode");
                QVERIFY(editor && editor->isVisible());
                auto* control = editor->findChild<QAbstractButton*>(i == 4 ? "vlessFastOpen"
                                                                           : "passwordFastOpen");
                QVERIFY(control && control->isVisible() && control->isEnabled());
                QCOMPARE(control->isChecked(), round == 1);
                if (auto* scroller = editor->findChild<QScrollArea*>("vlessFields");
                    i == 4 && scroller)
                    scroller->ensureWidgetVisible(control);
                QCoreApplication::processEvents();
                QVERIFY(!control->visibleRegion().isEmpty());
                QVERIFY(capture(keys[i] + (round == 0   ? "-default"
                                           : round == 1 ? "-enabled"
                                                        : "-disabled")));
                if (round == 2) {
                    action(window, backName)->click();
                } else {
                    QTest::mouseClick(control, Qt::LeftButton);
                    QTRY_COMPARE(control->isChecked(), !round);
                    action(window, saveName)->click();
                    auto& item = expected.nodes[i];
                    if (item.vless)
                        item.vless->tcpFastOpen = !round;
                    else
                        item.passwordTcpFastOpen = !round;
                    ++expected.versions.catalogRevision;
                }
                QTRY_VERIFY(node(window, 4).isValid() && !action(window, saveName));
                QTRY_VERIFY(store.readCatalog() == expected);
            }
            const auto state = session::snapshot(sdk);
            QVERIFY(state.selectedNodeId == contract::NodeId{2} && !state.activeNodeId &&
                    !state.connectionEnabled);
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            QVERIFY(store.readCatalog() == expected);
        }
    }
};
QTEST_MAIN(DesktopTcpFastOpenTests)
#include "desktop-tcp-fast-open.e2e-tests.moc"
