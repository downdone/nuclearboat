// D07.5 · E2E-20。onlineAppend 用真实桌面和临时 SQLite 验证在线新增 HTTP 节点。
// 运行端与租约均受控。只在目录线程暂停只读核查，决策队列仍能处理停止与查询。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QComboBox>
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
#include <stdexcept>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::action;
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
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::CommitImport>(command.payload))
            commits.push_back(command.requestId);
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
    const QString folder = QApplication::platformName() == "windows" ? "native-online-append/"
                                                                     : "offscreen-online-append/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}

bool disconnected(const contract::DesktopSnapshot& state) {
    return state.connectionState == contract::ConnectionState::off && !state.connectionEnabled &&
           state.proxyLeaseState == contract::ProxyLeaseState::none && !state.activeNodeId &&
           !state.runtimeGeneration && state.selectedNodeId == contract::NodeId{2};
}
} // namespace

class DesktopOnlineAppendTests final : public QObject {
    Q_OBJECT

    static void exercise(bool english, bool stopBeforePublish) {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("append.sqlite").toStdWString());
        const QString a = english ? "Frankfurt 01" : "法兰克福 01";
        const QString b = english ? "Tokyo 02" : "东京 02";
        const LocalCatalog original{{2, 2}, {{2, "127.0.0.1", 18181, a.toStdString()}}, 2};
        auto appended = original;
        appended.nodes.push_back({3, "127.0.0.1", 18182, b.toStdString()});
        ++appended.versions.catalogRevision;
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, original.versions}, original),
                 CommitState::Committed);

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        Publication publication;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::make_unique<ObservedStore>(path, publication),
                                             nullptr, nullptr, nullptr, &runtime, &runtime),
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
        QTRY_VERIFY(binding.synchronized() && node(window, 0).data().toString() == a);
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
        const auto save = [&] { return action(window, english ? "Save" : "保存"); };
        const QString pending = english ? "Adding node" : "正在添加节点";
        QTRY_VERIFY(ready(false));
        QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
        QTRY_VERIFY(ready(true));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const contract::NodeId selected{2};
        QVERIFY(initial.onlineAppendAvailable && initial.runtimeGeneration &&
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
        if (!stopBeforePublish)
            QVERIFY(capture(window, english, "connected"));
        QTest::mouseClick(add, Qt::LeftButton);
        auto* type = window->findChild<QComboBox*>("nodeType");
        QPointer<QLineEdit> host = window->findChild<QLineEdit*>("httpServer");
        QPointer<QLineEdit> port = window->findChild<QLineEdit*>("httpPort");
        QPointer<QLineEdit> remark = window->findChild<QLineEdit*>("httpRemark");
        QVERIFY(type && host && port && remark);
        QVERIFY(type->count() == 1 && type->currentText() == "HTTP" && !type->isEnabled());
        host->setText("127.0.0.1");
        port->setText("18182");
        remark->setText(b);
        const auto confirm = [&](bool screenshot) {
            QTRY_VERIFY(save() && save()->isEnabled());
            QTest::mouseClick(save(), Qt::LeftButton);
            QTRY_VERIFY(QApplication::activeModalWidget());
            auto* preview = QApplication::activeModalWidget();
            QCOMPARE(preview->objectName(), "httpPreview");
            auto* submit = preview->findChild<QAbstractButton*>("confirmAction");
            QVERIFY(submit && submit->isEnabled() && submit->isVisible());
            if (screenshot)
                QVERIFY(capture(preview, english, "preview"));
            QTest::mouseClick(submit, Qt::LeftButton);
            QTRY_VERIFY(!QApplication::activeModalWidget());
        };

        if (!stopBeforePublish) {
            runtime.reloadTimeout = true;
            confirm(true);
            if (QTest::currentTestFailed())
                return;
            const QString failed =
                english ? "Could not add the node. Try again." : "添加节点失败，请重试";
            QTRY_VERIFY(feedback() == failed && save() && save()->isEnabled());
            QCOMPARE(commands.commits.size(), 1u);
            const auto result = session::result(sdk, instance, commands.commits.front().value);
            QVERIFY(result.status == contract::RequestStatus::failed && result.error &&
                    result.error->stage == "catalog" &&
                    result.error->code == "SERVICE.UNAVAILABLE");
            const auto kept = session::snapshot(sdk);
            QVERIFY(kept.runtimeGeneration == initial.runtimeGeneration &&
                    kept.selectedNodeId == selected && kept.activeNodeId == selected &&
                    kept.proxyLeaseState == contract::ProxyLeaseState::held &&
                    kept.catalogRevision == initial.catalogRevision &&
                    kept.runtimeRevision == initial.runtimeRevision);
            QCOMPARE(runtime.reloadPreflights.load(), 1u);
            QCOMPARE(runtime.reloadWrites.load(), 0u);
            QCOMPARE(publication.saves.load(), 0u);
            QVERIFY(stillA() && reader.readCatalog() == original);
            QVERIFY(host && port && remark && host->text() == "127.0.0.1" &&
                    port->text() == "18182" && remark->text() == b);
            QVERIFY(capture(window, english, "timeout"));
            runtime.reloadTimeout = false;
            runtime.pauseReloadReadback = true;
        }
        confirm(false);
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(commands.commits.size(), stopBeforePublish ? 1u : 2u);
        const auto id = commands.commits.back();
        if (!stopBeforePublish) {
            QVERIFY(commands.commits.front() != id);
            QTRY_VERIFY(runtime.reloadWaiting.load() && feedback() == pending);
            QCOMPARE(runtime.reloadWrites.load(), 1u);
            QCOMPARE(runtime.loadedMembers.load(), 2u);
            QCOMPARE(publication.saves.load(), 0u);
            QVERIFY(stillA() && reader.readCatalog() == original);
            QVERIFY(capture(window, english, "reloading"));
            runtime.resumeReload();
        }

        QTRY_VERIFY(publication.checking.load() && feedback() == pending);
        QCOMPARE(publication.saves.load(), 1u);
        QCOMPARE(publication.published.load(), 0u);
        QVERIFY(stillA() && reader.readCatalog() == appended);
        const auto receipt = reader.inspectCommit(publication.write.changeId);
        QVERIFY(receipt && receipt->state == CommitState::Committed &&
                receipt->write == publication.write &&
                receipt->write.expected == original.versions &&
                receipt->write.proposed == appended.versions);
        const auto held = session::snapshot(sdk);
        QVERIFY(held.catalogRevision == initial.catalogRevision &&
                held.runtimeRevision == initial.runtimeRevision && held.activeNodeId == selected &&
                held.nodeGroups.size() == 1 && held.nodeGroups.front().nodes.size() == 1);
        QVERIFY(session::result(sdk, instance, id.value).status ==
                contract::RequestStatus::pending);
        const auto blocked = session::submit(
            sdk,
            {instance, contract::RequestId{90},
             contract::SelectNode{selected, initial.catalogRevision, initial.runtimeRevision}});
        QVERIFY(blocked.error && blocked.error->code == "REQUEST.BUSY");
        const auto facts = runtime.inspectReload({});
        const std::vector<std::uint64_t> members{2, 3};
        QVERIFY(facts.binding == originalBinding && facts.memberIds == members &&
                facts.catalogRevision == appended.versions.catalogRevision &&
                facts.runtimeRevision == appended.versions.runtimeRevision &&
                facts.selectedId == selected.value && facts.activeNodeId == selected.value &&
                facts.loopbackOwned && facts.held && facts.ruleMode && facts.rejectFirst &&
                facts.globalSelectsGroup && facts.finalMatchSelectsGroup && facts.requestSucceeded);
        if (stopBeforePublish) {
            QVERIFY(session::submit(sdk, session::stop(instance, 91)).accepted());
            QTRY_VERIFY(runtime.idle() && disconnected(session::snapshot(sdk)));
            QVERIFY(session::result(sdk, instance, 91).status ==
                    contract::RequestStatus::succeeded);
            QVERIFY(session::result(sdk, instance, id.value).status ==
                    contract::RequestStatus::pending);
            QCOMPARE(publication.published.load(), 0u);
        } else {
            // 另一实例只读回已提交目录。不能代原实例补发命令或生成它的终态。
            DesktopRequests restart([] { return true; },
                                    std::make_unique<OfflineCatalog>(
                                        std::make_unique<sdk::adapters::SqliteCatalogStore>(path)));
            QTRY_VERIFY(session::snapshot(restart).catalogAvailable);
            const auto restored = session::snapshot(restart);
            QVERIFY(restored.sdkInstanceId != instance && disconnected(restored) &&
                    restored.nodeGroups.size() == 1 &&
                    restored.nodeGroups.front().nodes.size() == 2 &&
                    restored.nodeGroups.front().nodes.back().displayName == b.toStdString() &&
                    restored.recentRequestResults.empty() && restored.pendingRequestIds.empty());
            QVERIFY(session::result(restart, instance, id.value).status ==
                    contract::RequestStatus::instanceChanged);
        }
        publication.resume.release();
        QTRY_VERIFY(node(window, 1).data().toString() == b && ready(!stopBeforePublish));
        const auto final = session::snapshot(sdk);
        const auto result = session::result(sdk, instance, id.value);
        QVERIFY(result.operationKind == contract::OperationKind::commitImport &&
                result.status == contract::RequestStatus::succeeded &&
                result.eventSequence == final.eventSequence);
        QCOMPARE(
            std::ranges::count(final.recentRequestResults, id, &contract::RequestResult::requestId),
            1);
        QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QVERIFY(final.selectedNodeId == selected &&
                final.runtimeRevision == initial.runtimeRevision &&
                final.catalogRevision.value == appended.versions.catalogRevision &&
                final.pendingRequestIds.empty());
        QVERIFY(!publication.timedOut.load() && feedback().isEmpty());
        QCOMPARE(publication.attempts.load(), 2u);
        QCOMPARE(publication.published.load(), 1u);
        QCOMPARE(publication.checks.load(), 1u);
        QCOMPARE(publication.saves.load(), 1u);
        QCOMPARE(runtime.reloadPreflights.load(), stopBeforePublish ? 1u : 2u);
        QCOMPARE(runtime.reloadWrites.load(), 1u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        if (!stopBeforePublish) {
            QVERIFY(final.runtimeGeneration == initial.runtimeGeneration &&
                    final.activeNodeId == selected &&
                    final.proxyLeaseState == contract::ProxyLeaseState::held && stillA());
            QVERIFY(capture(window, english, "appended"));
            QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
            QTRY_VERIFY(ready(false) && runtime.idle());
            QVERIFY(capture(window, english, "disconnected"));
        }
        QVERIFY(disconnected(session::snapshot(sdk)) && runtime.idle() && !old.request());
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.restores.load(), 1u);
        QVERIFY(reader.readCatalog() == appended);
        qInfo() << "D07.5" << "stop_before_publication" << stopBeforePublish << "preflights"
                << runtime.reloadPreflights.load() << "reloads" << runtime.reloadWrites.load()
                << "saves" << publication.saves.load() << "attempts" << publication.attempts.load()
                << "published" << publication.published.load() << "acquisitions"
                << runtime.acquisitions.load();
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
    }

private slots:
    void onlineAppend_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void onlineAppend() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        exercise(english, false);
        if (!QTest::currentTestFailed())
            exercise(english, true);
    }
};

QTEST_MAIN(DesktopOnlineAppendTests)
#include "desktop-online-append.e2e-tests.moc"
