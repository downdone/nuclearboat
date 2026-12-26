// D10.2 · 快速订阅和添加表单经真实 UI、SDK 与临时库，仅替换 HTTPS 的字节来源。
// 验证 nuclearboat_desktop_subscriptions_tests。禁止读取系统设置、访问外部地址和打开用户库。
#include "../support/desktop-screenshot.hpp"
#include "desktop-binding.hpp"
#include "desktop-requests.hpp"
#include "desktop-text.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>
#include <atomic>
#include <filesystem>
#include <memory>

using namespace nuclearboat;
using namespace bootstrap;
using namespace sdk::application;
using namespace sdk::adapters;

namespace {
class Feed final : public RemoteSourceReader {
public:
    std::atomic<int> calls{};
    std::atomic<bool> invalidRequest{};
    std::string expectedAgent;
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        ++calls;
        if (stop.stop_requested())
            return RemoteReadFailure::Cancelled;
        if (source.url == "https://feed.invalid/bad")
            return std::string{"proxies: []\nrules:\n  - MATCH,DIRECT"};
        if (source.url != "https://feed.invalid/list?key=private-test" ||
            source.userAgent != expectedAgent) {
            invalidRequest = true;
            return RemoteReadFailure::InvalidInput;
        }
        return std::string{
            "proxies:\n"
            "  - name: Studio\n    type: http\n    server: studio.invalid\n    port: 8443\n"
            "  - {name: Edge One, type: socks5, server: one.invalid, port: 1080}\n"
            "  - {name: Edge Two, type: http, server: two.invalid, port: 8080}\n"};
    }
};
QWidget* modal(const QString& id) {
    auto* widget = QApplication::activeModalWidget();
    return widget && widget->objectName() == id ? widget : nullptr;
}
template <class T> T* field(QWidget* parent, const QString& name) {
    if (parent)
        for (auto* widget : parent->findChildren<T*>(name))
            if (widget->isVisible())
                return widget;
    return nullptr;
}
bool visible(const QWidget* widget) {
    return widget && widget->isVisible() && !widget->rect().isEmpty() &&
           widget->visibleRegion() == QRegion(widget->rect());
}
bool capture(QWidget* widget, bool english, const QString& phase,
             QString folder = "subscription-preview") {
    const QString prefix = QApplication::platformName() == "windows" ? "native-" : "offscreen-";
    return tests::recordScreenshot(prefix + folder + "/" + (english ? "en-" : "zh-") + phase +
                                       ".png",
                                   widget->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
bool firstRow(QWidget* window, bool english) {
    for (auto* tree : window->findChildren<QTreeView*>()) {
        if (!tree->isVisible() || tree->accessibleName() != (english ? "Import nodes" : "节点导入"))
            continue;
        const auto row = tree->model()->index(0, 0);
        if (!(row.flags() & Qt::ItemIsEnabled) ||
            row.data().toString() != (english ? "Add subscription" : "添加订阅"))
            return false;
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          tree->visualRect(row).center());
        return true;
    }
    return false;
}
bool setLanguage(const std::filesystem::path& db, bool english) {
    SqlitePreferenceStore settings(db);
    auto prefs = settings.readPreferences();
    if (!prefs)
        return false;
    prefs->values.language = english ? Language::English : Language::SimplifiedChinese;
    ++prefs->preferenceRevision;
    return settings.savePreferences(prefs->preferenceRevision - 1, *prefs).has_value();
}
} // namespace

class Subscriptions final : public QObject {
    Q_OBJECT
private slots:
    void saveAndReopen_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("zh") << false;
        QTest::newRow("en") << true;
    }
    void saveAndReopen() { runSubscriptionFlow(false); }
    void rename_data() { saveAndReopen_data(); }
    void rename() { runSubscriptionFlow(true); }

