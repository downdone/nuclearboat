// CONF-01 · 通过真实窗口预览、取消及保存配置，重启后核验 SQLite 与双语目录投影。
// 仅临时库，无网络、无内核。验收 desktop_routing_profiles。
#include "../support/desktop-screenshot.hpp"
#include "desktop-binding.hpp"
#include "desktop-requests.hpp"
#include "desktop-text.hpp"
#include "import-file-picker.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>
using namespace nuclearboat;
using namespace bootstrap;
using namespace sdk::application;
using namespace sdk::adapters;

namespace {
QDialog* dialog() {
    return qobject_cast<QDialog*>(QApplication::activeModalWidget());
}
bool showing(const QString& id) {
    return dialog() && dialog()->objectName() == id;
}
bool confirm() {
    auto* button = dialog() ? dialog()->findChild<QToolButton*>("confirmAction") : nullptr;
    if (!button || !button->isVisible() || !button->isEnabled())
        return false;
    QTest::mouseClick(button, Qt::LeftButton);
    return true;
}
QString summary(QWidget* window, const QString& name) {
    for (auto* tree : window->findChildren<QTreeView*>("profileList")) {
        if (!tree->isVisible())
            continue;
        for (int i = 0; i < tree->model()->rowCount(); ++i) {
            const auto index = tree->model()->index(i, 0);
            if (index.data().toString() == name)
                return index.data(Qt::AccessibleTextRole).toString();
        }
    }
    return {};
}
QToolButton* button(QWidget* window, const QString& id) {
    for (auto* control : window->findChildren<QToolButton*>())
        if (control->isVisible() && control->isEnabled() &&
            (control->objectName() == id || control->accessibleName() == id))
            return control;
    return nullptr;
}
bool capture(QWidget* widget, bool english, QString phase, QString series = "routing-profiles") {
    QCoreApplication::processEvents();
    const QString folder =
        (QApplication::platformName() == "windows" ? "native-" : "offscreen-") + series + "/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   widget->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
// 只替换 HTTPS 来源。故意在取消后交付合法内容，检验 GUI 与目录均不会接纳。
class ControlledProfileSource final : public RemoteSourceReader {
public:
    std::atomic<int> calls{};
    std::atomic<bool> stopped{};
    std::atomic<bool> wrongSource{};
    static constexpr auto rules = "DOMAIN-SUFFIX,studio.example,DIRECT\nMATCH,PROXY\n";
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (source.url != "https://source.invalid/data?code=private-test" ||
            !source.userAgent.empty()) {
            wrongSource = true;
            return RemoteReadFailure::InvalidInput;
        }
        switch (++calls) {
        case 1:
            return RemoteReadFailure::Unauthorized;
        case 2:
            return std::string{"proxies:\n  - name: extra\nMATCH,DIRECT"};
        case 3: {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            stopped = stop.stop_requested();
            break;
        }
        default:
            break;
        }
        return std::string{rules};
    }
};
QMenu* profileMenu() {
    return qobject_cast<QMenu*>(QApplication::activePopupWidget());
}
bool chooseProfileAction(const QString& id) {
    auto* menu = profileMenu();
    if (!menu || menu->objectName() != "profileAddMenu")
        return false;
    for (auto* item : menu->actions()) {
        if (item->objectName() == id && item->isEnabled()) {
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                              menu->actionGeometry(item).center());
            return true;
        }
    }
    return false;
}
} // namespace
class ProfileTests final : public QObject {
    Q_OBJECT
private slots:
    void importFromUrl_data() { createAndReopen_data(); }
    void importFromUrl() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path db = directory.filePath("library.sqlite").toStdWString();
        SqliteCatalogStore reader(db);
        const auto initial = reader.readCatalog();
        QVERIFY(initial && initial->nodes.empty() && initial->profiles.empty());
        SqlitePreferenceStore settings(db);
        auto prefs = settings.readPreferences();
        QVERIFY(prefs);
        prefs->values.language = english ? Language::English : Language::SimplifiedChinese;
        ++prefs->preferenceRevision;
        QVERIFY(settings.savePreferences(prefs->preferenceRevision - 1, *prefs));

