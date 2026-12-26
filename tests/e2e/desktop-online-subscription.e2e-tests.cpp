// D10.5 · E2E-20。onlineSubscription 用真实订阅解析与临时 SQLite 复核在线追加。
// 仅以受控样例提供网络内容，服务与租约均驻内存。目录提交、DPAPI 和窗口发布走正式路径。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
struct Publication {
    QSemaphore resume;
    std::atomic_uint saves{}, attempts{}, published{}, checks{};
    std::atomic_bool checking{}, timedOut{};
    CatalogWrite write{};

    void observe(CatalogPublicationStage stage) {
        if (stage == CatalogPublicationStage::beforePublish) {
            if (++attempts == 1)
                throw std::runtime_error("interrupt before publication");
        } else {
            ++published;
            // 已交付的可靠结果不能因观察方未收到确认而再发一次。
            throw std::runtime_error("lost publication acknowledgement");
        }
    }
};

class ObservedStore final : public LocalCatalogStore {
    sdk::adapters::SqliteCatalogStore store_;
    Publication& publication_;

public:
    ObservedStore(const std::filesystem::path& path, Publication& publication)
        : store_(path), publication_(publication) {}
    std::optional<LocalCatalog> readCatalog() override { return store_.readCatalog(); }
    std::optional<ProtectedAuthentication>
    protectAuthentication(const LocalNode& node, std::string_view user,
                          std::string_view password) override {
        return store_.protectAuthentication(node, user, password);
    }
    std::optional<ProtectedAuthentication>
    protectSubscriptionSource(std::uint64_t id, std::string_view url, std::string_view userAgent,
                              std::string_view filter, std::uint32_t limit) override {
        return store_.protectSubscriptionSource(id, url, userAgent, filter, limit);
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        if (++publication_.saves == 1)
            publication_.write = write;
        return store_.saveCatalog(write, candidate);
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
        if (publication_.attempts.load() && ++publication_.checks == 1) {
            publication_.checking = true;
            publication_.timedOut = !publication_.resume.tryAcquire(1, 10000);
            publication_.checking = false;
        }
        return store_.inspectCommit(id);
    }
};

struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sink) : delegate(sink) {}
    contract::DesktopCommands& delegate;
    std::vector<contract::RequestId> commits;
    std::optional<contract::RequestId> cancellation, cancelled;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::CommitImport>(command.payload))
            commits.push_back(command.requestId);
        if (const auto* cancel = std::get_if<contract::CancelRequest>(&command.payload)) {
            cancellation = command.requestId;
            cancelled = cancel->targetRequestId;
        }
        delegate.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* powerButton(QWidget* window, bool english) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == (english ? "Connect" : "连接"))
                return button;
    return nullptr;
}

bool capture(QWidget* widget, bool english, const QString& phase) {
    const QPointer<QWidget> target(widget);
    QCoreApplication::processEvents();
    if (!target || !target->isVisible())
        return false;
    const QString folder = QApplication::platformName() == "windows"
                               ? "native-online-subscription/"
                               : "offscreen-online-subscription/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}

bool disconnected(const contract::DesktopSnapshot& state) {
    return state.connectionState == contract::ConnectionState::off && !state.connectionEnabled &&
           state.proxyLeaseState == contract::ProxyLeaseState::none && !state.activeNodeId &&
           !state.runtimeGeneration && state.selectedNodeId == contract::NodeId{2};
}

class Feed final : public RemoteSourceReader {
public:
    std::atomic_uint calls{};
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        ++calls;
        if (stop.stop_requested())
            return RemoteReadFailure::Cancelled;
        if (source.url != "https://feed.invalid/list?key=private-test" ||
            source.userAgent != "DesktopTest")
            return RemoteReadFailure::InvalidInput;
        return std::string{
            "proxies:\n"
            "  - name: Excluded\n    type: http\n    server: studio.invalid\n    port: 8443\n"
            "  - {name: Edge One, type: socks5, server: one.invalid, port: 1080, username: user, "
            "password: fixture-secret}\n"
            "  - {name: Edge Two, type: http, server: two.invalid, port: 8080}\n"
            "  - {name: Edge Three, type: http, server: three.invalid, port: 8888}\n"};
    }
};

