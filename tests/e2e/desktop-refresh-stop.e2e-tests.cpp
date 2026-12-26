// D11.2 · E2E-11、E2E-12。refreshStop 在受控重载后从真实窗口停止服务。
// 三次打开同一临时 SQLite 库，真实事务与 DPAPI，故障只在目录线程的保存及只读核查处暂停。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QLabel>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
namespace session = nuclearboat::tests::session;

namespace {
enum class Fault { rollback, receipt, publish };

struct Evidence {
    explicit Evidence(Fault fault) : fault(fault) {}
    const Fault fault;
    QSemaphore resume;
    std::atomic_bool waiting{}, timedOut{}, wrongChange{};
    std::atomic_uint writes{}, checks{}, attempts{}, published{}, sources{}, accounts{};
    CatalogWrite write{};
    std::optional<CommitReceipt> receipt;
    LocalCatalog candidate;

    void pause() {
        waiting = true;
        timedOut = !resume.tryAcquire(1, 15000);
        waiting = false;
    }

    void publish(CatalogPublicationStage stage) {
        if (stage == CatalogPublicationStage::beforePublish) {
            if (++attempts == 1 && fault == Fault::publish)
                throw std::runtime_error("interrupt the first publication");
        } else {
            ++published;
        }
    }
};

class InterruptedStore final : public LocalCatalogStore {
    sdk::adapters::SqliteCatalogStore store_;
    Evidence& evidence_;

public:
    InterruptedStore(const std::filesystem::path& path, Evidence& evidence)
        : store_(path), evidence_(evidence) {}
    std::optional<LocalCatalog> readCatalog() override { return store_.readCatalog(); }
    bool withSubscriptionSource(const LocalSubscription& source,
                                const SubscriptionSourceReceiver& receive) override {
        ++evidence_.sources;
        return store_.withSubscriptionSource(source, receive);
    }
    bool withSubscriptionAccount(const LocalNode& node,
                                 const std::function<void(std::string_view)>& receive) override {
        ++evidence_.accounts;
        return store_.withSubscriptionAccount(node, receive);
    }
    std::optional<ProtectedAuthentication>
    protectAuthentication(const LocalNode& node, std::string_view user,
                          std::string_view password) override {
        return store_.protectAuthentication(node, user, password);
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        if (++evidence_.writes != 1)
            return CommitState::NotCommitted;
        evidence_.write = write;
        evidence_.candidate = candidate;
        if (evidence_.fault == Fault::rollback) {
            // 已更新组时间且已重写第一行后，最后一行触发 M22 校验失败，验证整个事务回滚。
            auto invalid = candidate;
            if (!invalid.nodes.empty())
                invalid.nodes.back().name.clear();
            const auto result = store_.saveCatalog(write, invalid);
            evidence_.receipt = store_.inspectCommit(write.changeId);
            evidence_.pause();
            return result;
        }
        const auto result = store_.saveCatalog(write, candidate);
        return evidence_.fault == Fault::receipt && result == CommitState::Committed
                   ? CommitState::Unknown
                   : result;
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
        if (id != evidence_.write.changeId)
            evidence_.wrongChange = true;
        const auto check = ++evidence_.checks;
        if (evidence_.fault == Fault::receipt && check == 1)
            return {}; // 首次核查仍无结论，后续独立恢复只认原变更。
        if ((evidence_.fault == Fault::receipt && check == 2) ||
            (evidence_.fault == Fault::publish && check == 1))
            evidence_.pause();
        return store_.inspectCommit(id);
    }
};

struct Feed final : RemoteSourceReader {
    explicit Feed(bool last) : last(last) {}
    const bool last;
    std::atomic_uint reads{};
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (++reads != 1 || source.url != "https://feed.invalid/list" ||
            source.userAgent != "DesktopTest" || stop.stop_requested())
            return RemoteReadFailure::Unavailable;
        std::string body = "proxies:\n  - {name: ";
        body += last ? "Edge West" : "Edge North";
        body += ", type: http, server: one.invalid, port: 8080, username: demo, password: "
                "fixture-new}\n"
                "  - {name: Edge Two, type: socks5, server: two.invalid, port: 1080}\n";
        if (last)
            body += "  - {name: Edge Three, type: http, server: three.invalid, port: 8081}\n";
        return body;
    }
};

struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sink) : sink(sink) {}
    contract::DesktopCommands& sink;
    std::vector<contract::RequestId> refreshes, stops;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::RefreshNodeSubscription>(command.payload))
            refreshes.push_back(command.requestId);
        if (command.isStop())
            stops.push_back(command.requestId);
        sink.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* control(QWidget* window, const QString& name) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == name)
                return button;
    return nullptr;
}

