// D26.1–2 · DATA-01、E2E-24。activityLogs 验只读分页和重开，clearActivity 验按类别清空。
// 独立的临时 SQLite 只写入模拟的时间、类别、结果和时长，不采集或展示访问内容。
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "activity-journal.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-activity-store.hpp"

#include <QDateTime>
#include <QDialog>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::action;
using tests::nodeEditor::endpointPreferences;
using tests::routingActions::capture;
using tests::routingActions::routing;
namespace session = nuclearboat::tests::session;

namespace {
struct Source final : ActivityLogSource {
    std::atomic_bool dns{true};
    mutable std::atomic_uint observations{};
    bool available(ActivityCategory category) const noexcept override {
        ++observations;
        return category == ActivityCategory::Proxy || dns.load();
    }
};

struct ClearStore final : ActivityStore {
    explicit ClearStore(const std::filesystem::path& path) : database(path) {}
    sdk::adapters::SqliteActivityStore database;
    std::atomic_uint attempts{};
    std::atomic_uint64_t upper{};
    std::atomic<ActivityCategory> category{};
    std::atomic_bool refuse{}, waiting{}, timeout{};
    QSemaphore proceed;

    bool append(ActivityCategory kind, const ActivityEntry& entry) override {
        return database.append(kind, entry);
    }
    std::optional<std::vector<StoredActivity>> read(ActivityCategory kind, std::uint64_t beforeId,
                                                    std::size_t limit) override {
        return database.read(kind, beforeId, limit);
    }
    std::optional<std::uint64_t> eraseThrough(ActivityCategory kind,
                                              std::uint64_t through) override {
        category = kind;
        upper = through;
        ++attempts;
        // 只在执行端阻塞，确认窗口尚未清掉旧行，再决定是否放行真实事务。
        waiting = true;
        const auto ready = proceed.tryAcquire(1, 10000);
        waiting = false;
        if (!ready) {
            timeout = true;
            return {};
        }
        if (refuse.exchange(false))
            return {};
        return database.eraseThrough(kind, through);
    }
};

struct Writes final : contract::DesktopCommands {
    explicit Writes(contract::DesktopCommands& sink) : sink(sink) {}
    contract::DesktopCommands& sink;
    std::vector<contract::DesktopCommand> sent;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        sent.push_back(command);
        sink.submitCommand(std::move(command), std::move(receive));
    }
};
} // namespace