template <class T> T* field(QWidget* parent, const QString& name) {
    if (parent)
        for (auto* widget : parent->findChildren<T*>(name))
            if (widget->isVisible())
                return widget;
    return nullptr;
}

bool showsGroups(QWidget* window, const LocalCatalog& catalog) {
    auto* tree = field<QTreeView>(window, "nodeList");
    if (!tree || QApplication::activeModalWidget())
        return false;
    auto* model = tree->model();
    if (model->rowCount() != 2)
        return false;
    int row = 0;
    for (int group = 0; group < 2; ++group) {
        const auto parent = model->index(group, 0);
        const auto& saved = catalog.subscriptions[group];
        const auto time = QDateTime::fromSecsSinceEpoch(qint64(saved.updatedAtUtc))
                              .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (parent.data().toString() != QString::fromStdString(saved.name) ||
            parent.data(Qt::UserRole).toULongLong() != saved.id ||
            parent.data(Qt::UserRole + 1).toString() != time ||
            model->rowCount(parent) != group + 1)
            return false;
        for (int n = 0; n <= group; ++n) {
            const auto index = model->index(n, 0, parent);
            const auto& item = catalog.nodes[row++];
            if (item.subscriptionId != saved.id ||
                index.data().toString() != QString::fromStdString(item.name) ||
                index.data(Qt::UserRole).toULongLong() != item.id ||
                index.data(Qt::CheckStateRole).toInt() !=
                    (catalog.selected == item.id ? Qt::Checked : Qt::Unchecked))
                return false;
        }
    }
    return true;
}
} // namespace

