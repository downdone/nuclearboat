// D28.1、D28.2 · 便携预览单独装配 M11/M12、M25/M26。仅包内数据，所有网络与接管端口受控。
// 验证 tests/e2e/desktop-portable-preview.e2e-tests.cpp 双语首屏、隔离启动和断开重开。
#include "../support/controlled-session-runtime.hpp"
#include "../support/controlled-traffic-source.hpp"
#include "activity-journal.hpp"
#include "desktop-lifecycle.hpp"
#include "desktop-requests.hpp"
#include "diagnostics.hpp"
#include "hourly-traffic-history.hpp"
#include "offline-catalog.hpp"
#include "ports/remote-source-port.hpp"
#include "sdk-client.hpp"
#include "sqlite-activity-store.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include "sqlite-traffic-store.hpp"
#include "view-state.hpp"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QLockFile>
#include <QMetaObject>
#include <QSaveFile>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace nuclearboat;
using namespace sdk::application;
using namespace sdk::adapters;
using namespace std::chrono_literals;
namespace presentation = ui::presentation;
using Protocol = LocalPasswordProtocol;
using Path = std::filesystem::path;
using bootstrap::DesktopLifecycle;

struct Endpoint {
    const char* name;
    const char* region;
    const char* host;
    int port;
    Protocol protocol;
    bool vless{};
    bool favorite{};
};
constexpr Endpoint local[] = {
    {"Tokyo 01", "JP", "tyo1.preview.invalid", 443, Protocol::Http, true, true},
    {"Hong Kong 01", "HK", "hkg1.preview.invalid", 443, Protocol::TrojanTls},
    {"Singapore 01", "SG", "sin1.preview.invalid", 8388, Protocol::ShadowsocksAes128Gcm, false,
     true},
    {"Los Angeles 01", "US", "lax1.preview.invalid", 1080, Protocol::Socks5},
    {"Frankfurt 01", "DE", "fra1.preview.invalid", 443, Protocol::Http, true},
    {"London 01", "UK", "lon1.preview.invalid", 8080, Protocol::Http},
    {"Amsterdam 01", "NL", "ams1.preview.invalid", 443, Protocol::TrojanTls},
    {"Paris 01", "FR", "par1.preview.invalid", 8388, Protocol::ShadowsocksAes128Gcm},
    {"Osaka 02", "JP", "osa2.preview.invalid", 443, Protocol::Http, true},
    {"Seattle 02", "US", "sea2.preview.invalid", 1080, Protocol::Socks5},
    {"Hong Kong 02", "HK", "hkg2.preview.invalid", 443, Protocol::TrojanTls},
    {"Singapore 02", "SG", "sin2.preview.invalid", 8080, Protocol::Http},
};
struct Group {
    const char* name;
    const char* url;
    Endpoint nodes[4];
};
constexpr Group groups[] = {
    {"Pacific",
     "https://preview.invalid/pacific",
     {{"Tokyo 03", "JP", "tyo3.preview.invalid", 1080, Protocol::Socks5},
      {"Singapore 03", "SG", "sin3.preview.invalid", 8080, Protocol::Http},
      {"Hong Kong 03", "HK", "hkg3.preview.invalid", 1080, Protocol::Socks5},
      {"San Jose 03", "US", "sjc3.preview.invalid", 8080, Protocol::Http}}},
    {"Europe",
     "https://preview.invalid/europe",
     {{"Frankfurt 02", "DE", "fra2.preview.invalid", 8080, Protocol::Http},
      {"London 02", "UK", "lon2.preview.invalid", 1080, Protocol::Socks5},
      {"Amsterdam 02", "NL", "ams2.preview.invalid", 8080, Protocol::Http},
      {"Paris 02", "FR", "par2.preview.invalid", 1080, Protocol::Socks5}}},
};

class PreviewSources final : public RemoteSourceReader {
public:
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (stop.stop_requested())
            return RemoteReadFailure::Cancelled;
        for (const auto& group : groups) {
            if (source.url != group.url)
                continue;
            std::string yaml = "proxies:\n";
            for (const auto& node : group.nodes) {
                yaml += "  - {name: ";
                yaml += node.name;
                yaml += node.protocol == Protocol::Http ? ", type: http" : ", type: socks5";
                yaml += std::string(", server: ") + node.host +
                        ", port: " + std::to_string(node.port) + "}\n";
            }
            return yaml;
        }
        return RemoteReadFailure::Unavailable;
    }
};

