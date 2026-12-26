// D07.3 · E2E-13。selectionRecovery 验证倒序预检、手动重新选择及丢失末条事件后的只读找回。
// 控制端和租约仅驻内存。临时 SQLite、命令回执、可靠序号和请求结果均由实际 SDK 产生。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "../support/window-delivery-probe.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
struct CountingStore final : LocalCatalogStore {
    explicit CountingStore(const std::filesystem::path& path) : store(path) {}
    sdk::adapters::SqliteCatalogStore store;
    std::atomic_uint saves{};
    std::optional<LocalCatalog> readCatalog() override { return store.readCatalog(); }
    std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
        return store.inspectCommit(id);
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        ++saves;
        return store.saveCatalog(write, candidate);
    }
};

struct SelectionDelivery final : contract::DesktopCommands, contract::DesktopEvents {
    explicit SelectionDelivery(DesktopRequests& sdk) : sdk(sdk) {}
    DesktopRequests& sdk;
    struct Selection {
        contract::RequestId id;
        contract::SelectNode target;
    };
    std::vector<Selection> submissions;
    struct Omission {
        std::atomic_uint64_t request{}, sequence{};
    };
    std::shared_ptr<Omission> omission = std::make_shared<Omission>();
    bool omitNext{};

    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (const auto* select = std::get_if<contract::SelectNode>(&command.payload)) {
            submissions.push_back({command.requestId, *select});
            // 在真实受理前指定请求，避免发布早于回执时误丢别的事件。
            if (std::exchange(omitNext, false))
                omission->request = command.requestId.value;
        }
        sdk.submitCommand(std::move(command), std::move(receive));
    }

    contract::Subscription
    subscribeToDesktopEvents(contract::SubscribeToDesktopEvents request,
                             std::function<void(contract::DesktopEvent)> receive) override {
        return sdk.subscribeToDesktopEvents(
            request,
            [state = omission, receive = std::move(receive)](contract::DesktopEvent event) {
                const auto* result = std::get_if<contract::RequestResult>(&event.payload);
                std::uint64_t unseen{};
                if (result && result->operationKind == contract::OperationKind::selectNode &&
                    result->status == contract::RequestStatus::succeeded &&
                    result->requestId.value == state->request.load() &&
                    state->sequence.compare_exchange_strong(unseen, event.eventSequence))
                    return;
                receive(std::move(event));
            });
    }
};

QAbstractButton* connectionButton(QWidget* window, const QString& name) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == name)
                return button;
    return nullptr;
}
} // namespace

