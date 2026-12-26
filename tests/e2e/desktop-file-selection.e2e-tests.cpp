// D10.4、D24 · 验证宿主选择、文件核销与隔离清单。仅用临时文件、临时库和演示数据。
// 夹具替换宿主的文件选择器，真实 SDK 和界面走生产路径。验收 desktop_file_selection。
#include <winsock2.h>

// IP Helper 依赖 Winsock 2，需早于 Qt 和平台窗口头。
#include <iphlpapi.h>

#include "../support/desktop-screenshot.hpp"
#include "config.hpp"
#include "desktop-binding.hpp"
#include "desktop-commands.hpp"
#include "desktop-requests.hpp"
#include "desktop-text.hpp"
#include "home.hpp"
#include "import-file-picker.hpp"
#include "offline-catalog.hpp"
#include "ports/preference-store.hpp"
#include "sqlite-catalog-store.hpp"
#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>
using namespace nuclearboat;
using namespace ui::pages;
using namespace ui::presentation;
namespace {
// 只比较测试进程自身的监听归属，访问失败不能视为零监听。禁止输出系统端点表。
template <class Table, class Fetch> bool noTestEndpoints(Fetch fetch) {
    std::vector<DWORD> storage(4096);
    DWORD bytes = static_cast<DWORD>(storage.size() * sizeof(DWORD));
    for (int retry = 0; retry < 3; ++retry) {
        const auto status = fetch(storage.data(), &bytes);
        if (status == ERROR_INSUFFICIENT_BUFFER) {
            storage.resize((bytes + sizeof(DWORD) - 1) / sizeof(DWORD));
            continue;
        }
        if (status != NO_ERROR) {
            qWarning("Listener ownership unavailable (Windows %lu)", status);
            return false;
        }
        const auto* values = reinterpret_cast<const Table*>(storage.data());
        for (DWORD i = 0; i < values->dwNumEntries; ++i)
            if (values->table[i].dwOwningPid == GetCurrentProcessId()) {
                qWarning("Test process owns a listener");
                return false;
            }
        return true;
    }
    return false;
}
bool noTestListeners() {
    auto tcp = [](ULONG family) {
        return [family](void* target, DWORD* length) {
            return GetExtendedTcpTable(target, length, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER,
                                       0);
        };
    };
    auto udp = [](ULONG family) {
        return [family](void* target, DWORD* length) {
            return GetExtendedUdpTable(target, length, FALSE, family, UDP_TABLE_OWNER_PID, 0);
        };
    };
    return noTestEndpoints<MIB_TCPTABLE_OWNER_PID>(tcp(AF_INET)) &&
           noTestEndpoints<MIB_TCP6TABLE_OWNER_PID>(tcp(AF_INET6)) &&
           noTestEndpoints<MIB_UDPTABLE_OWNER_PID>(udp(AF_INET)) &&
           noTestEndpoints<MIB_UDP6TABLE_OWNER_PID>(udp(AF_INET6));
}
} // namespace
class FileSelectionTests final : public QObject {
    Q_OBJECT
private slots:
    void demoListThroughDesktop_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void demoListThroughDesktop() {
        QFETCH(bool, english);
        using namespace sdk::application;
        using namespace bootstrap;
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path root = temp.path().toStdWString();
        const auto file = root / "private.json";
        auto write = [&](const std::string& body) {
            std::ofstream output(file, std::ios::binary);
            output << body;
            output.close();
            return !!output;
        };
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        ImportFileGrants grants(files);
        int picks = 0;
        bool cancel = false;
        auto selection = std::make_shared<ImportFileSelection>(
            bindImportPicker(grants,
                             [&](ImportFileKind kind) {
                                 ++picks;
                                 return kind == ImportFileKind::NodeList && !cancel
                                            ? file
                                            : std::filesystem::path{};
                             }),
            [grants](contract::FileToken token) { grants.revoke(token); });
        struct Preferences final : PreferenceStore {
            PreferenceSnapshot initial{1};
            std::optional<PreferenceSnapshot> readPreferences() override { return initial; }
            std::optional<PreferenceSnapshot> savePreferences(std::uint64_t,
                                                              const PreferenceSnapshot&) override {
                return {};
            }
        };
        auto prefs = std::make_unique<Preferences>();
        prefs->initial.values.language = english ? Language::English : Language::SimplifiedChinese;
        foundation::DiagnosticBuffer diagnostics(8);
        const auto database = root / "isolated.sqlite3";
        DesktopRequests service(
            [] { return true; },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(database), files),
            {}, {}, {}, std::move(prefs));
        struct CountCommands final : contract::DesktopCommands {
            contract::DesktopCommands& service;
            int unexpected{}, commits{}, releases{};
            explicit CountCommands(contract::DesktopCommands& sdk) : service(sdk) {}
            void submitCommand(contract::DesktopCommand command,
                               std::function<void(contract::CommandReceipt)> receive) override {
                if (auto* commit = std::get_if<contract::CommitImport>(&command.payload);
                    commit && commit->demoList)
                    ++commits;
                else if (std::holds_alternative<contract::ReleaseImportPreview>(command.payload))
                    ++releases;
                else
                    ++unexpected;
                service.submitCommand(std::move(command), std::move(receive));
            }
        } probe(service);
        bool released = false;
        DesktopBinding binding(
            {probe, service, service}, diagnostics,
            [&](DesktopLifecycle::Task ready) { service.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; }, selection);
        auto* window = binding.window();
        window->resize(996, 662);
        binding.show();
        auto button = [&](QString text) -> QToolButton* {
            for (auto* value : window->findChildren<QToolButton*>())
                if (value->isVisible() && value->accessibleName() == text)
                    return value;
            return nullptr;
        };
        bool receiving = false;
        const bool verifyEndpoints =
            QApplication::platformName() == "windows" ||
            qEnvironmentVariableIntValue("NB_VERIFY_SAMPLE_ENDPOINTS") == 1;
        if (verifyEndpoints)
            qInfo("Checking test process listener ownership");
        auto capture = [&](QWidget* value, QString phase) {
            QCoreApplication::processEvents();
            const QString platform =
                QApplication::platformName() == "windows" ? "native-" : "offscreen-";
            const QString folder = platform + (receiving ? "demo-receive/" : "demo-confirm/");
            return tests::recordScreenshot(
                folder + (english ? "en-" : "zh-") + phase + ".png",
                value->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        auto clickRow = [&](const QString& text) {
            for (auto* list : window->findChildren<QTreeView*>()) {
                if (!list->isVisible())
                    continue;
                for (int row = 0; row < list->model()->rowCount(); ++row) {
                    auto index = list->model()->index(row, 0);
                    if (index.data(Qt::AccessibleTextRole).toString() != text ||
                        !(index.flags() & Qt::ItemIsEnabled))
                        continue;
                    list->scrollTo(index);
                    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                                      list->visualRect(index).center());
                    return true;
                }
            }
            return false;
        };
        auto modal = [&]() { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); };
        auto verifyCounts = [&](QDialog* dialog, DemoListCounts expected) {
            const auto values = dialog->findChildren<QLabel*>("detailValue");
            QCOMPARE(values.size(), 4);
            QCOMPARE(values[0]->text().toInt(), expected.added);
            QCOMPARE(values[1]->text().toInt(), expected.overwritten);
            QCOMPARE(values[2]->text().toInt(), expected.skipped);
            QCOMPARE(values[3]->text().toInt(), expected.renamed);
        };
        auto checkPreview = [&](QString phase, bool valid,
                                DemoListCounts counts = DemoListCounts{2, 0, 0, 0},
                                bool confirm = false) {
            QTRY_VERIFY_WITH_TIMEOUT(modal(), 2500);
            auto* dialog = modal();
            if (receiving && verifyEndpoints)
                QVERIFY(noTestListeners());
            QCOMPARE(dialog->objectName(), valid ? "demoListPreview" : "demoListError");
            const QString expected = valid
                                         ? (english ? "Demo list preview" : "演示清单预览")
                                         : (english ? "Cannot read the file or the list is invalid."
                                                    : "无法读取文件或清单格式无效");
            bool found = false;
            for (auto* label : dialog->findChildren<QLabel*>()) {
                found |= label->text() == expected;
                QVERIFY(!label->text().contains("private") && !label->text().contains("sensitive"));
            }
            QVERIFY(found);
            if (valid)
                verifyCounts(dialog, counts);
            auto* accept = dialog->findChild<QToolButton*>("confirmAction");
            QCOMPARE(bool(accept && accept->isEnabled() && accept->isVisible()), valid);
            if (!phase.isEmpty())
                QVERIFY(capture(dialog, phase));
            if (confirm) {
                QTest::mouseClick(accept, Qt::LeftButton);
                QTRY_VERIFY_WITH_TIMEOUT(modal() && modal()->objectName() == "demoListResult",
                                         2500);
                dialog = modal();
                auto* heading = dialog->findChild<QLabel*>("detailName");
                QVERIFY(heading);
                QCOMPARE(heading->text(), english ? "Demo list imported" : "演示清单已导入");
                verifyCounts(dialog, counts);
                if (!phase.isEmpty())
                    QVERIFY(capture(dialog, phase + "-result"));
            }
            QTest::keyClick(dialog, Qt::Key_Escape);
            QTRY_VERIFY(!modal());
            QCOMPARE(probe.unexpected, 0);
        };
        const QString add = english ? "Add node" : "添加节点";
        const QString fromFile = english ? "Import from file" : "从文件导入";
        QTRY_VERIFY(binding.synchronized() && button(add) && ui::usesEnglish() == english);
        cancel = true;
        QVERIFY(clickRow(fromFile));
        QCOMPARE(picks, 1);
        QVERIFY(!modal());
        cancel = false;
        QVERIFY(write(
            R"([{"name":"one","protocol":"HTTP","group":"foreign"},{"name":"two","protocol":"SOCKS5"}])"));
        QVERIFY(capture(window, "empty"));
        QVERIFY(clickRow(fromFile));
        checkPreview("preview", true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(picks, 2);
        button(add)->click();
        QTRY_VERIFY(button(fromFile));
        QVERIFY(capture(window, "add"));
        button(fromFile)->click();
        checkPreview({}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(picks, 3);
        // 弹窗关闭与主窗快捷键重新激活异步，明确触发添加页自己的返回动作。
        auto* back = button(english ? "Back" : "返回");
        QVERIFY(back && back->isEnabled());
        back->click();
        QTRY_VERIFY(button(add));
        QTRY_VERIFY(button(english ? "Data" : "数据"));
        button(english ? "Data" : "数据")->click();
        const QString import = english ? "Import nodes…" : "导入节点…";
        QTRY_VERIFY(window->findChild<QTreeView*>("dataActions"));
        QVERIFY(capture(window, "data"));
        QVERIFY(clickRow(import));
        checkPreview({}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(picks, 4);
        QVERIFY(write(R"([{"name":"one","protocol":"HTTP","host":"sensitive"}])"));
        QVERIFY(clickRow(import));
        checkPreview("error", false);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(picks, 5);
        QCOMPARE(probe.commits, 0);
        QCOMPARE(probe.releases, 3);
        QVERIFY(write(
            R"([{"name":"one","protocol":"HTTP","group":"a"},{"name":"one","protocol":"VLESS","group":"b"}])"));
        QVERIFY(clickRow(import));
        checkPreview("skip", true, {1, 0, 1, 0}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 1);
        auto policy = [&](int row) {
            auto* tree = window->findChild<QTreeView*>("dataActions");
            return tree
                       ? tree->model()->index(row, 0).data(Qt::AccessibleDescriptionRole).toString()
                       : QString{};
        };
        const QString off = english ? "Off" : "关闭";
        const QString on = english ? "On" : "开启";
        QCOMPARE(policy(3), off);
        QCOMPARE(policy(4), off);
        QVERIFY(clickRow(english ? "Overwrite protocol" : "覆盖协议"));
        QTRY_COMPARE(policy(3), on);
        QCOMPARE(policy(4), off);
        QVERIFY(capture(window, "overwrite-policy"));
        QVERIFY(clickRow(import));
        checkPreview("overwrite", true, {0, 2, 0, 0}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 2);
        QVERIFY(clickRow(english ? "Rename automatically" : "自动重命名"));
        QTRY_COMPARE(policy(4), on);
        QCOMPARE(policy(3), off);
        QVERIFY(capture(window, "rename-policy"));
        QVERIFY(clickRow(import));
        checkPreview("rename", true, {2, 0, 0, 2}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 3);
        QVERIFY(clickRow(english ? "Rename automatically" : "自动重命名"));
        QTRY_COMPARE(policy(4), off);
        QVERIFY(clickRow(import));
        checkPreview({}, true, {0, 0, 2, 0}, false);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 3);
        QCOMPARE(probe.releases, 4);
        receiving = true;
        const auto filePicks = picks;
        const QString sample = english ? "Receive sample list" : "模拟接收清单";
        if (verifyEndpoints)
            QVERIFY(noTestListeners());
        QVERIFY(capture(window, "data"));
        QVERIFY(clickRow(sample));
        checkPreview("cancel", true, {2, 0, 0, 0}, false);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 3);
        QCOMPARE(probe.releases, 5);
        QVERIFY(clickRow(sample));
        checkPreview("import", true, {2, 0, 0, 0}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 4);
        QVERIFY(clickRow(sample));
        checkPreview("duplicate", true, {0, 0, 2, 0}, false);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(clickRow(english ? "Rename automatically" : "自动重命名"));
        QTRY_COMPARE(policy(4), on);
        QVERIFY(clickRow(sample));
        checkPreview("rename", true, {2, 0, 0, 2}, true);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(probe.commits, 5);
        QCOMPARE(probe.releases, 6);
        QCOMPARE(picks, filePicks);
        QCOMPARE(probe.unexpected, 0);
        if (verifyEndpoints)
            QVERIFY(noTestListeners());
        button(english ? "Home" : "首页")->click();
        QTRY_VERIFY(button(add));
        QVERIFY(!window->findChild<QTreeView*>("nodeList"));

        QVERIFY(!window->close());
        QTRY_VERIFY(released);
    }