// 在同卷临时库完成首次初始化后再发布。用户主动清空后重启不应重新出现演示节点。
bool seedCatalog(const QDir& data, const QString& destination, Language language,
                 std::uint64_t now) {
    if (QFileInfo::exists(destination))
        return true;
    QTemporaryDir staging(data.filePath(".initial-XXXXXX"));
    if (!staging.isValid())
        return false;
    const auto file = staging.filePath("catalog.sqlite");
    const Path path(file.toStdWString());
    SqliteCatalogStore store(path);
    LocalCatalog catalog;
    if (store.readCatalog() != catalog)
        return false;
    auto commit = [&](CatalogVersions previous) {
        const auto id = "preview-" + std::to_string(catalog.versions.catalogRevision);
        return store.saveCatalog({id, previous, catalog.versions}, catalog) ==
               CommitState::Committed;
    };
    for (const auto& item : local) {
        const auto previous = catalog.versions;
        LocalNode node{++catalog.versions.catalogRevision, item.host, item.port, item.name,
                       item.favorite};
        node.passwordProtocol = item.protocol;
        if (item.vless)
            node.vless = LocalVlessOptions{};
        if (node.vless || requiresSinglePassword(item.protocol)) {
            auto auth = store.protectAuthentication(
                node, "", item.vless ? "12345678-1234-4234-8234-123456789abc" : "preview-pass");
            if (!auth)
                return false;
            node.authentication = std::move(*auth);
        }
        if (!catalog.selected) {
            catalog.selected = node.id;
            ++catalog.versions.runtimeRevision;
        }
        catalog.nodes.push_back(std::move(node));
        if (!commit(previous))
            return false;
    }
    for (const auto& group : groups) {
        const auto previous = catalog.versions;
        auto id = std::max(previous.catalogRevision, catalog.nodes.back().id);
        const auto groupId = ++catalog.versions.catalogRevision;
        auto source = store.protectSubscriptionSource(groupId, group.url, "", "", 500);
        if (!source)
            return false;
        catalog.subscriptions.push_back({groupId, group.name, now, std::move(*source)});
        for (const auto& item : group.nodes) {
            LocalNode node{++id, item.host, item.port, item.name};
            node.subscriptionId = groupId;
            node.passwordProtocol = item.protocol;
            catalog.nodes.push_back(std::move(node));
        }
        if (!commit(previous))
            return false;
    }
    const auto previous = catalog.versions;
    catalog.profiles.push_back({++catalog.versions.catalogRevision, "Office.conf",
                                "DOMAIN-SUFFIX,office.invalid,DIRECT\nMATCH,PROXY\n", now});
    if (!commit(previous))
        return false;
    SqlitePreferenceStore preferences(path);
    auto saved = preferences.readPreferences();
    if (!saved)
        return false;
    if (saved->values.language != language) {
        const auto revision = saved->preferenceRevision++;
        saved->values.language = language;
        if (preferences.savePreferences(revision, *saved) != saved)
            return false;
    }
    return QFile::rename(file, destination);
}