private:
    void runSubscriptionFlow(bool rename) {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const auto path = folder.filePath("catalog.sqlite");
        const std::filesystem::path db = path.toStdWString();
        SqliteCatalogStore store(db);
        const auto before = store.readCatalog();
        QVERIFY(before && setLanguage(db, english));
        std::optional<LocalCatalog> persisted;
        for (bool restart : {false, true}) {
            auto feed = std::make_shared<Feed>();
            foundation::DiagnosticBuffer diagnostics(8);
            DesktopRequests service(
                [] { return true; },
                std::make_unique<OfflineCatalog>(std::make_unique<SqliteCatalogStore>(db), nullptr,
                                                 nullptr, feed),
                {}, {}, {}, std::make_unique<SqlitePreferenceStore>(db));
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
            auto add = [&] { return field<QToolButton>(window, "titleAdd"); };
            auto tree = [&] { return field<QTreeView>(window, "nodeList"); };
            auto matches = [&](int count) {
                return tree() && tree()->model()->rowCount() == count &&
                       !QApplication::activeModalWidget();
            };
            auto shot = [&](QWidget* screen, const QString& phase) {
                return rename || capture(screen, english, phase, "subscription-save");
            };
            QTRY_VERIFY(binding.synchronized() && ui::usesEnglish() == english && add() &&
                        add()->isEnabled());
            if (!restart) {
                for (bool first : {true, false}) {
                    const auto previous = store.readCatalog();
                    if (first) {
                        QVERIFY(firstRow(window, english));
                        QTRY_VERIFY(modal("quickSubscription"));
                    } else {
                        add()->click();
                    }
                    auto* form = first ? modal("quickSubscription") : window;
                    QTRY_VERIFY(field<QLineEdit>(form, "subscriptionAddress"));
                    auto* url = field<QLineEdit>(form, "subscriptionAddress");
                    auto* name = field<QLineEdit>(form, "subscriptionRemark");
                    auto* preview =
                        field<QToolButton>(form, first ? "confirmAction" : "previewSubscription");
                    QVERIFY(name && preview);
                    name->setText(first ? "Pacific" : "Studio Lab");
                    if (!first) {
                        auto* filter = field<QLineEdit>(form, "subscriptionFilter");
                        auto* limit = field<QLineEdit>(form, "subscriptionLimit");
                        QVERIFY(filter && limit);
                        filter->setText("Edge");
                        limit->setText("1");
                    }
                    url->setText("https://feed.invalid/list?key=private-test");
                    QTRY_VERIFY(preview->isEnabled());
                    preview->click();
                    QTRY_VERIFY(modal("subscriptionPreview"));
                    auto* dialog = modal("subscriptionPreview");
                    auto* save = field<QToolButton>(dialog, "confirmAction");
                    QVERIFY(save && save->isEnabled());
                    QCOMPARE(save->accessibleName(), english ? "Save" : "保存");
                    auto* scroll = dialog->findChild<QScrollArea*>();
                    QVERIFY(scroll);
                    QTRY_VERIFY(!scroll->verticalScrollBar()->isVisible() &&
                                !scroll->horizontalScrollBar()->isVisible());
                    QVERIFY(shot(dialog, first ? "first-confirm" : "append-confirm"));
                    QVERIFY(store.readCatalog() == previous);
                    QTest::mouseClick(save, Qt::LeftButton);
                    QTRY_VERIFY_WITH_TIMEOUT(matches(first ? 1 : 2), 4500);
                    QTRY_VERIFY(add() && add()->isEnabled());
                    persisted = store.readCatalog();
                    QVERIFY(persisted && persisted->subscriptions.size() == (first ? 1u : 2u));
                    QCOMPARE(persisted->nodes.size(), first ? 3u : 4u);
                    QCOMPARE(persisted->selected, persisted->nodes.front().id);
                    QCOMPARE(persisted->versions.runtimeRevision,
                             before->versions.runtimeRevision + 1);
                    QCOMPARE(persisted->versions.catalogRevision,
                             previous->versions.catalogRevision + 1);
                    for (const auto& group : persisted->subscriptions)
                        QVERIFY(!group.protectedSource.empty() && group.updatedAtUtc);
                    QVERIFY(shot(window, first ? "first-saved" : "appended"));
                }
            }
            QTRY_VERIFY(matches(2));
            if (rename && !restart) {
                for (bool cancel : {true, false}) {
                    auto* list = tree();
                    const auto info = list->model()->index(0, 2);
                    QVERIFY(list->visualRect(info).isValid());
                    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                                      list->visualRect(info).center());
                    QTRY_VERIFY(modal("renameSubscription"));
                    auto* dialog = modal("renameSubscription");
                    auto* name = field<QLineEdit>(dialog, "subscriptionName");
                    auto* save = field<QToolButton>(dialog, "confirmAction");
                    auto* discard = field<QToolButton>(dialog, "cancelAction");
                    QVERIFY(name && save && discard && !save->isEnabled());
                    QCOMPARE(name->text(), "Pacific");
                    auto* scroll = dialog->findChild<QScrollArea*>();
                    QVERIFY(scroll);
                    auto fits = [&] {
                        return visible(name) && !scroll->horizontalScrollBar()->maximum() &&
                               !scroll->verticalScrollBar()->maximum();
                    };
                    QTRY_VERIFY(fits());
                    if (cancel) {
                        QVERIFY(capture(dialog, english, "opened", "subscription-rename"));
                        name->setText("Discard");
                        discard->click();
                        QTRY_VERIFY(matches(2));
                        QVERIFY(store.readCatalog() == persisted);
                        continue;
                    }
                    name->setText("   ");
                    QVERIFY(!save->isEnabled());
                    name->setText("Studio Lab");
                    QTRY_VERIFY(fits() && visible(field<QLabel>(dialog, "fieldError")));
                    QCOMPARE(field<QLabel>(dialog, "fieldError")->text(),
                             english ? "Subscription name already exists." : "订阅名称已存在");
                    QVERIFY(!save->isEnabled());
                    QVERIFY(capture(dialog, english, "duplicate", "subscription-rename"));
                    name->setText("  Research  ");
                    QTRY_VERIFY(save->isEnabled());
                    QTRY_VERIFY(fits() && !field<QLabel>(dialog, "fieldError"));
                    QVERIFY(capture(dialog, english, "ready", "subscription-rename"));
                    save->click();
                    QTRY_VERIFY(matches(2) &&
                                tree()->model()->index(0, 0).data().toString() == "Research");
                    persisted->subscriptions.front().name = "Research";
                    ++persisted->versions.catalogRevision;
                }
            }
            if (rename)
                QVERIFY(capture(window, english, restart ? "reopened" : "saved",
                                "subscription-rename"));
            QVERIFY(persisted && store.readCatalog() == persisted);
            QCOMPARE(feed->calls.load(), restart ? 0 : 2);
            QVERIFY(!feed->invalidRequest);
            auto* model = tree()->model();
            int checked = 0;
            for (int i = 0; i < 2; ++i) {
                const auto group = model->index(i, 0);
                QCOMPARE(group.data().toString(),
                         i ? "Studio Lab" : (rename ? "Research" : "Pacific"));
                QCOMPARE(group.data(Qt::UserRole).toULongLong(), persisted->subscriptions[i].id);
                QCOMPARE(group.data(Qt::UserRole + 1).toString().size(), 19);
                QCOMPARE(model->rowCount(group), i ? 1 : 3);
                for (int n = 0; n < model->rowCount(group); ++n) {
                    const auto item = model->index(n, 0, group);
                    QVERIFY(!item.data(Qt::UserRole + 1).toString().isEmpty());
                    if (item.data(Qt::CheckStateRole).toInt() == Qt::Checked) {
                        ++checked;
                        QCOMPARE(item.data(Qt::UserRole).toULongLong(), *persisted->selected);
                    }
                }
            }
            QCOMPARE(checked, 1);
            if (restart)
                QVERIFY(shot(window, "reopened"));
            window->close();
            QTRY_VERIFY(released);
        }
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(!bytes.contains("private-test") && !bytes.contains("feed.invalid") &&
                !bytes.contains("https://"));
    }

