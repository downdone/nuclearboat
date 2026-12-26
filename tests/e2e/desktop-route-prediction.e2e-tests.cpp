// D14.1 · CONF-04。routePrediction 对照桌面预测、临时 SQLite 和随后独立发起的受控请求。
// 从文件和受控网址导入有序规则。预测回执只观察身份、版本和判断，不记录原网址。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "selected-import-files.hpp"
#include "sqlite-catalog-store.hpp"

#include <QDialog>
#include <QFile>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string_view>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::tests::routingActions;
using tests::nodeEditor::endpointPreferences;
namespace session = nuclearboat::tests::session;

namespace {
constexpr auto localRules = "DOMAIN-SUFFIX,local,DIRECT\nDOMAIN-SUFFIX,cn,DIRECT\nMATCH,PROXY\n";
constexpr auto workRules = "DOMAIN,blocked.office.example,REJECT\nDOMAIN-SUFFIX,local,DIRECT\n"
                           "DOMAIN-SUFFIX,office.example,DIRECT\nMATCH,PROXY\n";
constexpr auto sourceAddress = "https://source.invalid/Work.conf";

struct Remote final : RemoteSourceReader {
    std::atomic_uint reads{};
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (++reads != 1 || source.url != sourceAddress || !source.userAgent.empty() ||
            stop.stop_requested())
            return RemoteReadFailure::Unavailable;
        return std::string{workRules};
    }
};

struct Prediction {
    const char* input;
    const char* host;
    std::uint32_t line;
    PredictedRoute matched;
};

// 自动复测发生在切换模式的独立回读之后。按每次查询的收发边界比较计数，不能把切换
// 时的必要探测记到预测头上，也不能漏掉用户点击测试和看到结果之间的请求。
struct ObservedQueries final : DesktopQueries {
    using Counts = std::array<std::uint32_t, 7>;
    struct Observation {
        bool matchingInput{}, matchingReply{};
        DomainRoutePrediction result{};
        std::atomic_bool ready{};
    };
    DesktopRequests& sdk;
    std::function<Counts()> counters;
    std::string_view expected;
    std::vector<std::shared_ptr<Observation>> predictions;

    ObservedQueries(DesktopRequests& sdk, std::function<Counts()> counters)
        : sdk(sdk), counters(std::move(counters)) {}

    QueryHandle runQuery(PredictDomainRoute query,
                         std::function<void(QueryReply<DomainRoutePrediction>)> receive) override {
        auto call = std::make_shared<Observation>();
        call->matchingInput = query.validEnvelope() && query.destination == expected;
        predictions.push_back(call);
        const auto before = counters();
        const auto observe = [call, before, counts = counters, id = query.queryId,
                              instance = query.sdkInstanceId, profile = query.profileId,
                              catalog = query.catalogRevision, runtime = query.runtimeRevision,
                              receive =
                                  std::move(receive)](QueryReply<DomainRoutePrediction> reply) {
            if (const auto* value = std::get_if<DomainRoutePrediction>(&reply.result)) {
                call->result = *value;
                call->matchingReply = id == reply.queryId && instance == reply.sdkInstanceId &&
                                      value->valid() && value->profileId == profile &&
                                      value->catalogRevision == catalog &&
                                      value->runtimeRevision == runtime && counts() == before;
            }
            call->ready = true;
            receive(std::move(reply));
        };
        return sdk.runQuery(std::move(query), observe);
    }
    QueryHandle runQuery(GetDesktopSnapshot input,
                         std::function<void(SnapshotReply)> receive) override {
        return sdk.runQuery(input, std::move(receive));
    }
    QueryHandle runQuery(GetRequestResult input,
                         std::function<void(RequestResultReply)> receive) override {
        return sdk.runQuery(input, std::move(receive));
    }
    QueryHandle runQuery(GetNodeDetails input,
                         std::function<void(NodeDetailsReply)> receive) override {
        return sdk.runQuery(input, std::move(receive));
    }
    QueryHandle runQuery(PreviewImport input, std::function<void(PreviewReply)> receive) override {
        return sdk.runQuery(std::move(input), std::move(receive));
    }
};