// 只投影已提交目录的运行成员和已知地区。手动编辑地址、端口、名称或协议后不沿用旧旗帜。
class PreviewCatalog final : public LocalCatalogStore {
public:
    explicit PreviewCatalog(const Path& path) : store_(path) {}
    std::optional<ProtectedAuthentication>
    protectAuthentication(const LocalNode& node, std::string_view user,
                          std::string_view password) override {
        return store_.protectAuthentication(node, user, password);
    }
    std::optional<ProtectedAuthentication>
    protectSubscriptionSource(std::uint64_t id, std::string_view url, std::string_view agent,
                              std::string_view filter, std::uint32_t limit) override {
        return store_.protectSubscriptionSource(id, url, agent, filter, limit);
    }
    bool withSubscriptionSource(const LocalSubscription& source,
                                const SubscriptionSourceReceiver& receive) override {
        return store_.withSubscriptionSource(source, receive);
    }
    bool withSubscriptionAccount(const LocalNode& node,
                                 const std::function<void(std::string_view)>& receive) override {
        return store_.withSubscriptionAccount(node, receive);
    }
    std::optional<LocalCatalog> readCatalog() override {
        auto catalog = store_.readCatalog();
        if (catalog)
            remember(*catalog);
        return catalog;
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        auto state = store_.saveCatalog(write, candidate);
        if (state == CommitState::Committed)
            remember(candidate);
        return state;
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view changeId) const override {
        return store_.inspectCommit(changeId);
    }
    bool prepare(tests::ControlledSessionRuntime& runtime, const SessionStartRequest& request) {
        std::lock_guard guard(mutex_);
        if (versions_ != CatalogVersions{request.catalogRevision, request.runtimeRevision})
            return false;
        runtime.initialMembers = members_;
        runtime.initialProfileId = profile_;
        runtime.initialRoutingRules = rules_;
        return true;
    }
    void decorate(presentation::CatalogView& view) {
        std::lock_guard guard(mutex_);
        if (view.catalogRevision != versions_.catalogRevision)
            return;
        for (auto& node : view.nodes)
            if (auto match = regions_.find(node.id); match != regions_.end())
                node.regionCode = match->second;
    }

private:
    void remember(const LocalCatalog& catalog) {
        std::lock_guard guard(mutex_);
        versions_ = catalog.versions;
        profile_ = catalog.activeProfileId;
        rules_ = "MATCH,PROXY\n";
        for (const auto& profile : catalog.profiles)
            if (profile.id == profile_)
                rules_ = profile.rules;
        members_.clear();
        regions_.clear();
        for (const auto& node : catalog.nodes) {
            members_.push_back(node.id);
            const auto match = [&](const Endpoint& item) {
                if (node.name == item.name && node.host == item.host && node.port == item.port &&
                    node.passwordProtocol == item.protocol && node.vless.has_value() == item.vless)
                    regions_[node.id] = item.region;
            };
            for (const auto& item : local)
                match(item);
            for (const auto& group : groups)
                for (const auto& item : group.nodes)
                    match(item);
        }
    }
    SqliteCatalogStore store_;
    std::mutex mutex_;
    CatalogVersions versions_{};
    std::uint64_t profile_{};
    std::string rules_;
    std::vector<std::uint64_t> members_;
    std::map<std::uint64_t, std::string> regions_;
};

class PreviewActivity final : public ActivityLogSource {
public:
    bool available(ActivityCategory category) const noexcept override {
        return category == ActivityCategory::Proxy || category == ActivityCategory::Dns;
    }
};

bool seedActivity(ActivityStore& store, std::uint64_t now) {
    for (std::uint32_t i = 32; i > 0; --i) {
        const auto time = now - i * 60000;
        const auto outcome = i % 7 == 0   ? ActivityOutcome::Rejected
                             : i % 3 == 0 ? ActivityOutcome::Direct
                                          : ActivityOutcome::Proxied;
        if (!store.append(ActivityCategory::Proxy, {time, outcome, 16 + i * 19 % 111}) ||
            !store.append(
                ActivityCategory::Dns,
                {time, i % 13 ? ActivityOutcome::Resolved : ActivityOutcome::Failed, 3 + i % 11}))
            return false;
    }
    return true;
}

bool seedTraffic(TrafficStore& store, std::uint64_t hour) {
    auto stream = store.beginStream();
    if (!stream)
        return false;
    std::uint64_t sample{};
    for (std::uint64_t age = 144;; age -= age > 24 ? 4 : 1) {
        const auto size = (15 + (age * 59) % 117) * 1024 * 1024;
        if (!store.accumulate({*stream, 1, ++sample, {hour - age, size / 5, size, false, true}}))
            return false;
        if (!age)
            return true;
    }
}

void streamTraffic(std::stop_token stop, tests::ControlledTrafficSource& source,
                   tests::ControlledSessionRuntime& runtime) {
    std::uint64_t sample{}, upload{}, download{};
    while (source.waitForSample(stop, 1s)) {
        const auto generation = runtime.generation.load();
        if (!generation || !source.active.load() || stop.stop_requested())
            continue;
        ++sample;
        upload += (60 + sample * 17 % 75) * 1024;
        download += (395 + sample * 171 % 1290) * 1024;
        source.push({generation, sample, upload, download, sample * 1000});
    }
}

void post(DesktopLifecycle::Task action) {
    QMetaObject::invokeMethod(QCoreApplication::instance(), std::move(action),
                              Qt::QueuedConnection);
}

// 数据库、SQLite 的辅助文件及截图只能使用包内普通文件，不能通过已有链接改写外部文件。
bool safeFile(const QString& path) {
    const QFileInfo entry(path);
    if (entry.isSymLink() || entry.isJunction())
        return false;
    if (!entry.exists())
        return true;
    std::error_code error;
    return entry.isFile() &&
           std::filesystem::hard_link_count(Path(path.toStdWString()), error) == 1 && !error;
}

bool safeDatabase(const QString& path) {
    return safeFile(path) && safeFile(path + "-journal") && safeFile(path + "-wal") &&
           safeFile(path + "-shm");
}