bool shows(QWidget* window, const LocalCatalog& data, const QString& status = {}) {
    auto* tree = window->findChild<QTreeView*>("nodeList");
    if (!tree || !tree->isVisible() || data.subscriptions.size() != 1)
        return false;
    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
        if (label->isVisible() && !label->text().isEmpty())
            return false;
    const auto* model = tree->model();
    const auto group = model->index(0, 0);
    auto subtitle = QDateTime::fromSecsSinceEpoch(qint64(data.subscriptions.front().updatedAtUtc))
                        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (!status.isEmpty())
        subtitle += " · " + status;
    if (model->rowCount() != 1 || model->rowCount(group) != int(data.nodes.size()) ||
        group.data().toString() != "Pacific" || group.data(Qt::UserRole).toULongLong() != 2 ||
        group.data(Qt::UserRole + 1).toString() != subtitle)
        return false;
    int row{};
    for (const auto& item : data.nodes) {
        const auto index = model->index(row++, 0, group);
        if (index.data().toString() != QString::fromStdString(item.name) ||
            index.data(Qt::UserRole).toULongLong() != item.id ||
            index.data(Qt::UserRole + 2).toBool() != item.favorite ||
            index.data(Qt::CheckStateRole).toInt() !=
                (item.id == data.selected ? Qt::Checked : Qt::Unchecked))
            return false;
    }
    return true;
}

bool disconnected(const contract::DesktopSnapshot& state) {
    return state.connectionState == contract::ConnectionState::off && !state.connectionEnabled &&
           state.proxyLeaseState == contract::ProxyLeaseState::none && !state.activeNodeId &&
           !state.runtimeGeneration && !state.connectedAtUnixMs &&
           state.selectedNodeId == contract::NodeId{2};
}
} // namespace

class DesktopRefreshStopTests final : public QObject {
    Q_OBJECT