class DesktopOnlineSubscriptionTests final : public QObject {
    Q_OBJECT

private slots:
    void onlineSubscription_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void onlineSubscription() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto file = directory.filePath("subscription.sqlite");
        const auto path = std::filesystem::path(file.toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        auto sealed =
            reader.protectSubscriptionSource(2, "https://archive.invalid/old", "", "", 500);
        QVERIFY(sealed);
        LocalCatalog original{{2, 2}, {{2, "127.0.0.1", 18181, "Frankfurt 01"}}, 2};
        original.nodes.front().subscriptionId = 2;
        original.subscriptions.push_back({2, "Pacific", 1700000000, std::move(*sealed)});
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, original.versions}, original),
                 CommitState::Committed);
        std::optional<LocalCatalog> stored;
        contract::SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer log(8);
            tests::ControlledSessionRuntime runtime;
            VerifiedSession verified{runtime};
            auto feed = std::make_shared<Feed>();
            Publication publication;
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(std::make_unique<ObservedStore>(path, publication),
                                                 nullptr, nullptr, feed, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); },
                [&](CatalogPublicationStage stage) { publication.observe(stage); }, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
            ObservedCommands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, log,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            const auto unblock = qScopeGuard([&] {
                runtime.resumeReload();
                publication.resume.release();
            });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            QTRY_VERIFY(binding.synchronized() &&
                        node(window, 0).data().toString() == "Frankfurt 01");
            const auto ready = [&](bool on) {
                auto* power = powerButton(window, english);
                return power && power->isEnabled() && power->isChecked() == on;
            };
            const auto feedback = [&]() -> QString {
                for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
                    if (label->isVisible())
                        return label->text();
                return {};
            };

            QTRY_VERIFY(ready(false));
            if (restart) {
                QTRY_VERIFY(showsGroups(window, *stored));
                const auto reopened = session::snapshot(sdk);
                QVERIFY(previous != reopened.sdkInstanceId && disconnected(reopened) &&
                        reopened.recentRequestResults.empty() &&
                        reopened.pendingRequestIds.empty());
                QVERIFY(reader.readCatalog() == stored && runtime.idle());
                QCOMPARE(feed->calls.load(), 0u);
                QCOMPARE(publication.saves.load(), 0u);
                QVERIFY(capture(window, english, "reopened"));
                QVERIFY(!window->close());
                QTRY_VERIFY(released);
                continue;
            }
            QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
            QTRY_VERIFY(ready(true));
            const auto initial = session::snapshot(sdk);
            const auto instance = initial.sdkInstanceId;
            const contract::NodeId selected{2};
            QVERIFY(initial.onlineSubscriptionAvailable && initial.runtimeGeneration &&
                    initial.selectedNodeId == selected && initial.activeNodeId == selected);
            const auto old = runtime.openRequest();
            const auto originalBinding = runtime.inspectReload({}).binding;
            QVERIFY(originalBinding.valid() &&
                    originalBinding.generation == initial.runtimeGeneration->value);
            const auto stillA = [&] {
                return runtime.generation.load() == originalBinding.generation &&
                       runtime.controlPort.load() == originalBinding.controlPort &&
                       runtime.httpPort.load() == originalBinding.httpPort &&
                       runtime.acquisitions.load() == 1 && runtime.restores.load() == 0 &&
                       old.request() == selected.value && runtime.request() == selected.value;
            };
            QVERIFY(stillA());
            auto* add = window->findChild<QToolButton*>("titleAdd");
            QVERIFY(add && add->isVisible() && add->isEnabled());

            previous = instance;
            QVERIFY(initial.nodeGroups.size() == 1 &&
                    initial.nodeGroups.front().updatedAtUtc == 1700000000);
            QVERIFY(capture(window, english, "connected"));
            QTest::mouseClick(add, Qt::LeftButton);
            const auto input = [&](const QString& key) { return field<QLineEdit>(window, key); };
            QTRY_VERIFY(input("subscriptionAddress"));
            QVERIFY(input("subscriptionRemark") && input("subscriptionFilter") &&
                    input("subscriptionLimit") && input("subscriptionUserAgent"));
            input("subscriptionRemark")->setText("Studio Lab");
            input("subscriptionFilter")->setText("Edge");
            input("subscriptionLimit")->setText("2");
            const auto summary = []() -> QWidget* {
                auto* dialog = QApplication::activeModalWidget();
                return dialog && dialog->objectName() == "subscriptionPreview" ? dialog : nullptr;
            };
            const auto saving = [&] {
                auto* button = field<QToolButton>(summary(), "confirmAction");
                return button && !button->isEnabled() &&
                       button->text() == (english ? "Saving…" : "保存中…");
            };
            const auto begin = [&](unsigned attempt) {
                QVERIFY(input("subscriptionAddress") && input("subscriptionUserAgent"));
                QVERIFY(input("subscriptionAddress")->text().isEmpty() &&
                        input("subscriptionUserAgent")->text().isEmpty());
                QVERIFY(input("subscriptionRemark")->text() == "Studio Lab" &&
                        input("subscriptionFilter")->text() == "Edge" &&
                        input("subscriptionLimit")->text() == "2");
                input("subscriptionAddress")->setText("https://feed.invalid/list?key=private-test");
                input("subscriptionUserAgent")->setText("DesktopTest");
                auto* preview = field<QToolButton>(window, "previewSubscription");
                QVERIFY(preview && preview->isEnabled());
                QTest::mouseClick(preview, Qt::LeftButton);
                QTRY_VERIFY(summary());
                QStringList labels;
                for (auto* label : summary()->findChildren<QLabel*>())
                    if (label->isVisible()) {
                        labels << label->text();
                        QVERIFY(!label->text().contains("private-test") &&
                                !label->text().contains(".invalid"));
                    }
                QVERIFY(labels.contains("Studio Lab") && labels.contains("2"));
                QCOMPARE(feed->calls.load(), attempt);
                QVERIFY(reader.readCatalog() == original && stillA());
                auto* save = field<QToolButton>(summary(), "confirmAction");
                QVERIFY(save && save->isEnabled() &&
                        save->accessibleName() == (english ? "Save" : "保存"));
                if (attempt == 1)
                    QVERIFY(capture(summary(), english, "preview"));
                QTest::mouseClick(save, Qt::LeftButton);
                QTRY_COMPARE(commands.commits.size(), attempt);
            };
            const auto unchanged = [&] {
                const auto state = session::snapshot(sdk);
                return state.catalogRevision == initial.catalogRevision &&
                       state.runtimeRevision == initial.runtimeRevision &&
                       state.runtimeGeneration == initial.runtimeGeneration &&
                       state.selectedNodeId == selected && state.activeNodeId == selected &&
                       state.nodeGroups.size() == 1 &&
                       state.nodeGroups.front().updatedAtUtc == 1700000000 &&
                       state.proxyLeaseState == contract::ProxyLeaseState::held && stillA();
            };

            runtime.reloadTimeout = true;
            begin(1);
            if (QTest::currentTestFailed())
                return;
            const QString failed =
                english ? "Could not add the subscription. Try again." : "添加订阅失败，请重试";
            QTRY_VERIFY(!summary() && feedback() == failed);
            const auto timeout = session::result(sdk, instance, commands.commits.front().value);
            QVERIFY(timeout.status == contract::RequestStatus::failed && timeout.error &&
                    timeout.error->code == "SERVICE.UNAVAILABLE");
            QVERIFY(unchanged() && reader.readCatalog() == original);
            QCOMPARE(runtime.reloadPreflights.load(), 1u);
            QCOMPARE(runtime.reloadWrites.load(), 0u);
            QCOMPARE(publication.saves.load(), 0u);
            QVERIFY(capture(window, english, "timeout"));

            runtime.reloadTimeout = false;
            runtime.pauseReloadReadback = true;
            begin(2);
            if (QTest::currentTestFailed())
                return;
            const auto cancel = [&] { return field<QToolButton>(summary(), "cancelAction"); };
            QTRY_VERIFY(runtime.reloadWaiting.load() && saving() && cancel() &&
                        cancel()->isEnabled() &&
                        feedback() == (english ? "Adding subscription" : "正在添加订阅"));
            QCOMPARE(runtime.loadedMembers.load(), 3u);
            QCOMPARE(runtime.reloadWrites.load(), 1u);
            QVERIFY(unchanged() && reader.readCatalog() == original);
            QVERIFY(capture(summary(), english, "reloading"));
            QTest::mouseClick(cancel(), Qt::LeftButton);
            QTRY_COMPARE(runtime.reloadWrites.load(), 2u);
            runtime.resumeReload();
            const QString cancelled = english ? "Subscription cancelled." : "已取消添加订阅";
            QTRY_VERIFY(!summary() && feedback() == cancelled);
            QVERIFY(commands.cancellation && commands.cancelled == commands.commits.back());
            QVERIFY(session::result(sdk, instance, commands.cancelled->value).status ==
                    contract::RequestStatus::cancelled);
            QVERIFY(session::result(sdk, instance, commands.cancellation->value).status ==
                    contract::RequestStatus::succeeded);
            QCOMPARE(runtime.loadedMembers.load(), 1u);
            QCOMPARE(runtime.loadedRevision.load(), original.versions.catalogRevision);
            QCOMPARE(publication.saves.load(), 0u);
            QVERIFY(unchanged() && reader.readCatalog() == original);
            QVERIFY(capture(window, english, "cancelled"));

            const auto earliest = std::uint64_t(QDateTime::currentSecsSinceEpoch());
            begin(3);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY(publication.checking.load() && saving());
            QCOMPARE(publication.saves.load(), 1u);
            QCOMPARE(publication.published.load(), 0u);
            QVERIFY(unchanged());
            const auto pending = commands.commits.back();
            QVERIFY(session::result(sdk, instance, pending.value).status ==
                    contract::RequestStatus::pending);
            stored = reader.readCatalog();
            QVERIFY(stored && stored->subscriptions.size() == 2 && stored->nodes.size() == 3 &&
                    stored->selected == original.selected &&
                    stored->versions.catalogRevision == 3 &&
                    stored->versions.runtimeRevision == 2 &&
                    stored->nodes.front() == original.nodes.front() &&
                    stored->subscriptions.front() == original.subscriptions.front());
            const auto& group = stored->subscriptions.back();
            QVERIFY(group.id == 3 && group.name == "Studio Lab" && !group.protectedSource.empty() &&
                    group.updatedAtUtc >= earliest &&
                    group.updatedAtUtc <= std::uint64_t(QDateTime::currentSecsSinceEpoch()));
            const auto& one = stored->nodes[1];
            const auto& two = stored->nodes[2];
            QVERIFY(one.id == 3 && one.subscriptionId == group.id && one.name == "Edge One" &&
                    one.passwordProtocol == LocalPasswordProtocol::Socks5 &&
                    !one.authentication.empty());
            QVERIFY(two.id == 4 && two.subscriptionId == group.id && two.name == "Edge Two" &&
                    two.passwordProtocol == LocalPasswordProtocol::Http &&
                    two.authentication.empty());
            const auto receipt = reader.inspectCommit(publication.write.changeId);
            QVERIFY(receipt && receipt->state == CommitState::Committed &&
                    receipt->write == publication.write &&
                    receipt->write.expected == original.versions &&
                    receipt->write.proposed == stored->versions);
            const auto blocked = session::submit(
                sdk,
                {instance, contract::RequestId{90},
                 contract::SelectNode{selected, initial.catalogRevision, initial.runtimeRevision}});
            QVERIFY(blocked.error && blocked.error->code == "REQUEST.BUSY");
            publication.resume.release();
            QTRY_VERIFY(showsGroups(window, *stored) && ready(true));
            const auto saved = session::snapshot(sdk);
            const auto result = session::result(sdk, instance, pending.value);
            QVERIFY(result.status == contract::RequestStatus::succeeded &&
                    result.operationKind == contract::OperationKind::commitImport &&
                    result.eventSequence == saved.eventSequence && saved.pendingRequestIds.empty());
            QCOMPARE(std::ranges::count(saved.recentRequestResults, pending,
                                        &contract::RequestResult::requestId),
                     1);
            QVERIFY(saved.nodeGroups.size() == 2 &&
                    saved.nodeGroups.front().updatedAtUtc == 1700000000 &&
                    saved.nodeGroups.back().updatedAtUtc == group.updatedAtUtc &&
                    saved.selectedNodeId == selected && saved.activeNodeId == selected &&
                    saved.runtimeGeneration == initial.runtimeGeneration &&
                    saved.runtimeRevision == initial.runtimeRevision &&
                    saved.catalogRevision.value == stored->versions.catalogRevision && stillA());
            const auto plan = runtime.inspectReload({});
            const std::vector<std::uint64_t> members{2, 3, 4};
            QVERIFY(plan.binding == originalBinding && plan.memberIds == members &&
                    plan.selectedId == selected.value && plan.activeNodeId == selected.value &&
                    plan.held && plan.ruleMode && plan.globalSelectsGroup &&
                    plan.finalMatchSelectsGroup && plan.requestSucceeded);
            QVERIFY(!publication.timedOut.load() && reader.readCatalog() == stored);
            QCOMPARE(publication.attempts.load(), 2u);
            QCOMPARE(publication.published.load(), 1u);
            QCOMPARE(publication.saves.load(), 1u);
            QCOMPARE(publication.checks.load(), 1u);
            QCOMPARE(runtime.reloadPreflights.load(), 3u);
            QCOMPARE(runtime.reloadWrites.load(), 3u);
            QCOMPARE(feed->calls.load(), 3u);
            QCOMPARE(commands.commits.size(), 3u);
            QVERIFY(capture(window, english, "appended"));
            QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
            QTRY_VERIFY(ready(false) && runtime.idle() && showsGroups(window, *stored));
            QVERIFY(disconnected(session::snapshot(sdk)) && !old.request());
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.restores.load(), 1u);
            QVERIFY(capture(window, english, "disconnected"));
            qInfo() << "D10.5" << "reads" << feed->calls.load() << "preflights"
                    << runtime.reloadPreflights.load() << "reloads_including_rollback"
                    << runtime.reloadWrites.load() << "saves" << publication.saves.load()
                    << "published" << publication.published.load() << "new_group_nodes"
                    << saved.nodeGroups.back().nodes.size();
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
        QFile database(file);
        QVERIFY(database.open(QIODevice::ReadOnly));
        const auto bytes = database.readAll();
        QVERIFY(!bytes.isEmpty() && !bytes.contains("feed.invalid") &&
                !bytes.contains("private-test") && !bytes.contains("DesktopTest") &&
                !bytes.contains("fixture-secret"));
    }
};

QTEST_MAIN(DesktopOnlineSubscriptionTests)
#include "desktop-online-subscription.e2e-tests.moc"
