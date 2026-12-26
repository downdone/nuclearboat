// D17.2–3、D18.3、D26.3 · 用真实窗口和临时 SQLite 验证偏好回读、失败与重启，不接触用户目录。
// 验证　nuclearboat_desktop_preferences_tests，原生与离屏截图分开保存。
#include "../support/desktop-screenshot.hpp"
#include "desktop-binding.hpp"
#include "desktop-requests.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <utility>
#include <variant>

using namespace nuclearboat;
namespace {
using Task = bootstrap::DesktopLifecycle::Task;
using sdk::application::PreferenceSnapshot;

// 仅在工作线程第一次提交前注入故障。读取和后续重试都走原始持久化实现。
class TestPreferenceStore final : public sdk::application::PreferenceStore {
public:
    TestPreferenceStore(const std::filesystem::path& path, bool rejectFirst)
        : store_(path), rejectFirst_(rejectFirst) {}
    std::optional<PreferenceSnapshot> readPreferences() override {
        return store_.readPreferences();
    }
    std::optional<PreferenceSnapshot>
    savePreferences(std::uint64_t version, const PreferenceSnapshot& candidate) override {
        if (std::exchange(rejectFirst_, false))
            return std::nullopt;
        return store_.savePreferences(version, candidate);
    }

private:
    sdk::adapters::SqlitePreferenceStore store_;
    bool rejectFirst_;
};

class PreferenceWindow final : private contract::DesktopCommands {
public:
    explicit PreferenceWindow(const std::filesystem::path& path, bool rejectFirst = false,
                              sdk::application::ProbeService probes = {})
        : service_([] { return true; },
                   std::make_unique<sdk::application::OfflineCatalog>(
                       std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
                   {}, {}, std::move(probes),
                   std::make_unique<TestPreferenceStore>(path, rejectFirst)),
          binding_(
              {*this, service_, service_}, log_,
              [this](Task ready) { service_.beginDesktopShutdown(std::move(ready)); },
              [this] { released_ = true; }) {
        binding_.window()->resize(996, 662);
        binding_.show();
    }

    QWidget* host() const { return binding_.window(); }
    bool ready() const { return binding_.synchronized() && binding_.window()->isVisible(); }
    bool requestClose() { return !binding_.window()->close(); }
    bool released() const { return released_; }
    bool onlyPreferenceCommands(int count) const {
        return !otherCommand_ && preferenceCommands_ == count;
    }
    QToolButton* button(const QString& text) const {
        for (auto* action : binding_.window()->findChildren<QToolButton*>())
            if (action->isVisible() && action->isEnabled() && action->accessibleName() == text)
                return action;
        return nullptr;
    }
    bool press(const QString& text) const {
        auto* action = button(text);
        if (!action)
            return false;
        action->click();
        return true;
    }

    // 回读时 M11 会重挂页面，旧树延迟销毁。每次操作只从当前可见树重新取得行。
    QTreeView* list(const char* name) const {
        for (auto* tree : binding_.window()->findChildren<QTreeView*>(name))
            if (tree->isVisible())
                return tree;
        return nullptr;
    }
    QModelIndex item(const char* name, int row) const {
        auto* tree = list(name);
        return tree ? tree->model()->index(row, 0) : QModelIndex{};
    }
    QString latency(int row) const {
        const auto group = item("nodeList", 0);
        return group.isValid() ? group.model()->index(row, 1, group).data().toString() : QString{};
    }
    bool choose(const char* name, int row, bool keyboard = false) const {
        auto* tree = list(name);
        auto index = item(name, row);
        if (!tree || !index.flags().testFlag(Qt::ItemIsEnabled))
            return false;
        tree->scrollTo(index);
        if (keyboard) {
            tree->setCurrentIndex(index);
            QTest::keyClick(tree, Qt::Key_Return);
        } else {
            // 分组首行的顶部含标题和间隔，点击实际行的中线。
            const auto box = tree->visualRect(index);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              QPoint(box.center().x(), box.bottom() - 18));
        }
        return true;
    }
    bool selected(const char* name, int row, bool english) const {
        const auto current = item(name, row);
        return current.isValid() && current.data(Qt::AccessibleDescriptionRole).toString() ==
                                        (english ? "Selected" : "已选中");
    }
    bool feedbackVisible() const {
        auto* feedback = binding_.window()->findChild<QLabel*>("catalogFeedback");
        return feedback && feedback->isVisible() && !feedback->text().isEmpty();
    }
    bool capture(const QString& group, const QString& frame) const {
        QCoreApplication::processEvents();
        const QString platform =
            QApplication::platformName() == "windows" ? "native-" : "offscreen-";
        return tests::recordScreenshot(
            platform + group + "/" + frame + ".png",
            binding_.window()->grab().toImage().convertToFormat(QImage::Format_ARGB32));
    }

private:
    // 只观察窗口发给 SDK 的命令类型，原样转发。自动删除偏好不能顺带提交清空日志。
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::UpdateDesktopPreferences>(command.payload))
            ++preferenceCommands_;
        else
            otherCommand_ = true;
        service_.submitCommand(std::move(command), std::move(receive));
    }

    int preferenceCommands_{};
    bool otherCommand_{};
    bool released_{};
    foundation::DiagnosticBuffer log_{4};
    sdk::application::DesktopRequests service_;
    bootstrap::DesktopBinding binding_;
};