    static void exercise(bool english, const std::filesystem::path& path, LocalCatalog& data,
                         Fault fault) {
        const bool rollback = fault == Fault::rollback;
        const bool lost = fault == Fault::receipt;
        const bool publication = fault == Fault::publish;
        const QString name = rollback ? "rollback" : lost ? "receipt" : "publish";
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == data);
        foundation::DiagnosticBuffer diagnostics(8);
        tests::ControlledSessionRuntime runtime;
        for (const auto& node : data.nodes)
            runtime.initialMembers.push_back(node.id);
        VerifiedSession verified{runtime};
        Evidence evidence(fault);
        auto feed = std::make_shared<Feed>(publication);
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::make_unique<InterruptedStore>(path, evidence),
                                             nullptr, nullptr, feed, &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage stage) { evidence.publish(stage); }, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        ObservedCommands commands(sdk);
        bool released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, diagnostics,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] { evidence.resume.release(); });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto ready = [&](bool on) {
            auto* button = power();
            return button && button->isEnabled() && button->isChecked() == on;
        };
        const auto capture = [&](const QString& phase) {
            QCoreApplication::processEvents();
            const QString folder = QApplication::platformName() == "windows"
                                       ? "native-refresh-stop/"
                                       : "offscreen-refresh-stop/";
            return tests::recordScreenshot(
                folder + (english ? "en-" : "zh-") + name + "-" + phase + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        QTRY_VERIFY(binding.synchronized() && ready(false) && shows(window, data));
        QVERIFY(runtime.idle() && disconnected(session::snapshot(sdk)) && !feed->reads.load());
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true));
        const auto online = session::snapshot(sdk);
        const auto instance = online.sdkInstanceId;
        const contract::NodeId selected{2};
        QVERIFY(online.subscriptionRefreshAvailable && online.runtimeGeneration &&
                online.activeNodeId == selected && online.selectedNodeId == selected);
        const auto old = runtime.openRequest();
        const auto bindingBefore = runtime.inspectReload({}).binding;
        QVERIFY(bindingBefore.valid() &&
                bindingBefore.generation == online.runtimeGeneration->value);
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree && tree->isVisible());
        const auto icon = tree->model()->index(0, 1);
        const auto box = tree->visualRect(icon);
        QVERIFY(box.isValid() && tree->indexAt(box.center()) == icon &&
                icon.flags().testFlag(Qt::ItemIsEnabled));
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, box.center());
        const QString progress =
            lost ? (english ? "Checking" : "正在核查") : (english ? "Updating" : "更新中");
        QTRY_VERIFY(evidence.waiting.load() && ready(true) && shows(window, data, progress));
        QCOMPARE(commands.refreshes.size(), 1u);
        const auto refresh = commands.refreshes.front();
        const auto before = session::snapshot(sdk);
        QVERIFY(before.catalogRevision == online.catalogRevision &&
                before.runtimeRevision == online.runtimeRevision &&
                before.runtimeGeneration == online.runtimeGeneration &&
                before.activeNodeId == selected &&
                before.proxyLeaseState == contract::ProxyLeaseState::held);
        const auto pending = session::result(sdk, instance, refresh.value);
        if (lost) {
            QVERIFY(pending.status == contract::RequestStatus::failed && pending.error &&
                    pending.error->code == "RUNTIME.UNCONFIRMED" && before.catalogVerification &&
                    before.catalogVerification->requestId == refresh &&
                    before.catalogVerification->status == contract::CatalogCommitStatus::checking);
        } else {
            QCOMPARE(pending.status, contract::RequestStatus::pending);
        }
        const auto& candidate = evidence.candidate;
        const auto& write = evidence.write;
        QVERIFY(!write.changeId.empty() && write.expected == data.versions &&
                write.proposed == candidate.versions &&
                candidate.versions.catalogRevision == data.versions.catalogRevision + 1 &&
                candidate.versions.runtimeRevision == data.versions.runtimeRevision &&
                candidate.selected == data.selected &&
                candidate.nodes.size() == data.nodes.size() + 1 &&
                candidate.nodes.front().id == 2 && candidate.nodes.front().favorite &&
                candidate.nodes.front().name == (publication ? "Edge West" : "Edge North") &&
                candidate.subscriptions.size() == 1 &&
                candidate.subscriptions.front().updatedAtUtc >
                    data.subscriptions.front().updatedAtUtc &&
                candidate.subscriptions.front().protectedSource ==
                    data.subscriptions.front().protectedSource);
        const auto persisted = rollback ? data : candidate;
        QVERIFY(reader.readCatalog() == persisted);
        const auto receipt = reader.inspectCommit(write.changeId);
        if (rollback) {
            QVERIFY(!receipt && evidence.receipt && evidence.receipt->write == write &&
                    evidence.receipt->state == CommitState::NotCommitted);
        } else {
            QVERIFY(receipt && receipt->write == write && receipt->state == CommitState::Committed);
        }
        const auto facts = runtime.inspectReload({});
        std::vector<std::uint64_t> members;
        for (const auto& item : candidate.nodes)
            members.push_back(item.id);
        QVERIFY(facts.binding == bindingBefore && facts.memberIds == members && facts.held &&
                facts.loopbackOwned && facts.activeNodeId == 2 && facts.selectedId == 2 &&
                facts.requestSucceeded && facts.catalogRevision == write.proposed.catalogRevision &&
                facts.runtimeRevision == write.expected.runtimeRevision &&
                runtime.liveServices.load() == 1 && runtime.liveGuards.load() == 1 &&
                runtime.request() == 2 && old.request() == 2);
        QCOMPARE(evidence.published.load(), 0u);
        QVERIFY(capture("ready"));

        QElapsedTimer timer;
        timer.start();
        if (lost) {
            window->activateWindow();
            tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            tree->setFocus();
            QTRY_VERIFY(tree->hasFocus());
            QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
        } else {
            QTest::mouseClick(power(), Qt::LeftButton);
        }
        QTRY_COMPARE(commands.stops.size(), 1u);
        const auto stop = commands.stops.front();
        QVERIFY(stop != refresh);
        if (publication) {
            // 只余发布修复时可先停服务，目录仍显示旧组，不能点亮新连接。
            QTRY_VERIFY(runtime.idle() && disconnected(session::snapshot(sdk)) && power() &&
                        !power()->isChecked());
            QVERIFY(!old.request() && !runtime.request());
            QCOMPARE(session::result(sdk, instance, stop.value).status,
                     contract::RequestStatus::succeeded);
            QCOMPARE(session::result(sdk, instance, refresh.value).status,
                     contract::RequestStatus::pending);
        } else {
            // 保存结果或补偿资格未明，保留运行引用直到原写入交回控制权。
            QTRY_VERIFY(power() && !power()->isEnabled() &&
                        control(window, english ? "Disconnecting" : "正在断开"));
            QTRY_COMPARE(session::result(sdk, instance, stop.value).status,
                         contract::RequestStatus::pending);
            QVERIFY(!runtime.restores.load() && !runtime.stops.load() && runtime.held.load() &&
                    runtime.request() == 2 && old.request() == 2);
        }
        QVERIFY(evidence.waiting.load() && shows(window, data, progress));
        QVERIFY(capture("stop"));
        evidence.resume.release();
        const QString status = rollback ? (english ? "Update failed" : "更新失败") : "";
        QTRY_VERIFY(runtime.idle() && ready(false) && shows(window, persisted, status));
        const auto final = session::snapshot(sdk);
        const auto result = session::result(sdk, instance, refresh.value);
        const auto stopped = session::result(sdk, instance, stop.value);
        QVERIFY(stopped.validTerminal() && stopped.status == contract::RequestStatus::succeeded &&
                stopped.operationKind == contract::OperationKind::setConnectionEnabled &&
                !stopped.targetNodeId && result.validTerminal() &&
                result.operationKind == contract::OperationKind::refreshNodeSubscription &&
                result.refreshResults.size() == 1 &&
                result.refreshResults.front().subscriptionId == contract::SubscriptionId{2});
        if (lost) {
            QVERIFY(result.status == contract::RequestStatus::failed &&
                    result.eventSequence == pending.eventSequence &&
                    result.refreshResults.front().refreshStatus ==
                        contract::RefreshStatus::checking &&
                    final.catalogVerification && final.catalogVerification->requestId == refresh &&
                    final.catalogVerification->status == contract::CatalogCommitStatus::committed);
        } else if (rollback) {
            QVERIFY(result.status == contract::RequestStatus::failed && result.error &&
                    result.error->code == "SERVICE.UNAVAILABLE" &&
                    result.refreshResults.front().refreshStatus == contract::RefreshStatus::failed);
        } else {
            QVERIFY(result.status == contract::RequestStatus::succeeded &&
                    result.eventSequence > stopped.eventSequence);
        }
        for (const auto id : {refresh, stop})
            QCOMPARE(std::ranges::count(final.recentRequestResults, id,
                                        &contract::RequestResult::requestId),
                     1);
        QVERIFY(disconnected(final) && final.catalogAvailable && final.pendingRequestIds.empty() &&
                final.catalogRevision.value == persisted.versions.catalogRevision &&
                final.runtimeRevision == online.runtimeRevision && final.nodeGroups.size() == 1 &&
                final.nodeGroups.front().updatedAtUtc ==
                    persisted.subscriptions.front().updatedAtUtc &&
                final.nodeGroups.front().nodes.size() == persisted.nodes.size());
        QVERIFY(reader.readCatalog() == persisted && !old.request() && !runtime.request());
        QVERIFY(!evidence.timedOut.load() && !evidence.wrongChange.load());
        QCOMPARE(evidence.sources.load(), 1u);
        QCOMPARE(evidence.accounts.load(), 1u);
        QCOMPARE(feed->reads.load(), 1u);
        QCOMPARE(evidence.writes.load(), 1u);
        QCOMPARE(evidence.checks.load(), rollback ? 0u : lost ? 2u : 1u);
        QCOMPARE(evidence.attempts.load(), publication ? 2u : 0u);
        QCOMPARE(evidence.published.load(), publication ? 1u : 0u);
        QCOMPARE(runtime.reloadWrites.load(), 1u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.restores.load(), 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.guardChecks.load(), 1u);
        QVERIFY(capture("settled"));
        qInfo() << "D11.2" << name << "change_id_verified" << true << "checks"
                << evidence.checks.load() << "revision" << final.catalogRevision.value
                << "runtime_revision" << final.runtimeRevision.value << "updated_at"
                << final.nodeGroups.front().updatedAtUtc << "reloads" << runtime.reloadWrites.load()
                << "stops" << runtime.stops.load() << "stop_to_settled_ms" << timer.elapsed();
        QCOMPARE(commands.stops.size(), 1u);
        QCOMPARE(commands.refreshes.size(), 1u);
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        data = persisted;
    }