        auto source = std::make_shared<ControlledProfileSource>();
        foundation::DiagnosticBuffer diagnostics(8);
        DesktopRequests service(
            [] { return true; },
            std::make_unique<OfflineCatalog>(std::make_unique<SqliteCatalogStore>(db), nullptr,
                                             nullptr, source),
            {}, {}, {}, std::make_unique<SqlitePreferenceStore>(db));
        bool released = false;
        DesktopBinding binding(
            {service, service, service}, diagnostics,
            [&](DesktopLifecycle::Task ready) { service.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        auto* window = binding.window();
        window->resize(996, 662);
        binding.show();
        const QString profiles = english ? "Profiles" : "配置";
        QTRY_VERIFY(binding.synchronized() && ui::usesEnglish() == english &&
                    button(window, profiles));
        button(window, profiles)->click();
        const QString active = english ? "Active" : "已启用";
        QTRY_VERIFY(summary(window, "default.conf").contains(active));
        auto shoot = [&](const QString& phase) {
            return capture(dialog(), english, phase, "profile-url");
        };
        for (int attempt = 1; attempt <= 5; ++attempt) {
            QTRY_VERIFY(button(window, "titleAdd"));
            if (attempt == 1 || attempt == 5) {
                QTreeView* tree = nullptr;
                for (auto* candidate : window->findChildren<QTreeView*>("profileList"))
                    if (candidate->isVisible())
                        tree = candidate;
                QVERIFY(tree);
                const auto index = tree->model()->index(1, 0);
                QCOMPARE(index.data().toString(), english ? "Import…" : "导入…");
                QVERIFY(index.flags().testFlag(Qt::ItemIsEnabled));
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  tree->visualRect(index).center());
            } else {
                button(window, "titleAdd")->click();
                QTRY_VERIFY(profileMenu());
                if (attempt == 2)
                    QVERIFY(capture(profileMenu(), english, "menu", "profile-url"));
                QVERIFY(chooseProfileAction("importProfileUrl"));
            }
            QTRY_VERIFY(showing("profileUrlEditor"));
            auto* name = dialog()->findChild<QLineEdit*>("profileName");
            auto* url = dialog()->findChild<QLineEdit*>("profileUrl");
            auto* error = dialog()->findChild<QLabel*>("fieldError");
            QVERIFY(name && url && error);
            QCOMPARE(url->echoMode(), QLineEdit::Password);
            name->setText("Studio");
            if (attempt == 1) {
                url->setText("http://source.invalid/data");
                QVERIFY(confirm());
                QTRY_VERIFY(error->isVisible());
                QCOMPARE(error->text(),
                         english ? "Enter a valid HTTPS URL." : "请输入有效的 HTTPS 网址");
                QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
                QVERIFY(shoot("invalid"));
                QCOMPARE(source->calls.load(), 0);
            }
            url->setText("https://source.invalid/data?code=private-test");
            QVERIFY(!url->displayText().contains("private-test"));
            QTRY_COMPARE(url->visibleRegion(), QRegion(url->rect()));
            if (attempt == 2)
                QVERIFY(shoot("masked"));
            QVERIFY(confirm());
            QTRY_COMPARE(source->calls.load(), attempt);
            if (attempt <= 2) {
                QTRY_VERIFY(showing("profileUrlEditor") && error->isVisible());
                QCOMPARE(error->text(), english ? "Check the profile name and URL."
                                                : "无法导入配置，请检查名称和网址");
                QCOMPARE(name->text(), "Studio");
                QVERIFY(url->text().isEmpty() && !url->isUndoAvailable());
                QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
                if (attempt == 2)
                    QVERIFY(shoot("denied"));
            } else if (attempt == 3) {
                QVERIFY(showing("profileUrlEditor"));
                QVERIFY(url->text().isEmpty());
                QVERIFY(!confirm());
            } else {
                QTRY_VERIFY(showing("profilePreview"));
                auto* title = dialog()->findChild<QLabel*>("detailName");
                QVERIFY(title);
                QCOMPARE(title->text(), "Studio.conf");
                auto fields = dialog()->findChildren<QLabel*>("detailValue");
                QCOMPARE(fields.size(), 2);
                QCOMPARE(fields[0]->text(), "2");
                QVERIFY(reader.readCatalog() == initial);
                if (attempt == 5) {
                    QVERIFY(confirm());
                    QTRY_VERIFY(!dialog());
                    break;
                }
                QVERIFY(shoot("preview"));
            }
            QTest::keyClick(dialog(), Qt::Key_Escape);
            QTRY_VERIFY(!dialog());
            if (attempt == 3)
                QTRY_VERIFY_WITH_TIMEOUT(source->stopped.load(), 2500);
            QVERIFY(reader.readCatalog() == initial);
        }
        QTRY_VERIFY(!summary(window, "Studio.conf").isEmpty());
        QVERIFY(summary(window, "default.conf").contains(active));
        QVERIFY(!summary(window, "Studio.conf").contains(active));
        QVERIFY(!source->wrongSource);
        QCOMPARE(source->calls.load(), 5);
        QVERIFY(capture(window, english, "saved", "profile-url"));
        window->close();
        QTRY_VERIFY(released);
        const auto saved = SqliteCatalogStore(db).readCatalog();
        QVERIFY(saved && saved->nodes.empty() && !saved->selected && saved->profiles.size() == 1);
        QCOMPARE(saved->profiles[0].name, "Studio.conf");
        QCOMPARE(saved->profiles[0].rules, ControlledProfileSource::rules);
        QCOMPARE(saved->versions.runtimeRevision, initial->versions.runtimeRevision);
        QCOMPARE(saved->versions.catalogRevision, initial->versions.catalogRevision + 1);
    }
    void importFromFile_data() { createAndReopen_data(); }
    void importFromFile() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path db = directory.filePath("library.sqlite").toStdWString();
        SqliteCatalogStore reader(db);
        const auto initial = reader.readCatalog();
        QVERIFY(initial && initial->nodes.empty() && initial->profiles.empty());
        SqlitePreferenceStore settings(db);
        auto prefs = settings.readPreferences();
        QVERIFY(prefs);
        prefs->values.language = english ? Language::English : Language::SimplifiedChinese;
        ++prefs->preferenceRevision;
        QVERIFY(settings.savePreferences(prefs->preferenceRevision - 1, *prefs));
        const QString fileName = directory.filePath("Studio.conf");
        auto write = [&](QByteArray data) {
            QFile file(fileName);
            return file.open(QFile::WriteOnly | QFile::Truncate) &&
                   file.write(data) == data.size() && file.flush();
        };
        const QByteArray rules = "DOMAIN,printer.example,DIRECT\r\nMATCH,PROXY\r\n";
        auto files = std::make_shared<SelectedImportFiles>();
        ImportFileGrants grants(files);
        int picks = 0;
        auto selection = std::make_shared<ui::presentation::ImportFileSelection>(
            bindImportPicker(grants,
                             [&](ui::presentation::ImportFileKind kind) {
                                 if (kind != ui::presentation::ImportFileKind::RoutingProfile ||
                                     !picks++)
                                     return std::filesystem::path{};
                                 return std::filesystem::path(fileName.toStdWString());
                             }),
            [grants](contract::FileToken token) { grants.revoke(token); });
        foundation::DiagnosticBuffer diagnostics(8);
        DesktopRequests service(
            [] { return true; },
            std::make_unique<OfflineCatalog>(std::make_unique<SqliteCatalogStore>(db), files), {},
            {}, {}, std::make_unique<SqlitePreferenceStore>(db));
        bool released = false;
        DesktopBinding binding(
            {service, service, service}, diagnostics,
            [&](DesktopLifecycle::Task ready) { service.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; }, selection);
        auto* window = binding.window();
        window->resize(996, 662);
        binding.show();
        const QString profiles = english ? "Profiles" : "配置";
        QTRY_VERIFY(binding.synchronized() && ui::usesEnglish() == english &&
                    button(window, profiles));
        button(window, profiles)->click();
        const QString active = english ? "Active" : "已启用";
        QTRY_VERIFY(summary(window, "default.conf").contains(active));
        const auto menu = profileMenu;
        const auto select = chooseProfileAction;
        QTRY_VERIFY(button(window, "titleAdd"));
        button(window, "titleAdd")->click();
        QTRY_VERIFY(menu());
        QCOMPARE(menu()->objectName(), "profileAddMenu");
        QVERIFY(capture(menu(), english, "menu", "profile-file"));
        QVERIFY(select("newProfile"));
        QTRY_VERIFY(showing("profileEditor"));
        QTest::keyClick(dialog(), Qt::Key_Escape);
        QTRY_VERIFY(!dialog());
        QCOMPARE(picks, 0);
        for (int attempt = 0; attempt < 4; ++attempt) {
            if (attempt == 1)
                QVERIFY(write("proxies:\n  - name: hidden\nMATCH,PROXY"));
            if (attempt == 2)
                QVERIFY(write(rules));
            QTRY_VERIFY(button(window, "titleAdd"));
            button(window, "titleAdd")->click();
            QTRY_VERIFY(menu());
            QVERIFY(select("importProfileFile"));
            QTRY_COMPARE(picks, attempt + 1);
            if (!attempt) {
                QTRY_VERIFY(!menu() && !dialog());
                QVERIFY(reader.readCatalog() == initial);
                continue;
            }
            if (attempt == 1) {
                QTRY_VERIFY_WITH_TIMEOUT(showing("profileFileError"), 3000);
                auto* error = dialog()->findChild<QLabel*>("profileFileErrorMessage");
                QVERIFY(error);
                QCOMPARE(error->text(),
                         english ? "Cannot import the profile file." : "无法导入配置文件");
                QVERIFY(capture(dialog(), english, "error", "profile-file"));
            } else {
                QTRY_VERIFY_WITH_TIMEOUT(showing("profilePreview"), 3000);
                auto* title = dialog()->findChild<QLabel*>("detailName");
                QVERIFY(title);
                QCOMPARE(title->text(), "Studio.conf");
                const auto fields = dialog()->findChildren<QLabel*>("detailValue");
                QCOMPARE(fields.size(), 2);
                QCOMPARE(fields[0]->text(), "2");
                QCOMPARE(fields[1]->text().toInt(), rules.size());
                QVERIFY(reader.readCatalog() == initial);
                if (attempt == 3) {
                    // 预览后磁盘被换内容也不能替换用户确认的那份候选。
                    QVERIFY(write("MATCH,REJECT"));
                    QVERIFY(confirm());
                    QTRY_VERIFY(!dialog());
                    break;
                }
                QVERIFY(capture(dialog(), english, "preview", "profile-file"));
            }
            QTest::keyClick(dialog(), Qt::Key_Escape);
            QTRY_VERIFY(!dialog());
            QVERIFY(reader.readCatalog() == initial);
        }
        QTRY_VERIFY_WITH_TIMEOUT(!summary(window, "Studio.conf").isEmpty(), 3000);
        QVERIFY(summary(window, "default.conf").contains(active));
        QVERIFY(!summary(window, "Studio.conf").contains(active));
        QVERIFY(capture(window, english, "saved", "profile-file"));
        window->close();
        QTRY_VERIFY(released);
        const auto saved = SqliteCatalogStore(db).readCatalog();
        QVERIFY(saved && saved->nodes.empty() && !saved->selected && saved->profiles.size() == 1);
        QCOMPARE(saved->profiles[0].name, "Studio.conf");
        QCOMPARE(saved->profiles[0].rules, rules.toStdString());
        QCOMPARE(saved->versions.runtimeRevision, initial->versions.runtimeRevision);
        QCOMPARE(saved->versions.catalogRevision, initial->versions.catalogRevision + 1);
    }
    void createAndReopen_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("zh") << false;
        QTest::newRow("en") << true;
    }
    void createAndReopen() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path db = directory.filePath("test.sqlite").toStdWString();
        SqliteCatalogStore reader(db);
        QVERIFY(reader.readCatalog());
        LocalCatalog original{{2, 2}, {{2, "local.invalid", 8080, "Pacific"}}, 2};
        QCOMPARE(reader.saveCatalog({"fixture", {1, 1}, original.versions}, original),
                 CommitState::Committed);
        SqlitePreferenceStore settings(db);
        auto preference = settings.readPreferences();
        QVERIFY(preference);
        preference->values.language = english ? Language::English : Language::SimplifiedChinese;
        ++preference->preferenceRevision;
        QVERIFY(settings.savePreferences(preference->preferenceRevision - 1, *preference));
        const QString rules =
            "DOMAIN,printer.example,DIRECT\nDOMAIN-SUFFIX,ads.example,REJECT\nMATCH,PROXY";
        const QString profiles = english ? "Profiles" : "配置";
        const QString active = english ? "Active" : "已启用";
        const QString primary = english ? "Default" : "默认";
        const QString updated = english ? "Updated" : "更新于";
        for (int round = 0; round < 2; ++round) {
            foundation::DiagnosticBuffer diagnostics(8);
            DesktopRequests service(
                [] { return true; },
                std::make_unique<OfflineCatalog>(std::make_unique<SqliteCatalogStore>(db)), {}, {},
                {}, std::make_unique<SqlitePreferenceStore>(db));
            bool released = false;
            DesktopBinding binding(
                {service, service, service}, diagnostics,
                [&](DesktopLifecycle::Task ready) {
                    service.beginDesktopShutdown(std::move(ready));
                },
                [&] { released = true; });
            auto* window = binding.window();
            window->resize(996, 662);
            binding.show();
            QTRY_VERIFY(binding.synchronized() && ui::usesEnglish() == english &&
                        button(window, profiles));
            button(window, profiles)->click();
            QTRY_VERIFY(summary(window, "default.conf").contains(active));
            QVERIFY(summary(window, "default.conf").contains(primary));
            if (!round) {
                QVERIFY(summary(window, "work.conf").isEmpty());
                QVERIFY(capture(window, english, "initial"));
                for (int pass = 0; pass < 2; ++pass) {
                    QTRY_VERIFY(button(window, "titleAdd"));
                    button(window, "titleAdd")->click();
                    QTRY_VERIFY(profileMenu());
                    QVERIFY(chooseProfileAction("newProfile"));
                    QTRY_VERIFY(showing("profileEditor"));
                    auto* name = dialog()->findChild<QLineEdit*>("profileName");
                    auto* text = dialog()->findChild<QPlainTextEdit*>("profileRules");
                    auto* error = dialog()->findChild<QLabel*>("profileError");
                    QVERIFY(name && text && error);
                    QCOMPARE(text->toPlainText().trimmed(), "MATCH,PROXY");
                    name->setText("work");
                    if (!pass) {
                        text->setPlainText("MATCH,UNKNOWN");
                        QVERIFY(confirm());
                        QTRY_VERIFY_WITH_TIMEOUT(showing("profileEditor") && error->isVisible(),
                                                 2500);
                        // isVisible 只代表祖先未隐藏，滚动区裁掉的提示也会返回真。
                        QTRY_COMPARE_WITH_TIMEOUT(error->visibleRegion(), QRegion(error->rect()),
                                                  1500);
                        QCOMPARE(error->text(), english ? "Check the profile name and rules."
                                                        : "请检查配置名称和规则");
                        QVERIFY(capture(dialog(), english, "error"));
                        QVERIFY(reader.readCatalog() == original);
                        QCOMPARE(name->text(), "work");
                    }
                    text->setPlainText(rules);
                    if (!pass)
                        QVERIFY(capture(dialog(), english, "editor"));
                    QVERIFY(confirm());
                    QTRY_VERIFY_WITH_TIMEOUT(showing("profilePreview"), 3500);
                    auto values = dialog()->findChildren<QLabel*>("detailValue");
                    QCOMPARE(values.size(), 2);
                    QCOMPARE(values[0]->text(), "3");
                    QCOMPARE(values[1]->text().toInt(), rules.size());
                    QVERIFY(reader.readCatalog() == original);
                    if (!pass) {
                        QVERIFY(capture(dialog(), english, "preview"));
                        QTest::keyClick(dialog(), Qt::Key_Escape);
                        QTRY_VERIFY(!dialog());
                        QVERIFY(reader.readCatalog() == original);
                    } else {
                        QVERIFY(confirm());
                        QTRY_VERIFY(!dialog());
                    }
                }
            }
            QTRY_VERIFY_WITH_TIMEOUT(summary(window, "work.conf").contains(updated), 3500);
            const auto row = summary(window, "work.conf");
            QVERIFY(!row.contains(active) && !row.contains(primary));
            QVERIFY(row.contains(QString::number(rules.size())));
            QVERIFY(summary(window, "default.conf").contains(primary) &&
                    summary(window, "default.conf").contains(active));
            QVERIFY(capture(window, english, round ? "reopened" : "saved"));
            auto actual = reader.readCatalog();
            QVERIFY(actual);
            QCOMPARE(actual->profiles.size(), 1u);
            QVERIFY(actual->profiles[0].updatedAtUtc > 0);
            QCOMPARE(actual->profiles[0].rules, rules.toStdString());
            QCOMPARE(actual->profiles[0].name, "work.conf");
            QVERIFY(actual->nodes == original.nodes && actual->selected == original.selected);
            QCOMPARE(actual->versions.catalogRevision, 3u);
            QCOMPARE(actual->versions.runtimeRevision, 2u);
            window->close();
            QTRY_VERIFY(released);
        }
    }
};
QTEST_MAIN(ProfileTests)
#include "desktop-routing-profiles.e2e-tests.moc"
