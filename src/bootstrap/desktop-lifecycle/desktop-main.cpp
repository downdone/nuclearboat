// M25 · 本机 HTTP 代理入口。用户数据锁覆盖业务库的完整寿命，不修改系统代理。验证见 tests/e2e。
// 对象按声明逆序销毁。窗口先解绑，SDK 工作者退出后才释放会话和 Qt 的投递上下文。
#include "connection-session.hpp"
#include "desktop-binding.hpp"
#include "desktop-network.hpp"
#include "desktop-requests.hpp"
#include "desktop-startup.hpp"
#include "desktop-text.hpp"
#include "diagnostic-file.hpp"
#include "diagnostics.hpp"
#include "endpoint-probe.hpp"
#include "export-file-picker.hpp"
#include "hourly-traffic-history.hpp"
#include "https-import-reader.hpp"
#include "import-file-picker.hpp"
#include "local-proxy-runtime.hpp"
#include "local-proxy-session.hpp"
#include "managed-credentials.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include "sqlite-traffic-store.hpp"
#include "startup-lease-inspection.hpp"
#include <array>
#include <thread>

#include <QApplication>
#include <QFileDialog>
#include <QIcon>

#include "resume-deadline-filter.hpp"

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

int main(int argc, char** argv) {
    using namespace nuclearboat;
    foundation::DiagnosticBuffer diagnostics(128);
    bootstrap::DesktopInitialization startup(diagnostics);
    try {
        std::array<wchar_t, 32768> path{};
        const auto length =
            GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size())
            return EXIT_FAILURE;
        const std::filesystem::path host(path.data());
        const auto dataRoot = _wcsicmp(host.filename().c_str(), L"nuclearboat-desktop.exe") == 0
                                  ? host.parent_path().parent_path() / L"Data"
                                  : sdk::adapters::currentUserDataRoot();
        return bootstrap::runAfterLeaseInspection(
            [&] { return sdk::adapters::ReadOnlyControlLease(dataRoot); },
            sdk::application::ConnectionSession::canStartDesktop,
            [&](const sdk::adapters::ReadOnlyControlLease& lease) {
                QApplication application(argc, argv);
                application.setApplicationName(QStringLiteral("nuclearboat"));
                application.setWindowIcon(QIcon(QStringLiteral(":/brand/nuclearboat.png")));
                application.setQuitOnLastWindowClosed(false);

                std::optional<foundation::DiagnosticFile> output;
                std::optional<foundation::DiagnosticWriter> writer;
                startup.startDiagnosticOutput([&] {
                    output.emplace(dataRoot / "diagnostics.log");
                    writer.emplace(diagnostics, *output);
                });
                bootstrap::DesktopNetwork network(sdk::adapters::observePlatformNetwork);
                sdk::adapters::LocalProxyRuntime runtime(bootstrap::readMemberCredentials,
                                                         sdk::adapters::checkTcpService);
                auto store = [&] {
                    return std::make_unique<sdk::adapters::SqliteCatalogStore>(dataRoot /
                                                                               "catalog.sqlite3");
                };
                sdk::application::LocalProxySession session(runtime, lease, store);
                auto history = std::make_shared<sdk::application::HourlyTrafficHistory>(
                    std::make_shared<sdk::adapters::SqliteTrafficStore>(dataRoot /
                                                                        "traffic.sqlite"));
                auto files = std::make_shared<sdk::adapters::SelectedImportFiles>();
                bootstrap::ImportFileGrants grants(files);
                auto selection = std::make_shared<ui::presentation::ImportFileSelection>(
                    bootstrap::bindImportPicker(
                        grants,
                        [](ui::presentation::ImportFileKind kind) {
                            if (kind == ui::presentation::ImportFileKind::RoutingProfile) {
                                return std::filesystem::path(
                                    QFileDialog::getOpenFileName(
                                        QApplication::activeWindow(),
                                        ui::uiText("从本地文件导入", "Import from local file"), {},
                                        ui::uiText("规则配置 (*.conf)",
                                                   "Routing profiles (*.conf)"),
                                        nullptr, QFileDialog::DontResolveSymlinks)
                                        .toStdWString());
                            }
                            if (kind != ui::presentation::ImportFileKind::NodeList)
                                return std::filesystem::path{};
                            return std::filesystem::path(
                                QFileDialog::getOpenFileName(
                                    QApplication::activeWindow(),
                                    ui::uiText("导入演示清单", "Import demo list"), {},
                                    ui::uiText("JSON 清单 (*.json)", "JSON lists (*.json)"),
                                    nullptr, QFileDialog::DontResolveSymlinks)
                                    .toStdWString());
                        }),
                    [grants](contract::FileToken token) { grants.revoke(token); });
                auto targets = std::make_shared<sdk::adapters::SelectedExportFiles>();
                auto exports = bootstrap::bindExportPicker(targets, [] {
                    return std::filesystem::path(
                        QFileDialog::getSaveFileName(
                            QApplication::activeWindow(), ui::uiText("导出节点", "Export nodes"),
                            "nuclearboat.json",
                            ui::uiText("JSON 清单 (*.json)", "JSON lists (*.json)"), nullptr,
                            QFileDialog::DontResolveSymlinks)
                            .toStdWString());
                });
                return bootstrap::runDesktopHost(
                    startup, {},
                    [&] {
                        auto catalog = std::make_unique<sdk::application::OfflineCatalog>(
                            store(), files, targets,
                            std::make_shared<sdk::adapters::HttpsImportReader>(), &runtime,
                            &runtime);
                        return sdk::application::DesktopRequests(
                            [&] { return session.stop(); }, std::move(catalog),
                            [&](const auto& request) { return session.start(request); }, {},
                            {.method = sdk::application::ProbeMethod::Tcp,
                             .execute =
                                 sdk::application::ProbeExecutors{
                                     .tcp = sdk::adapters::measureTcpEndpoint,
                                     .http =
                                         [&](const auto& task, std::stop_token stop) {
                                             return runtime.measure(task, stop);
                                         },
                                     .icmp = sdk::adapters::measureIcmpEndpoint},
                             .allowWhileConnected = true},
                            std::make_unique<sdk::adapters::SqlitePreferenceStore>(
                                dataRoot / "catalog.sqlite3"),
                            sdk::application::SessionExecution::worker, runtime.traffic(), {}, {},
                            {}, {}, history);
                    },
                    [&](bootstrap::DesktopPorts ports,
                        bootstrap::DesktopLifecycle::Dispatch begin) {
                        return bootstrap::DesktopBinding(
                            ports, diagnostics, std::move(begin), [&] { application.quit(); },
                            selection, exports);
                    },
                    [&](sdk::application::DesktopRequests& control) {
                        bootstrap::ResumeDeadlineFilter wake(
                            [&] { control.checkResumeDeadline(); });
                        std::jthread watch([&](std::stop_token stop) {
                            while (!stop.stop_requested()) {
                                if (const auto lost = runtime.poll(stop))
                                    control.reportSessionExit(contract::RuntimeGeneration{lost},
                                                              sdk::application::SessionExit::core);
                                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                            }
                        });
                        return application.exec();
                    },
                    [&](sdk::application::DesktopRequests& control) {
                        return network.bind([&control](sdk::application::NetworkSample sample) {
                            control.reportNetworkStatus(sample);
                        });
                    });
            },
            [&](bootstrap::StartupBlock reason) {
                using Block = bootstrap::StartupBlock;
                const auto code = reason == Block::AlreadyRunning ? foundation::ErrorCode::Busy
                                  : reason == Block::RecoveryRequired
                                      ? foundation::ErrorCode::Unconfirmed
                                      : foundation::ErrorCode::Unavailable;
                startup.recordFailure(code);
                // 初次核查不依赖 Qt 平台插件。此处没有可用的业务窗口。
                const wchar_t* chinese = reason == Block::AlreadyRunning ? L"本地目录正在使用中"
                                         : reason == Block::RecoveryRequired
                                             ? L"上次代理设置的归还状态未确认，已停止启动。"
                                             : L"无法锁定本地目录";
                const wchar_t* english = reason == Block::AlreadyRunning
                                             ? L"The local catalog is already in use."
                                         : reason == Block::RecoveryRequired
                                             ? L"Startup stopped. Restoration of the previous "
                                               L"proxy settings has not been confirmed."
                                             : L"Could not lock the local catalog.";
                // 取得排他权前禁止访问偏好库，启动阻断提示跟随系统界面语言。
                const auto* text =
                    PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english;
                MessageBoxW(nullptr, text, L"nuclearboat", MB_OK | MB_ICONWARNING);
                return EXIT_FAILURE;
            });
    } catch (...) {
        startup.recordFailure(foundation::ErrorCode::Internal);
        return EXIT_FAILURE;
    }
}