private slots:
    void refreshStop_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void refreshStop() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("stop.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        const auto source =
            store.protectSubscriptionSource(2, "https://feed.invalid/list", "DesktopTest", "", 500);
        LocalCatalog data{{2, 2}, {{2, "one.invalid", 8080, "Edge One", true}}, 2};
        data.nodes.front().subscriptionId = 2;
        const auto auth = store.protectAuthentication(data.nodes.front(), "demo", "fixture-old");
        QVERIFY(auth && source);
        data.nodes.front().authentication = *auth;
        data.subscriptions.push_back({2, "Pacific", 1700000000, *source});
        QCOMPARE(store.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        for (const auto fault : {Fault::rollback, Fault::receipt, Fault::publish}) {
            exercise(english, path, data, fault);
            if (QTest::currentTestFailed())
                return;
        }
        DesktopRequests restart([] { return true; },
                                std::make_unique<OfflineCatalog>(
                                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path)));
        QTRY_VERIFY(session::snapshot(restart).catalogAvailable);
        const auto restored = session::snapshot(restart);
        QVERIFY(disconnected(restored) && restored.pendingRequestIds.empty() &&
                restored.catalogRevision.value == data.versions.catalogRevision &&
                restored.nodeGroups.size() == 1 && restored.nodeGroups.front().nodes.size() == 3 &&
                restored.nodeGroups.front().updatedAtUtc ==
                    data.subscriptions.front().updatedAtUtc &&
                store.readCatalog() == data);
    }
};

QTEST_MAIN(DesktopRefreshStopTests)
#include "desktop-refresh-stop.e2e-tests.moc"
