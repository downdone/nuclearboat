// D25.1 · E2E-22 · 仅替换文件选择器，贯通公开命令、真实写入、回读与关窗等待。
// 测试目录与凭据均为合成数据。用独立 JSON 解析器检查公开清单字段。
#include "../support/desktop-screenshot.hpp"
#include "desktop-binding.hpp"
#include "desktop-requests.hpp"
#include "desktop-text.hpp"
#include "export-file-picker.hpp"
#include "import-file-picker.hpp"
#include "offline-catalog.hpp"
#include "ports/preference-store.hpp"
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>
#include <atomic>
#include <memory>
#include <thread>
using namespace nuclearboat;
using namespace ui::presentation;
using namespace sdk::application;
using namespace bootstrap;
namespace {
struct Source final : LocalCatalogStore {
    std::atomic_int& writes;
    explicit Source(std::atomic_int& count) : writes(count) {}
    std::optional<LocalCatalog> readCatalog() override {
        return LocalCatalog{{3, 3},
                            {{2, "server.invalid", 8080, "Pacific", false, {'x', 'y', 'z'}},
                             {3,
                              "private.invalid",
                              1080,
                              "Atlantic",
                              false,
                              {},
                              {},
                              LocalPasswordProtocol::Socks5}},
                            2};
    }
    CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
        ++writes;
        return CommitState::NotCommitted;
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }
};
struct Preferences final : PreferenceStore {
    PreferenceSnapshot initial{1};
    std::optional<PreferenceSnapshot> readPreferences() override { return initial; }
    std::optional<PreferenceSnapshot> savePreferences(std::uint64_t,
                                                      const PreferenceSnapshot&) override {
        return {};
    }
};
QDialog* activeDialog() {
    return qobject_cast<QDialog*>(QApplication::activeModalWidget());
}
bool clickRow(QWidget* window, const QString& text) {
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
}
} // namespace
class NodeExportTests final : public QObject {
    Q_OBJECT
private slots:
    void exportAndReadBack_data() {
        QTest::addColumn<bool>("english");
        QTest::addColumn<bool>("closing");
        QTest::newRow("zh") << false << false;
        QTest::newRow("en") << true << false;
        QTest::newRow("closing") << true << true;
    }
    void exportAndReadBack() {
        QFETCH(bool, english);
        QFETCH(bool, closing);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile file(temp.filePath("export.json"));
        QVERIFY(file.open(QFile::WriteOnly));
        QCOMPARE(file.write("existing"), 8);
        file.close();
        const std::filesystem::path path = file.fileName().toStdWString();
        auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        ImportFileGrants grants(files);
        auto selection = std::make_shared<ImportFileSelection>(
            bindImportPicker(grants,
                             [&](ImportFileKind kind) {
                                 return kind == ImportFileKind::NodeList ? path
                                                                         : std::filesystem::path{};
                             }),
            [grants](contract::FileToken token) { grants.revoke(token); });
        // 用替换完成后的阻塞点复现关闭，防止关窗早于写入者归还工作线程。
        std::atomic_bool reached{}, resume{};
        std::atomic_int writes{};
        sdk::adapters::ExportFileOptions options;
        if (closing)
            options.observe = [&](auto stage) {
                if (stage != sdk::adapters::ExportFileStage::Replaced)
                    return;
                reached = true;
                for (int i = 0; i < 500 && !resume; ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
            };
        auto targets = std::make_shared<sdk::adapters::SelectedExportFiles>(std::move(options));
        int picks = 0;
        auto exports = bindExportPicker(
            targets, [&] { return ++picks == 1 && !closing ? std::filesystem::path{} : path; });
        auto prefs = std::make_unique<Preferences>();
        prefs->initial.values.language = english ? Language::English : Language::SimplifiedChinese;
        foundation::DiagnosticBuffer diagnostics(8);
        DesktopRequests service(
            [] { return true; },
            std::make_unique<OfflineCatalog>(std::make_unique<Source>(writes), files, targets), {},
            {}, {}, std::move(prefs));
        bool released = false;
        DesktopBinding binding(
            {service, service, service}, diagnostics,
            [&](DesktopLifecycle::Task ready) { service.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; }, selection, exports);
        const auto unblock = qScopeGuard([&] { resume = true; });
        auto* window = binding.window();
        window->resize(996, 662);
        binding.show();
        auto capture = [&](QWidget* value, QString phase) {
            QCoreApplication::processEvents();
            const QString folder = QApplication::platformName() == "windows"
                                       ? "native-node-export/"
                                       : "offscreen-node-export/";
            return tests::recordScreenshot(
                folder + (english ? "en-" : "zh-") + phase + ".png",
                value->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        auto data = [&]() -> QToolButton* {
            for (auto* item : window->findChildren<QToolButton*>())
                if (item->isVisible() && item->accessibleName() == (english ? "Data" : "数据"))
                    return item;
            return nullptr;
        };
        QTRY_VERIFY(binding.synchronized() && data() && ui::usesEnglish() == english);
        data()->click();
        const QString label = english ? "Export nodes" : "导出节点";
        auto shown = [](QString name) {
            return activeDialog() && activeDialog()->objectName() == name;
        };
        auto confirm = [] {
            auto* action = activeDialog()->findChild<QToolButton*>("confirmAction");
            if (!action || !action->isEnabled() || !action->isVisible())
                return false;
            QTest::mouseClick(action, Qt::LeftButton);
            return true;
        };
        if (!closing) {
            QVERIFY(capture(window, "data"));
            QVERIFY(clickRow(window, label));
            QTRY_VERIFY(shown("exportNodeList"));
            auto values = activeDialog()->findChildren<QLabel*>("detailValue");
            QCOMPARE(values.size(), 2);
            QCOMPARE(values[0]->text(), "2");
            QCOMPARE(values[1]->text(), english ? "Name, protocol and group" : "名称、协议和分组");
            QVERIFY(capture(activeDialog(), "confirm"));
            QTest::keyClick(activeDialog(), Qt::Key_Escape);
            QTRY_VERIFY(!activeDialog());
            QCOMPARE(picks, 0);
            QVERIFY(clickRow(window, label));
            QTRY_VERIFY(shown("exportNodeList"));
            QVERIFY(confirm());
            QTRY_COMPARE(picks, 1);
            QTRY_VERIFY(!activeDialog());
            QVERIFY(file.open(QFile::ReadOnly));
            QCOMPARE(file.readAll(), "existing");
            file.close();
        }
        QVERIFY(clickRow(window, label));
        QTRY_VERIFY(shown("exportNodeList"));
        QVERIFY(confirm());
        if (closing) {
            QTRY_VERIFY_WITH_TIMEOUT(reached.load(), 2500);
            QVERIFY(!window->close());
            QTest::qWait(60);
            QVERIFY(!released);
            resume = true;
            QTRY_VERIFY(released);
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(shown("exportNodeListResult"), 3000);
            auto values = activeDialog()->findChildren<QLabel*>("detailValue");
            QCOMPARE(values.size(), 2);
            QCOMPARE(values[0]->text(), "2");
            QCOMPARE(values[1]->text().toLongLong(), file.size());
            QVERIFY(capture(activeDialog(), "receipt"));
            QTest::keyClick(activeDialog(), Qt::Key_Escape);
            QTRY_VERIFY(!activeDialog());
        }
        QVERIFY(file.open(QFile::ReadOnly));
        auto json = QJsonDocument::fromJson(file.readAll());
        file.close();
        QJsonArray expected{
            QJsonObject{{"name", "Pacific"}, {"protocol", "HTTP"}, {"group", "Local"}},
            QJsonObject{{"name", "Atlantic"}, {"protocol", "SOCKS5"}, {"group", "Local"}}};
        QCOMPARE(json.array(), expected);
        if (!closing) {
            const QString read = english ? "Import nodes…" : "导入节点…";
            for (int pass = 0; pass < 2; ++pass) {
                QVERIFY(clickRow(window, read));
                QTRY_VERIFY_WITH_TIMEOUT(shown("demoListPreview"), 3000);
                auto values = activeDialog()->findChildren<QLabel*>("detailValue");
                QCOMPARE(values.size(), 4);
                QCOMPARE(values[0]->text().toInt(), pass ? 0 : 2);
                QCOMPARE(values[2]->text().toInt(), pass ? 2 : 0);
                QVERIFY(capture(activeDialog(), pass ? "duplicate" : "readback"));
                if (!pass) {
                    QVERIFY(confirm());
                    QTRY_VERIFY_WITH_TIMEOUT(shown("demoListResult"), 3000);
                }
                QTest::keyClick(activeDialog(), Qt::Key_Escape);
                QTRY_VERIFY(!activeDialog());
            }
            window->close();
            QTRY_VERIFY(released);
        }
        QCOMPARE(writes.load(), 0);
    }
};
QTEST_MAIN(NodeExportTests)
#include "desktop-node-export.e2e-tests.moc"