    void scopedFileDelivery_data() {
        QTest::addColumn<bool>("english");
        QTest::addColumn<bool>("profile");
        QTest::newRow("en-list") << true << false;
        QTest::newRow("zh-list") << false << false;
        QTest::newRow("en-profile") << true << true;
        QTest::newRow("zh-profile") << false << true;
    }

    void scopedFileDelivery() {
        QFETCH(bool, english);
        QFETCH(bool, profile);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        ui::setEnglish(english);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path selected = directory.filePath("private.source").toStdWString();
        const std::string input = profile ? "profile-fixture" : "node-list-fixture";
        QVERIFY(std::ofstream(selected, std::ios::binary).write(input.data(), input.size()));
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        bootstrap::ImportFileGrants grants(files);
        int choices = 0;
        auto kind = profile ? ImportFileKind::RoutingProfile : ImportFileKind::NodeList;
        auto pick = bootstrap::bindImportPicker(grants, [&](ImportFileKind request) {
            if (request != kind)
                return std::filesystem::path{};
            return ++choices == 1 ? std::filesystem::path{} : selected;
        });
        const contract::SdkInstanceId instance{41};
        std::optional<contract::PreviewImport> received;
        int requests = 0;
        ImportFileSelection selection(pick,
                                      [&](contract::FileToken token) { grants.revoke(token); });
        int attempts = 0;
        auto choose = [&] {
            const contract::QueryId query{static_cast<std::uint64_t>(++attempts)};
            (void)selection.choose(
                instance, kind, query, [] { return true; },
                [&](contract::PreviewImport request) {
                    ++requests;
                    received = std::move(request);
                    return true;
                });
        };
        DesktopPages pages({}, [] {});
        if (profile)
            pages.present(ConfigPage::build({{}, choose, {}}));
        else
            pages.present(HomePage::emptyCatalog({{}, {}, {}, choose}));
        auto* window = pages.window();
        window->resize(996, 662);
        window->show();
        QCoreApplication::processEvents();
        QTreeView* list = nullptr;
        for (auto* view : window->findChildren<QTreeView*>())
            if (view->isVisible())
                list = view;
        QVERIFY(list);
        const auto index = list->model()->index(profile ? 1 : 3, 0);
        QVERIFY(index.isValid() && (index.flags() & Qt::ItemIsEnabled));
        const auto point = list->visualRect(index).center();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QVERIFY(!received && choices == 1 && requests == 0);
        list->setCurrentIndex(index);
        QTest::keyClick(list, Qt::Key_Return);
        QVERIFY(received && received->validPayload() && received->sdkInstanceId == instance &&
                choices == 2 && requests == 1);
        auto* source = &*received->source;
        QVERIFY(profile ? std::holds_alternative<contract::RoutingProfileFile>(*source)
                        : std::holds_alternative<contract::NodeListFile>(*source));
        auto token = profile ? std::get<contract::RoutingProfileFile>(*source).fileToken
                             : std::get<contract::NodeListFile>(*source).fileToken;
        using namespace sdk::application;
        const AuthorizedFileRead request{{token.value},
                                         instance.value,
                                         profile ? ImportFilePurpose::RoutingProfile
                                                 : ImportFilePurpose::NodeList};
        const auto result = readImportFile(*files, request, {});
        QVERIFY(std::holds_alternative<std::string>(result) &&
                std::get<std::string>(result) == input);
        QCOMPARE(std::get<ReadFailure>(readImportFile(*files, request, {})),
                 ReadFailure::Unauthorized);
        // 截图只验页面保持与路径隔离，实际核销和读取由上面的断言验证。
        QVERIFY(list->isVisible());
        QVERIFY(!list->accessibleDescription().contains("private.source"));
        const QString folder = QApplication::platformName() == "windows" ? "native-file-grant/"
                                                                         : "offscreen-file-grant/";
        QVERIFY(tests::recordScreenshot(
            folder + QTest::currentDataTag() + ".png",
            window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
    }
};
QTEST_MAIN(FileSelectionTests)
#include "desktop-file-selection.e2e-tests.moc"