constexpr auto settings = "settingsActions";
constexpr auto frequencyList = "updateFrequencyActions";
constexpr auto methodList = "probeMethodActions";
bool seedProbeNodes(const std::filesystem::path& path, int count) {
    using namespace sdk::application;
    const QStringList names{"Tokyo 01", "Frankfurt 02", "Singapore 03", "Seattle 04"};
    OfflineCatalog catalog(std::make_unique<sdk::adapters::SqliteCatalogStore>(path));
    auto current = catalog.load();
    for (int i = 0; i < count; ++i) {
        const auto* before = std::get_if<OfflineSnapshot>(&current);
        const auto preview = catalog.preview("127.0.0.1", 8181 + i, names.at(i).toStdString());
        const auto* entry = std::get_if<HttpPreview>(&preview);
        if (!before || !entry)
            return false;
        current = catalog.commit(entry->token, {before->catalogRevision, before->runtimeRevision});
    }
    return std::holds_alternative<OfflineSnapshot>(current);
}

using Frequencies = std::array<int, 3>;
QStringList frequencyLabels(bool english) {
    return english ? QStringList{"Manual", "Every 6 hours", "Daily", "Weekly"}
                   : QStringList{"手动", "每 6 小时", "每天", "每周"};
}
bool frequencyValuesMatch(const PreferenceWindow& window, const Frequencies& expected,
                          bool english) {
    const auto labels = frequencyLabels(english);
    for (int i = 0; i < 3; ++i)
        if (window.item(settings, i + 2).data(Qt::AccessibleDescriptionRole).toString() !=
            labels[expected[i]])
            return false;
    return true;
}

using Switches = std::array<bool, 3>;
bool switchValuesMatch(const PreferenceWindow& window, const Switches& expected, bool english) {
    const QString on = english ? "On" : "开启";
    const QString off = english ? "Off" : "关闭";
    for (int i = 0; i < 3; ++i) {
        const auto row = window.item(settings, i + 5);
        if (!row.flags().testFlag(Qt::ItemIsEnabled) ||
            row.data(Qt::AccessibleDescriptionRole).toString() != (expected[i] ? on : off))
            return false;
    }
    return true;
}
} // namespace