// M12 在呈现前已生成路由名称。只在重开进程读取真实偏好后覆盖内存语言，让两层使用同一选择。
class ReopenPreferences final : public PreferenceStore {
public:
    ReopenPreferences(const Path& path, Language language) : store_(path), language_(language) {}
    std::optional<PreferenceSnapshot> readPreferences() override {
        auto value = store_.readPreferences();
        if (value)
            value->values.language = language_;
        return value;
    }
    std::optional<PreferenceSnapshot> savePreferences(std::uint64_t,
                                                      const PreferenceSnapshot&) override {
        return {};
    }

private:
    SqlitePreferenceStore store_;
    Language language_;
};

// 沿用 M25 的关窗握手。此处单独装配以在呈现前补充受控地区，并通过真实命令触发首轮测量。
class PreviewWindow {
public:
    PreviewWindow(DesktopRequests& requests, PreviewCatalog& catalog,
                  const tests::ControlledSessionRuntime& runtime, const QString& output,
                  bool reopen)
        : lifecycle_(
              diagnostics_,
              [&requests](auto ready) { requests.beginDesktopShutdown(std::move(ready)); }, post,
              [this] {
                  view_.allowClose();
                  QCoreApplication::exit(exitCode_);
              }),
          view_([this] {
              lifecycle_.requestShutdown();
              client_.beginShutdown();
          }),
          client_(requests, requests, requests, post) {
        view_.setCloseRetry([this] {
            if (lifecycle_.phase() == DesktopLifecycle::Phase::Waiting)
                client_.retryShutdown();
        });
        auto actions = client_.catalogActions();
        auto measure = actions.testAll;
        view_.bindCatalog(std::move(actions));
        client_.observeCatalog([this, &catalog, measure, reopen](presentation::CatalogView value) {
            catalog.decorate(value);
            const bool ready = disconnected_ && value.available && !value.busy &&
                               value.catalogRevision && value.runtimeRevision &&
                               !value.connectionGeneration && !value.connection && !value.pause &&
                               !value.waitingNetwork && !value.disconnecting;
            // 已确认清空的目录同样是可重开的合法快照。临时库首屏必须展示预置节点。
            measured_ = ready && value.preferences && !value.measurementPending &&
                        (reopen || !value.nodes.empty()) &&
                        std::ranges::all_of(value.nodes, [](const auto& node) {
                            return node.latencyMs.has_value();
                        });
            if (ready && !value.nodes.empty() && value.canTestAll && !tested_ && measure) {
                tested_ = true;
                QTimer::singleShot(0, view_.window(), measure);
            }
            view_.presentCatalog(std::move(value));
            if (synchronized_)
                show();
        });
        client_.start([this](presentation::ConnectionView state) {
            synchronized_ = state.sync == presentation::SyncState::Ready;
            disconnected_ = synchronized_ && state.confirmedOff && !state.releaseFault;
            view_.setDisconnectedConfirmed(disconnected_);
            if (lifecycle_.phase() == DesktopLifecycle::Phase::Waiting)
                view_.setCloseFailure(state.needsCloseRetry());
            if (state.sync == presentation::SyncState::Incompatible ||
                state.sync == presentation::SyncState::Unavailable)
                show();
        });
        if (!output.isEmpty()) {
            exitCode_ = 8;
            QObject::connect(&capture_, &QTimer::timeout, view_.window(), [this, output, &runtime] {
                if (!shown_ || !disconnected_ || !measured_ || !runtime.idle())
                    return;
                capture_.stop();
                QImage image(QSize(996, 662), QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                auto* window = view_.window();
                window->render(&image);
                QSaveFile file(output);
                exitCode_ = window->size() == image.size() && safeFile(output) &&
                                    file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") &&
                                    file.commit()
                                ? 0
                                : 7;
                window->close();
            });
            capture_.start(80);
            QTimer::singleShot(12000, view_.window(), [this] {
                if (capture_.isActive()) {
                    capture_.stop();
                    view_.window()->close();
                }
            });
        }
    }

private:
    void show() {
        if (shown_)
            return;
        shown_ = true;
        view_.window()->setWindowTitle("nuclearboat Preview");
        view_.window()->resize(996, 662);
        view_.show();
    }
    foundation::DiagnosticBuffer diagnostics_{16};
    DesktopLifecycle lifecycle_;
    presentation::ViewState view_;
    presentation::SdkClient client_;
    QTimer capture_;
    int exitCode_{};
    bool synchronized_{}, disconnected_{}, shown_{}, tested_{}, measured_{};
};

int run(const QDir& data, Language language, const QString& output, bool reopen = false) {
    const auto lockPath = data.filePath("preview.lock");
    if (!safeFile(lockPath))
        return 3;
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return 3;
    const auto now = static_cast<std::uint64_t>(QDateTime::currentMSecsSinceEpoch());
    const auto catalogFile = data.filePath("catalog.sqlite");
    const auto activityFile = data.filePath("activity.sqlite");
    const auto trafficFile = data.filePath("traffic.sqlite");
    if (!safeDatabase(catalogFile) || !safeDatabase(activityFile) || !safeDatabase(trafficFile) ||
        !seedCatalog(data, catalogFile, reopen ? Language::SimplifiedChinese : language,
                     now / 1000))
        return 4;
    auto activity = std::make_shared<SqliteActivityStore>(Path(activityFile.toStdWString()));
    auto traffic = std::make_shared<SqliteTrafficStore>(Path(trafficFile.toStdWString()));
    if ((!QFileInfo::exists(activityFile) && !seedActivity(*activity, now)) ||
        (!QFileInfo::exists(trafficFile) && !seedTraffic(*traffic, now / 3600000)))
        return 5;
    auto journal =
        std::make_shared<ActivityJournal>(activity, std::make_shared<PreviewActivity>(), true);
    auto history = std::make_shared<HourlyTrafficHistory>(traffic);
    auto source = std::make_shared<tests::ControlledTrafficSource>();
    tests::ControlledSessionRuntime runtime;
    VerifiedSession session(runtime);
    const Path path(catalogFile.toStdWString());
    auto store = std::make_unique<PreviewCatalog>(path);
    auto& catalog = *store;
    auto offline = std::make_unique<OfflineCatalog>(
        std::move(store), nullptr, nullptr, std::make_shared<PreviewSources>(), &runtime, &runtime);
    ProbeService probes{ProbeMethod::Tcp,
                        [](const ProbeTask& task, std::stop_token stop) -> LatencyResult {
                            std::this_thread::sleep_for(15ms);
                            if (stop.stop_requested())
                                return {task.identity, LatencyStatus::Cancelled, {}};
                            return {task.identity, LatencyStatus::Success,
                                    static_cast<std::uint32_t>(17 + task.target.nodeId * 19 % 113)};
                        }};
    std::unique_ptr<PreferenceStore> preferences;
    if (reopen)
        preferences = std::make_unique<ReopenPreferences>(path, language);
    else
        preferences = std::make_unique<SqlitePreferenceStore>(path);
    DesktopRequests requests([&] { return session.stop(); }, std::move(offline),
                             [&](const SessionStartRequest& request) -> SessionStartReceipt {
                                 if (!catalog.prepare(runtime, request))
                                     return false;
                                 return session.start(request);
                             },
                             {}, probes, std::move(preferences), SessionExecution::immediate,
                             source, {}, {}, {}, journal, history);
    std::jthread samples(streamTraffic, std::ref(*source), std::ref(runtime));
    PreviewWindow window(requests, catalog, runtime, output, reopen);
    return QApplication::exec();
}
} // namespace

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    application.setApplicationName("nuclearboat");
    application.setWindowIcon(QIcon(":/brand/nuclearboat.png"));
    application.setQuitOnLastWindowClosed(false);
    const auto args = application.arguments();
    const auto option = args.value(1);
    const bool capture = option == "--capture-zh" || option == "--capture-en";
    const bool reopen = option == "--reopen-zh" || option == "--reopen-en";
    const bool english = option == "--capture-en" || option == "--reopen-en";
    if (args.size() > 2 || (args.size() == 2 && !capture && !reopen))
        return 2;
    const QDir root(QDir::cleanPath(QCoreApplication::applicationDirPath() + "/.."));
    QString output;
    if (capture || reopen) {
        // 只核实包内 TLS 后端可加载；演示来源始终通过内存端口交付。
        if (!QSslSocket::supportsSsl() || QSslSocket::activeBackend() != "schannel")
            return 6;
        output = root.filePath(english ? "capture-en.png" : "capture-zh.png");
        if (!safeFile(output))
            return 7;
    }
    if (capture) {
        QTemporaryDir scratch(root.filePath(".preview-XXXXXX"));
        if (!scratch.isValid())
            return 4;
        return run(QDir(scratch.path()), english ? Language::English : Language::SimplifiedChinese,
                   output);
    }
    const QFileInfo data(root.filePath("Data"));
    if (data.isSymLink() || data.isJunction() || !root.mkpath("Data"))
        return 4;
    return run(QDir(data.filePath()), english ? Language::English : Language::SimplifiedChinese,
               output, reopen);
}
