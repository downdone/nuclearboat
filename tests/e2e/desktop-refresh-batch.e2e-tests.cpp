// D11.3 · E2E-21。refreshBatch 用同一 SDK、两次建窗和临时 SQLite 核对逐组事实。
// 受控来源不联网。只在 B 的可靠结果发布后暂缓下一组，取消仍从真实窗口提交。
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QDateTime>
#include <QLabel>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
namespace session = nuclearboat::tests::session;

namespace {
struct Sources final : RemoteSourceReader {
    std::atomic_uint order{};
    std::atomic_bool atBoundary{}, stopped{}, retrying{}, timedOut{};
    QSemaphore boundary, retry;

    void afterSource(contract::SubscriptionId group, std::stop_token stop) {
        if (group.value != 3 || order.load() != 23)
            return;
        std::stop_callback cancel(stop, [this] { boundary.release(); });
        atBoundary = true;
        if (!boundary.tryAcquire(1, 12000))
            timedOut = true;
        stopped = stop.stop_requested();
        atBoundary = false;
    }

    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        const unsigned id = source.url == "https://a.invalid/list"   ? 2
                            : source.url == "https://b.invalid/list" ? 3
                            : source.url == "https://c.invalid/list" ? 4
                                                                     : 0;
        if (!id || source.userAgent != "DesktopTest" || stop.stop_requested())
            return RemoteReadFailure::InvalidInput;
        const auto sequence = order.load() * 10 + id;
        order = sequence;
        if (sequence == 23)
            return RemoteReadFailure::Unavailable;
        if (sequence == 233) {
            retrying = true;
            if (!retry.tryAcquire(1, 12000))
                timedOut = true;
            retrying = false;
            if (timedOut.load() || stop.stop_requested())
                return RemoteReadFailure::Cancelled;
        }
        const std::string name = id == 2 ? "Alpha" : id == 3 ? "Bravo" : "Charlie";
        const std::string host = id == 2   ? "one.invalid"
                                 : id == 3 ? "two.invalid"
                                           : "three.invalid";
        return "proxies:\n  - {name: " + name + (sequence > 233 ? " 03" : " 02") +
               ", type: http, server: " + host + ", port: 8080}\n";
    }
};

struct Events {
    std::mutex mutex;
    std::vector<contract::DesktopEvent> events;
    std::optional<contract::DesktopEvent> omitted;
    bool record(const contract::DesktopEvent& event, bool firstWindow) {
        std::lock_guard lock(mutex);
        events.push_back(event);
        // 模拟旧窗口在收到逐组事实后丢失末段可靠流，不能靠下一条序号缺口提前补回汇总。
        if (firstWindow) {
            const auto* result = std::get_if<contract::RequestResult>(&event.payload);
            if (result &&
                result->operationKind == contract::OperationKind::refreshAllNodeSubscriptions)
                omitted = event;
            if (omitted)
                return false;
        }
        return true;
    }
    std::vector<contract::DesktopEvent> snapshot() {
        std::lock_guard lock(mutex);
        return events;
    }
    std::optional<contract::DesktopEvent> missed() {
        std::lock_guard lock(mutex);
        return omitted;
    }
};

class Delivery final : public contract::DesktopCommands, public contract::DesktopEvents {
    DesktopRequests& sdk_;
    std::function<void(contract::DesktopEvent)> latest_;

public:
    explicit Delivery(DesktopRequests& sdk) : sdk_(sdk) {}
    std::shared_ptr<Events> log = std::make_shared<Events>();
    bool firstWindow{true};
    std::vector<contract::DesktopCommand> batches, cancellations, singles;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::RefreshAllNodeSubscriptions>(command.payload))
            batches.push_back(command);
        else if (std::holds_alternative<contract::CancelRequest>(command.payload))
            cancellations.push_back(command);
        else if (std::holds_alternative<contract::RefreshNodeSubscription>(command.payload))
            singles.push_back(command);
        sdk_.submitCommand(std::move(command), std::move(receive));
    }
    contract::Subscription
    subscribeToDesktopEvents(contract::SubscribeToDesktopEvents request,
                             std::function<void(contract::DesktopEvent)> receive) override {
        latest_ = receive;
        return sdk_.subscribeToDesktopEvents(
            request, [state = log, first = firstWindow,
                      receive = std::move(receive)](contract::DesktopEvent event) {
                if (state->record(event, first))
                    receive(std::move(event));
            });
    }
    void deliverLateResult() { latest_(log->missed().value()); }
};