private slots:
    void preview_data() {
        QTest::addColumn<bool>("english");
        QTest::addColumn<bool>("quick");
        QTest::newRow("zh-quick") << false << true;
        QTest::newRow("en-quick") << true << true;
        QTest::newRow("zh-add") << false << false;
        QTest::newRow("en-add") << true << false;
    }
    void preview() {
        QFETCH(bool, english);
        QFETCH(bool, quick);
        QApplication::setQuitOnLastWindowClosed(false);
        const auto language = qScopeGuard([] { ui::setEnglish(false); });
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const std::filesystem::path db = folder.filePath("catalog.sqlite").toStdWString();
        SqliteCatalogStore store(db);
        const auto before = store.readCatalog();
        QVERIFY(before && setLanguage(db, english));
        auto feed = std::make_shared<Feed>();
        feed->expectedAgent = quick ? "" : "DesktopTest";
        foundation::DiagnosticBuffer diagnostics(8);
        DesktopRequests service(
            [] { return true; },
            std::make_unique<OfflineCatalog>(std::make_unique<SqliteCatalogStore>(db), nullptr,
                                             nullptr, feed),
            {}, {}, {}, std::make_unique<SqlitePreferenceStore>(db));
        bool released = false;
        DesktopBinding binding(
            {service, service, service}, diagnostics,
            [&](DesktopLifecycle::Task ready) { service.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        auto* window = binding.window();
        window->resize(996, 662);
        binding.show();
        const QString mode = quick ? "quick-" : "add-";
        auto add = [&] { return field<QToolButton>(window, "titleAdd"); };
        QTRY_VERIFY(binding.synchronized() && ui::usesEnglish() == english && add() &&
                    add()->isEnabled());
        if (quick) {
            QVERIFY(firstRow(window, english));
            QTRY_VERIFY(modal("quickSubscription"));
        } else {
            add()->click();
        }
        auto* form = quick ? modal("quickSubscription") : window;
        QTRY_VERIFY(field<QLineEdit>(form, "subscriptionAddress"));
        auto* url = field<QLineEdit>(form, "subscriptionAddress");
        auto* name = field<QLineEdit>(form, "subscriptionRemark");
        auto* filter = field<QLineEdit>(form, "subscriptionFilter");
        auto* agent = field<QLineEdit>(form, "subscriptionUserAgent");
        auto* limit = field<QLineEdit>(form, "subscriptionLimit");
        auto* preview = field<QToolButton>(form, quick ? "confirmAction" : "previewSubscription");
        QVERIFY(url && name && preview && !preview->isEnabled());
        QCOMPARE(url->echoMode(), QLineEdit::Password);
        name->setText("Pacific");
        if (!quick) {
            QVERIFY(filter && agent && limit);
            filter->setText("Missing");
            agent->setText("DesktopTest");
            limit->setText("1");
        }
        url->setText(quick ? "https://feed.invalid/bad"
                           : "https://feed.invalid/list?key=private-test");
        QTRY_VERIFY(visible(url) && visible(name) && visible(preview) && preview->isEnabled());
        if (!quick)
            QTRY_VERIFY(visible(filter) && visible(agent) && visible(limit));
        QVERIFY(capture(form, english, mode + "input"));
        preview->click();
        QTRY_COMPARE(feed->calls.load(), 1);
        QTRY_VERIFY(visible(field<QLabel>(form, "fieldError")));
        QCOMPARE(field<QLabel>(form, "fieldError")->text(),
                 english ? "Unable to preview subscription." : "无法预览订阅");
        QCOMPARE(name->text(), "Pacific");
        QVERIFY(url->text().isEmpty() && !url->isUndoAvailable());
        QVERIFY(store.readCatalog() == before);
        QVERIFY(capture(form, english, mode + "error"));
        if (!quick) {
            QVERIFY(agent->text().isEmpty());
            QCOMPARE(filter->text(), "Missing");
            QCOMPARE(limit->text(), "1");
            filter->setText("Edge");
            agent->setText("DesktopTest");
        }
        url->setText("https://feed.invalid/list?key=private-test");
        QTRY_VERIFY(preview->isEnabled());
        preview->click();
        QTRY_VERIFY(modal("subscriptionPreview"));
        auto* summary = modal("subscriptionPreview");
        QTRY_VERIFY(visible(field<QToolButton>(summary, "cancelAction")));
        auto* scroll = summary->findChild<QScrollArea*>();
        QVERIFY(scroll);
        QTRY_COMPARE_WITH_TIMEOUT(scroll->verticalScrollBar()->maximum(), 0, 1500);
        QTRY_COMPARE_WITH_TIMEOUT(scroll->horizontalScrollBar()->maximum(), 0, 1500);
        // 切换正文先归零滚动范围，随后才真正隐藏上个窗体的滚动条。
        QTRY_VERIFY_WITH_TIMEOUT(!scroll->verticalScrollBar()->isVisible() &&
                                     !scroll->horizontalScrollBar()->isVisible(),
                                 1500);
        QStringList labels;
        for (auto* label : summary->findChildren<QLabel*>())
            if (label->isVisible()) {
                labels << label->text();
                QVERIFY(!label->text().contains("private-test") &&
                        !label->text().contains(".invalid"));
            }
        QVERIFY(labels.contains("Pacific") && labels.contains(quick ? "3" : "1"));
        QVERIFY(capture(summary, english, mode + "summary"));
        QCOMPARE(feed->calls.load(), 2);
        QVERIFY(!feed->invalidRequest && store.readCatalog() == before);
        field<QToolButton>(summary, "cancelAction")->click();
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QVERIFY(store.readCatalog() == before);
        window->close();
        QTRY_VERIFY(released);
        QVERIFY(SqliteCatalogStore(db).readCatalog() == before);
    }
};
QTEST_MAIN(Subscriptions)
#include "desktop-subscriptions.e2e-tests.moc"