QDialog* dialog(const QString& name) {
    auto* sheet = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return sheet && sheet->objectName() == name ? sheet : nullptr;
}

QAbstractButton* button(QWidget* root, const QString& name) {
    if (root)
        for (auto* item : root->findChildren<QAbstractButton*>())
            if (item->isVisible() && item->isEnabled() &&
                (item->objectName() == name || item->accessibleName() == name))
                return item;
    return nullptr;
}

QModelIndex item(QWidget* window, const QString& name) {
    for (auto* tree : window->findChildren<QTreeView*>("profileList"))
        if (tree->isVisible())
            for (int row = 0; row < tree->model()->rowCount(); ++row) {
                const auto index = tree->model()->index(row, 0);
                if (index.data().toString() == name)
                    return index;
            }
    return {};
}

bool chooseItem(QWidget* window, const QString& name, bool keyboard = false) {
    const auto index = item(window, name);
    if (!index.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    for (auto* tree : window->findChildren<QTreeView*>("profileList")) {
        if (!tree->isVisible() || tree->model() != index.model())
            continue;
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
    }
    return false;
}

QString action(PredictedRoute route, bool english) {
    if (route == PredictedRoute::proxy)
        return english ? "Proxy" : "代理";
    if (route == PredictedRoute::direct)
        return english ? "Direct" : "直连";
    return english ? "Reject" : "拒绝";
}
} // namespace

class DesktopRoutePredictionTests final : public QObject {
    Q_OBJECT

    static void importProfiles(DesktopRequests& sdk, sdk::adapters::SelectedImportFiles& files,
                               const std::filesystem::path& path) {
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable);
        for (bool remote : {false, true}) {
            const auto before = session::snapshot(sdk);
            const auto instance = before.sdkInstanceId;
            const std::uint64_t id = remote ? 802 : 801;
            PreviewImport preview{QueryId{id}, instance};
            if (remote) {
                preview.source = RemoteRoutingProfile{"Work", sourceAddress};
            } else {
                const auto token =
                    files.authorize(path, instance.value, ImportFilePurpose::RoutingProfile,
                                    std::chrono::steady_clock::now() + std::chrono::minutes(1));
                QVERIFY(token);
                preview.source = RoutingProfileFile{contract::FileToken{token->value}};
            }
            const auto result = session::read<ImportPreview>(sdk, preview);
            QVERIFY(result.validRoutingProfile() &&
                    result.routingProfile->ruleCount == (remote ? 4u : 3u));
            QVERIFY(session::submit(
                        sdk, {instance, RequestId{id},
                              CommitImport{result.routingProfile->token, before.catalogRevision,
                                           before.runtimeRevision, false, true}})
                        .accepted());
            QTRY_VERIFY(session::result(sdk, instance, id).status == RequestStatus::succeeded);
        }
    }

