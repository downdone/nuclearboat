// D11.4 · E2E-21。replaceSource 从在线批次失败进入订阅详情，只替换目标组的受保护来源。
// 真实窗口、SDK、临时 SQLite 和 DPAPI。外部来源、服务、租约受控，敏感样例不写入报告。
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
namespace session = nuclearboat::tests::session;

namespace {
constexpr auto originalUrl = "https://old-source.invalid/feed?key=private-previous";
constexpr auto otherUrl = "https://other-source.invalid/feed?key=private-other";
constexpr auto badUrl = "https://bad-source.invalid/feed?key=private-unavailable";
constexpr auto newUrl = "https://new-source.invalid/feed?key=private-replacement";
constexpr auto userAgent = "DesktopPrivateAgent";

struct Sources final : RemoteSourceReader {
    std::atomic_uint oldReads{}, otherReads{}, badReads{}, newReads{};
    std::atomic_bool unexpected{};

    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (stop.stop_requested())
            return RemoteReadFailure::Cancelled;
        if (source.url == otherUrl && source.userAgent.empty()) {
            ++otherReads;
            return RemoteReadFailure::Unavailable;
        }
        if (source.userAgent == userAgent) {
            if (source.url == originalUrl) {
                ++oldReads;
                return RemoteReadFailure::Unavailable;
            }
            if (source.url == badUrl) {
                ++badReads;
                return RemoteReadFailure::Unavailable;
            }
            if (source.url == newUrl) {
                const auto number = ++newReads;
                // 原筛选排除第一条，原上限仅保留第二条。确认不应重新下载。
                const std::string name = number == 4 ? "Edge South" : "Edge North";
                return "proxies:\n"
                       "  - {name: Excluded, type: http, server: excluded.invalid, port: 8181}\n"
                       "  - {name: " +
                       name +
                       ", type: http, server: one.invalid, port: 8080}\n"
                       "  - {name: Edge Extra, type: http, server: extra.invalid, port: 8081}\n";
            }
        }
        unexpected = true;
        return RemoteReadFailure::InvalidInput;
    }
};

struct Commands final : contract::DesktopCommands {
    explicit Commands(DesktopRequests& sdk) : sdk(sdk) {}
    DesktopRequests& sdk;
    std::vector<contract::DesktopCommand> replacements, releases;
    unsigned imports{};
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::ReplaceNodeSubscriptionSource>(command.payload))
            replacements.push_back(command);
        if (std::holds_alternative<contract::ReleaseImportPreview>(command.payload))
            releases.push_back(command);
        if (std::holds_alternative<contract::CommitImport>(command.payload))
            ++imports;
        sdk.submitCommand(std::move(command), std::move(receive));
    }
};

template <class T> T* field(QWidget* parent, const QString& name) {
    if (parent)
        for (auto* item : parent->findChildren<T*>(name))
            if (item->isVisible())
                return item;
    return nullptr;
}

QWidget* dialog(const QString& name) {
    auto* active = QApplication::activeModalWidget();
    return active && active->isVisible() && active->objectName() == name ? active : nullptr;
}

bool safeText(const QString& value) {
    return !value.contains("-source.invalid") && !value.contains("private-") &&
           !value.contains(userAgent);
}

bool publicSurface(QWidget* widget) {
    if (!widget || !widget->isVisible() || !safeText(widget->windowTitle()))
        return false;
    for (auto* item : widget->findChildren<QWidget*>()) {
        if (!item->isVisible())
            continue;
        if (!safeText(item->accessibleName()) || !safeText(item->accessibleDescription()) ||
            !safeText(item->toolTip()) || !safeText(item->statusTip()))
            return false;
        if (auto* label = qobject_cast<QLabel*>(item); label && !safeText(label->text()))
            return false;
        if (auto* button = qobject_cast<QAbstractButton*>(item);
            button && !safeText(button->text()))
            return false;
        if (auto* input = qobject_cast<QLineEdit*>(item); input && !safeText(input->text()))
            return false;
    }
    return true;
}