QToolButton* action(QWidget* window, const QString& title, bool enabled = true) {
    for (auto* item : window->findChildren<QToolButton*>("refreshAll"))
        if (item->isVisible() && item->isEnabled() == enabled && item->accessibleName() == title)
            return item;
    return nullptr;
}

QModelIndex refreshCell(QWidget* window, int row) {
    auto* tree = window->findChild<QTreeView*>("nodeList");
    if (!tree || !tree->isVisible())
        return {};
    return tree->model()->index(row, 1);
}

bool shows(QWidget* window, const LocalCatalog& expected, const QString& bravo = {},
           const QString& charlie = {}) {
    const auto local = refreshCell(window, 0);
    if (!local.isValid() || local.model()->rowCount() != 4 ||
        local.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
        if (label->isVisible() && !label->text().isEmpty())
            return false;
    for (int row = 0; row < 4; ++row) {
        const auto group = local.model()->index(row, 0);
        if (local.model()->rowCount(group) != 1)
            return false;
        if (row) {
            const auto& saved = expected.subscriptions[row - 1];
            QString time = QDateTime::fromSecsSinceEpoch(qint64(saved.updatedAtUtc))
                               .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            const auto status = row == 2 ? bravo : row == 3 ? charlie : QString{};
            if (!status.isEmpty())
                time += " · " + status;
            if (group.data(Qt::UserRole).toULongLong() != saved.id ||
                group.data().toString() != QString::fromStdString(saved.name) ||
                group.data(Qt::UserRole + 1).toString() != time)
                return false;
        }
        const auto index = local.model()->index(0, 0, group);
        const auto& node = expected.nodes[row ? row - 1 : 3];
        if (index.data().toString() != QString::fromStdString(node.name) ||
            index.data(Qt::UserRole).toULongLong() != node.id ||
            index.data(Qt::UserRole + 2).toBool() != node.favorite ||
            index.data(Qt::CheckStateRole).toInt() !=
                (expected.selected == node.id ? Qt::Checked : Qt::Unchecked))
            return false;
    }
    return true;
}

bool capture(QWidget* window, bool english, const QString& phase) {
    QCoreApplication::processEvents();
    const QString folder = QApplication::platformName() == "windows" ? "native-refresh-batch/"
                                                                     : "offscreen-refresh-batch/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
} // namespace

class DesktopRefreshBatchTests final : public QObject {
    Q_OBJECT

    static void verifyEvents(Delivery& delivery, const contract::RequestResult& result) {
        using namespace contract;
        const auto events = delivery.log->snapshot();
        std::size_t next{};
        unsigned terminals{};
        for (const auto& event : events) {
            if (auto* fact = std::get_if<SubscriptionRefreshFact>(&event.payload);
                fact && fact->requestId == result.requestId) {
                QVERIFY(next < result.refreshResults.size() && fact->batchId == result.batchId &&
                        fact->source == result.refreshResults[next] &&
                        fact->source.subscriptionId.value == next + 2 && event.catalogSnapshot &&
                        event.catalogSnapshot->eventSequence == event.eventSequence &&
                        event.eventSequence < result.eventSequence && !terminals);
                ++next;
            }
            if (auto* end = std::get_if<RequestResult>(&event.payload);
                end && end->requestId == result.requestId) {
                QCOMPARE(next, 3u);
                QCOMPARE(end->status, result.status);
                QVERIFY(end->eventSequence == result.eventSequence &&
                        end->refreshResults == result.refreshResults);
                ++terminals;
            }
        }
        QCOMPARE(next, 3u);
        QCOMPARE(terminals, 1u);
    }

    static void expire(DesktopRequests& sdk, contract::SdkInstanceId instance,
                       contract::RequestId batch) {
        using namespace contract;
        // 让 SDK 正常淘汰原结果。仅生成并释放临时预览，目录、来源和组上保留的恢复动作不变。
        for (std::uint64_t id = 1000; id < 1032; ++id) {
            const auto preview = session::read<ImportPreview>(
                sdk, PreviewImport{QueryId{id}, instance, "draft.invalid", 8080, "Draft"});
            QVERIFY(preview.token.valid());
            QVERIFY(
                session::submit(sdk, {instance, RequestId{id}, ReleaseImportPreview{preview.token}})
                    .accepted());
            QTRY_VERIFY(session::result(sdk, instance, id).status == RequestStatus::succeeded);
            if (session::result(sdk, instance, batch.value).status == RequestStatus::expired)
                return;
        }
        QFAIL("Batch result did not expire");
    }

private slots:
    void refreshBatch_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void refreshBatch() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("batch.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        LocalCatalog data{};
        QVERIFY(reader.readCatalog() == data);
        const std::string names[]{"Alpha", "Bravo", "Charlie"};
        const std::string hosts[]{"one.invalid", "two.invalid", "three.invalid"};
        const std::string urls[]{"https://a.invalid/list", "https://b.invalid/list",
                                 "https://c.invalid/list"};
        for (unsigned i = 0; i < 3; ++i) {
            const auto source =
                reader.protectSubscriptionSource(i + 2, urls[i], "DesktopTest", "", 500);
            QVERIFY(source);
            const auto previous = data.versions;
            data.versions = {i + 2, 2};
            data.selected = 2;
            data.nodes.push_back({i + 2, hosts[i], 8080, names[i] + " 01", i == 0});
            data.nodes.back().subscriptionId = i + 2;
            data.subscriptions.push_back({i + 2, names[i], 1700000000 + 86400 * i, *source});
            QCOMPARE(reader.saveCatalog({names[i], previous, data.versions}, data),
                     CommitState::Committed);
        }
        data.nodes.push_back({5, "127.0.0.1", 18181, "Local 01"});
        data.versions.catalogRevision = 5;
        QCOMPARE(reader.saveCatalog({"local", {4, 2}, data.versions}, data),
                 CommitState::Committed);
        const auto accept = [&](unsigned index, const std::string& suffix) {
            const auto saved = reader.readCatalog();
            QVERIFY(saved && saved->subscriptions.size() == 3 &&
                    saved->subscriptions[index].updatedAtUtc >
                        data.subscriptions[index].updatedAtUtc);
            ++data.versions.catalogRevision;
            data.nodes[index].name = names[index] + suffix;
            data.subscriptions[index].updatedAtUtc = saved->subscriptions[index].updatedAtUtc;
        };
        auto feed = std::make_shared<Sources>();
        foundation::DiagnosticBuffer diagnostics(8);
        DesktopRequests sdk(
            [] { return true; },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr, feed),
            {}, {}, {}, endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::immediate,
            {}, [&](SubscriptionId id, std::stop_token stop) { feed->afterSource(id, stop); });
        const auto unblock = qScopeGuard([&] {
            feed->boundary.release();
            feed->retry.release();
        });
        Delivery delivery(sdk);
        const QString refresh = english ? "Refresh all" : "全部更新";
        const QString cancel = english ? "Cancel refresh" : "取消更新";
        const QString failed = english ? "Update failed" : "更新失败";
        const QString skipped = english ? "Skipped" : "未执行";
        RequestId first;
        SdkInstanceId instance;
        {
            // 仅销毁首个视图，SDK 的生命周期延续到重建后的窗口关闭。
            DesktopBinding binding(
                {delivery, sdk, delivery}, diagnostics, [](DesktopLifecycle::Task done) { done(); },
                [] {});
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            QTRY_VERIFY(binding.synchronized() && action(window, refresh) && shows(window, data));
            instance = session::snapshot(sdk).sdkInstanceId;
            QVERIFY(capture(window, english, "ready"));
            QTest::mouseClick(action(window, refresh), Qt::LeftButton);
            QTRY_VERIFY(feed->atBoundary.load() && action(window, cancel));
            QCOMPARE(delivery.batches.size(), 1u);
            const auto& batch = delivery.batches.front();
            first = batch.requestId;
            const auto& command = std::get<RefreshAllNodeSubscriptions>(batch.payload);
            QVERIFY(batch.sdkInstanceId == instance && command.batchId.valid() &&
                    command.catalogRevision.value == 5 && command.runtimeRevision.value == 2);
            const auto original = session::result(sdk, instance, first.value);
            QVERIFY(original.validPending() && original.cancellable &&
                    original.batchId == command.batchId);
            QCOMPARE(feed->order.load(), 23u);
            accept(0, " 02");
            QVERIFY(reader.readCatalog() == data);
            QTRY_VERIFY(shows(window, data, failed, english ? "Pending" : "待更新"));
            QVERIFY(!refreshCell(window, 2).flags().testFlag(Qt::ItemIsEnabled));
            const auto mid = session::snapshot(sdk);
            QVERIFY(mid.catalogRevision.value == 6 && mid.runtimeRevision.value == 2 &&
                    mid.nodeGroups.size() == 4 && !mid.nodeGroups[0].lastRefresh &&
                    mid.nodeGroups[1].lastRefresh && mid.nodeGroups[2].lastRefresh &&
                    !mid.nodeGroups[3].lastRefresh);
            const auto conflicting = session::submit(
                sdk, {instance, RequestId{900},
                      RefreshNodeSubscription{SubscriptionId{3}, mid.catalogRevision,
                                              mid.runtimeRevision}});
            QVERIFY(!conflicting.accepted() && conflicting.error &&
                    conflicting.error->code == "REQUEST.BUSY");
            QVERIFY(capture(window, english, "mixed"));
            QTest::mouseClick(action(window, cancel), Qt::LeftButton);
            QTRY_VERIFY(feed->stopped.load() && delivery.log->missed());
            QCOMPARE(delivery.cancellations.size(), 1u);
            const auto& cancellation = delivery.cancellations.front();
            QVERIFY(cancellation.requestId != first &&
                    std::get<CancelRequest>(cancellation.payload).targetRequestId == first);
            QTRY_VERIFY(action(window, english ? "Cancelling" : "正在取消", false));
            QVERIFY(capture(window, english, "cancelling"));
            QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty());
            const auto result = session::result(sdk, instance, first.value);
            const auto cancelled = session::result(sdk, instance, cancellation.requestId.value);
            QVERIFY(result.validTerminal() &&
                    result.operationKind == OperationKind::refreshAllNodeSubscriptions &&
                    result.batchId == command.batchId && result.status == RequestStatus::failed &&
                    result.refreshResults.size() == 3 &&
                    result.refreshResults[0].refreshStatus == RefreshStatus::succeeded &&
                    result.refreshResults[1].refreshStatus == RefreshStatus::failed &&
                    result.refreshResults[1].recoveryAction == RecoveryAction::retry &&
                    result.refreshResults[2].refreshStatus == RefreshStatus::skipped);
            QVERIFY(cancelled.validTerminal() &&
                    cancelled.operationKind == OperationKind::cancelRequest &&
                    cancelled.status == RequestStatus::succeeded &&
                    cancelled.eventSequence > result.eventSequence);
            verifyEvents(delivery, result);
            QVERIFY(!QTest::currentTestFailed() && reader.readCatalog() == data &&
                    feed->order.load() == 23);
            window->hide();
        }
        expire(sdk, instance, first);
        if (QTest::currentTestFailed())
            return;
        const auto saved = session::snapshot(sdk);
        QVERIFY(saved.sdkInstanceId == instance && saved.nodeGroups.size() == 4 &&
                saved.pendingRequestIds.empty() && saved.nodeGroups[2].lastRefresh &&
                saved.nodeGroups[2].lastRefresh->recoveryAction == RecoveryAction::retry &&
                saved.nodeGroups[3].lastRefresh &&
                saved.nodeGroups[3].lastRefresh->refreshStatus == RefreshStatus::skipped &&
                std::ranges::find(saved.recentRequestResults, first, &RequestResult::requestId) ==
                    saved.recentRequestResults.end());
        delivery.firstWindow = false;
        bool released{};
        DesktopBinding binding(
            {delivery, sdk, delivery}, diagnostics,
            [&](DesktopLifecycle::Task done) { sdk.beginDesktopShutdown(std::move(done)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        QTRY_VERIFY(binding.synchronized() && shows(window, data, failed, skipped) &&
                    action(window, refresh));
        const auto retry = refreshCell(window, 2);
        QVERIFY(retry.flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(retry.data(Qt::AccessibleTextRole).toString(),
                 english ? "Bravo, retry refresh" : "Bravo，重试更新");
        QCOMPARE(feed->order.load(), 23u);
        QVERIFY(capture(window, english, "reopened"));
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        tree->setCurrentIndex(retry);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Return);
        QTRY_VERIFY(feed->retrying.load() &&
                    shows(window, data, english ? "Updating" : "更新中", skipped));
        QCOMPARE(delivery.singles.size(), 1u);
        const auto& single = delivery.singles.front();
        QVERIFY(std::get<RefreshNodeSubscription>(single.payload).subscriptionId ==
                    SubscriptionId{3} &&
                !refreshCell(window, 2).flags().testFlag(Qt::ItemIsEnabled) &&
                reader.readCatalog() == data);
        QVERIFY(capture(window, english, "retrying"));
        feed->retry.release();
        QTRY_VERIFY(action(window, refresh) && session::snapshot(sdk).catalogRevision.value == 7);
        accept(1, " 02");
        QTRY_VERIFY(shows(window, data, {}, skipped));
        QVERIFY(reader.readCatalog() == data && feed->order.load() == 233 &&
                session::result(sdk, instance, single.requestId.value).status ==
                    RequestStatus::succeeded);
        delivery.deliverLateResult();
        QCoreApplication::processEvents();
        QVERIFY(shows(window, data, {}, skipped) && capture(window, english, "retried"));
        QTest::mouseClick(action(window, refresh), Qt::LeftButton);
        QTRY_VERIFY(delivery.batches.size() == 2 && feed->order.load() == 233234 &&
                    action(window, refresh));
        const auto& again = delivery.batches.back();
        const auto complete = session::result(sdk, instance, again.requestId.value);
        QVERIFY(
            again.requestId != first && complete.validTerminal() &&
            complete.status == RequestStatus::succeeded &&
            complete.batchId !=
                std::get<RefreshAllNodeSubscriptions>(delivery.batches.front().payload).batchId &&
            complete.refreshResults.size() == 3);
        verifyEvents(delivery, complete);
        for (unsigned i = 0; i < 3; ++i)
            accept(i, " 03");
        QTRY_VERIFY(shows(window, data));
        const auto final = session::snapshot(sdk);
        QVERIFY(reader.readCatalog() == data && final.catalogRevision.value == 10 &&
                final.runtimeRevision.value == 2 && final.selectedNodeId == NodeId{2} &&
                !final.activeNodeId && !final.connectionEnabled && !feed->timedOut.load() &&
                delivery.singles.size() == 1 && delivery.cancellations.size() == 1);
        QVERIFY(capture(window, english, "completed"));
        qInfo() << "D11.3" << "read_order" << feed->order.load() << "batches"
                << delivery.batches.size() << "cancel" << delivery.cancellations.size() << "retry"
                << delivery.singles.size() << "catalog_revision" << final.catalogRevision.value
                << "runtime_revision" << final.runtimeRevision.value;
        QVERIFY(!window->close());
        QTRY_VERIFY(released);
    }
};

QTEST_MAIN(DesktopRefreshBatchTests)
#include "desktop-refresh-batch.e2e-tests.moc"