private slots:
    void routePrediction_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void routePrediction() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("prediction.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        LocalCatalog seed{{2, 2}, {{2, "one.invalid", 8080, "Pacific 01"}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, seed.versions}, seed), CommitState::Committed);
        QFile file(directory.filePath("China.conf"));
        const QByteArray bytes(localRules);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
                file.flush());
        file.close();
        const auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
        const auto remote = std::make_shared<Remote>();
        foundation::DiagnosticBuffer diagnostics(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), files, nullptr, remote,
                &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        importProfiles(sdk, *files, std::filesystem::path(file.fileName().toStdWString()));
        if (QTest::currentTestFailed())
            return;
        const auto saved = reader.readCatalog();
        QVERIFY(saved && saved->profiles.size() == 2 && saved->defaultProfileId == 1 &&
                saved->activeProfileId == 1 && saved->profiles[0].name == "China.conf" &&
                saved->profiles[0].rules == localRules && saved->profiles[1].name == "Work.conf" &&
                saved->profiles[1].rules == workRules);
        auto data = *saved;
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const auto builtin = session::read<RoutingProfileDetails>(
            sdk, GetRoutingProfile{QueryId{807}, instance, 1, initial.catalogRevision});
        QVERIFY(builtin.name == "default.conf" && builtin.rules.size() == 1 &&
                builtin.rules.front() == "MATCH,PROXY");
        ObservedCommands commands(sdk);
        ObservedQueries queries(sdk, [&] {
            return ObservedQueries::Counts{
                remote->reads.load(),           runtime.requests.load(),
                runtime.directRequests.load(),  runtime.reloadReads.load(),
                runtime.reloadWrites.load(),    runtime.preflights.load(),
                runtime.reloadPreflights.load()};
        });
        bool released{};
        DesktopBinding binding(
            {commands, queries, sdk}, diagnostics,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-route-prediction/"
                                   : "offscreen-route-prediction/";
        const QString profiles = english ? "Profiles" : "配置";
        const QString home = english ? "Home" : "首页";
        const QString power = english ? "Connect" : "连接";
        const QString test = english ? "Test rules" : "测试规则";
        const QString retest = english ? "Use profile and retest" : "改用配置并复测";
        const auto navigate = [&](const QString& name) {
            auto* tab = button(window, name);
            if (tab)
                QTest::mouseClick(tab, Qt::LeftButton);
            return tab != nullptr;
        };
        QTRY_VERIFY(binding.synchronized() && button(window, power));
        QTest::mouseClick(button(window, power), Qt::LeftButton);
        QTRY_VERIFY(button(window, power) && button(window, power)->isChecked());
        const auto live = session::snapshot(sdk);
        QVERIFY(live.runtimeGeneration && live.connectionEnabled && live.activeNodeId == NodeId{2});
        QVERIFY(navigate(profiles));
        const auto ready = [&] {
            return !QApplication::activeModalWidget() &&
                   item(window, test).flags().testFlag(Qt::ItemIsEnabled);
        };
        QTRY_VERIFY(ready());
        const auto activate = [&](std::size_t index) {
            const auto& profile = data.profiles[index];
            const auto name = QString::fromStdString(profile.name);
            QVERIFY(chooseItem(window, name, index == 1));
            QTRY_VERIFY(ready() && item(window, name)
                                       .data(Qt::AccessibleTextRole)
                                       .toString()
                                       .contains(english ? "Active" : "已启用"));
            data.activeProfileId = profile.id;
            ++data.versions.runtimeRevision;
            QVERIFY(reader.readCatalog() == data && runtime.activeProfileId.load() == profile.id &&
                    runtime.inspectReload({}).routingRules == profile.rules);
            QVERIFY(item(window, "default.conf")
                        .data(Qt::AccessibleTextRole)
                        .toString()
                        .contains(english ? "Default" : "默认"));
        };
        const auto mode = [&] {
            return data.routeMode == ControlMode::Rule     ? RouteMode::profile
                   : data.routeMode == ControlMode::Global ? RouteMode::proxy
                                                           : RouteMode::direct;
        };
        unsigned checked{};
        const auto verify = [&](const Prediction& sample, const QString& phase) {
            ++checked;
            QTRY_VERIFY(queries.predictions.size() == checked &&
                        queries.predictions.back()->ready.load());
            const auto& call = *queries.predictions.back();
            QVERIFY(call.matchingInput && call.matchingReply);
            const auto& prediction = call.result;
            const auto effective = !sample.line                  ? PredictedRoute::unknown
                                   : mode() == RouteMode::proxy  ? PredictedRoute::proxy
                                   : mode() == RouteMode::direct ? PredictedRoute::direct
                                                                 : sample.matched;
            QVERIFY(prediction.profileId == data.activeProfileId &&
                    prediction.catalogRevision.value == data.versions.catalogRevision &&
                    prediction.runtimeRevision.value == data.versions.runtimeRevision &&
                    prediction.routeMode == mode() && prediction.ruleLine == sample.line &&
                    prediction.matched == sample.matched && prediction.effective == effective &&
                    prediction.host == sample.host);
            QTRY_VERIFY(dialog("rulePrediction"));
            auto* result = dialog("rulePrediction");
            auto* text = result->findChild<QLabel*>("predictionResult");
            QVERIFY(text && text->isVisible());
            QStringList expected{data.activeProfileId == data.profiles.front().id ? "China.conf"
                                                                                  : "Work.conf"};
            const bool overridden = mode() != RouteMode::profile;
            if (sample.line) {
                expected << sample.host
                         << QString(english ? "Rule %1 · %2" : "命中第 %1 行 · %2")
                                .arg(sample.line)
                                .arg(action(sample.matched, english));
                if (overridden)
                    expected << (english ? "Override · " : "模式覆盖 · ") +
                                    action(effective, english);
                else
                    expected << (english ? "Routing · Profile" : "路由 · 配置");
                expected << (english ? "Result · " : "预测结果 · ") + action(effective, english);
            } else {
                expected << (english ? "Undetermined" : "无法判定");
            }
            expected << QString(english ? "Catalog %1 · Runtime %2" : "目录 %1 · 运行 %2")
                            .arg(data.versions.catalogRevision)
                            .arg(data.versions.runtimeRevision);
            QVERIFY(text->text() == expected.join('\n'));
            QVERIFY(bool(button(result, retest)) == (overridden && sample.line));
            if (!phase.isEmpty())
                QVERIFY(capture(result, english, phase, folder));
            const auto state = session::snapshot(sdk);
            QVERIFY(state.routeMode == mode() &&
                    state.runtimeGeneration == live.runtimeGeneration &&
                    state.runtimeRevision == prediction.runtimeRevision &&
                    state.catalogRevision == prediction.catalogRevision &&
                    state.activeRoutingProfileId == prediction.profileId &&
                    state.defaultRoutingProfileId == 1 && state.selectedNodeId == NodeId{2} &&
                    state.connectionEnabled && state.pendingRequestIds.empty() &&
                    reader.readCatalog() == data && remote->reads.load() == 1);
        };
        const auto predict = [&](const Prediction& sample, const QString& phase) {
            const auto counts = queries.counters();
            QTRY_VERIFY(ready());
            QVERIFY(chooseItem(window, test, checked % 2 == 1));
            QTRY_VERIFY(dialog("ruleTest"));
            auto* sheet = dialog("ruleTest");
            auto* field = sheet->findChild<QLineEdit*>("routeDestination");
            QVERIFY(field && field->isVisible() && field->text().isEmpty() &&
                    field->echoMode() == QLineEdit::Password);
            field->setText(sample.input);
            queries.expected = sample.input;
            if (!checked)
                QVERIFY(capture(sheet, english, "input", folder));
            QTRY_VERIFY(button(sheet, "confirmAction"));
            QTest::mouseClick(button(sheet, "confirmAction"), Qt::LeftButton);
            verify(sample, phase);
            QVERIFY(counts == queries.counters());
        };
        const auto close = [&] {
            QTest::keyClick(dialog("rulePrediction"), Qt::Key_Escape);
            QTRY_VERIFY(ready());
        };
        // 独立观测放在零请求断言之后，使用受控运行端自己的匹配器。
        const auto compareRequest = [&](const Prediction& sample) {
            const auto actual = runtime.routeFor(sample.host);
            const auto effective = queries.predictions.back()->result.effective;
            const auto proxy = runtime.requests.load();
            const auto direct = runtime.directRequests.load();
            QVERIFY(actual == (effective == PredictedRoute::direct  ? "DIRECT"
                               : effective == PredictedRoute::proxy ? "PROXY"
                                                                    : "REJECT"));
            QCOMPARE(runtime.requestFor(sample.host), effective == PredictedRoute::proxy ? 2u : 0u);
            QCOMPARE(runtime.requests.load(), proxy + (effective == PredictedRoute::proxy));
            QCOMPARE(runtime.directRequests.load(), direct + (effective == PredictedRoute::direct));
        };
        const Prediction china[] = {
            {"printer.local", "printer.local", 1, PredictedRoute::direct},
            {"https://news.cn/path?test=private", "news.cn", 2, PredictedRoute::direct}};
        const Prediction office{"https://team.office.example/docs?test=private",
                                "team.office.example", 3, PredictedRoute::direct};
        const Prediction fallback{"news.cn", "news.cn", 4, PredictedRoute::proxy};
        const Prediction work[] = {
            office,
            {"blocked.office.example", "blocked.office.example", 1, PredictedRoute::reject},
            fallback,
            {"192.0.2.1", "", 0, PredictedRoute::unknown}};
        const auto cases = [&](const auto& samples, const QStringList& phases) {
            int index{};
            for (const auto& sample : samples) {
                predict(sample, phases[index++]);
                if (QTest::currentTestFailed())
                    return;
                if (sample.line)
                    compareRequest(sample);
                close();
                if (QTest::currentTestFailed())
                    return;
            }
        };
        activate(0);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(capture(window, english, "profiles", folder));
        cases(china, {"local", "china"});
        if (QTest::currentTestFailed())
            return;
        activate(1);
        if (QTest::currentTestFailed())
            return;
        cases(work, {"office", "exact", "fallback", "unknown"});
        if (QTest::currentTestFailed())
            return;
        const auto overrideMode = [&](bool direct) {
            QVERIFY(navigate(home));
            const QString routingName = english ? "Global routing" : "全局路由";
            QTRY_VERIFY(button(window, routingName));
            QTest::mouseClick(button(window, routingName), Qt::LeftButton);
            QTRY_VERIFY(showsModes(window, english, direct ? 1 : 0, true));
            const int row = direct ? 2 : 1;
            QVERIFY(choose(window, row, direct));
            QTRY_VERIFY(showsModes(window, english, row, true));
            data.routeMode = direct ? ControlMode::Direct : ControlMode::Global;
            ++data.versions.runtimeRevision;
            QVERIFY(reader.readCatalog() == data);
            QVERIFY(navigate(profiles));
            QTRY_VERIFY(ready());
        };
        overrideMode(false);
        if (QTest::currentTestFailed())
            return;
        predict(office, "proxy");
        if (QTest::currentTestFailed())
            return;
        compareRequest(office);
        auto* cancel = button(dialog("rulePrediction"), "cancelAction");
        QVERIFY(cancel);
        QTest::mouseClick(cancel, Qt::LeftButton);
        QTRY_VERIFY(ready());
        QVERIFY(commands.changes.size() == 1 && reader.readCatalog() == data);
        overrideMode(true);
        if (QTest::currentTestFailed())
            return;
        const Prediction retestUrl{"https://news.cn/item?test=private", "news.cn", 4,
                                   PredictedRoute::proxy};
        predict(retestUrl, "direct");
        if (QTest::currentTestFailed())
            return;
        compareRequest(retestUrl);
        queries.expected = retestUrl.host;
        QTest::mouseClick(button(dialog("rulePrediction"), retest), Qt::LeftButton);
        QTRY_COMPARE(commands.changes.size(), 3u);
        const auto& command = commands.changes.back();
        const auto& change = std::get<SetRouteMode>(command.payload);
        QVERIFY(change.routeMode == RouteMode::profile &&
                change.catalogRevision.value == data.versions.catalogRevision &&
                change.runtimeRevision.value == data.versions.runtimeRevision);
        QTRY_VERIFY(session::result(sdk, instance, command.requestId.value).status ==
                    RequestStatus::succeeded);
        data.routeMode = ControlMode::Rule;
        ++data.versions.runtimeRevision;
        verify(retestUrl, "retested");
        if (QTest::currentTestFailed())
            return;
        compareRequest(retestUrl);
        close();
        if (QTest::currentTestFailed())
            return;
        QVERIFY(navigate(home));
        QTRY_VERIFY(button(window, power) && button(window, power)->isChecked());
        QTest::mouseClick(button(window, power), Qt::LeftButton);
        QTRY_VERIFY(runtime.idle() && button(window, power) && !button(window, power)->isChecked());
        QCOMPARE(queries.predictions.size(), 9u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.restores.load(), 1u);
        qInfo() << "D14.1" << "predictions" << checked << "source_reads" << remote->reads.load()
                << "mode_changes" << commands.changes.size() << "runtime_revision"
                << data.versions.runtimeRevision;
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
    }
};

QTEST_MAIN(DesktopRoutePredictionTests)
#include "desktop-route-prediction.e2e-tests.moc"