bool capture(QWidget* widget, bool english, const QString& phase) {
    const QPointer<QWidget> target(widget);
    QCoreApplication::processEvents();
    if (!publicSurface(target))
        return false;
    const QString folder = QApplication::platformName() == "windows" ? "native-replace-source/"
                                                                     : "offscreen-replace-source/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}

QModelIndex cell(QWidget* window, int column) {
    auto* tree = field<QTreeView>(window, "nodeList");
    return tree ? tree->model()->index(0, column) : QModelIndex{};
}

bool shows(QWidget* window, const LocalCatalog& data, const QString& pacific,
           const QString& studio) {
    const auto* model = cell(window, 0).model();
    if (!model || model->rowCount() != 2 || QApplication::activeModalWidget())
        return false;
    if (auto* notice = field<QLabel>(window, "catalogFeedback");
        notice && !notice->text().isEmpty())
        return false;
    for (int i = 0; i < 2; ++i) {
        const auto group = model->index(i, 0);
        const auto node = model->index(0, 0, group);
        const auto& saved = data.subscriptions[i];
        const auto& member = data.nodes[i];
        auto time = QDateTime::fromSecsSinceEpoch(qint64(saved.updatedAtUtc))
                        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        const auto& status = i ? studio : pacific;
        if (!status.isEmpty())
            time += " · " + status;
        if (group.data(Qt::UserRole).toULongLong() != saved.id ||
            group.data().toString() != QString::fromStdString(saved.name) ||
            group.data(Qt::UserRole + 1).toString() != time || model->rowCount(group) != 1 ||
            node.data(Qt::UserRole).toULongLong() != member.id ||
            node.data().toString() != QString::fromStdString(member.name) ||
            node.data(Qt::UserRole + 2).toBool() != member.favorite ||
            node.data(Qt::CheckStateRole).toInt() !=
                (member.id == data.selected ? Qt::Checked : Qt::Unchecked))
            return false;
    }
    return true;
}
} // namespace

