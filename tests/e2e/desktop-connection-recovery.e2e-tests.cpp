// SYS-01、E2E-13 · 实窗选线失败、漏收结果恢复和离线目录回归。未接入系统代理与内核。
// 验证　CTest · desktop-connection-recovery.e2e-tests
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "../support/uncertain-catalog-store.hpp"
#include "../support/window-delivery-probe.hpp"
#include "connection-session.hpp"
#include "desktop-binding.hpp"
#include "desktop-requests.hpp"
#include "node-authentication.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include <QDir>
#include <QImage>
#include <QScrollArea>
#include <QScrollBar>
#include <QUuid>

#include <QtTest/QTest>

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFontMetrics>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMetaObject>
#include <QPixmap>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>
#include <QTreeView>
#include <QWidget>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>
#include <utility>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

namespace session = nuclearboat::tests::session;

using nuclearboat::tests::nodeEditor::action;
using nuclearboat::tests::nodeEditor::endpointPreferences;
using nuclearboat::tests::nodeEditor::node;

class DesktopSmokeTests final : public QObject {
    Q_OBJECT

    static void addHttp(QWidget* window, int row, const QString& name) {
        auto* add = action(window, "添加节点");
        QVERIFY(add && add->isEnabled());
        add->click();
        auto* type = window->findChild<QComboBox*>("nodeType");
        auto* save = action(window, "保存");
        auto* host = window->findChild<QLineEdit*>("httpServer");
        auto* port = window->findChild<QLineEdit*>("httpPort");
        auto* remark = window->findChild<QLineEdit*>("httpRemark");
        QVERIFY(type && save && host && port && remark);
        QVERIFY(!save->isEnabled());
        type->setCurrentText("HTTP");
        host->setText(row == 0 ? "first.example" : "second.example");
        port->setText("8080");
        remark->setText(name);
        if (!row) {
            auto* user = window->findChild<QLineEdit*>("httpUsername");
            auto* password = window->findChild<QLineEdit*>("httpPassword");
            QVERIFY(user && password);
            user->setText("demo-account");
            password->setText("example-password");
            save->click();
            QVERIFY(user->text().isEmpty() && password->text().isEmpty());
            QTRY_VERIFY(QApplication::activeModalWidget());
            QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
            QTRY_VERIFY(save->isEnabled());
            QCOMPARE(remark->text(), name);
            user->setText("demo-account");
            password->setText("example-password");
        }
        save->click();
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto* confirmation = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(confirmation);
        confirmation->accept();
        QTRY_COMPARE(node(window, row).data().toString(), name);
        QVERIFY(!node(window, row + 1).isValid());
        QVERIFY(node(window, row).data(Qt::AccessibleDescriptionRole).toString().contains("HTTP"));
        QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    }

private slots:
    // D17.1 · 同一临时库重建三次真实绑定。只经可见控件发起切换，读取控件核对回执。
    void languageSwitchPersistsAcrossDesktopRestarts() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("language.sqlite").toStdWString());
        sdk::adapters::SqlitePreferenceStore store(path);

        for (int round = 0; round < 3; ++round) {
            foundation::DiagnosticBuffer log(4);
            sdk::application::DesktopRequests sdk(
                [] { return true; },
                std::make_unique<sdk::application::OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
                {}, {}, {}, std::make_unique<sdk::adapters::SqlitePreferenceStore>(path));
            bool released = false;
            DesktopBinding binding(
                {sdk, sdk, sdk}, log, [&](Task task) { sdk.beginDesktopShutdown(std::move(task)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            auto list = [&](const char* id) -> QTreeView* {
                for (auto* tree : window->findChildren<QTreeView*>(id))
                    if (tree->isVisible())
                        return tree;
                return nullptr;
            };
            auto choose = [&](const char* id, int row) {
                auto* tree = list(id);
                QVERIFY(tree);
                auto item = tree->model()->index(row, 0);
                QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
                tree->scrollTo(item);
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  tree->visualRect(item).center());
            };
            auto capture = [&](const QString& name) {
                QCoreApplication::processEvents();
                QVERIFY(tests::recordScreenshot(
                    (QApplication::platformName() == "windows" ? "native-language/"
                                                               : "offscreen-language/") +
                        name + ".png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
            };
            QTRY_VERIFY(binding.synchronized());
            QTRY_VERIFY(action(window, round != 2 ? "Settings" : "设置"));
            if (round == 0) {
                capture("first-launch");
                action(window, "Settings")->click();
                choose("settingsActions", 0);
                QVERIFY(list("languageActions"));
                QCOMPARE(list("languageActions")->currentIndex().row(), 2);
                choose("languageActions", 1);
                QTRY_VERIFY(action(window, "首页"));
                action(window, "首页")->click();
                QTRY_VERIFY(action(window, "添加节点") && action(window, "添加节点")->isEnabled());
                addHttp(window, 0, "东京 · Tokyo 01");
            }
            QTRY_COMPARE(node(window, 0).data().toString(), "东京 · Tokyo 01");
            if (round == 1) {
                QCOMPARE(node(window, 0).parent().data().toString(), "Local nodes");
                capture("home");
                QVERIFY(action(window, "Global routing"));
                action(window, "Global routing")->click();
                QVERIFY(action(window, "Back"));
                capture("routing");
                action(window, "Back")->click();
                QVERIFY(action(window, "Add node"));
                action(window, "Add node")->click();
                auto* type = window->findChild<QComboBox*>("nodeType");
                QVERIFY(type);
                type->setCurrentText("VLESS");
                QVERIFY(action(window, "Back") && action(window, "Save"));
                capture("editor");
                type->setCurrentText("HTTP");
                auto* host = window->findChild<QLineEdit*>("httpServer");
                auto* port = window->findChild<QLineEdit*>("httpPort");
                QVERIFY(host && port);
                host->setText("preview.example");
                port->setText("8080");
                action(window, "Save")->click();
                QTRY_VERIFY(QApplication::activeModalWidget());
                auto* preview = QApplication::activeModalWidget();
                QVERIFY(tests::recordScreenshot(
                    QApplication::platformName() == "windows" ? "native-language/preview.png"
                                                              : "offscreen-language/preview.png",
                    preview->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
                QTest::keyClick(preview, Qt::Key_Escape);
                QTRY_VERIFY(!QApplication::activeModalWidget() && action(window, "Back"));

                action(window, "Back")->click();
                QVERIFY(action(window, "Profiles"));
                action(window, "Profiles")->click();
                capture("profiles");
                QVERIFY(action(window, "Data"));
                action(window, "Data")->click();
                capture("data");
            }
            action(window, round == 1 ? "Settings" : "设置")->click();
            QTRY_VERIFY(list("settingsActions"));
            auto preference = [&] {
                return list("settingsActions")
                    ->model()
                    ->index(0, 0)
                    .data(Qt::AccessibleDescriptionRole)
                    .toString();
            };
            QTRY_COMPARE(preference(), round == 1 ? "English" : "简体中文");
            if (round == 1) {
                capture("settings");
                choose("settingsActions", 9);
                QVERIFY(list("aboutDocuments"));
                choose("aboutDocuments", 0);
                capture("features");
                QVERIFY(action(window, "Back"));
                action(window, "Back")->click();
                QVERIFY(action(window, "Back"));
                action(window, "Back")->click();
            }
            choose("settingsActions", 0);
            QVERIFY(list("languageActions"));
            QCOMPARE(list("languageActions")->currentIndex().row(), round == 1 ? 2 : 1);
            if (round != 2) {
                choose("languageActions", round == 0 ? 2 : 1);
                QTRY_VERIFY(action(window, round == 0 ? "Settings" : "设置"));
                QTRY_VERIFY(list("languageActions") &&
                            list("languageActions")->currentIndex().row() == (round == 0 ? 2 : 1));
                capture(round == 0 ? "english" : "chinese");
                auto* back = action(window, round == 0 ? "Back" : "返回");
                QVERIFY(back);
                back->click();
                QVERIFY(list("settingsActions"));
                QCOMPARE(preference(), round == 0 ? "English" : "简体中文");
            } else {
                choose("languageActions", 0);
                QTRY_VERIFY(list("languageActions") &&
                            list("languageActions")->currentIndex().row() == 0);
                QVERIFY(action(window, QLocale::system().language() == QLocale::Chinese
                                           ? "设置"
                                           : "Settings"));
                capture("system");
                choose("languageActions", 1);
                QTRY_VERIFY(list("languageActions") &&
                            list("languageActions")->currentIndex().row() == 1);
                QVERIFY(action(window, "设置"));
            }
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
        }
        const auto final = store.readPreferences();
        QVERIFY(final && final->preferenceRevision == 6 &&
                final->values.language == sdk::application::Language::SimplifiedChinese);
    }

    void lateMeasurementFollowsTheRequestAcrossDesktopRecreation() {
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QApplication::setQuitOnLastWindowClosed(false);
        std::atomic_int calls{};
        std::atomic_bool finish{};
        foundation::DiagnosticBuffer log(4);
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {},
                            {ProbeMethod::Http,
                             [&](const ProbeTask& task, std::stop_token stop) {
                                 ++calls;
                                 while (!finish.load() && !stop.stop_requested() &&
                                        std::chrono::steady_clock::now() < task.deadline)
                                     std::this_thread::sleep_for(1ms);
                                 return LatencyResult{task.identity, LatencyStatus::Success, 17};
                             },
                             10s});
        bool released = false;
        for (int round = 0; round < 2; ++round) {
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->activateWindow();
            QTRY_VERIFY(binding.synchronized() && window->isActiveWindow() &&
                        node(window, 0).isValid());
            if (!round) {
                auto* all = action(window, "连通性测试");
                QVERIFY(all && all->isEnabled());
                all->click();
                QTRY_COMPARE(calls.load(), 1);
                window->hide();
                continue;
            }
            QTRY_VERIFY(action(window, "取消测试") && action(window, "取消测试")->isEnabled());
            QCOMPARE(node(window, 0, 1).data().toString(), "测试中");
            QCOMPARE(calls.load(), 1);
            action(window, "取消测试")->click();
            QTRY_VERIFY(action(window, "连通性测试") && action(window, "连通性测试")->isEnabled());
            const auto cancelled = session::snapshot(sdk);
            QVERIFY(cancelled.pendingRequestIds.empty() && cancelled.eventSequence == 2);
            action(window, "连通性测试")->click();
            QTRY_COMPARE(calls.load(), 2);
            QTest::keyClick(window, Qt::Key_3, Qt::AltModifier);
            QTRY_VERIFY(!node(window, 0).isValid());
            finish = true;
            QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty());
            QTest::keyClick(window, Qt::Key_1, Qt::AltModifier);
            QTRY_COMPARE(node(window, 0, 1).data().toString(), "17 ms");
            QVERIFY(session::snapshot(sdk).eventSequence == 3);
            QCOMPARE(calls.load(), 2);
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
        }
    }

    void batchMeasurementCanBeCancelledFromTheOriginalRow() {
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QApplication::setQuitOnLastWindowClosed(false);
        struct Store final : LocalCatalogStore {
            std::optional<LocalCatalog> readCatalog() override {
                LocalCatalog catalog{{9, 1}, {}, 2};
                for (unsigned id = 1; id <= 8; ++id)
                    catalog.nodes.push_back(
                        {id, "host.invalid", 443, "东京 " + std::to_string(id)});
                return catalog;
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
                return CommitState::NotCommitted;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        std::atomic_int calls{}, returned{};
        std::atomic_bool release{};
        foundation::DiagnosticBuffer log(4);
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::make_unique<Store>()), {}, {},
                            {ProbeMethod::Tcp,
                             [&](const ProbeTask& task, std::stop_token stop) {
                                 ++calls;
                                 while (!release.load() && !stop.stop_requested() &&
                                        std::chrono::steady_clock::now() < task.deadline)
                                     std::this_thread::sleep_for(1ms);
                                 if (stop.stop_requested())
                                     ++returned;
                                 return LatencyResult{
                                     task.identity, LatencyStatus::Success,
                                     static_cast<std::uint32_t>(task.target.nodeId + 20)};
                             },
                             10s});
        bool closed = false;
        DesktopBinding binding(
            {sdk, sdk, sdk}, log, [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { closed = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow());
        QTRY_VERIFY(binding.synchronized());
        QVERIFY(session::snapshot(sdk).catalogAvailable);
        QTRY_VERIFY(node(window, 7, 1).isValid());
        auto* tree = window->findChild<QTreeView*>("nodeList");
        auto* testAll = action(window, "连通性测试");
        QVERIFY(testAll && testAll->isEnabled() && tree);
        QTest::keyClick(tree, Qt::Key_T, Qt::AltModifier);
        QTRY_COMPARE(calls.load(), 4);
        QTRY_VERIFY(action(window, "取消测试") == testAll);
        const auto pending = session::snapshot(sdk);
        QCOMPARE(pending.pendingRequestIds.size(), 1u);
        const auto original =
            session::result(sdk, pending.sdkInstanceId, pending.pendingRequestIds.front().value);
        QVERIFY(original.validPending() && original.targetNodeIds.size() == 8 &&
                original.cancellable);
        QCOMPARE(node(window, 7, 1).data().toString(), "测试中");
        if (QApplication::platformName() == "windows")
            QVERIFY(tests::recordScreenshot(
                "native-measurement/batch.png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
        QTest::mouseClick(testAll, Qt::LeftButton);
        QTRY_VERIFY(action(window, "连通性测试") == testAll && testAll->isEnabled());
        QTRY_COMPARE(returned.load(), 4);
        QCOMPARE(calls.load(), 4);
        const auto cancelled = session::snapshot(sdk);
        QVERIFY(cancelled.eventSequence == 2 && cancelled.pendingRequestIds.empty());
        QCOMPARE(cancelled.recentRequestResults.front().status, contract::RequestStatus::cancelled);
        QCOMPARE(cancelled.recentRequestResults.back().operationKind,
                 contract::OperationKind::cancelRequest);
        for (int row = 0; row < 8; ++row)
            QCOMPARE(node(window, row, 1).data().toString(), "—");
        release = true;
        QTest::mouseClick(testAll, Qt::LeftButton);
        QTRY_COMPARE(node(window, 7, 1).data().toString(), "28 ms");
        QCOMPARE(calls.load(), 12);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.eventSequence == 3 && final.pendingRequestIds.empty() &&
                final.selectedNodeId == contract::NodeId{2});
        QVERIFY(final.recentRequestResults.back().targetNodeIds.size() == 8 &&
                final.recentRequestResults.back().batchId != original.batchId);
        QVERIFY(!window->close());
        QTRY_VERIFY(closed);
    }

private:
    // D08.1、D18.2 共用同一份只读目录。HTTP 任务不得携带这里的端点。
    static auto endpointCatalog() {
        using namespace sdk::application;
        struct Store final : LocalCatalogStore {
            std::optional<LocalCatalog> readCatalog() override {
                return LocalCatalog{{7, 1},
                                    {{1, "p1.invalid", 443, "JP Tokyo 01"},
                                     {2, "p2.invalid", 443, "DE Frankfurt 02"},
                                     {3, "p3.invalid", 443, "SG Singapore 03"},
                                     {4, "p4.invalid", 443, "US Seattle 04"}},
                                    1};
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
                return CommitState::NotCommitted;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        return std::make_unique<OfflineCatalog>(std::make_unique<Store>());
    }

private slots:
    void icmpEndpointFeedback_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    // D18.2 · 仅替换探测端口。首轮全测在取消后迟到，第二轮须等原四个名额归还。
    void icmpEndpointFeedback() {
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        std::atomic_int calls{}, stopped{};
        std::atomic_bool wrongTarget{}, releaseLate{};
        foundation::DiagnosticBuffer log(4);
        DesktopRequests sdk(
            [] { return true; }, endpointCatalog(), {}, {},
            ProbeService{ProbeMethod::Icmp,
                         [&](const ProbeTask& task, std::stop_token stop) {
                             const auto& id = task.identity;
                             const auto number = calls.fetch_add(1);
                             if (id.method != ProbeMethod::Icmp ||
                                 id.purpose != ProbePurpose::Manual || id.catalogRevision != 7 ||
                                 id.nodeId != std::to_string(task.target.nodeId) ||
                                 task.target.host != "p" + id.nodeId + ".invalid" ||
                                 task.target.port != 443 ||
                                 (number == 0 && task.target.nodeId != 2))
                                 wrongTarget = true;
                             if (number >= 1 && number <= 4) {
                                 while (!stop.stop_requested() && !releaseLate.load() &&
                                        std::chrono::steady_clock::now() < task.deadline)
                                     std::this_thread::sleep_for(1ms);
                                 if (stop.stop_requested())
                                     ++stopped;
                                 while (!releaseLate.load() &&
                                        std::chrono::steady_clock::now() < task.deadline)
                                     std::this_thread::sleep_for(1ms);
                                 return LatencyResult{id, LatencyStatus::Success, 999};
                             }
                             if (task.target.nodeId == 3)
                                 return LatencyResult{id, LatencyStatus::Timeout, {}};
                             if (task.target.nodeId == 4)
                                 return LatencyResult{id, LatencyStatus::Unavailable, {}};
                             return LatencyResult{id, LatencyStatus::Success,
                                                  number == 0               ? 19u
                                                  : task.target.nodeId == 1 ? 26u
                                                                            : 38u};
                         },
                         15s},
            endpointPreferences(english, ProbeMethod::Icmp));
        bool closed = false;
        DesktopBinding binding(
            {sdk, sdk, sdk}, log, [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { closed = true; });
        const auto unblock = qScopeGuard([&] { releaseLate = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        const QString testAll = english ? "Connectivity test" : "连通性测试";
        const QString cancel = english ? "Cancel test" : "取消测试";
        const QString testing = english ? "Testing" : "测试中";
        auto capture = [&](const QString& phase) {
            const QString directory =
                QApplication::platformName() == "windows" ? "native-icmp/" : "offscreen-icmp/";
            return tests::recordScreenshot(
                directory + (english ? "en-" : "zh-") + phase + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        QTRY_VERIFY(binding.synchronized() && node(window, 3, 1).isValid() &&
                    action(window, testAll));
        const auto initial = session::snapshot(sdk);
        QVERIFY(initial.selectedNodeId == contract::NodeId{1} && !initial.activeNodeId &&
                !initial.connectionEnabled && initial.measurementAvailable);
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        const auto cell = node(window, 1, 1);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          tree->visualRect(cell).center());
        QTRY_COMPARE(node(window, 1, 1).data().toString(), "19 ms");
        QCOMPARE(calls.load(), 1);
        QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        auto* all = action(window, testAll);
        QVERIFY(all && all->isEnabled());
        QTest::mouseClick(all, Qt::LeftButton);
        QTRY_COMPARE(calls.load(), 5);
        QTRY_VERIFY(action(window, cancel) == all && all->isEnabled());
        for (int row = 0; row < 4; ++row)
            QCOMPARE(node(window, row, 1).data().toString(), testing);
        QVERIFY(capture("testing"));
        QTest::mouseClick(all, Qt::LeftButton);
        QTRY_COMPARE(stopped.load(), 4);
        QTRY_VERIFY(action(window, testAll) == all && all->isEnabled());
        QCOMPARE(node(window, 1, 1).data().toString(), "19 ms");
        const auto cancelled = session::snapshot(sdk);
        QVERIFY(cancelled.pendingRequestIds.empty() && cancelled.recentRequestResults.size() == 3);
        const auto& obsolete = cancelled.recentRequestResults[1];
        QCOMPARE(obsolete.status, contract::RequestStatus::cancelled);
        QCOMPARE(obsolete.targetNodeIds.size(), 4u);
        QTest::mouseClick(all, Qt::LeftButton);
        QTRY_VERIFY(action(window, cancel) == all &&
                    session::snapshot(sdk).pendingRequestIds.size() == 1);
        QCOMPARE(calls.load(), 5);
        releaseLate = true;
        QTRY_VERIFY(action(window, testAll) == all && all->isEnabled());
        QCOMPARE(calls.load(), 9);
        QVERIFY(!wrongTarget.load());
        const QStringList labels{"26 ms", "38 ms", english ? "Timeout" : "超时",
                                 english ? "Unavailable" : "不可用"};
        for (int row = 0; row < 4; ++row) {
            QCOMPARE(node(window, row, 1).data().toString(), labels[row]);
            QCOMPARE(node(window, row).data(Qt::CheckStateRole).toInt(),
                     int(row == 0 ? Qt::Checked : Qt::Unchecked));
        }
        const auto final = session::snapshot(sdk);
        QVERIFY(final.pendingRequestIds.empty() && final.recentRequestResults.size() == 4 &&
                final.eventSequence == initial.eventSequence + 4);
        const auto& latest = final.recentRequestResults.back();
        QVERIFY(latest.status == contract::RequestStatus::succeeded &&
                latest.targetNodeIds.size() == 4 && latest.batchId != obsolete.batchId);
        QVERIFY(final.selectedNodeId == initial.selectedNodeId &&
                final.activeNodeId == initial.activeNodeId &&
                final.connectionEnabled == initial.connectionEnabled &&
                final.runtimeRevision == initial.runtimeRevision);
        QVERIFY(final.nodeGroups.size() == 1 && final.nodeGroups.front().nodes.size() == 4);
        const auto& rows = final.nodeGroups.front().nodes;
        QVERIFY(rows[0].latencyMilliseconds == 26 && !rows[0].measurementFailure);
        QVERIFY(rows[1].latencyMilliseconds == 38 && !rows[1].measurementFailure);
        QVERIFY(!rows[2].latencyMilliseconds &&
                rows[2].measurementFailure == contract::MeasurementFailure::timeout);
        QVERIFY(!rows[3].latencyMilliseconds &&
                rows[3].measurementFailure == contract::MeasurementFailure::unavailable);
        QVERIFY(capture("results"));
        QVERIFY(!window->close());
        QTRY_VERIFY(closed);
    }

    void httpEndpointFeedback_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    // D08.1 · 由真实延迟单元格发起四次单测。仅在 M17 执行端替换 M20，不发网络请求。
    void httpEndpointFeedback() {
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        std::atomic_int calls{}, stopped{}, starts{};
        std::atomic_bool wrongTarget{}, releaseSingle{}, releaseBatch{};
        auto execute = [&](const ProbeTask& task, std::stop_token stop) -> LatencyResult {
            const auto& id = task.identity;
            const auto target = task.target.nodeId;
            const int number = calls.fetch_add(1);
            if (id.method != ProbeMethod::Http || id.purpose != ProbePurpose::Manual ||
                id.catalogRevision != 7 || !id.batchId || !id.sampleId || id.generation ||
                id.nodeId != std::to_string(target) || target < 1 || target > 4 ||
                !task.target.host.empty() || task.target.port)
                wrongTarget = true;
            if (number == 0 || number >= 4) {
                const auto& release = number == 0 ? releaseSingle : releaseBatch;
                while (!release.load() && !stop.stop_requested() &&
                       std::chrono::steady_clock::now() < task.deadline)
                    std::this_thread::sleep_for(1ms);
                if (stop.stop_requested()) {
                    ++stopped;
                    return {id, LatencyStatus::Success, 999};
                }
            }
            switch (target) {
            case 1:
                return {id, LatencyStatus::Timeout, {}};
            case 2:
                return {id, LatencyStatus::Success, 37};
            case 3:
                return {id, LatencyStatus::Failed, {}};
            default:
                return {id, LatencyStatus::Unavailable, {}};
            }
        };
        foundation::DiagnosticBuffer log(4);
        DesktopRequests sdk([] { return true; }, endpointCatalog(),
                            [&](const SessionStartRequest&) {
                                ++starts;
                                return false;
                            },
                            {}, ProbeService{ProbeMethod::Http, execute, 15s},
                            endpointPreferences(english, ProbeMethod::Http));
        bool closed = false;
        DesktopBinding binding(
            {sdk, sdk, sdk}, log, [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { closed = true; });
        const auto unblock = qScopeGuard([&] {
            releaseSingle = true;
            releaseBatch = true;
        });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        const QString testAll = english ? "Connectivity test" : "连通性测试";
        const QString cancel = english ? "Cancel test" : "取消测试";
        const QString testing = english ? "Testing" : "测试中";
        const QString routing = english ? "Global routing" : "全局路由";
        const QString method = english ? "Test method" : "测试方法";
        const QStringList labels{english ? "Timeout" : "超时", "37 ms", english ? "Failed" : "失败",
                                 english ? "Unavailable" : "不可用"};
        auto capture = [&](const QString& phase) {
            const QString directory = QApplication::platformName() == "windows"
                                          ? "native-http-delay/"
                                          : "offscreen-http-delay/";
            return tests::recordScreenshot(
                directory + (english ? "en-" : "zh-") + phase + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        QTRY_VERIFY(binding.synchronized() && node(window, 3, 1).isValid() &&
                    action(window, routing) && action(window, method));
        const auto route = action(window, routing)->accessibleDescription();
        QCOMPARE(action(window, method)->accessibleDescription(), "HTTP");
        const auto initial = session::snapshot(sdk);
        QVERIFY(initial.measurementAvailable && initial.selectedNodeId == contract::NodeId{1} &&
                !initial.activeNodeId && !initial.connectionEnabled && !initial.runtimeGeneration);
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        int count = 0;
        for (int row : {1, 0, 2, 3}) {
            const auto cell = node(window, row, 1);
            QVERIFY(cell.flags().testFlag(Qt::ItemIsEnabled));
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree->visualRect(cell).center());
            ++count;
            QTRY_COMPARE(calls.load(), count);
            if (count == 1) {
                QTRY_COMPARE(node(window, row, 1).data().toString(), testing);
                for (int other : {0, 2, 3})
                    QCOMPARE(node(window, other, 1).data().toString(), "—");
                QVERIFY(!node(window, row, 1).flags().testFlag(Qt::ItemIsEnabled));
                const auto pending = session::snapshot(sdk);
                QCOMPARE(pending.pendingRequestIds.size(), 1u);
                const auto test = session::result(sdk, pending.sdkInstanceId,
                                                  pending.pendingRequestIds.front().value);
                QVERIFY(test.validPending() && test.cancellable &&
                        test.operationKind == contract::OperationKind::testNodeLatency &&
                        test.targetNodeIds.size() == 1 &&
                        test.targetNodeIds.front() == contract::NodeId{2});
                QVERIFY(capture("testing"));
                releaseSingle = true;
            }
            QTRY_COMPARE(node(window, row, 1).data().toString(), labels[row]);
            const auto snapshot = session::snapshot(sdk);
            QVERIFY(snapshot.pendingRequestIds.empty() &&
                    snapshot.recentRequestResults.size() == static_cast<std::size_t>(count));
            const auto& done = snapshot.recentRequestResults.back();
            QVERIFY(done.status == contract::RequestStatus::succeeded &&
                    done.operationKind == contract::OperationKind::testNodeLatency &&
                    done.targetNodeIds.size() == 1 &&
                    done.targetNodeIds.front().value == static_cast<std::uint64_t>(row + 1));
            QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            QVERIFY(action(window, routing));
            QCOMPARE(action(window, routing)->accessibleDescription(), route);
            QVERIFY(snapshot.selectedNodeId == initial.selectedNodeId &&
                    snapshot.activeNodeId == initial.activeNodeId &&
                    snapshot.runtimeRevision == initial.runtimeRevision);
        }
        QVERIFY(capture("results"));

        // 切页后取消同一批，四个迟到成功值都不能覆盖上面的单测结果。
        QVERIFY(action(window, testAll) && action(window, testAll)->isEnabled());
        QTest::mouseClick(action(window, testAll), Qt::LeftButton);
        QTRY_COMPARE(calls.load(), 8);
        const auto measuring = session::snapshot(sdk);
        QCOMPARE(measuring.pendingRequestIds.size(), 1u);
        auto* settings = action(window, english ? "Settings" : "设置");
        QVERIFY(settings);
        QTest::mouseClick(settings, Qt::LeftButton);
        QTRY_VERIFY(!node(window, 0).isValid());
        auto* home = action(window, english ? "Home" : "首页");
        QVERIFY(home);
        QTest::mouseClick(home, Qt::LeftButton);
        QTRY_VERIFY(action(window, cancel) && action(window, cancel)->isEnabled());
        QTRY_COMPARE(node(window, 3, 1).data().toString(), testing);
        QTest::mouseClick(action(window, cancel), Qt::LeftButton);
        QTRY_COMPARE(stopped.load(), 4);
        QTRY_VERIFY(action(window, testAll) && action(window, testAll)->isEnabled());
        QCOMPARE(calls.load(), 8);
        QVERIFY(!wrongTarget.load() && !starts.load());
        for (int row = 0; row < 4; ++row) {
            QCOMPARE(node(window, row, 1).data().toString(), labels[row]);
            QCOMPARE(node(window, row).data(Qt::CheckStateRole).toInt(),
                     int(row == 0 ? Qt::Checked : Qt::Unchecked));
        }
        const auto final = session::snapshot(sdk);
        QVERIFY(final.pendingRequestIds.empty() && final.recentRequestResults.size() == 6 &&
                final.eventSequence == initial.eventSequence + 6);
        const auto& cancelled = final.recentRequestResults[4];
        QVERIFY(cancelled.requestId == measuring.pendingRequestIds.front() &&
                cancelled.status == contract::RequestStatus::cancelled &&
                cancelled.targetNodeIds.size() == 4);
        QVERIFY(final.nodeGroups.size() == 1 && final.nodeGroups.front().nodes.size() == 4);
        const auto& rows = final.nodeGroups.front().nodes;
        QVERIFY(!rows[0].latencyMilliseconds &&
                rows[0].measurementFailure == contract::MeasurementFailure::timeout);
        QVERIFY(rows[1].latencyMilliseconds == 37 && !rows[1].measurementFailure);
        QVERIFY(!rows[2].latencyMilliseconds &&
                rows[2].measurementFailure == contract::MeasurementFailure::failed);
        QVERIFY(!rows[3].latencyMilliseconds &&
                rows[3].measurementFailure == contract::MeasurementFailure::unavailable);
        QVERIFY(final.selectedNodeId == initial.selectedNodeId &&
                final.activeNodeId == initial.activeNodeId &&
                final.connectionEnabled == initial.connectionEnabled &&
                final.runtimeGeneration == initial.runtimeGeneration &&
                final.runtimeRevision == initial.runtimeRevision &&
                final.catalogRevision == initial.catalogRevision &&
                final.preferences == initial.preferences);
        QVERIFY(action(window, routing) && action(window, method));
        QCOMPARE(action(window, routing)->accessibleDescription(), route);
        QCOMPARE(action(window, method)->accessibleDescription(), "HTTP");
        QVERIFY(!window->close());
        QTRY_VERIFY(closed);
    }

    void singleMeasurementLeavesSelectionAndFocusIntact() {
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QApplication::setQuitOnLastWindowClosed(false);
        struct Store final : LocalCatalogStore {
            std::optional<LocalCatalog> readCatalog() override {
                return LocalCatalog{{7, 1},
                                    {{1, "a.invalid", 443, "日本 东京 01"},
                                     {2, "b.invalid", 8443, "德国 法兰克福 02"},
                                     {3, "c.invalid", 8080, "新加坡 01"},
                                     {4, "d.invalid", 8888, "美国 洛杉矶 03"}},
                                    1};
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
                return CommitState::NotCommitted;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        std::atomic_bool release{}, matched{};
        std::atomic_int calls{};
        foundation::DiagnosticBuffer log(4);
        DesktopRequests sdk(
            [] { return true; }, std::make_unique<OfflineCatalog>(std::make_unique<Store>()), {},
            {},
            {ProbeMethod::Tcp,
             [&](const ProbeTask& task, std::stop_token stop) {
                 ++calls;
                 if (task.target.nodeId == 2) {
                     matched = task.identity.catalogRevision == 7 &&
                               task.identity.method == ProbeMethod::Tcp &&
                               task.target.host == "b.invalid" && task.target.port == 8443;
                     while (!release.load() && !stop.stop_requested() &&
                            std::chrono::steady_clock::now() < task.deadline)
                         std::this_thread::sleep_for(1ms);
                     return LatencyResult{task.identity, LatencyStatus::Success, 37};
                 }
                 return LatencyResult{task.identity,
                                      task.target.nodeId == 3 ? LatencyStatus::Timeout
                                                              : LatencyStatus::Failed,
                                      {}};
             },
             8s});
        bool closed = false;
        DesktopBinding binding(
            {sdk, sdk, sdk}, log, [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { closed = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        QTRY_VERIFY(binding.synchronized() && node(window, 3, 1).isValid());
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        QCOMPARE(calls.load(), 0);
        auto invoke = [&](int row) {
            auto cell = node(window, row, 1);
            tree->setCurrentIndex(cell);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree->visualRect(cell).center());
        };
        invoke(1);
        QTRY_VERIFY(matched.load());
        QTRY_COMPARE(node(window, 1, 1).data().toString(), "测试中");
        QVERIFY(!node(window, 1, 1).flags().testFlag(Qt::ItemIsEnabled));
        release = true;
        QTRY_COMPARE(node(window, 1, 1).data().toString(), "37 ms");
        QCOMPARE(tree->currentIndex(), node(window, 1, 1));
        invoke(2);
        QTRY_COMPARE(node(window, 2, 1).data().toString(), "超时");
        invoke(3);
        QTRY_COMPARE(node(window, 3, 1).data().toString(), "失败");
        QCOMPARE(calls.load(), 3);
        QCOMPARE(node(window, 1, 1).data().toString(), "37 ms");
        QCOMPARE(node(window, 0, 1).data().toString(), "—");
        QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        const auto final = session::snapshot(sdk);
        QVERIFY(final.selectedNodeId == contract::NodeId{1} && !final.connectionEnabled &&
                !final.activeNodeId);
        if (QApplication::platformName() == "windows")
            QVERIFY(tests::recordScreenshot(
                "native-measurement/single.png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
        QVERIFY(!window->close());
        QTRY_VERIFY(closed);
    }

    void scanSampleStaysLocal_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    // D24.3 · UI 可以演示扫码，任何内容都不能进入 SDK 预览或写入。只统计调用，不记录输入。
    void scanSampleStaysLocal() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        struct QueryCounter final : DesktopQueries {
            DesktopQueries& sdk;
            int calls{};
            explicit QueryCounter(DesktopQueries& target) : sdk(target) {}
            QueryHandle runQuery(GetDesktopSnapshot q,
                                 std::function<void(SnapshotReply)> cb) override {
                ++calls;
                return sdk.runQuery(q, std::move(cb));
            }
            QueryHandle runQuery(GetRequestResult q,
                                 std::function<void(RequestResultReply)> cb) override {
                ++calls;
                return sdk.runQuery(q, std::move(cb));
            }
            QueryHandle runQuery(GetNodeDetails q,
                                 std::function<void(NodeDetailsReply)> cb) override {
                ++calls;
                return sdk.runQuery(q, std::move(cb));
            }
            QueryHandle runQuery(PreviewImport q, std::function<void(PreviewReply)> cb) override {
                ++calls;
                return sdk.runQuery(std::move(q), std::move(cb));
            }
        };
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("scan.sqlite").toStdWString());
        const QString scanName = english ? "Scan QR code" : "扫描二维码";
        const QString demoName = english ? "Scan QR code (demo)" : "扫描二维码（演示）";
        const QString clearName = english ? "Clear sample" : "清除样例";
        const QString addName = english ? "Add node" : "添加节点";
        const QString saveName = english ? "Save" : "保存";
        const QString backName = english ? "Back" : "返回";
        const QString sample = "https://scan.example.invalid/sample";
        for (int launch = 0; launch < 2; ++launch) {
            foundation::DiagnosticBuffer log(4);
            sdk::application::DesktopRequests sdk(
                [] { return true; },
                std::make_unique<sdk::application::OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
                {}, {}, {}, endpointPreferences(english, sdk::application::ProbeMethod::Tcp));
            QueryCounter reads(sdk);
            tests::WindowDeliveryProbe probe(sdk, reads, sdk);
            bool released = false;
            DesktopBinding binding(
                {probe, probe, probe}, log,
                [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            auto capture = [&](const QString& phase) {
                QCoreApplication::processEvents();
                const QString folder = QApplication::platformName() == "windows"
                                           ? "native-scan-sample/"
                                           : "offscreen-scan-sample/";
                return tests::recordScreenshot(
                    folder + (english ? "en-" : "zh-") + phase + ".png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
            };
            QTRY_VERIFY(binding.synchronized() && action(window, addName));
            const auto initialReads = reads.calls;
            QVERIFY(initialReads == probe.snapshots && initialReads > 0);
            QVERIFY(!action(window, scanName) && !action(window, demoName));
            if (!launch) {
                QTreeView* imports = nullptr;
                for (auto* tree : window->findChildren<QTreeView*>())
                    if (tree->isVisible() &&
                        tree->accessibleName() == (english ? "Import nodes" : "节点导入"))
                        imports = tree;
                QVERIFY(imports);
                const auto scan = imports->model()->index(2, 0);
                QCOMPARE(scan.data(Qt::AccessibleTextRole).toString(), demoName);
                QVERIFY(scan.flags().testFlag(Qt::ItemIsEnabled));
                QVERIFY(capture("empty"));
                QTest::mouseClick(imports->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  imports->visualRect(scan).center());
                QTRY_VERIFY(action(window, clearName));
                auto* button = action(window, clearName);
                auto* address = window->findChild<QLineEdit*>("subscriptionAddress");
                QVERIFY(address && address->isVisible() && address->isEnabled());
                QCOMPARE(address->text(), sample);
                QCOMPARE(address->echoMode(), QLineEdit::Password);
                QCOMPARE(button->objectName(), "scanSampleAction");
                QTRY_COMPARE(window->focusWidget(), button);
                auto* save = action(window, saveName);
                QVERIFY(save && !save->isEnabled());
                save->click();
                QTest::keyClick(address, Qt::Key_Return);
                QVERIFY(!QApplication::activeModalWidget() && address->text() == sample);
                QVERIFY(capture("sample"));
                QTest::keyClick(button, Qt::Key_Space);
                QVERIFY(address->text().isEmpty() && !address->isUndoAvailable());
                QCOMPARE(button->accessibleName(), demoName);
                QTest::mouseClick(button, Qt::LeftButton);
                QCOMPARE(address->text(), sample);
                QTest::keyClick(window, Qt::Key_Escape);
                QTRY_VERIFY(action(window, addName));
            }

            // 从加号重入以及重启客户端都应回到空白订阅页，旧正文延迟销毁不得影响新编辑器。
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QTest::mouseClick(action(window, addName), Qt::LeftButton);
            QTRY_VERIFY(action(window, demoName));
            auto* button = action(window, demoName);
            auto* source = window->findChild<QLineEdit*>("subscriptionAddress");
            auto* type = window->findChild<QComboBox*>("nodeType");
            auto* save = action(window, saveName);
            QVERIFY(source && source->isVisible() && source->text().isEmpty() &&
                    !source->isUndoAvailable() && button->isEnabled() && type && save &&
                    !save->isEnabled());
            QCOMPARE(button->objectName(), "scanSampleAction");
            if (!launch) {
                QVERIFY(capture("add"));
                const QString typed = "https://manual.example.invalid/list";
                source->setText(typed);
                QVERIFY(!button->isEnabled() && !save->isEnabled());
                button->click();
                QCOMPARE(source->text(), typed);
                source->selectAll();
                QTest::keyClick(source, Qt::Key_Backspace);
                QVERIFY(button->isEnabled());
                QTest::keyClick(button, Qt::Key_Space);
                QCOMPARE(source->text(), sample);
                QCOMPARE(button->accessibleName(), clearName);
                type->setCurrentText("HTTP");
                QVERIFY(!button->isVisible() && !source->isVisible() && source->text().isEmpty() &&
                        !source->isUndoAvailable());
                type->setCurrentIndex(0);
                QVERIFY(source->isVisible() && source->text().isEmpty() && !save->isEnabled());
                QTest::mouseClick(button, Qt::LeftButton);
                QCOMPARE(source->text(), sample);
            }
            QVERIFY(action(window, backName));
            action(window, backName)->click();
            QTRY_VERIFY(action(window, addName));
            QVERIFY(!action(window, scanName) && !action(window, demoName) &&
                    !action(window, clearName));
            auto* profiles = action(window, english ? "Profiles" : "配置");
            QVERIFY(profiles);
            profiles->click();
            QTRY_VERIFY(action(window, english ? "Add profile" : "添加配置"));
            QVERIFY(!action(window, scanName) && !action(window, demoName));
            QCOMPARE(reads.calls, initialReads);
            QCOMPARE(probe.writes, 0);
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            QVERIFY(sdk::adapters::SqliteCatalogStore(path).readCatalog() ==
                    sdk::application::LocalCatalog{});
        }
    }

    void socks5EditorPersists_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    // D19.1 · 临时库内先加匿名节点，再加认证节点。重开只允许确认原绑定，不回传口令。
    void socks5EditorPersists() {
        verifyPasswordNode("SOCKS5", "socks5", sdk::application::LocalPasswordProtocol::Socks5);
    }
    void trojanEditorPersists_data() { socks5EditorPersists_data(); }
    void trojanEditorPersists() {
        verifyPasswordNode("Trojan", "trojan", sdk::application::LocalPasswordProtocol::TrojanTls);
    }
    void certificateNamePersists_data() { socks5EditorPersists_data(); }
    void certificateNamePersists() {
        verifyPasswordNode("Trojan", "certificate-name",
                           sdk::application::LocalPasswordProtocol::TrojanTls, true);
    }
    void shadowsocksEditorPersists_data() { socks5EditorPersists_data(); }
    void shadowsocksEditorPersists() {
        verifyPasswordNode("Shadowsocks", "shadowsocks",
                           sdk::application::LocalPasswordProtocol::ShadowsocksAes128Gcm);
    }

private:
    // 同库先选中匿名 SOCKS5。追加第二条节点后重建窗口，检查协议、凭据和选择不串用。
    void verifyPasswordNode(const QString& protocol, const QString& folderName,
                            sdk::application::LocalPasswordProtocol kind,
                            bool explicitName = false) {
        const bool singlePassword = kind != sdk::application::LocalPasswordProtocol::Socks5;
        using namespace sdk::application;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("password-nodes.sqlite").toStdWString());
        const QString addName = english ? "Add node" : "添加节点";
        const QString saveName = english ? "Save" : "保存";
        const QStringList names{english ? "Tokyo 01" : "东京 01",
                                english ? "Frankfurt 02" : "法兰克福 02"};
        const QString updatedName = english ? "Frankfurt 03" : "法兰克福 03";
        const QString username = "test-user";
        const bool trojan = kind == LocalPasswordProtocol::TrojanTls;
        const QString destinationPort = trojan ? "443" : singlePassword ? "8388" : "1080";
        const QString password = QUuid::createUuid().toString(QUuid::WithoutBraces);
        std::optional<contract::NodeId> selected;
        for (int round = 0; round < 2; ++round) {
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
                const QString folder =
                    (QApplication::platformName() == "windows" ? "native-" : "offscreen-") +
                    folderName + "/";
                return tests::recordScreenshot(
                    folder + (english ? "en-" : "zh-") + phase + ".png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
            };
            QTRY_VERIFY(binding.synchronized() && action(window, addName));
            if (round == 0) {
                for (int row = 0; row < 2; ++row) {
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                    auto* add = action(window, addName);
                    QVERIFY(add && add->isEnabled());
                    QTest::mouseClick(add, Qt::LeftButton);
                    auto* type = window->findChild<QComboBox*>("nodeType");
                    auto* save = action(window, saveName);
                    QVERIFY(type && save && !save->isEnabled());
                    const QString selectedType = row ? protocol : "SOCKS5";
                    type->setCurrentText(selectedType);
                    QCOMPARE(type->currentText(), selectedType);
                    auto* host = window->findChild<QLineEdit*>("httpServer");
                    auto* port = window->findChild<QLineEdit*>("httpPort");
                    auto* remark = window->findChild<QLineEdit*>("httpRemark");
                    auto* user = window->findChild<QLineEdit*>("httpUsername");
                    auto* secret = window->findChild<QLineEdit*>("httpPassword");
                    QVERIFY(host && port && remark && user && secret && save->isEnabled());
                    host->setText(row ? "de.example" : "jp.example");
                    port->setText(row ? destinationPort : "1080");
                    remark->setText(names[row]);
                    if (!row) {
                        QVERIFY(user->text().isEmpty() && secret->text().isEmpty());
                        if (!singlePassword)
                            QVERIFY(capture("add"));
                    } else if (singlePassword) {
                        QVERIFY(!user->isVisible() && !user->isEnabled() &&
                                secret->echoMode() == QLineEdit::Password);
                        auto* method =
                            window->findChild<QLabel*>(trojan ? "trojanTls" : "shadowsocksMethod");
                        QVERIFY(method && method->isVisible());
                        QCOMPARE(method->text(),
                                 trojan ? (english ? "Certificate verification required"
                                                   : "强制校验证书")
                                        : "aes-128-gcm");
                        QVERIFY(capture("add"));
                        if (explicitName) {
                            auto* identity = window->findChild<QLineEdit*>("trojanCertificateName");
                            QVERIFY(identity && identity->isVisible() &&
                                    identity->text().isEmpty());
                            identity->setText("bad..name");
                            save->click();
                            QCOMPARE(identity->accessibleDescription(),
                                     english ? "Enter a valid certificate name."
                                             : "请输入有效的证书域名");
                            QVERIFY(capture("invalid"));
                            identity->setText("edge.example");
                        }
                        save->click();
                        QCOMPARE(secret->accessibleDescription(),
                                 english ? "Enter a password." : "请输入密码");
                        QVERIFY(!QApplication::activeModalWidget() && save->isEnabled());
                        QVERIFY(capture("missing"));
                        secret->setText(password);
                    } else {
                        user->setText(username);
                        save->click();
                        QCOMPARE(secret->accessibleDescription(),
                                 english ? "Enter both a username and a password."
                                         : "请同时填写用户名和密码");
                        QVERIFY(!QApplication::activeModalWidget() && save->isEnabled());
                        secret->setText(password);
                    }
                    save->click();
                    QVERIFY(user->text().isEmpty() && secret->text().isEmpty());
                    QTRY_VERIFY(QApplication::activeModalWidget());
                    auto* confirm = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(confirm);
                    auto* label = confirm->findChild<QLabel*>();
                    QVERIFY(label && label->text().startsWith(names[row] + "\n" + selectedType) &&
                            !label->text().contains(".example") &&
                            !label->text().contains(username) && !label->text().contains(password));
                    confirm->accept();
                    QTRY_COMPARE(node(window, row).data().toString(), names[row]);
                    const auto published = session::snapshot(sdk);
                    if (!row)
                        selected = published.selectedNodeId;
                    QVERIFY(selected && selected == published.selectedNodeId);
                }
            } else {
                QTRY_COMPARE(node(window, 1).data().toString(), names[1]);
                for (int row = 0; row < 2; ++row) {
                    const auto cell = node(window, row);
                    const auto description = cell.data(Qt::AccessibleDescriptionRole).toString();
                    QVERIFY(description.contains(row ? protocol : "SOCKS5") &&
                            !description.contains(".example") && !description.contains(username) &&
                            !description.contains(password));
                    QCOMPARE(cell.data(Qt::CheckStateRole).toInt(),
                             int(row == 0 ? Qt::Checked : Qt::Unchecked));
                }
                QVERIFY(capture("list"));
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree);
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  tree->visualRect(node(window, 1, 2)).center());
                QTRY_VERIFY(action(window, saveName));
                auto* editor = window->findChild<QWidget*>("editLocalNode");
                QVERIFY(editor && !QApplication::activeModalWidget());
                auto* type = editor->findChild<QComboBox*>("nodeType");
                auto* user = editor->findChild<QLineEdit*>("httpUsername");
                auto* secret = editor->findChild<QLineEdit*>("httpPassword");
                QVERIFY(type && type->isHidden() && !type->isEnabled() &&
                        type->currentText() == protocol);
                QVERIFY(user && user->text().isEmpty() && secret && secret->text().isEmpty() &&
                        secret->echoMode() == QLineEdit::Password);
                if (singlePassword)
                    QVERIFY(!user->isVisible() && !user->isEnabled());
                else
                    QCOMPARE(user->placeholderText(), secret->placeholderText());
                QCOMPARE(secret->placeholderText(), english ? "Saved" : "已保存");
                QCOMPARE(editor->findChild<QLineEdit*>("httpServer")->text(), "de.example");
                auto* currentPort = editor->findChild<QLineEdit*>("httpPort");
                QVERIFY(currentPort);
                QCOMPARE(currentPort->text(), destinationPort);
                QVERIFY(capture("editor"));
                if (explicitName) {
                    auto* identity = editor->findChild<QLineEdit*>("trojanCertificateName");
                    QVERIFY(identity && identity->isVisible());
                    QCOMPARE(identity->text(), "edge.example");
                    identity->setText("new.example");
                    action(window, saveName)->click();
                    QCOMPARE(secret->accessibleDescription(),
                             english ? "Enter the password again." : "请重新填写密码");
                    QVERIFY(!QApplication::activeModalWidget());
                    QVERIFY(capture("changed"));
                    identity->setText("edge.example");
                }
                if (singlePassword) {
                    currentPort->setText("8389");
                    action(window, saveName)->click();
                    QVERIFY(!secret->accessibleDescription().isEmpty() &&
                            !QApplication::activeModalWidget());
                    QVERIFY(capture("endpoint"));
                    currentPort->setText(destinationPort);
                }
                editor->findChild<QLineEdit*>("httpRemark")->setText(updatedName);
                action(window, saveName)->click();
                QTRY_COMPARE(node(window, 1).data().toString(), updatedName);
            }
            const auto final = session::snapshot(sdk);
            QVERIFY(final.selectedNodeId == selected && !final.activeNodeId &&
                    !final.connectionEnabled && !node(window, 2).isValid());
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
        }
        const auto saved = sdk::adapters::SqliteCatalogStore(path).readCatalog();
        QVERIFY(saved && saved->nodes.size() == 2 && saved->selected == selected->value &&
                saved->nodes[0].authentication.empty() &&
                saved->nodes[1].name == updatedName.toStdString());
        QVERIFY(!saved->nodes[0].vless &&
                saved->nodes[0].passwordProtocol == LocalPasswordProtocol::Socks5);
        QVERIFY(!saved->nodes[1].vless && saved->nodes[1].passwordProtocol == kind);
        QCOMPARE(saved->nodes[1].certificateName, explicitName ? "edge.example" : "");
        bool matched{};
        QVERIFY(sdk::adapters::readNodeAuthentication(saved->nodes[1], [&](auto user, auto secret) {
            matched = (singlePassword ? user.empty() : user == username.toStdString()) &&
                      secret == password.toStdString();
        }));
        QVERIFY(matched);
    }

private slots:

    void udpCapabilityLimits_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    // D19.5 · 用存储端口构造真实旧值。首次关闭后返回，重开再明确保存，第三次只核对回读。
    void udpCapabilityLimits() {
        using namespace sdk::application;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("legacy.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        LocalNode legacy{2, "de.example", 443, english ? "Frankfurt 01" : "法兰克福 01"};
        legacy.vless = LocalVlessOptions{true, true, false, false, true};
        const auto identity = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto auth = store.protectAuthentication(legacy, {}, identity.toStdString());
        QVERIFY(auth);
        legacy.authentication = *auth;
        LocalCatalog expected{{2, 2}, {legacy}, legacy.id};
        QCOMPARE(store.saveCatalog({"legacy", {1, 1}, expected.versions}, expected),
                 CommitState::Committed);
        expected.nodes.push_back({3, "jp.example", 8080, english ? "Tokyo 02" : "东京 02"});
        expected.versions.catalogRevision++;
        QCOMPARE(store.saveCatalog({"http", {2, 2}, expected.versions}, expected),
                 CommitState::Committed);
        expected.nodes.push_back({4, "sg.example", 1080, english ? "Singapore 03" : "新加坡 03"});
        expected.nodes.back().passwordProtocol = LocalPasswordProtocol::Socks5;
        expected.versions.catalogRevision++;
        QCOMPARE(store.saveCatalog({"socks", {3, 2}, expected.versions}, expected),
                 CommitState::Committed);
        const QString saveName = english ? "Save" : "保存";
        const QString backName = english ? "Back" : "返回";
        const QString unavailable = english ? "Unavailable" : "不可用";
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
                                           ? "native-udp-limit/"
                                           : "offscreen-udp-limit/";
                return tests::recordScreenshot(
                    folder + (english ? "en-" : "zh-") + phase + ".png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
            };
            QTRY_VERIFY(binding.synchronized() && node(window, 2).isValid());
            for (int row : {0, 1, 2}) {
                const auto cell = node(window, row);
                const auto description = cell.data(Qt::AccessibleDescriptionRole).toString();
                QVERIFY(description.contains(row == 0   ? "VLESS / XTLS-RPRX-VISION"
                                             : row == 1 ? "HTTP"
                                                        : "SOCKS5"));
                QVERIFY(!description.contains("UDP", Qt::CaseInsensitive) &&
                        !description.contains(identity));
                QCOMPARE(cell.data(Qt::CheckStateRole).toInt(),
                         int(row == 0 ? Qt::Checked : Qt::Unchecked));
            }
            if (!round)
                QVERIFY(capture("list"));
            for (int row : {1, 2, 0}) {
                if (row && round)
                    continue;
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree && tree->isVisible());
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  tree->visualRect(node(window, row, 2)).center());
                QTRY_VERIFY(action(window, saveName));
                auto* editor = window->findChild<QWidget*>("editLocalNode");
                auto* back = action(window, backName);
                QVERIFY(editor && editor->isVisible() && back);
                if (row) {
                    auto* field = editor->findChild<QLabel*>("passwordUdp");
                    QVERIFY(field && field->isVisible() && field->focusPolicy() == Qt::NoFocus);
                    QCOMPARE(field->accessibleName(), english ? "UDP forwarding" : "UDP 转发");
                    QCOMPARE(field->text(), unavailable);
                    QVERIFY(capture(row == 1 ? "http" : "socks5"));
                    back->click();
                } else {
                    auto* uuid = editor->findChild<QLineEdit*>("vlessUuid");
                    auto* udp = editor->findChild<QComboBox*>("vlessUdp");
                    QVERIFY(uuid && uuid->text().isEmpty() && udp && udp->isVisible());
                    if (round == 2) {
                        QVERIFY(!udp->isEnabled() && udp->count() == 1);
                        QCOMPARE(udp->currentText(), unavailable);
                        QVERIFY(capture("reopened"));
                        back->click();
                    } else {
                        QVERIFY(udp->isEnabled() && udp->count() == 2);
                        QCOMPARE(udp->currentText(), "xudp · " + unavailable);
                        auto* save = action(window, saveName);
                        if (!round) {
                            save->click();
                            QCOMPARE(udp->accessibleDescription(),
                                     english ? "Turn off UDP forwarding first."
                                             : "请先关闭 UDP 转发");
                            QVERIFY(!QApplication::activeModalWidget() && save->isEnabled());
                            QVERIFY(capture("legacy"));
                        }
                        QTest::keyClick(udp, Qt::Key_Down);
                        QTRY_VERIFY(!udp->isEnabled() && udp->count() == 1);
                        QCOMPARE(udp->currentText(), english ? "Off" : "关闭");
                        QVERIFY(store.readCatalog() == expected);
                        if (!round) {
                            back->click();
                        } else {
                            save->click();
                            expected.nodes.front().vless->xudp = false;
                            expected.versions.catalogRevision++;
                        }
                    }
                }
                QTRY_VERIFY(node(window, 2).isValid());
            }
            const auto state = session::snapshot(sdk);
            QVERIFY(state.selectedNodeId == contract::NodeId{legacy.id} && !state.activeNodeId &&
                    !state.connectionEnabled &&
                    state.runtimeRevision == contract::RuntimeRevision{2});
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            // 比较完整目录，包括原密文和双版本。只有保存那一轮允许改动 xudp 及目录版本。
            QVERIFY(store.readCatalog() == expected);
        }
    }

    void vlessEditorPersistsWithoutDisclosingIdentity() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = std::filesystem::path(dir.filePath("vless.sqlite").toStdWString());
        const QString identity = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto snapshot = [](QWidget* window, const QString& name) {
            QCoreApplication::processEvents();
            return tests::recordScreenshot(
                (QApplication::platformName() == "windows" ? "native-editor/" : "selection/") +
                    name + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        for (int round = 0; round < 2; ++round) {
            foundation::DiagnosticBuffer log(4);
            sdk::application::DesktopRequests sdk(
                [] { return true; },
                std::make_unique<sdk::application::OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path)));
            bool released = false;
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            QTRY_VERIFY(binding.synchronized());
            auto* window = binding.window();
            window->resize(996, 662);
            if (!round) {
                auto* add = action(window, "添加节点");
                QVERIFY(add && add->isEnabled());
                add->click();
                auto* type = window->findChild<QComboBox*>("nodeType");
                QVERIFY(type);
                type->setCurrentText("VLESS");
                auto* save = action(window, "保存");
                QVERIFY(save && save->isEnabled());
                auto* uuid = window->findChild<QLineEdit*>("vlessUuid");
                QVERIFY(uuid && uuid->isVisible());
                window->findChild<QLineEdit*>("vlessHost")->setText("de-01.example");
                window->findChild<QLineEdit*>("vlessPort")->setText("18443");
                window->findChild<QLineEdit*>("vlessRemark")->setText("法兰克福 01");
                window->findChild<QComboBox*>("vlessFlow")->setCurrentIndex(1);
                auto* udp = window->findChild<QComboBox*>("vlessUdp");
                QVERIFY(udp && !udp->isEnabled() && udp->count() == 1);
                QCOMPARE(udp->currentText(), "不可用");
                uuid->setText("bad");
                save->click();
                QVERIFY(!uuid->accessibleDescription().isEmpty() &&
                        !QApplication::activeModalWidget());
                uuid->setText(identity);
                save->click();
                QVERIFY(uuid->text().isEmpty());
                QTRY_VERIFY(QApplication::activeModalWidget());
                auto* confirmation = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(confirmation);
                confirmation->accept();
                QTRY_COMPARE(node(window, 0).data().toString(), "法兰克福 01");
            } else {
                QTRY_COMPARE(node(window, 0).data().toString(), "法兰克福 02");
            }
            auto description = node(window, 0).data(Qt::AccessibleDescriptionRole).toString();
            QVERIFY(description.contains("VLESS / XTLS-RPRX-VISION") &&
                    !description.contains("UDP") && !description.contains(identity));
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            tree->setCurrentIndex(node(window, 0, 2));
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree->visualRect(tree->currentIndex()).center());
            QTRY_VERIFY(action(window, "保存"));
            auto* editor = window->findChild<QWidget*>("editLocalNode");
            QVERIFY(editor && !QApplication::activeModalWidget());
            auto* uuid = editor->findChild<QLineEdit*>("vlessUuid");
            QVERIFY(uuid && uuid->text().isEmpty() && uuid->echoMode() == QLineEdit::Password);
            QCOMPARE(editor->findChild<QComboBox*>("vlessFlow")->currentText(), "xtls-rprx-vision");
            auto* udp = editor->findChild<QComboBox*>("vlessUdp");
            QVERIFY(udp && !udp->isEnabled() && udp->count() == 1);
            QCOMPARE(udp->currentText(), "不可用");
            auto* scroller = editor->findChild<QScrollArea*>("vlessFields");
            QVERIFY(scroller);
            if (!round) {
                QVERIFY(snapshot(window, "vless"));
                window->resize(660, 480);
                QCoreApplication::processEvents();
                scroller->verticalScrollBar()->setValue(scroller->verticalScrollBar()->maximum());
                QVERIFY(snapshot(window, "vless-compact"));
                editor->findChild<QLineEdit*>("vlessRemark")->setText("法兰克福 02");
                action(window, "保存")->click();
                QTRY_COMPARE(node(window, 0).data().toString(), "法兰克福 02");
            } else {
                action(window, "返回")->click();
                QTRY_VERIFY(node(window, 0).isValid());
                QVERIFY(snapshot(window, "vless-list"));
                for (bool enabled : {true, false}) {
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                    tree = window->findChild<QTreeView*>("nodeList");
                    QVERIFY(tree);
                    tree->setCurrentIndex(node(window, 0, 2));
                    QTest::keyClick(tree, Qt::Key_Return);
                    QTRY_VERIFY(action(window, "保存"));
                    auto* star = window->findChild<QAbstractButton*>("vlessFavorite");
                    QVERIFY(star && star->isChecked() != enabled);
                    star->click();
                    action(window, "保存")->click();
                    QTRY_VERIFY(node(window, 0).isValid());
                    QCOMPARE(node(window, 0)
                                 .data(Qt::AccessibleDescriptionRole)
                                 .toString()
                                 .contains("已收藏"),
                             enabled);
                    QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
                }
            }
            QVERIFY(!node(window, 1).isValid());
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
        }
        auto saved = sdk::adapters::SqliteCatalogStore(path).readCatalog();
        QVERIFY(saved && saved->nodes.size() == 1 && saved->nodes.front().vless &&
                !saved->nodes.front().vless->xudp);
        bool matches = false;
        QVERIFY(sdk::adapters::readNodeAuthentication(
            saved->nodes.front(), [&](auto user, auto secret) {
                matches = user.empty() && secret == identity.toStdString();
            }));
        QVERIFY(matches);
    }

    void commitBetweenFirstReadAndSubscribeReplaysExactlyOnce() {
        using namespace contract;
        foundation::DiagnosticBuffer log(4);
        sdk::application::DesktopRequests sdk([] { return true; });
        tests::WindowDeliveryProbe probe(sdk, sdk, sdk);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        probe.beforeSubscribe = [&] {
            QVERIFY(session::submit(sdk, session::stop(instance, 2000)).accepted());
            QCOMPARE(session::snapshot(sdk).eventSequence, 1u);
        };
        {
            DesktopBinding binding({probe, probe, probe}, log, [](Task) {}, [] {});
            binding.show();
            QTRY_VERIFY(binding.synchronized());
            QTRY_COMPARE(probe.counts->events.load(), 1);
            QCOMPARE(probe.counts->lastDelivered.load(), 1u);
            QCOMPARE(probe.snapshots, 1);
            QCOMPARE(probe.writes, 0);
        }
        QCOMPARE(probe.counts->subscriptions.load(), 0);
        QCOMPARE(probe.counts->activeReads.load(), 0);
    }

    void missingSelectionResult_data() {
        QTest::addColumn<int>("subsequent");
        QTest::newRow("gap") << 2;
        QTest::newRow("last") << 0;
        QTest::newRow("expired") << 16;
    }

    void missingSelectionResult() {
        using namespace contract;
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QFETCH(int, subsequent);
        struct FailingSelection final : LocalCatalogStore {
            std::atomic_int attempts{};
            std::optional<LocalCatalog> readCatalog() override {
                return LocalCatalog{
                    {3, 3}, {{2, "a.invalid", 80, "东京 01"}, {3, "b.invalid", 80, "大阪 02"}}, 2};
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
                ++attempts;
                return CommitState::NotCommitted;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        foundation::DiagnosticBuffer log(2);
        auto storage = std::make_unique<FailingSelection>();
        auto& evidence = *storage;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(storage)));
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        for (int i = 1; i <= 39; ++i)
            QVERIFY(session::submit(sdk, session::stop(instance, 4000 + i)).accepted());
        const auto baseline = session::snapshot(sdk);
        QVERIFY(baseline.catalogAvailable && baseline.selectedNodeId == NodeId{2});
        QCOMPARE(baseline.eventSequence, 39u);
        tests::WindowDeliveryProbe probe(sdk, sdk, sdk);
        probe.dropFrom = 40;
        probe.dropThrough = subsequent == 16 ? 56 : 40;
        probe.omitRecentResults = subsequent == 0;
        {
            DesktopBinding binding({probe, probe, probe}, log, [](Task) {}, [] {});
            auto* window = binding.window();
            window->resize(996, 662);
            binding.show();
            QTRY_VERIFY(binding.synchronized() && node(window, 1).isValid());
            auto* tree = window->findChild<QTreeView*>("nodeList");
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            auto* add = action(window, "添加节点");
            QVERIFY(tree && feedback && add && add->isEnabled());
            tree->setCurrentIndex(node(window, 1));
            QTest::keyClick(tree, Qt::Key_Return);
            QTRY_COMPARE(probe.counts->dropped.load(), 1);
            QCOMPARE(probe.writes, 1);
            QVERIFY(!add->isEnabled());
            const auto failure = session::result(sdk, instance, probe.submitted.value);
            QVERIFY(failure.status == RequestStatus::failed && failure.eventSequence == 40);
            for (int i = 1; i <= subsequent; ++i)
                QVERIFY(session::submit(sdk, session::stop(instance, 5000 + i)).accepted());
            QTRY_VERIFY_WITH_TIMEOUT(feedback->isVisible() && add->isEnabled(), 6000);
            const auto expected =
                subsequent == 16 ? QStringLiteral("未确认") : QStringLiteral("操作未完成");
            QVERIFY2(feedback->text().contains(expected), qPrintable(feedback->text()));
            QCOMPARE(probe.snapshots, 2);
            QCOMPARE(probe.lookups, subsequent == 2 ? 0 : 1);
            if (probe.lookups)
                QVERIFY(probe.queried == probe.submitted);
            QVERIFY(probe.lateReceipt().wait_for(0s) == std::future_status::ready);
            probe.lateReceipt().get()();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QVERIFY(add->isEnabled() && feedback->text().contains(expected));
            QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            QCOMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
            QCOMPARE(probe.writes, 1);
            QCOMPARE(evidence.attempts.load(), 1);
            const auto current = session::snapshot(sdk);
            QVERIFY(current.pendingRequestIds.empty() && current.selectedNodeId == NodeId{2});
            QCOMPARE(current.eventSequence, static_cast<std::uint64_t>(40 + subsequent));
            const auto path = "recovery/" + QString::fromLatin1(QTest::currentDataTag()) + ".png";
            const auto screenshot = window->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            QVERIFY(nuclearboat::tests::recordScreenshot(path, screenshot));
        }
        QCOMPARE(probe.counts->subscriptions.load(), 0);
        QCOMPARE(probe.counts->activeReads.load(), 0);
    }

    void delayedVerificationLeavesOnlyUncommittedDraftEditable() {
        QApplication::setQuitOnLastWindowClosed(false);
        for (bool committed : {true, false}) {
            auto store = std::make_unique<tests::UncertainCatalogStore>(committed);
            auto& evidence = *store;
            sdk::application::DesktopRequests sdk(
                [] { return true; },
                std::make_unique<sdk::application::OfflineCatalog>(std::move(store)));
            foundation::DiagnosticBuffer log(4);
            bool released = false;
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            QTRY_VERIFY(binding.synchronized());
            auto* window = binding.window();
            auto* add = action(window, "添加节点");
            QVERIFY(add);
            add->click();
            auto* type = window->findChild<QComboBox*>("nodeType");
            auto* save = action(window, "保存");
            auto* host = window->findChild<QLineEdit*>("httpServer");
            auto* port = window->findChild<QLineEdit*>("httpPort");
            QVERIFY(type && save && host && port);
            type->setCurrentText("HTTP");
            host->setText("draft.example");
            port->setText("8080");
            save->click();
            QTRY_VERIFY(QApplication::activeModalWidget());
            auto* confirmation = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(confirmation);
            confirmation->accept();
            QVERIFY(!save->isEnabled());
            if (committed) {
                QTRY_VERIFY(node(window, 0).isValid());
                QVERIFY(!action(window, "保存"));
                QVERIFY(!node(window, 1).isValid());
            } else {
                QTRY_VERIFY(save->isEnabled());
                QCOMPARE(host->text(), "draft.example");
                auto* feedback = window->findChild<QLabel*>("catalogFeedback");
                QVERIFY(feedback && feedback->isVisible() && feedback->text().contains("未写入"));
            }
            QCOMPARE(evidence.writes.load(), 1);
            QCOMPARE(evidence.inspections.load(), 2);
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
        }
    }

    // E2E-01、E2E-19 的断开分支。每轮销毁窗口、工作线程和存储，只保留同一个临时库。
    static void verifyFirstNode(QWidget* window, sdk::application::DesktopRequests& sdk,
                                qulonglong identity, bool appended, const QString& frame) {
        const auto state = session::snapshot(sdk);
        QVERIFY(!state.connectionEnabled && !state.activeNodeId && state.pendingRequestIds.empty());
        QVERIFY(state.selectedNodeId && state.selectedNodeId->value == identity);
        QCOMPARE(state.nodeGroups.size(), 1u);
        QCOMPARE(state.nodeGroups.front().nodes.size(), appended ? 2u : 1u);
        QCOMPARE(node(window, 0).data(Qt::UserRole).toULongLong(), identity);
        QCOMPARE(node(window, 0).data().toString(), "上海 01");
        QVERIFY(node(window, 0).data(Qt::AccessibleDescriptionRole).toString().contains("HTTP"));
        QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        if (appended) {
            QCOMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        }
        QVERIFY(!node(window, appended ? 2 : 1).isValid());
        bool found = false;
        for (auto* button : window->findChildren<QAbstractButton*>()) {
            if (button->isVisible() && button->accessibleName() == "连接") {
                QVERIFY(!button->isChecked());
                found = true;
            }
        }
        QVERIFY(found);
        QCOMPARE(window->size(), QSize(996, 662));
        QVERIFY(tests::recordScreenshot(
            "catalog/" + frame + ".png",
            window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
    }

    void offlineCatalogPersistsAcrossInstances() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = std::filesystem::path(dir.filePath("目录.sqlite3").toStdWString());
        qulonglong first = 0, selected = 0;
        std::atomic_int starts{};
        for (int round = 0; round < 4; ++round) {
            if (round == 1 || round == 2) {
                // 上轮窗口和工作线程均已销毁，只读相同临时库，检查 UI 至 M22 没有漏传认证。
                const auto saved = sdk::adapters::SqliteCatalogStore(path).readCatalog();
                QVERIFY(saved && saved->nodes.size() == static_cast<std::size_t>(round) &&
                        saved->selected == (round == 1 ? first : selected));
                bool matches = false;
                QVERIFY(sdk::adapters::readNodeAuthentication(
                    saved->nodes.front(), [&](std::string_view user, std::string_view password) {
                        matches = user == "demo-account" && password == "example-password";
                    }));
                QVERIFY(matches);
            }
            foundation::DiagnosticBuffer log(4);
            sdk::application::ConnectionSession session;
            auto store = std::make_unique<sdk::adapters::SqliteCatalogStore>(path);
            sdk::application::DesktopRequests sdk(
                [&] { return session.stopSession(); },
                std::make_unique<sdk::application::OfflineCatalog>(std::move(store)),
                [&](const sdk::application::SessionStartRequest&) {
                    ++starts;
                    return false;
                });
            bool released = false;
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            QTRY_VERIFY(binding.synchronized());
            auto* window = binding.window();
            window->resize(996, 662);
            if (round == 0) {
                if (qEnvironmentVariableIsSet("NUCLEARBOAT_CAPTURE_SHELL")) {
                    QVERIFY(window->grab().save("desktop-shell.png"));
                }
                addHttp(window, 0, "上海 01");
                if (QTest::currentTestFailed())
                    return;
                first = node(window, 0).data(Qt::UserRole).toULongLong();
                QVERIFY(first != 0);
                verifyFirstNode(window, sdk, first, false, "saved");
            } else if (round == 1) {
                verifyFirstNode(window, sdk, first, false, "reopened");
                addHttp(window, 1, "东京 02");
                if (QTest::currentTestFailed())
                    return;
                verifyFirstNode(window, sdk, first, true, "appended");
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree);
                selected = node(window, 1).data(Qt::UserRole).toULongLong();
                QVERIFY(selected != 0);
                tree->setCurrentIndex(node(window, 1));
                QTest::keyClick(tree, Qt::Key_Return);
                QTRY_COMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
                QVERIFY(tests::recordScreenshot(
                    "selection/selected.png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
                const auto before = session::snapshot(sdk);
                tree->setCurrentIndex(node(window, 0, 2));
                QTest::keyClick(tree, Qt::Key_Return);
                QTRY_VERIFY(action(window, "保存"));
                QVERIFY(!QApplication::activeModalWidget());
                auto* editor = window->findChild<QWidget*>("editLocalNode");
                QVERIFY(editor);
                auto* host = editor->findChild<QLineEdit*>("httpServer");
                auto* account = editor->findChild<QLineEdit*>("httpUsername");
                auto* password = editor->findChild<QLineEdit*>("httpPassword");
                auto* name = editor->findChild<QLineEdit*>("httpRemark");
                auto* star = editor->findChild<QAbstractButton*>("nodeFavorite");
                QVERIFY(host && account && password && name && star);
                QCOMPARE(host->text(), "first.example");
                QCOMPARE(name->text(), "上海 01");
                QVERIFY(!star->isChecked() && account->text().isEmpty() &&
                        password->text().isEmpty());
                const auto after = session::snapshot(sdk);
                QVERIFY(before.eventSequence == after.eventSequence &&
                        before.selectedNodeId == after.selectedNodeId);
                QVERIFY(after.selectedNodeId && after.selectedNodeId->value == selected &&
                        !after.connectionEnabled);
                QVERIFY(tests::recordScreenshot(
                    "selection/details.png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
                name->setText("上海 03");
                star->click();
                QVERIFY(star->isChecked());
                action(window, "保存")->click();
                QTRY_COMPARE(node(window, 0).data().toString(), "上海 03");
                QCOMPARE(node(window, 0).data(Qt::UserRole).toULongLong(), first);
                QVERIFY(!node(window, 2).isValid());
                QTRY_COMPARE(window->findChild<QTreeView*>("nodeList")->currentIndex(),
                             node(window, 0, 2));
                QTRY_VERIFY(node(window, 0)
                                .data(Qt::AccessibleDescriptionRole)
                                .toString()
                                .contains("已收藏"));
            } else if (round == 2) {
                QCOMPARE(node(window, 0).data().toString(), "上海 03");
                QCOMPARE(node(window, 1).data().toString(), "东京 02");
                QVERIFY(node(window, 0)
                            .data(Qt::AccessibleDescriptionRole)
                            .toString()
                            .contains("已收藏"));
                QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
                QCOMPARE(node(window, 1).data(Qt::UserRole).toULongLong(), selected);
                QCOMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
                if (qEnvironmentVariableIsSet("NUCLEARBOAT_CAPTURE_SHELL")) {
                    QVERIFY(window->grab().save("desktop-catalog.png"));
                }
                const auto restored = session::snapshot(sdk);
                QVERIFY(!restored.connectionEnabled && !restored.activeNodeId &&
                        restored.selectedNodeId && restored.selectedNodeId->value == selected);
                QVERIFY(tests::recordScreenshot(
                    "selection/reopened.png",
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
                auto* data = action(window, "数据");
                QVERIFY(data);
                data->click();
                auto* list = window->findChild<QTreeView*>("dataActions");
                QVERIFY(list);
                auto* model = list->model();
                const auto rows = model->match(model->index(0, 0), Qt::DisplayRole,
                                               QString("删除所有节点"), 1, Qt::MatchExactly);
                QCOMPARE(rows.size(), 1);
                list->setCurrentIndex(rows.front());
                QTest::keyClick(list, Qt::Key_Return);
                QTRY_VERIFY(QApplication::activeModalWidget());
                auto* confirm = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(confirm);
                confirm->accept();
                auto* home = action(window, "首页");
                QVERIFY(home);
                home->click();
                QTRY_VERIFY(!node(window, 0).isValid());
            } else {
                QVERIFY(!node(window, 0).isValid());
                QVERIFY(action(window, "添加节点"));
                const auto* feedback = window->findChild<QLabel*>("catalogFeedback");
                QVERIFY(!feedback || !feedback->isVisible());
            }
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            QCOMPARE(starts.load(), 0);
            QVERIFY(!log.take());
        }
    }

    void realClientAndSdkRecoverFromUnconfirmedStop() {
        using namespace ui::presentation;
        std::atomic_int attempts{};
        QObject receiver;
        sdk::application::DesktopRequests requests([&] { return ++attempts > 1; });
        ConnectionView state;
        SdkClient client(requests, requests, requests, [&](Task deliver) {
            QMetaObject::invokeMethod(&receiver, std::move(deliver), Qt::QueuedConnection);
        });
        client.start([&](ConnectionView current) {
            QCOMPARE(QThread::currentThread(), receiver.thread());
            state = current;
        });
        QTRY_VERIFY(state.sync == SyncState::Ready && state.confirmedOff);
        QVERIFY(client.requestDisconnect());
        QTRY_VERIFY(state.stop == StopState::Unknown);
        QVERIFY(!state.confirmedOff);
        QCOMPARE(state.sequence, 1u);
        QCOMPARE(attempts.load(), 1);
        QVERIFY(client.requestDisconnect());
        QTRY_VERIFY(state.stop == StopState::Succeeded && state.confirmedOff);
        QCOMPARE(state.sequence, 2u);
        QCOMPARE(attempts.load(), 2);
    }

    void desktopRoundTrip() {
        QApplication::setQuitOnLastWindowClosed(false);
        foundation::DiagnosticBuffer log(1);
        sdk::application::ConnectionSession session;
        sdk::application::DesktopRequests sdk([&] { return session.stopSession(); });
        bool released = false;
        DesktopBinding binding(
            {sdk, sdk, sdk}, log, [&](Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        QTRY_VERIFY(binding.synchronized());
        auto* window = binding.window();
        QVERIFY(window->isVisible());
        QVERIFY(QFontMetrics(window->font()).inFontUcs4(U'首'));
        auto* title = window->findChild<QLabel*>("pageTitle");
        QVERIFY(title && title->accessibleName() == "nuclearboat");
        QVERIFY(!title->pixmap().isNull());
        auto* feedback = window->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->isVisible());
        QVERIFY(!window->close());
        QTRY_VERIFY(released);
        QVERIFY(!window->isVisible());
        QVERIFY(binding.phase() == DesktopLifecycle::Phase::Released);
        QVERIFY(!log.take());
    }
};

QTEST_MAIN(DesktopSmokeTests)
#include "desktop-connection-recovery.e2e-tests.moc"