class DesktopActivityLogsTests final : public QObject {
    Q_OBJECT

private slots:
    void activityLogs_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void activityLogs() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("activity.sqlite").toStdWString());
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-activity-logs/"
                                   : "offscreen-activity-logs/";
        auto source = std::make_shared<Source>();
        auto store = std::make_shared<sdk::adapters::SqliteActivityStore>(path);
        constexpr std::uint64_t epoch = 1700000000123ULL;
        constexpr ActivityOutcome outcomes[] = {ActivityOutcome::Proxied, ActivityOutcome::Direct,
                                                ActivityOutcome::Rejected};
        const auto proxy = [&](unsigned i) {
            return ActivityEntry{epoch + i * 1000, outcomes[i % 3], 10 + i};
        };
        for (unsigned i = 0; i < 23; ++i)
            QVERIFY(store->append(ActivityCategory::Proxy, proxy(i)));
        const ActivityEntry resolved{epoch + 24000, ActivityOutcome::Resolved, 6};
        const ActivityEntry failed{epoch + 25000, ActivityOutcome::Failed, 79};
        const QString proxyTitle = english ? "Proxy logs" : "代理日志";
        const QString dnsTitle = english ? "DNS logs" : "DNS 日志";
        const QString next = english ? "Next page" : "下一页";
        const QString previous = english ? "Previous page" : "上一页";
        const QStringList labels = {english ? "Proxied" : "代理", english ? "Direct" : "直连",
                                    english ? "Rejected" : "拒绝"};
        const auto rowMatches = [](const QModelIndex& item, const QString& label,
                                   const ActivityEntry& entry) {
            const auto time = QDateTime::fromMSecsSinceEpoch(qint64(entry.observedAtUtcMs))
                                  .toString("yyyy-MM-dd HH:mm:ss");
            const auto detail = time + " · " + QString::number(entry.durationMs) + " ms";
            return item.isValid() && item.data().toString() == label &&
                   item.data(Qt::AccessibleDescriptionRole).toString() == detail;
        };
        contract::SdkInstanceId first{};
        for (const bool reopened : {false, true}) {
            if (reopened) {
                store = std::make_shared<sdk::adapters::SqliteActivityStore>(path);
                source = std::make_shared<Source>();
            }
            foundation::DiagnosticBuffer log(8);
            DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {},
                                endpointPreferences(english, ProbeMethod::Tcp),
                                SessionExecution::immediate, {}, {}, {}, {},
                                std::make_shared<ActivityJournal>(store, source));
            bool released{};
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            window->activateWindow();
            const auto photo = [&](const QString& phase) {
                return capture(window, english, phase, folder);
            };
            const auto data = [&] { return routing(window, "dataActions"); };
            const auto logs = [&](bool dns) {
                return routing(window, dns ? "dnsLogs" : "proxyLogs");
            };
            const auto activate = [](QTreeView* tree, int row, bool keyboard) {
                if (!tree)
                    return false;
                const auto index = tree->model()->index(row, 0);
                if (!index.isValid() || !index.flags().testFlag(Qt::ItemIsEnabled))
                    return false;
                tree->scrollTo(index);
                if (keyboard) {
                    tree->setCurrentIndex(index);
                    tree->setFocus();
                    QTest::keyClick(tree, Qt::Key_Return);
                } else {
                    const auto box = tree->visualRect(index);
                    const QPoint point(box.center().x(), box.bottom() - 19);
                    if (!box.contains(point) || tree->indexAt(point) != index)
                        return false;
                    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
                }
                return true;
            };
            const auto back = [&](bool dns) {
                auto* page = logs(dns);
                QVERIFY(page);
                window->activateWindow();
                QTRY_VERIFY(window->isActiveWindow());
                QTest::keyClick(page, Qt::Key_Escape);
                QTRY_VERIFY(data() && data()->hasFocus() &&
                            data()->currentIndex().row() == (dns ? 2 : 1));
            };
            const auto proxyPage = [&](unsigned newest, int count, const QString& navigation) {
                auto* tree = logs(false);
                if (!tree || tree->accessibleName() != proxyTitle ||
                    tree->model()->rowCount() != count + 1)
                    return false;
                auto* model = tree->model();
                for (int row = 0; row < count; ++row) {
                    const auto i = newest - unsigned(row);
                    if (!rowMatches(model->index(row, 0), labels.at(i % 3), proxy(i)))
                        return false;
                }
                const auto link = model->index(count, 0);
                return link.data().toString() == navigation &&
                       link.flags().testFlag(Qt::ItemIsEnabled);
            };
            const auto dnsStatus = [&](const QString& label) {
                auto* tree = logs(true);
                return tree && tree->accessibleName() == dnsTitle &&
                       tree->model()->rowCount() == 1 &&
                       tree->model()->index(0, 0).data().toString() == label;
            };
            const auto dnsResults = [&] {
                auto* tree = logs(true);
                return tree && tree->accessibleName() == dnsTitle &&
                       tree->model()->rowCount() == 2 &&
                       rowMatches(tree->model()->index(0, 0), english ? "Failed" : "失败",
                                  failed) &&
                       rowMatches(tree->model()->index(1, 0), english ? "Resolved" : "解析成功",
                                  resolved);
            };
            QTRY_VERIFY(binding.synchronized() && action(window, english ? "Data" : "数据"));
            const auto initial = session::snapshot(sdk);
            QVERIFY(initial.sdkInstanceId.valid() && initial.sdkInstanceId != first);
            first = initial.sdkInstanceId;
            QTest::mouseClick(action(window, english ? "Data" : "数据"), Qt::LeftButton);
            QTRY_VERIFY(data() &&
                        data()->model()->index(1, 0).data().toString() ==
                            (english ? "Proxy" : "代理") &&
                        data()->model()->index(2, 0).data().toString() == "DNS");
            QCOMPARE(source->observations.load(), 0u);
            QVERIFY(activate(data(), 1, true));
            if (!reopened) {
                QTRY_VERIFY(proxyPage(22, 20, next));
                QVERIFY(photo("first"));
                // 新记录在正在阅读的范围之外。下一页不重叠，返回时仍是原来的第一页。
                QVERIFY(store->append(ActivityCategory::Proxy, proxy(23)));
                auto* tree = logs(false);
                tree->setCurrentIndex(tree->model()->index(20, 0));
                tree->scrollTo(tree->currentIndex());
                QTRY_VERIFY(tree->viewport()->rect().contains(
                    tree->visualRect(tree->currentIndex()).center()));
                QVERIFY(photo("next"));
                QVERIFY(activate(tree, 20, true));
                QTRY_VERIFY(proxyPage(2, 3, previous));
                QVERIFY(photo("last"));
                QVERIFY(activate(logs(false), 3, false));
                QTRY_VERIFY(proxyPage(22, 20, next));
            } else {
                QTRY_VERIFY(proxyPage(23, 20, next));
                QVERIFY(photo("proxy-reopened"));
            }
            back(false);
            if (QTest::currentTestFailed())
                return;
            if (!reopened) {
                QVERIFY(activate(data(), 2, false));
                QTRY_VERIFY(dnsStatus(english ? "No logs" : "暂无日志"));
                QVERIFY(photo("dns-empty"));
                back(true);
                if (QTest::currentTestFailed())
                    return;
                // 有库存记录时撤去采集能力，页面不得用旧记录或诊断缓冲替代不可用状态。
                QVERIFY(store->append(ActivityCategory::Dns, resolved));
                QVERIFY(store->append(ActivityCategory::Dns, failed));
                source->dns = false;
                QVERIFY(activate(data(), 2, true));
                QTRY_VERIFY(dnsStatus(english ? "Not collected" : "未采集"));
                QVERIFY(photo("dns-unavailable"));
                back(true);
                if (QTest::currentTestFailed())
                    return;
                source->dns = true;
            }
            QVERIFY(activate(data(), 2, true));
            QTRY_VERIFY(dnsResults());
            QVERIFY(photo(reopened ? "dns-reopened" : "dns-results"));
            back(true);
            if (QTest::currentTestFailed())
                return;
            const auto after = session::snapshot(sdk);
            QVERIFY(after.sdkInstanceId == initial.sdkInstanceId &&
                    after.eventSequence == initial.eventSequence &&
                    after.catalogRevision == initial.catalogRevision &&
                    after.runtimeRevision == initial.runtimeRevision &&
                    after.pendingRequestIds.empty());
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            qInfo() << "D26.1" << "reopened" << reopened << "observations"
                    << source->observations.load();
        }
    }

    void clearActivity_data() { activityLogs_data(); }

    void clearActivity() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("clear.sqlite").toStdWString());
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-clear-activity/"
                                   : "offscreen-clear-activity/";
        auto store = std::make_shared<ClearStore>(path);
        auto source = std::make_shared<Source>();
        sdk::adapters::SqliteActivityStore reader(path);
        constexpr ActivityEntry proxies[] = {{1700000000123ULL, ActivityOutcome::Proxied, 21},
                                             {1700000002123ULL, ActivityOutcome::Direct, 14},
                                             {1700000004123ULL, ActivityOutcome::Rejected, 9}};
        constexpr ActivityEntry lookups[] = {{1700000001123ULL, ActivityOutcome::Resolved, 17},
                                             {1700000003123ULL, ActivityOutcome::Failed, 37},
                                             {1700000005123ULL, ActivityOutcome::Resolved, 8}};
        for (int i = 0; i < 2; ++i) {
            QVERIFY(store->append(ActivityCategory::Proxy, proxies[i]));
            QVERIFY(store->append(ActivityCategory::Dns, lookups[i]));
        }
        std::atomic_uint seconds{1};
        auto journal = std::make_shared<ActivityJournal>(store, source, true, [&] {
            return ActivityJournal::Clock::time_point{} + std::chrono::seconds(seconds.load());
        });
        foundation::DiagnosticBuffer log(8);
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {},
                            endpointPreferences(english, ProbeMethod::Tcp),
                            SessionExecution::immediate, {}, {}, {}, {}, journal);
        Writes writes(sdk);
        bool released{};
        DesktopBinding binding(
            {writes, sdk, sdk}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] { store->proceed.release(); });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        QTRY_VERIFY(binding.synchronized() && action(window, english ? "Data" : "数据"));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        QTest::mouseClick(action(window, english ? "Data" : "数据"), Qt::LeftButton);
        const auto data = [&] { return routing(window, "dataActions"); };
        const auto result = [&](contract::RequestId id) {
            return session::result(sdk, instance, id.value);
        };
        const auto scope = [&]() -> QDialog* {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            return dialog && dialog->objectName() == "clearLogs" ? dialog : nullptr;
        };
        for (const bool dns : {false, true}) {
            using contract::LogCategory;
            const auto category = dns ? ActivityCategory::Dns : ActivityCategory::Proxy;
            const auto other = dns ? ActivityCategory::Proxy : ActivityCategory::Dns;
            const auto kind = dns ? LogCategory::dns : LogCategory::proxy;
            const auto anchor = dns ? 2 : 1;
            const auto entries = dns ? lookups : proxies;
            const auto prefix = dns ? QStringLiteral("dns-") : QStringLiteral("proxy-");
            const auto photo = [&](QWidget* target, const QString& phase) {
                return capture(target, english, prefix + phase, folder);
            };
            const auto original = reader.read(category, 0, 10);
            const auto untouched = reader.read(other, 0, 10);
            QVERIFY(original && original->size() == 2 && untouched && !untouched->empty());
            const auto bound = original->front().id;
            const auto list = [&] { return routing(window, dns ? "dnsLogs" : "proxyLogs"); };
            const auto row = [&](int index, int entry) {
                if (!list())
                    return false;
                const auto item = list()->model()->index(index, 0);
                const auto time =
                    QDateTime::fromMSecsSinceEpoch(qint64(entries[entry].observedAtUtcMs))
                        .toString("yyyy-MM-dd HH:mm:ss");
                const auto detail =
                    time + " · " + QString::number(entries[entry].durationMs) + " ms";
                return item.isValid() &&
                       item.data(Qt::AccessibleDescriptionRole).toString() == detail;
            };
            const auto oldRows = [&] { return row(0, 1) && row(1, 0); };
            const auto back = [&] {
                QVERIFY(list());
                window->activateWindow();
                QTRY_VERIFY(window->isActiveWindow());
                QTest::keyClick(list(), Qt::Key_Escape);
                QTRY_VERIFY(data() && data()->hasFocus() && data()->currentIndex().row() == anchor);
            };
            const QString clearTitle = english ? "Clear logs" : "清空日志";
            const QString question = dns ? (english ? "Clear all DNS logs?" : "清空 DNS 日志？")
                                         : (english ? "Clear all proxy logs?" : "清空代理日志？");
            const QString failure =
                english ? "Could not clear logs. Try again." : "清空失败，请重试";
            const auto clearRow = [&] {
                if (!list())
                    return QModelIndex{};
                auto* model = list()->model();
                const auto last = model->index(model->rowCount() - 1, 0);
                return last.data().toString() == clearTitle ? last : QModelIndex{};
            };
            const auto enabled = [&] { return clearRow().flags().testFlag(Qt::ItemIsEnabled); };
            const auto open = [&] {
                QTRY_VERIFY(data());
                QVERIFY(tests::routingActions::choose(window, anchor, true, "dataActions"));
                QTRY_VERIFY(oldRows() && enabled());
            };
            const auto ask = [&](bool keyboard) {
                QTRY_VERIFY(oldRows() && enabled());
                QVERIFY(tests::routingActions::choose(window, clearRow().row(), keyboard,
                                                      dns ? "dnsLogs" : "proxyLogs"));
                QTRY_VERIFY(scope());
                auto* dialog = scope();
                QCOMPARE(dialog->windowTitle(), clearTitle);
                QVERIFY(std::ranges::any_of(dialog->findChildren<QLabel*>(), [&](auto* label) {
                    return label->isVisible() && label->text() == question;
                }));
                auto* cancel = dialog->findChild<QAbstractButton*>("cancelAction");
                auto* confirm = dialog->findChild<QAbstractButton*>("confirmAction");
                QVERIFY(cancel && cancel->isEnabled() && confirm && confirm->isEnabled());
                QCOMPARE(confirm->accessibleName(), english ? "Clear" : "清空");
                QTRY_COMPARE(dialog->focusWidget(), cancel);
            };
            open();
            if (QTest::currentTestFailed())
                return;
            ask(true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(photo(scope(), "confirm"));
            const auto beforeCancel = writes.sent.size();
            const auto beforeAttempts = store->attempts.load();
            QTest::keyClick(scope(), Qt::Key_Escape);
            QTRY_VERIFY(!QApplication::activeModalWidget() && oldRows() && enabled());
            QVERIFY(
                writes.sent.size() == beforeCancel && store->attempts.load() == beforeAttempts &&
                reader.read(category, 0, 10) == original && reader.read(other, 0, 10) == untouched);
            QVERIFY(photo(window, "cancelled"));

            enum class Case { Expired, Refused, Committed };
            contract::ClearToken previous{};
            for (auto step : {Case::Expired, Case::Refused, Case::Committed}) {
                if (step != Case::Expired) {
                    // 失败已经消费了凭据。重新进入本类日志，重新确认这次读取的范围。
                    back();
                    if (QTest::currentTestFailed())
                        return;
                    open();
                    if (QTest::currentTestFailed())
                        return;
                }
                ask(false);
                if (QTest::currentTestFailed())
                    return;
                const auto count = writes.sent.size();
                const auto attempts = store->attempts.load();
                if (step == Case::Expired)
                    seconds += 61;
                if (step == Case::Refused)
                    store->refuse = true;
                if (step == Case::Committed) {
                    // 在确认框打开后插入，本次删除不能追到新行。
                    QVERIFY(store->append(category, entries[2]));
                }
                const auto beforeWrite = reader.read(category, 0, 10);
                QVERIFY(beforeWrite && beforeWrite->size() == (step == Case::Committed ? 3u : 2u));
                QTest::mouseClick(scope()->findChild<QAbstractButton*>("confirmAction"),
                                  Qt::LeftButton);
                QTRY_VERIFY(!QApplication::activeModalWidget() && writes.sent.size() == count + 1);
                const auto& command = writes.sent.back();
                const auto* clear = std::get_if<contract::ClearActivityLogs>(&command.payload);
                QVERIFY(command.validPayload() && command.sdkInstanceId == instance && clear &&
                        clear->logCategory == kind && clear->clearToken != previous);
                previous = clear->clearToken;
                const auto id = command.requestId;
                if (step != Case::Expired) {
                    QTRY_VERIFY(store->waiting.load());
                    QVERIFY(store->attempts.load() == attempts + 1 &&
                            store->category.load() == category && store->upper.load() == bound);
                    QVERIFY(oldRows() && !enabled() &&
                            reader.read(category, 0, 10) == beforeWrite &&
                            reader.read(other, 0, 10) == untouched);
                    if (step == Case::Committed)
                        QVERIFY(photo(window, "pending"));
                    store->proceed.release();
                }
                QTRY_VERIFY(result(id).validTerminal());
                const auto outcome = result(id);
                QVERIFY(outcome.operationKind == contract::OperationKind::clearActivityLogs &&
                        writes.sent.size() == count + 1 && !store->timeout.load() &&
                        reader.read(other, 0, 10) == untouched);
                if (step != Case::Committed) {
                    const bool expired = step == Case::Expired;
                    QVERIFY(outcome.status == contract::RequestStatus::failed &&
                            !outcome.clearedLogCount && outcome.error &&
                            outcome.error->code ==
                                (expired ? "INPUT.INVALID" : "SERVICE.UNAVAILABLE") &&
                            outcome.error->stage == "clearActivity");
                    QCOMPARE(store->attempts.load(), attempts + (expired ? 0u : 1u));
                    QTRY_VERIFY(oldRows() && !enabled() &&
                                tests::routingActions::feedback(window) == failure);
                    QVERIFY(reader.read(category, 0, 10) == original);
                    QVERIFY(photo(window, expired ? "expired" : "refused"));
                    continue;
                }
                QVERIFY(outcome.status == contract::RequestStatus::succeeded &&
                        outcome.clearedLogCount == 2 && !outcome.error);
                const auto after = reader.read(category, 0, 10);
                QVERIFY(after && after->size() == 1 && after->front() == beforeWrite->front() &&
                        after->front().entry == entries[2] && after->front().id > bound);
                QTRY_VERIFY(row(0, 2) && enabled() && clearRow().row() == 1);
                QVERIFY(photo(window, "retained"));
            }
            back();
            if (QTest::currentTestFailed())
                return;
        }
        QCOMPARE(writes.sent.size(), 6u);
        QCOMPARE(store->attempts.load(), 4u);
        for (const auto& command : writes.sent)
            QVERIFY(result(command.requestId).validTerminal());
        const auto finalState = session::snapshot(sdk);
        QVERIFY(finalState.preferences == initial.preferences &&
                finalState.catalogRevision == initial.catalogRevision &&
                finalState.runtimeRevision == initial.runtimeRevision &&
                finalState.proxyLeaseState == initial.proxyLeaseState &&
                finalState.selectedNodeId == initial.selectedNodeId &&
                finalState.pendingRequestIds.empty());
        QVERIFY(!window->close());
        QTRY_VERIFY(released);
    }
};

QTEST_MAIN(DesktopActivityLogsTests)
#include "desktop-activity-logs.e2e-tests.moc"