class DesktopReplaceSourceTests final : public QObject {
    Q_OBJECT

private slots:
    void replaceSource_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void replaceSource() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto file = directory.filePath("replace.sqlite");
        const auto path = std::filesystem::path(file.toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const auto original =
            reader.protectSubscriptionSource(2, originalUrl, userAgent, "Edge", 1);
        const auto other = reader.protectSubscriptionSource(3, otherUrl, "", "", 500);
        QVERIFY(original && other);
        LocalCatalog data{{2, 2}, {{2, "one.invalid", 8080, "Edge One", true}}, 2};
        data.nodes.front().subscriptionId = 2;
        data.subscriptions.push_back({2, "Pacific", 1700000000, *original});
        QCOMPARE(reader.saveCatalog({"first", {1, 1}, data.versions}, data),
                 CommitState::Committed);
        data.versions.catalogRevision = 3;
        data.nodes.push_back({3, "two.invalid", 8081, "Studio One"});
        data.nodes.back().subscriptionId = 3;
        data.subscriptions.push_back({3, "Studio", 1700100000, *other});
        QCOMPARE(reader.saveCatalog({"other", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        const auto persisted = [&](std::string_view expected) {
            const auto saved = reader.readCatalog();
            if (saved != data)
                return false;
            bool matches{};
            return reader.withSubscriptionSource(saved->subscriptions.front(), [&](auto url,
                                                                                   auto agent,
                                                                                   auto filter,
                                                                                   auto limit) {
                matches = url == expected && agent == userAgent && filter == "Edge" && limit == 1;
            }) && matches;
        };
        QVERIFY(persisted(originalUrl));

        foundation::DiagnosticBuffer diagnostics(8);
        tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified{runtime};
        auto feed = std::make_shared<Sources>();
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr, feed,
                &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        Commands commands(sdk);
        bool released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, diagnostics,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] { runtime.resumeReload(); });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        const auto power = [&]() -> QAbstractButton* {
            for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
                for (auto* button : controls->findChildren<QAbstractButton*>())
                    if (button->isVisible() &&
                        button->accessibleName() == (english ? "Connect" : "连接"))
                        return button;
            return nullptr;
        };
        const auto ready = [&](bool on) {
            auto* button = power();
            return button && button->isEnabled() && button->isChecked() == on;
        };
        const QString failed = english ? "Update failed" : "更新失败";
        const QString updating = english ? "Updating" : "更新中";
        QTRY_VERIFY(binding.synchronized() && ready(false) && shows(window, data, {}, {}));
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true));
        const auto online = session::snapshot(sdk);
        const auto instance = online.sdkInstanceId;
        const NodeId selected{2};
        QVERIFY(online.runtimeGeneration && online.selectedNodeId == selected &&
                online.activeNodeId == selected && online.onlineSubscriptionAvailable &&
                online.subscriptionRefreshAvailable);
        const auto old = runtime.openRequest();
        const auto ports = runtime.inspectReload({}).binding;
        const auto stillOnline = [&] {
            return runtime.generation.load() == online.runtimeGeneration->value &&
                   runtime.controlPort.load() == ports.controlPort &&
                   runtime.httpPort.load() == ports.httpPort && runtime.acquisitions.load() == 1 &&
                   !runtime.restores.load() && runtime.held.load() &&
                   old.request() == selected.value && runtime.request() == selected.value;
        };
        const auto confirmed = [&](bool success) {
            const auto state = session::snapshot(sdk);
            if (!stillOnline() || state.runtimeGeneration != online.runtimeGeneration ||
                state.activeNodeId != selected || state.selectedNodeId != selected ||
                state.runtimeRevision != online.runtimeRevision ||
                state.catalogRevision.value != data.versions.catalogRevision ||
                state.nodeGroups.size() != 2 || !state.pendingRequestIds.empty())
                return false;
            for (int i = 0; i < 2; ++i) {
                const auto& group = state.nodeGroups[i];
                const bool ok = !i && success;
                if (group.subscriptionId != SubscriptionId{data.subscriptions[i].id} ||
                    group.displayName != data.subscriptions[i].name ||
                    group.updatedAtUtc != data.subscriptions[i].updatedAtUtc ||
                    group.nodes.size() != 1 ||
                    group.nodes.front().displayName != data.nodes[i].name || !group.lastRefresh ||
                    group.lastRefresh->refreshStatus !=
                        (ok ? RefreshStatus::succeeded : RefreshStatus::failed) ||
                    group.lastRefresh->recoveryAction !=
                        (ok ? RecoveryAction::none : RecoveryAction::retry))
                    return false;
            }
            return true;
        };
        auto* batch = field<QToolButton>(window, "refreshAll");
        QVERIFY(batch && batch->isEnabled());
        QTest::mouseClick(batch, Qt::LeftButton);
        QTRY_VERIFY(shows(window, data, failed, failed) && ready(true) && confirmed(false));
        QCOMPARE(feed->oldReads.load(), 1u);
        QCOMPARE(feed->otherReads.load(), 1u);
        QVERIFY(capture(window, english, "failed"));
        const auto clickGroup = [&](int column) {
            auto* tree = field<QTreeView>(window, "nodeList");
            const auto index = cell(window, column);
            QVERIFY(tree && index.isValid() && index.flags().testFlag(Qt::ItemIsEnabled));
            const auto box = tree->visualRect(index);
            QVERIFY(box.isValid() && tree->indexAt(box.center()) == index);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, box.center());
        };
        const auto editor = [] { return dialog("subscriptionReplacement"); };
        const auto summary = [] { return dialog("subscriptionPreview"); };
        const auto enter = [&](bool initial) {
            QTRY_VERIFY(cell(window, 2).flags().testFlag(Qt::ItemIsEnabled));
            QCOMPARE(cell(window, 2).data(Qt::AccessibleTextRole).toString(),
                     english ? "Pacific, subscription details" : "Pacific，订阅详情");
            clickGroup(2);
            QTRY_VERIFY(dialog("subscriptionDetails"));
            auto* details = dialog("subscriptionDetails");
            auto* change = field<QAbstractButton>(details, "replaceSubscriptionSource");
            QVERIFY(change && change->isEnabled() && publicSurface(details));
            QCOMPARE(change->accessibleName(),
                     english ? "Change subscription URL" : "修改订阅地址");
            if (initial)
                QVERIFY(capture(details, english, "details"));
            QTest::mouseClick(change, Qt::LeftButton);
            QTRY_VERIFY(editor());
            auto* input = field<QLineEdit>(editor(), "subscriptionAddress");
            QVERIFY(input && input->isEnabled() && input->text().isEmpty() &&
                    input->echoMode() == QLineEdit::Password);
            if (initial)
                QVERIFY(capture(editor(), english, "editor"));
        };
        const auto preview = [&](bool bad) {
            QPointer<QLineEdit> input = field<QLineEdit>(editor(), "subscriptionAddress");
            QVERIFY(input && input->text().isEmpty());
            input->setText(QString::fromUtf8(bad ? badUrl : newUrl));
            auto* confirm = field<QAbstractButton>(editor(), "confirmAction");
            QVERIFY(confirm && confirm->isEnabled());
            QTest::mouseClick(confirm, Qt::LeftButton);
            if (bad) {
                QTRY_VERIFY(field<QLabel>(editor(), "fieldError") && feed->badReads.load() == 1);
                QCOMPARE(field<QLabel>(editor(), "fieldError")->text(),
                         english ? "Unable to preview subscription." : "无法预览订阅");
                QVERIFY(input && input->isEnabled() && input->text().isEmpty() &&
                        !input->isUndoAvailable());
                QVERIFY(capture(editor(), english, "unavailable"));
            } else {
                QTRY_VERIFY(summary() && (!input || input->text().isEmpty()));
                QStringList labels;
                for (auto* label : summary()->findChildren<QLabel*>())
                    if (label->isVisible())
                        labels << label->text();
                QVERIFY(labels.contains("Pacific") && labels.contains("1") &&
                        publicSurface(summary()));
            }
            QVERIFY(persisted(originalUrl) && confirmed(false));
        };
        for (unsigned attempt = 1; attempt <= 3; ++attempt) {
            enter(attempt == 1);
            if (QTest::currentTestFailed())
                return;
            if (attempt == 1) {
                preview(true);
                if (QTest::currentTestFailed())
                    return;
            }
            preview(false);
            if (QTest::currentTestFailed())
                return;
            QCOMPARE(feed->newReads.load(), attempt);
            if (attempt == 1) {
                QVERIFY(capture(summary(), english, "preview"));
                auto* cancel = field<QAbstractButton>(summary(), "cancelAction");
                QVERIFY(cancel && cancel->isEnabled());
                QTest::mouseClick(cancel, Qt::LeftButton);
                QTRY_VERIFY(commands.releases.size() == 1 && shows(window, data, failed, failed) &&
                            confirmed(false));
                QTRY_VERIFY(
                    session::result(sdk, instance, commands.releases.front().requestId.value)
                        .status == RequestStatus::succeeded);
                const auto discarded =
                    session::result(sdk, instance, commands.releases.front().requestId.value);
                QVERIFY(discarded.validTerminal() && discarded.status == RequestStatus::succeeded &&
                        commands.replacements.empty() && persisted(originalUrl) &&
                        !runtime.reloadPreflights.load());
                QVERIFY(capture(window, english, "cancelled"));
                continue;
            }
            runtime.reloadTimeout = attempt == 2;
            runtime.pauseReloadReadback = attempt == 3;
            auto* save = field<QAbstractButton>(summary(), "confirmAction");
            QVERIFY(save && save->isEnabled());
            QCOMPARE(save->accessibleName(), english ? "Save" : "保存");
            QTest::mouseClick(save, Qt::LeftButton);
            QTRY_VERIFY(commands.replacements.size() == attempt - 1);
            const auto& command = commands.replacements.back();
            const auto& change = std::get<ReplaceNodeSubscriptionSource>(command.payload);
            QVERIFY(change.subscriptionId == SubscriptionId{2} &&
                    (change.previewToken.value >> 61) == 7 &&
                    change.previewToken !=
                        std::get<ReleaseImportPreview>(commands.releases.front().payload).token &&
                    change.catalogRevision == online.catalogRevision &&
                    change.runtimeRevision == online.runtimeRevision);
            if (attempt == 2) {
                QTRY_VERIFY(session::result(sdk, instance, command.requestId.value).status ==
                                RequestStatus::failed &&
                            ready(true) && shows(window, data, failed, failed));
                const auto rejected = session::result(sdk, instance, command.requestId.value);
                QVERIFY(rejected.validTerminal() && rejected.error &&
                        rejected.error->code == "SERVICE.UNAVAILABLE" &&
                        rejected.operationKind == OperationKind::replaceNodeSubscriptionSource &&
                        rejected.targetSubscriptionId == SubscriptionId{2});
                QVERIFY(confirmed(false) && persisted(originalUrl) && !runtime.reloadWrites.load());
                QVERIFY(capture(window, english, "rejected"));
            } else {
                QVERIFY(change.previewToken != std::get<ReplaceNodeSubscriptionSource>(
                                                   commands.replacements.front().payload)
                                                   .previewToken);
                QTRY_VERIFY(runtime.reloadWaiting.load() && shows(window, data, updating, failed));
                QVERIFY(stillOnline() && persisted(originalUrl) &&
                        runtime.reloadWrites.load() == 1);
                QVERIFY(capture(window, english, "reloading"));
                runtime.resumeReload();
                QTRY_VERIFY(session::result(sdk, instance, command.requestId.value).status ==
                            RequestStatus::succeeded);
                const auto accepted = session::result(sdk, instance, command.requestId.value);
                QVERIFY(accepted.validTerminal() &&
                        accepted.operationKind == OperationKind::replaceNodeSubscriptionSource &&
                        accepted.targetSubscriptionId == SubscriptionId{2});
            }
            QCOMPARE(feed->newReads.load(), attempt);
        }
        const auto changed = [&](bool replacement) {
            const auto saved = reader.readCatalog();
            QVERIFY(saved && saved->subscriptions.size() == 2 && saved->nodes.size() == 2);
            const auto& source = saved->subscriptions.front();
            QVERIFY(source.updatedAtUtc > data.subscriptions.front().updatedAtUtc &&
                    source.protectedSource != *original);
            if (replacement)
                data.subscriptions.front().protectedSource = source.protectedSource;
            data.subscriptions.front().updatedAtUtc = source.updatedAtUtc;
            data.nodes.front().name = replacement ? "Edge North" : "Edge South";
            ++data.versions.catalogRevision;
            QTRY_VERIFY(ready(true) && shows(window, data, {}, failed));
            QVERIFY(confirmed(true) && persisted(newUrl));
            // 健康组仍可从详情发起删除，只有改址入口随故障一起撤销。
            QVERIFY(cell(window, 2).flags().testFlag(Qt::ItemIsEnabled));
            clickGroup(2);
            QTRY_VERIFY(dialog("subscriptionDetails"));
            auto* details = dialog("subscriptionDetails");
            QVERIFY(publicSurface(details));
            auto* remove = field<QAbstractButton>(details, "deleteSubscription");
            QVERIFY(remove && remove->isEnabled());
            QVERIFY(!field<QAbstractButton>(details, "replaceSubscriptionSource"));
            QTest::keyClick(details, Qt::Key_Escape);
            QTRY_VERIFY(ready(true) && shows(window, data, {}, failed));
            QCOMPARE(cell(window, 1).data(Qt::AccessibleTextRole).toString(),
                     english ? "Pacific, refresh subscription" : "Pacific，更新订阅");
            QVERIFY(capture(window, english, replacement ? "replaced" : "refreshed"));
        };
        changed(true);
        if (QTest::currentTestFailed())
            return;
        clickGroup(1);
        QTRY_VERIFY(feed->newReads.load() == 4 &&
                    session::snapshot(sdk).catalogRevision.value == 5);
        changed(false);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(!feed->unexpected.load() && feed->oldReads.load() == 1 &&
                feed->otherReads.load() == 1 && feed->badReads.load() == 1 &&
                feed->newReads.load() == 4);
        QVERIFY(!commands.imports && commands.releases.size() == 1 &&
                commands.replacements.size() == 2);
        QCOMPARE(runtime.reloadPreflights.load(), 3u);
        QCOMPARE(runtime.reloadWrites.load(), 2u);
        QCOMPARE(runtime.loadedRevision.load(), data.versions.catalogRevision);
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(false) && runtime.idle() && !old.request() && !runtime.request());
        QVERIFY(shows(window, data, {}, failed) && persisted(newUrl));
        qInfo() << "D11.4" << "old_reads" << feed->oldReads.load() << "new_reads"
                << feed->newReads.load() << "preflights" << runtime.reloadPreflights.load()
                << "reloads" << runtime.reloadWrites.load() << "replacements"
                << commands.replacements.size() << "catalog_revision"
                << data.versions.catalogRevision;
        QVERIFY(!window->close());
        QTRY_VERIFY(released);
        QFile database(file);
        QVERIFY(database.open(QIODevice::ReadOnly));
        const auto bytes = database.readAll();
        QVERIFY(!bytes.isEmpty() && !bytes.contains("-source.invalid") &&
                !bytes.contains("private-") && !bytes.contains(userAgent));
    }
};

QTEST_MAIN(DesktopReplaceSourceTests)
#include "desktop-replace-source.e2e-tests.moc"