class DesktopSelectionRecoveryTests final : public QObject {
    Q_OBJECT

private slots:
    void selectionRecovery_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void selectionRecovery() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("recovery.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        LocalCatalog expected{};
        QVERIFY(reader.readCatalog() == expected);
        const contract::NodeId a{2}, b{3}, c{4};
        const QStringList names{english ? "Frankfurt 01" : "法兰克福 01",
                                english ? "Paris 02" : "巴黎 02", english ? "Tokyo 03" : "东京 03"};
        for (int row = 0; row < names.size(); ++row) {
            const auto before = expected.versions;
            const auto id = ++expected.versions.catalogRevision;
            expected.nodes.push_back({id, "127.0.0.1", 18181 + row, names[row].toStdString()});
            if (!row) {
                expected.selected = id;
                ++expected.versions.runtimeRevision;
            }
            QCOMPARE(reader.saveCatalog({"seed-" + std::to_string(id), before, expected.versions},
                                        expected),
                     CommitState::Committed);
        }

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        runtime.pausePreflightNode = b.value;
        runtime.pauseWriteNode = b.value;
        auto database = std::make_unique<CountingStore>(path);
        const auto& saves = database->saves;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(database), nullptr, nullptr, nullptr,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        SelectionDelivery delivery(sdk);
        tests::WindowDeliveryProbe probe(sdk, sdk, delivery);
        bool released{};
        DesktopBinding binding(
            {delivery, probe, probe}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] {
            runtime.resumePreflight();
            runtime.resumeWrite();
        });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        QTRY_VERIFY(binding.synchronized() && node(window, 2).isValid());
        const auto power = [&] { return connectionButton(window, english ? "Connect" : "连接"); };
        const auto displayed = [&](int selected, bool enabled) {
            for (int row = 0; row < names.size(); ++row) {
                const auto index = node(window, row);
                if (index.data().toString() != names[row] ||
                    index.data(Qt::CheckStateRole).toInt() !=
                        (row == selected ? Qt::Checked : Qt::Unchecked))
                    return false;
            }
            return power() && power()->isChecked() && power()->isEnabled() == enabled &&
                   connectionButton(window, names[selected]);
        };
        const auto feedback = [&]() -> QString {
            for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
                if (label->isVisible())
                    return label->text();
            return {};
        };
        const auto selectC = [&] {
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree && tree->isVisible() && tree->isEnabled());
            const auto index = node(window, 2);
            const auto cell = tree->visualRect(index);
            QVERIFY(cell.isValid() && tree->indexAt(cell.center()) == index);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
        };
        const auto capture = [&](const QString& phase) {
            QCoreApplication::processEvents();
            const QString folder = QApplication::platformName() == "windows"
                                       ? "native-selection-recovery/"
                                       : "offscreen-selection-recovery/";
            qInfo() << "D07.3" << phase << "preflights" << runtime.preflights.load() << "writes"
                    << runtime.selectionWrites.load() << "saves" << saves.load() << "ui_selections"
                    << delivery.submissions.size();
            return tests::recordScreenshot(
                folder + (english ? "en-" : "zh-") + phase + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        QTRY_VERIFY(power() && power()->isEnabled());
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(displayed(0, true));
        const auto initial = session::snapshot(sdk);
        QVERIFY(initial.onlineSelectionAvailable && initial.runtimeGeneration &&
                initial.activeNodeId == a && initial.selectedNodeId == a);
        const auto instance = initial.sdkInstanceId;
        const contract::RequestId first{9001};
        const contract::SelectNode selectB{b, initial.catalogRevision, initial.runtimeRevision};
        QVERIFY(session::submit(sdk, {instance, first, selectB}).accepted());
        QTRY_COMPARE(runtime.preflightWaiting.load(), 1u);
        selectC();
        QTRY_VERIFY(runtime.finishedPreflights.load() == 1 &&
                    runtime.lastPreparedNode.load() == c.value);
        QCOMPARE(runtime.peakPreflights.load(), 2u);
        QCOMPARE(delivery.submissions.size(), 1u);
        const auto old = delivery.submissions.front();
        QVERIFY(old.target.nodeId == c && old.target.catalogRevision == initial.catalogRevision &&
                old.target.runtimeRevision == initial.runtimeRevision);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        QCOMPARE(saves.load(), 0u);
        QCOMPARE(runtime.request(), a.value);
        QVERIFY(displayed(0, false) && reader.readCatalog() == expected);
        QVERIFY(capture("prepared"));

        runtime.resumePreflight();
        QTRY_COMPARE(runtime.writeWaiting.load(), 1u);
        QCOMPARE(runtime.activeNode.load(), b.value);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(saves.load(), 0u);
        const auto pending = session::snapshot(sdk);
        QVERIFY(pending.pendingRequestIds.size() == 2 && pending.selectedNodeId == a &&
                pending.activeNodeId == a && pending.runtimeRevision == initial.runtimeRevision);
        QVERIFY(displayed(0, false) && reader.readCatalog() == expected);
        QVERIFY(capture("write-pending"));
        QElapsedTimer timer;
        timer.start();
        runtime.resumeWrite();
        const QString changed = english ? "Nodes changed. Select again." : "节点已变化，请重新选择";
        QTRY_VERIFY(displayed(1, true) && feedback() == changed);
        const auto confirmMs = timer.elapsed();
        const auto committed = session::result(sdk, instance, first.value);
        const auto rejected = session::result(sdk, instance, old.id.value);
        QVERIFY(committed.status == contract::RequestStatus::succeeded &&
                committed.targetNodeId == b && committed.eventSequence);
        QVERIFY(rejected.status == contract::RequestStatus::failed && rejected.targetNodeId == c &&
                rejected.error && rejected.error->code == "RUNTIME.STALE" &&
                rejected.eventSequence && *rejected.eventSequence > *committed.eventSequence);
        expected.selected = b.value;
        ++expected.versions.runtimeRevision;
        const auto onB = session::snapshot(sdk);
        QVERIFY(onB.pendingRequestIds.empty() && onB.selectedNodeId == b && onB.activeNodeId == b &&
                onB.runtimeRevision.value == expected.versions.runtimeRevision);
        QCOMPARE(delivery.submissions.size(), 1u);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(saves.load(), 1u);
        QCOMPARE(runtime.request(), b.value);
        QVERIFY(reader.readCatalog() == expected);
        QVERIFY(capture("reselect"));

        // 省去补读快照的近期结果，确保必须按原请求取回终态。只拦截手动重选的成功事件。
        const auto snapshots = probe.snapshots;
        const auto lookups = probe.lookups;
        probe.omitRecentResults = true;
        delivery.omitNext = true;
        timer.restart();
        selectC();
        QTRY_VERIFY(delivery.omission->sequence.load() != 0);
        const auto publishMs = timer.elapsed();
        QCOMPARE(delivery.submissions.size(), 2u);
        const auto retry = delivery.submissions.back();
        QVERIFY(retry.id != old.id && retry.target.nodeId == c &&
                retry.target.catalogRevision == onB.catalogRevision &&
                retry.target.runtimeRevision == onB.runtimeRevision);
        const auto onC = session::snapshot(sdk);
        QCOMPARE(delivery.omission->sequence.load(), onC.eventSequence);
        QCOMPARE(probe.counts->lastDelivered.load(), onB.eventSequence);
        QVERIFY(onC.pendingRequestIds.empty() && onC.selectedNodeId == c && onC.activeNodeId == c &&
                onC.runtimeGeneration == initial.runtimeGeneration &&
                onC.catalogRevision == initial.catalogRevision);
        expected.selected = c.value;
        ++expected.versions.runtimeRevision;
        QCOMPARE(onC.runtimeRevision.value, expected.versions.runtimeRevision);
        QCOMPARE(runtime.request(), c.value);
        QCOMPARE(runtime.selectionWrites.load(), 2u);
        QCOMPARE(saves.load(), 2u);
        QVERIFY(reader.readCatalog() == expected);
        QVERIFY(displayed(1, false) && feedback().isEmpty());
        QCOMPARE(probe.snapshots, snapshots);
        QCOMPARE(probe.lookups, lookups);
        QVERIFY(capture("missing"));

        QTRY_VERIFY_WITH_TIMEOUT(
            binding.synchronized() && displayed(2, true) && feedback().isEmpty(), 7000);
        const auto recoveryMs = timer.elapsed();
        QCOMPARE(probe.snapshots, snapshots + 1);
        QCOMPARE(probe.lookups, lookups + 1);
        QVERIFY(probe.queried == retry.id);
        const auto recovered = session::result(sdk, instance, retry.id.value);
        QVERIFY(recovered.status == contract::RequestStatus::succeeded &&
                recovered.targetNodeId == c && recovered.eventSequence == onC.eventSequence);
        QCOMPARE(session::snapshot(sdk).eventSequence, onC.eventSequence);
        QCOMPARE(delivery.submissions.size(), 2u);
        QCOMPARE(runtime.preflights.load(), 3u);
        QCOMPARE(runtime.selectionWrites.load(), 2u);
        QCOMPARE(saves.load(), 2u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QVERIFY(reader.readCatalog() == expected);
        QVERIFY(capture("recovered"));
        qInfo() << "D07.3" << "write_release_to_stale_ms" << confirmMs << "reselect_to_publish_ms"
                << publishMs << "reselect_to_recovery_ms" << recoveryMs << "snapshots"
                << probe.snapshots - snapshots << "lookups" << probe.lookups - lookups;
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
    }
};

QTEST_MAIN(DesktopSelectionRecoveryTests)
#include "desktop-selection-recovery.e2e-tests.moc"