class DesktopPreferencesTests final : public QObject {
    Q_OBJECT
private slots:
    void lightModeAfterReadbackAndRestart() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("theme.sqlite").toStdWString());
        QVERIFY(seedProbeNodes(path, 4));
        for (int round = 0; round < 3; ++round) {
            const bool english = round == 0;
            PreferenceWindow window(path, english);
            QTRY_VERIFY(window.ready());
            auto canvas = [&] {
                const auto image = window.host()->grab().toImage();
                return image.pixelColor(image.width() - 12, image.height() - 12).name();
            };
            QVERIFY(window.press(english ? "Settings" : "设置"));
            auto confirmed = [&](bool light) {
                const auto row = window.item(settings, 8);
                return row.flags().testFlag(Qt::ItemIsEnabled) &&
                       row.data(Qt::AccessibleDescriptionRole).toString() ==
                           (english ? (light ? "On" : "Off") : (light ? "开启" : "关闭")) &&
                       canvas() == (light ? "#f3f5f8" : "#101113");
            };
            QTRY_VERIFY(confirmed(round == 1));
            if (english) {
                QVERIFY(window.capture("appearance", "en-dark"));
                QVERIFY(window.choose(settings, 8));
                QTRY_VERIFY(window.feedbackVisible() && confirmed(false));
                QVERIFY(window.choose(settings, 8, true));
                QTRY_VERIFY(confirmed(true));
                QCOMPARE(window.list(settings)->currentIndex().row(), 8);
                QVERIFY(window.capture("appearance", "en-light"));
                QVERIFY(window.press("Home"));
                QTRY_VERIFY(window.item("nodeList", 0).isValid());
                QVERIFY(window.capture("appearance", "en-home"));
                QVERIFY(window.press("Profiles"));
                QVERIFY(window.capture("appearance", "en-profiles"));
                QVERIFY(window.press("Data"));
                QVERIFY(window.capture("appearance", "en-data"));
                QVERIFY(window.press("Settings"));
                QVERIFY(window.choose(settings, 0));
                QVERIFY(window.choose("languageActions", 1));
                QTRY_VERIFY(window.selected("languageActions", 1, false));
                QVERIFY(window.press("返回"));
                QVERIFY(window.onlyPreferenceCommands(3));
            } else if (round == 1) {
                QVERIFY(window.capture("appearance", "zh-light"));
                QVERIFY(window.press("首页"));
                window.host()->resize(660, 480);
                QTRY_VERIFY(window.item("nodeList", 0).isValid());
                QVERIFY(window.capture("appearance", "zh-narrow"));
                window.host()->resize(996, 662);
                QVERIFY(window.press("设置"));
                QVERIFY(window.choose(settings, 8));
                QTRY_VERIFY(confirmed(false));
                QVERIFY(window.onlyPreferenceCommands(1));
            } else {
                QVERIFY(window.capture("appearance", "zh-dark"));
                QVERIFY(window.press("首页"));
                QVERIFY(window.capture("appearance", "zh-home"));
                QVERIFY(window.onlyPreferenceCommands(0));
            }
            QVERIFY(window.requestClose());
            QTRY_VERIFY(window.released());
        }
        const auto saved = sdk::adapters::SqlitePreferenceStore(path).readPreferences();
        QVERIFY(saved && !saved->values.lightMode && saved->preferenceRevision == 4);
    }

    void lightEditorAndPreview() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("editor.sqlite").toStdWString());
        QVERIFY(seedProbeNodes(path, 4));
        PreferenceWindow window(path);
        QTRY_VERIFY(window.ready());
        QVERIFY(window.press("Settings"));
        QVERIFY(window.choose(settings, 8));
        QTRY_COMPARE(window.item(settings, 8).data(Qt::AccessibleDescriptionRole).toString(),
                     QString("On"));
        QVERIFY(window.press("Home"));
        QVERIFY(window.press("Add node"));
        auto* protocol = window.host()->findChild<QComboBox*>("nodeType");
        QVERIFY(protocol);
        protocol->setCurrentText("VLESS");
        QVERIFY(window.capture("appearance", "en-editor"));
        protocol->setCurrentText("HTTP");
        auto* host = window.host()->findChild<QLineEdit*>("httpServer");
        auto* port = window.host()->findChild<QLineEdit*>("httpPort");
        QVERIFY(host && port);
        host->setText("preview.invalid");
        port->setText("8080");
        QVERIFY(window.press("Save"));
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog->windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(tests::recordScreenshot(
            QApplication::platformName() == "windows" ? "native-appearance/en-dialog.png"
                                                      : "offscreen-appearance/en-dialog.png",
            dialog->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activeModalWidget() && window.button("Back"));
        QVERIFY(window.press("Back"));
        QVERIFY(window.requestClose());
        QTRY_VERIFY(window.released());
    }

    void updateFrequencyRoundTrip() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("preferences.sqlite").toStdWString());
        Frequencies expected{};
        const QStringList targets{"profiles", "subscriptions", "geolite"};
        for (int round = 0; round < 3; ++round) {
            const bool english = round == 0;
            const QString locale = english ? "en" : "zh";
            PreferenceWindow window(path, round != 2);
            QTRY_VERIFY(window.ready());
            QVERIFY(window.press(english ? "Settings" : "设置"));
            QTRY_VERIFY(frequencyValuesMatch(window, expected, english));
            if (round == 2) {
                QVERIFY(window.capture("frequency", "zh-reopened"));
            } else {
                // 两个语言环境分别覆盖每个目标的全部四种值。每轮末尾三个值互异，
                // 避免切换语言或重建窗口时字段错位仍被当作通过。
                constexpr int choices[2][3][4]{{{2, 3, 0, 1}, {3, 0, 1, 2}, {1, 0, 2, 3}},
                                               {{0, 1, 2, 3}, {0, 2, 3, 1}, {0, 1, 3, 2}}};
                for (int target = 0; target < 3; ++target) {
                    const auto labels = frequencyLabels(english);
                    for (int pass = 1; pass <= 4; ++pass) {
                        const int choice = choices[round][target][pass - 1];
                        QVERIFY(choice != expected[target]);
                        QVERIFY(window.choose(settings, 2 + target));
                        QVERIFY(window.selected(frequencyList, expected[target], english));
                        QCOMPARE(window.list(frequencyList)->model()->rowCount(), 4);
                        for (int i = 0; i < 4; ++i)
                            QCOMPARE(window.item(frequencyList, i).data().toString(), labels[i]);
                        if (target == 0 && pass == 1) {
                            QVERIFY(window.choose(frequencyList, choice));
                            QTRY_VERIFY(window.feedbackVisible());
                            QVERIFY(window.selected(frequencyList, expected[target], english));
                            QVERIFY(window.capture("frequency", locale + "-retry"));
                        }
                        QVERIFY(window.choose(frequencyList, choice, pass % 2 == 0));
                        QTRY_VERIFY(window.selected(frequencyList, choice, english));
                        QVERIFY(!window.feedbackVisible());
                        expected[target] = choice;
                        if (pass == 4)
                            QVERIFY(window.capture("frequency", locale + "-" + targets[target]));
                        QVERIFY(window.press(english ? "Back" : "返回"));
                        QVERIFY(frequencyValuesMatch(window, expected, english));
                        QCOMPARE(window.list(settings)->currentIndex().row(), 2 + target);
                    }
                }
                QVERIFY(window.capture("frequency", locale + "-settings"));
            }
            if (english) {
                QVERIFY(window.choose(settings, 0));
                QVERIFY(window.choose("languageActions", 1));
                QTRY_VERIFY(window.selected("languageActions", 1, false));
                QVERIFY(window.press("返回"));
                QVERIFY(frequencyValuesMatch(window, expected, false));
            }
            QVERIFY(window.requestClose());
            QTRY_VERIFY(window.released());
        }
        const auto saved = sdk::adapters::SqlitePreferenceStore(path).readPreferences();
        QVERIFY(saved);
        // 初始版 1，两轮各 12 次真实修改，外加一次切换语言。两次失败均不推进版本。
        QCOMPARE(saved->preferenceRevision, 26u);
        using sdk::application::UpdateFrequency;
        QCOMPARE(saved->values.profileUpdate, UpdateFrequency::Weekly);
        QCOMPARE(saved->values.subscriptionUpdate, UpdateFrequency::Hours6);
        QCOMPARE(saved->values.regionDatabaseUpdate, UpdateFrequency::Daily);
    }

    void switchesRoundTrip() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("preferences.sqlite").toStdWString());
        Switches expected{false, true, false};
        Frequencies frequencies{};
        for (int round = 0; round < 3; ++round) {
            const bool english = round == 0;
            const QString locale = english ? "en" : "zh";
            PreferenceWindow window(path, round != 2);
            QTRY_VERIFY(window.ready());
            QVERIFY(window.press(english ? "Settings" : "设置"));
            QTRY_VERIFY(switchValuesMatch(window, expected, english));
            QVERIFY(frequencyValuesMatch(window, frequencies, english));
            if (round == 2) {
                QVERIFY(window.capture("switches", "zh-reopened"));
            } else {
                if (english)
                    QVERIFY(window.capture("switches", "en-defaults"));
                // 两轮从相反的值开始，分别拒绝一次开启与关闭，重试前仍应能操作原行。
                QVERIFY(window.choose(settings, 5));
                QTRY_VERIFY(window.feedbackVisible());
                QTRY_VERIFY(switchValuesMatch(window, expected, english));
                QVERIFY(window.capture("switches", locale + "-retry"));
                for (int i = 0; i < 3; ++i) {
                    QVERIFY(window.choose(settings, 5 + i, i == 1));
                    expected[i] = !expected[i];
                    QTRY_VERIFY(switchValuesMatch(window, expected, english));
                    QVERIFY(!window.feedbackVisible());
                    QCOMPARE(window.list(settings)->currentIndex().row(), 5 + i);
                    QVERIFY(frequencyValuesMatch(window, frequencies, english));
                    // 交错修改订阅频率，防止开关保存时整行覆盖为默认值。
                    if (english && i == 0) {
                        QVERIFY(window.choose(settings, 3));
                        QVERIFY(window.choose(frequencyList, 2));
                        QTRY_VERIFY(window.selected(frequencyList, 2, true));
                        QVERIFY(window.press("Back"));
                        frequencies[1] = 2;
                        QVERIFY(frequencyValuesMatch(window, frequencies, true));
                        QVERIFY(switchValuesMatch(window, expected, true));
                    }
                }
                QVERIFY(window.capture("switches", locale + "-saved"));
            }
            if (english) {
                QVERIFY(window.choose(settings, 0));
                QVERIFY(window.choose("languageActions", 1));
                QTRY_VERIFY(window.selected("languageActions", 1, false));
                QVERIFY(window.press("返回"));
                QVERIFY(switchValuesMatch(window, expected, false));
                QVERIFY(frequencyValuesMatch(window, frequencies, false));
            }
            QVERIFY(window.requestClose());
            QTRY_VERIFY(window.released());
        }
        const auto saved = sdk::adapters::SqlitePreferenceStore(path).readPreferences();
        QVERIFY(saved);
        // 初始版 1，六次开关、一次订阅频率和一次语言，拒写不增加版本。
        QCOMPARE(saved->preferenceRevision, 9u);
        QVERIFY(!saved->values.vpnReminder);
        QVERIFY(saved->values.gentlePolicy);
        QVERIFY(!saved->values.excludeRoute);
        QCOMPARE(saved->values.language, sdk::application::Language::SimplifiedChinese);
        QCOMPARE(saved->values.subscriptionUpdate, sdk::application::UpdateFrequency::Daily);
    }

    void probeMethodRoundTrip() {
        using namespace sdk::application;
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("preferences.sqlite").toStdWString());
        QVERIFY(seedProbeNodes(path, 1));
        constexpr auto chooser = methodList;
        constexpr std::array methods{ProbeMethod::Tcp, ProbeMethod::Http, ProbeMethod::Icmp};
        const QStringList labels{"TCP", "HTTP", "ICMP"};
        int current = 0;
        PreferenceSnapshot expected{1, {}};
        for (int round = 0; round < 3; ++round) {
            const bool english = round == 0;
            const bool editing = round < 2;
            const QString locale = english ? "en" : "zh";
            const QString method = english ? "Test method" : "测试方法";
            const QString test = english ? "Connectivity test" : "连通性测试";
            // 仅在受控执行端产生样本。固定装配 TCP，按收到的批次方法区分返回结果。
            std::atomic<ProbeMethod> received{ProbeMethod::Tcp};
            std::atomic<int> calls{};
            std::atomic<bool> validTarget{true};
            ProbeService probes{
                ProbeMethod::Tcp, [&](const ProbeTask& task, std::stop_token) -> LatencyResult {
                    const auto& id = task.identity;
                    const auto& target = task.target;
                    if (!target.nodeId || (id.method == ProbeMethod::Http
                                               ? !target.host.empty() || target.port != 0
                                               : target.host != "127.0.0.1" || target.port != 8181))
                        validTarget = false;
                    received = id.method;
                    ++calls;
                    if (id.method == ProbeMethod::Http)
                        return {id, LatencyStatus::Unavailable, {}};
                    return {id, LatencyStatus::Success, id.method == ProbeMethod::Tcp ? 18u : 32u};
                }};
            PreferenceWindow window(path, editing, std::move(probes));
            QTRY_VERIFY(window.ready() && window.button(method));
            window.button(method)->window()->activateWindow();
            QTRY_VERIFY(window.button(method) && window.button(method)->window()->isActiveWindow());
            auto methodMatches = [&] {
                auto* button = window.button(method);
                return button && button->accessibleDescription() == labels[current];
            };
            auto settingsValue = [&] {
                return window.item(settings, 1).data(Qt::AccessibleDescriptionRole).toString();
            };
            QVERIFY(methodMatches());
            // 两种语言按相反次序改值。第三轮只验证重启后的两处回显和实际分派。
            for (int pass = 0; pass < 2; ++pass) {
                const bool fromHome = (pass == 0) == (round != 1);
                if (fromHome) {
                    QVERIFY(methodMatches());
                    QTest::mouseClick(window.button(method), Qt::LeftButton);
                } else {
                    QVERIFY(window.press(english ? "Settings" : "设置"));
                    QCOMPARE(settingsValue(), labels[current]);
                    QVERIFY(window.choose(settings, 1, true));
                }
                QVERIFY(window.selected(chooser, current, english));
                QCOMPARE(window.list(chooser)->model()->rowCount(), 3);
                for (int i = 0; i < 3; ++i)
                    QCOMPARE(window.item(chooser, i).data().toString(), labels[i]);
                if (editing) {
                    const int next = (current + 1) % 3;
                    if (pass == 0) {
                        QVERIFY(window.choose(chooser, next));
                        QTRY_VERIFY(window.feedbackVisible());
                        QVERIFY(window.selected(chooser, current, english));
                        QVERIFY(!window.selected(chooser, next, english));
                        QVERIFY(window.capture("method", locale + "-retry"));
                    }
                    QVERIFY(window.choose(chooser, next, pass == 0));
                    QTRY_VERIFY(window.selected(chooser, next, english));
                    QVERIFY(!window.selected(chooser, current, english));
                    QVERIFY(!window.feedbackVisible());
                    current = next;
                    ++expected.preferenceRevision;
                    expected.values.probeMethod = methods[current];
                    if (pass == 1)
                        QVERIFY(window.capture("method", locale + "-saved"));
                }
                QVERIFY(window.press(english ? "Back" : "返回"));
                if (fromHome) {
                    QTRY_VERIFY(methodMatches() && window.button(method)->hasFocus());
                } else {
                    QCOMPARE(settingsValue(), labels[current]);
                    QTRY_VERIFY(window.list(settings) && window.list(settings)->hasFocus());
                    QCOMPARE(window.list(settings)->currentIndex().row(), 1);
                    QVERIFY(window.press(english ? "Home" : "首页"));
                    QTRY_VERIFY(methodMatches());
                }
                // 单击真实首页测试，检查任务收到确认值，HTTP 不可用时无替代测量。
                QTRY_VERIFY(window.button(test));
                QTest::mouseClick(window.button(test), Qt::LeftButton);
                QTRY_COMPARE(calls.load(), pass + 1);
                QVERIFY(validTarget.load());
                QCOMPARE(received.load(), methods[current]);
                QTRY_VERIFY(window.button(test));
                const QStringList results{"18 ms", english ? "Unavailable" : "不可用", "32 ms"};
                QTRY_COMPARE(window.latency(0), results[current]);
                if (editing && pass == 1)
                    QVERIFY(window.capture("method", locale + "-results"));
            }
            if (english) {
                QVERIFY(window.press("Settings"));
                QVERIFY(window.choose(settings, 0));
                QVERIFY(window.choose("languageActions", 1));
                QTRY_VERIFY(window.selected("languageActions", 1, false));
                ++expected.preferenceRevision;
                expected.values.language = Language::SimplifiedChinese;
                QVERIFY(window.press("返回"));
                QCOMPARE(settingsValue(), labels[current]);
            }
            QCOMPARE(calls.load(), 2);
            QVERIFY(window.requestClose());
            QTRY_VERIFY(window.released());
            const auto saved = sdk::adapters::SqlitePreferenceStore(path).readPreferences();
            QVERIFY(saved && *saved == expected);
        }
    }

    void methodDuringMeasurement_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void methodDuringMeasurement() {
        using namespace sdk::application;
        using namespace std::chrono_literals;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("preferences.sqlite").toStdWString());
        QVERIFY(seedProbeNodes(path, 4));

        // 首批占满四个名额。收到取消后故意迟交成功，逐一归还名额给新批次。
        QSemaphore lateTcp, finishIcmp;
        std::atomic_int calls{}, stopped{};
        std::atomic_bool invalid{};
        auto execute = [&](const ProbeTask& task, std::stop_token stop) -> LatencyResult {
            const auto& id = task.identity;
            const auto number = calls.fetch_add(1);
            const bool first = number < 4;
            if (id.method != (first ? ProbeMethod::Tcp : ProbeMethod::Icmp) ||
                task.target.host != "127.0.0.1" || task.target.port < 8181 ||
                task.target.port > 8184 || id.purpose != ProbePurpose::Manual)
                invalid = true;
            std::stop_callback onStop(stop, [&] { ++stopped; });
            if (!(first ? lateTcp : finishIcmp).tryAcquire(1, 15000))
                invalid = true;
            return {id, LatencyStatus::Success, first ? 999u : task.target.port - 8150u};
        };
        ProbeService probes{ProbeMethod::Tcp, std::move(execute), 20s};
        PreferenceWindow window(path, false, std::move(probes));
        const auto unblock = qScopeGuard([&] {
            lateTcp.release(4);
            finishIcmp.release(4);
        });
        QTRY_VERIFY(window.ready() && window.button("Test method"));
        if (!english) {
            QVERIFY(window.press("Settings"));
            QVERIFY(window.choose(settings, 0));
            QVERIFY(window.choose("languageActions", 1));
            QTRY_VERIFY(window.selected("languageActions", 1, false));
            QVERIFY(window.press("返回"));
            QVERIFY(window.press("首页"));
        }
        const QString run = english ? "Connectivity test" : "连通性测试";
        const QString cancel = english ? "Cancel test" : "取消测试";
        const QString testing = english ? "Testing" : "测试中";
        const QString method = english ? "Test method" : "测试方法";
        QTRY_VERIFY(window.button(run));
        QTest::mouseClick(window.button(run), Qt::LeftButton);
        QTRY_COMPARE(calls.load(), 4);
        QTRY_VERIFY(window.button(cancel));
        QVERIFY(window.press(english ? "Settings" : "设置"));
        QVERIFY(window.choose(settings, 1, true));
        QVERIFY(window.selected(methodList, 0, english));
        QVERIFY(window.choose(methodList, 2));
        QTRY_VERIFY(window.selected(methodList, 2, english));
        QVERIFY(!window.feedbackVisible());
        QVERIFY(window.press(english ? "Back" : "返回"));
        QCOMPARE(window.item(settings, 1).data(Qt::AccessibleDescriptionRole).toString(), "ICMP");
        QVERIFY(window.press(english ? "Home" : "首页"));
        QTRY_VERIFY(window.button(cancel) && window.button(method));
        QCOMPARE(window.button(method)->accessibleDescription(), "ICMP");
        QCOMPARE(stopped.load(), 0);
        for (int i = 0; i < 4; ++i)
            QCOMPARE(window.latency(i), testing);
        QVERIFY(window.capture("method", english ? "en-during" : "zh-during"));

        QTest::mouseClick(window.button(cancel), Qt::LeftButton);
        QTRY_COMPARE(stopped.load(), 4);
        QTRY_VERIFY(window.button(run));
        QTest::mouseClick(window.button(run), Qt::LeftButton);
        QTRY_VERIFY(window.button(cancel));
        QCOMPARE(calls.load(), 4);
        lateTcp.release();
        QTRY_COMPARE(calls.load(), 5);
        lateTcp.release(3);
        QTRY_COMPARE(calls.load(), 8);
        for (int i = 0; i < 4; ++i)
            QCOMPARE(window.latency(i), testing);
        finishIcmp.release(4);
        QTRY_VERIFY(window.button(run));
        for (int i = 0; i < 4; ++i)
            QCOMPARE(window.latency(i), QString::number(31 + i) + " ms");
        QCOMPARE(calls.load(), 8);
        QCOMPARE(stopped.load(), 4);
        QVERIFY(!invalid.load());
        QVERIFY(window.requestClose());
        QTRY_VERIFY(window.released());
        const auto saved = sdk::adapters::SqlitePreferenceStore(path).readPreferences();
        QVERIFY(saved && saved->values.probeMethod == ProbeMethod::Icmp);
        QCOMPARE(saved->preferenceRevision, english ? 2u : 3u);
    }

    void logRetentionRoundTrip() {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("preferences.sqlite").toStdWString());
        constexpr auto dataList = "dataActions";
        constexpr auto retentionList = "logRetentionActions";
        using sdk::application::LogRetention;
        constexpr std::array periods{LogRetention::Off, LogRetention::Hours24, LogRetention::Days7,
                                     LogRetention::Days30};
        PreferenceSnapshot expected{1, {}};
        for (const bool english : {true, false}) {
            const QString locale = english ? "en" : "zh";
            const QStringList labels = english ? QStringList{"Off", "24 hours", "7 days", "30 days"}
                                               : QStringList{"关闭", "24 小时", "7 天", "30 天"};
            // 每次只保存一档，下个窗口同时核对数据页的值和子页的勾选。
            for (int pass = 0; pass <= 4; ++pass) {
                const int current = pass % 4;
                const int next = (current + 1) % 4;
                PreferenceWindow window(path, pass == 0);
                QTRY_VERIFY(window.ready());
                QVERIFY(window.press(english ? "Data" : "数据"));
                auto value = [&] {
                    return window.item(dataList, 0).data(Qt::AccessibleDescriptionRole).toString();
                };
                QTRY_COMPARE(value(), labels[current]);
                QCOMPARE(window.item(dataList, 0).data().toString(),
                         english ? "Auto-delete" : "自动删除");
                if (current == 3)
                    QVERIFY(window.capture("retention", locale + "-reopened"));
                QVERIFY(window.choose(dataList, 0, pass == 1));
                QVERIFY(window.selected(retentionList, current, english));
                QCOMPARE(window.list(retentionList)->model()->rowCount(), 4);
                for (int i = 0; i < 4; ++i)
                    QCOMPARE(window.item(retentionList, i).data().toString(), labels[i]);
                int commands = 0;
                if (pass == 0) {
                    QVERIFY(window.choose(retentionList, next));
                    ++commands;
                    QTRY_VERIFY(window.feedbackVisible());
                    QVERIFY(window.selected(retentionList, current, english));
                    QVERIFY(!window.selected(retentionList, next, english));
                    QVERIFY(window.capture("retention", locale + "-retry"));
                }
                if (pass < 4) {
                    QVERIFY(window.choose(retentionList, next, pass % 2 == 0));
                    ++commands;
                    QTRY_VERIFY(window.selected(retentionList, next, english));
                    QVERIFY(!window.selected(retentionList, current, english));
                    QVERIFY(!window.feedbackVisible());
                    expected.values.logRetention = periods[next];
                    ++expected.preferenceRevision;
                    if (next == 2)
                        QVERIFY(window.capture("retention", locale + "-saved"));
                }
                QVERIFY(window.press(english ? "Back" : "返回"));
                QCOMPARE(value(), labels[pass < 4 ? next : current]);
                QCOMPARE(window.list(dataList)->currentIndex().row(), 0);
                if (english && pass == 4) {
                    QVERIFY(window.press("Settings"));
                    QVERIFY(window.choose(settings, 0));
                    QVERIFY(window.choose("languageActions", 1));
                    QTRY_VERIFY(window.selected("languageActions", 1, false));
                    ++commands;
                    expected.values.language = sdk::application::Language::SimplifiedChinese;
                    ++expected.preferenceRevision;
                    QVERIFY(window.press("返回"));
                }
                QVERIFY(window.onlyPreferenceCommands(commands));
                QVERIFY(window.requestClose());
                QTRY_VERIFY(window.released());
                const auto saved = sdk::adapters::SqlitePreferenceStore(path).readPreferences();
                QVERIFY(saved);
                QCOMPARE(saved->preferenceRevision, expected.preferenceRevision);
                QVERIFY(saved->values == expected.values);
            }
        }
    }
};

QTEST_MAIN(DesktopPreferencesTests)
#include "desktop-preferences.e2e-tests.moc"
