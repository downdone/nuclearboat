// U32 · 离线核对 HTTPS 来源和本地只读授权。无网络请求，文件仅在独立临时目录创建。
// 验证入口见同目录 unit-cases 和 CTest，实际分块及跳转另由 I8 验证。
#include "import-source-reader.hpp"
#include "https-import-reader-private.hpp"
#include "https-import-reader.hpp"
#include "selected-import-files.hpp"

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <windows.h>

#include <barrier>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <future>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <variant>

using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;
using namespace std::chrono_literals;

namespace {
using Clock = std::chrono::steady_clock;
using Purpose = ImportFilePurpose;
constexpr std::size_t limitBytes = 1024 * 1024;

struct InputFixture {
    QTemporaryDir directory;
    std::filesystem::path path;

    bool write(std::string_view bytes, const QString& filename = QStringLiteral("选定文件.bin")) {
        if (!directory.isValid())
            return false;
        path = directory.filePath(filename).toStdWString();
        std::ofstream output(path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        return output.good();
    }

    // 适配器仍存活时检查句柄，防止容器析构掩盖失败路径的资源泄漏。
    bool canOpenExclusively() const {
        auto handle = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        return handle != INVALID_HANDLE_VALUE && CloseHandle(handle);
    }
};
} // namespace

class ImportSourceReaderTests : public QObject {
    Q_OBJECT
private slots:
    void httpsOriginRequiresAnExplicitValidHostAndStrictEncoding() {
        for (const auto* url : {"https://source.invalid", "HTTPS://source.invalid:443/route",
                                "https://[2001:db8::1]:8443/import", "https://source.invalid:1",
                                "https://source.invalid:65535/path%20name?a=1&b=2",
                                "https://source.invalid/规则?key=fixture%23value"})
            QVERIFY(detail::validHttpsSource({url}));
        HttpsImportReader reader;
        for (const auto* url : {"",
                                "//source.invalid",
                                "http://source.invalid",
                                "file:///fixture.conf",
                                "https://",
                                "https:///path",
                                "https://?a",
                                "https://:443/path",
                                "https://source.invalid:",
                                "https://host:0",
                                "https://host:65536",
                                "https://host:invalid",
                                "https://[::1",
                                "https://@host",
                                "https://user:pass@host",
                                "https://host/#",
                                "https://host/#part",
                                "https://host\\path",
                                "https://host/ab cd",
                                "https://host/%",
                                "https://host/%zz",
                                "https://host/%00",
                                "https://host/?a=%0D%0A",
                                "https://host/%7f",
                                "https://host/%5C",
                                "https://host/\r\n",
                                "https://host/\xff"}) {
            QVERIFY(!detail::validHttpsSource({url}));
            QCOMPARE(std::get<RemoteReadFailure>(reader.readRemote({url}, {})),
                     RemoteReadFailure::InvalidInput);
        }
    }

    void httpsAddressAndUserAgentHaveSeparateByteBudgetsBeforeAnyNetworkAccess() {
        const std::string prefix = "https://source.invalid/";
        RemoteSource source{prefix + std::string(4096 - prefix.size(), 'x'), std::string(256, 'A')};
        QVERIFY(detail::validHttpsSource(source));
        source.url.push_back('x');
        QVERIFY(!detail::validHttpsSource(source));
        source.url = prefix;
        source.userAgent.push_back('A');
        QVERIFY(!detail::validHttpsSource(source));
        for (const auto* invalid : {"a\tb", "a\r\nX-Extra: value", "a\x7f", "名称"}) {
            source.userAgent = invalid;
            QVERIFY(!detail::validHttpsSource(source));
        }
        source.userAgent = "nuclearboat/1.0 (test)";
        QVERIFY(detail::validHttpsSource(source));
        std::stop_source cancel;
        cancel.request_stop();
        HttpsImportReader reader;
        QCOMPARE(std::get<RemoteReadFailure>(reader.readRemote(source, cancel.get_token())),
                 RemoteReadFailure::Cancelled);
        // U32 使用 QTEST_APPLESS_MAIN。无事件循环环境不能为有效来源尝试建立连接。
        QCOMPARE(std::get<RemoteReadFailure>(reader.readRemote(source, {})),
                 RemoteReadFailure::Unavailable);
    }

    void selectedProfileReturnsOnlyTheUtf8FilenameAndBytesFromOneGrant() {
        InputFixture input;
        const std::string rules = "DOMAIN,host.invalid,DIRECT\r\nMATCH,PROXY\r\n";
        QVERIFY(input.write(rules, QStringLiteral("选定文件.CoNF")));
        SelectedImportFiles files;
        const auto expires = Clock::now() + 60s;
        const auto token = files.authorize(input.path, 7, Purpose::RoutingProfile, expires);
        QVERIFY(token);
        const AuthorizedFileRead request{*token, 7, Purpose::RoutingProfile};
        const ProfileFileResult denied = ReadFailure::Unauthorized;
        QVERIFY(files.readProfileFile({*token, 8, Purpose::RoutingProfile}, {}) == denied);
        QVERIFY(files.readProfileFile({*token, 7, Purpose::NodeList}, {}) == denied);
        const ProfileFileResult expected = ProfileFileContent{"选定文件.CoNF", rules};
        QVERIFY(files.readProfileFile(request, {}) == expected);
        QVERIFY(files.readProfileFile(request, {}) == denied);
        QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Unauthorized});
        const auto other = files.authorize(input.path, 7, Purpose::NodeList, expires);
        QVERIFY(other);
        const AuthorizedFileRead nodeList{*other, 7, Purpose::NodeList};
        QVERIFY(files.readProfileFile(nodeList, {}) == denied);
        QVERIFY(files.readProfileFile({*other, 7, Purpose::RoutingProfile}, {}) == denied);
        QVERIFY(files.readFile(nodeList, {}) == SourceContent{rules});
        QVERIFY(input.canOpenExclusively());
    }

    void profileExtensionAndSizeAreCheckedAfterConsumptionBeforeDelivery() {
        SelectedImportFiles files;
        for (const auto size : {32767u, 32768u, 32769u}) {
            InputFixture input;
            const std::string bytes(size, 'a');
            QVERIFY(input.write(bytes, QStringLiteral("Rules.conf")));
            const auto token =
                files.authorize(input.path, 7, Purpose::RoutingProfile, Clock::now() + 60s);
            QVERIFY(token);
            const AuthorizedFileRead request{*token, 7, Purpose::RoutingProfile};
            const auto result = files.readProfileFile(request, {});
            if (size > 32768)
                QVERIFY(result == ProfileFileResult{ReadFailure::TooLarge});
            else {
                const ProfileFileResult expected = ProfileFileContent{"Rules.conf", bytes};
                QVERIFY(result == expected);
            }
            QVERIFY(files.readProfileFile(request, {}) ==
                    ProfileFileResult{ReadFailure::Unauthorized});
            QVERIFY(input.canOpenExclusively());
        }
        // 沙盒临时目录较长，用多字节字符构造 129 个 UTF-8 字节，避免先触及 MAX_PATH。
        const QString oversizedName = QString(41, QChar(u'测')) + QStringLiteral("a.conf");
        QCOMPARE(oversizedName.toUtf8().size(), 129);
        for (const auto& name : {QStringLiteral("Rules"), QStringLiteral("Rules.conf.bak"),
                                 QStringLiteral(".conf"), oversizedName}) {
            InputFixture input;
            QVERIFY(input.write("MATCH,PROXY", name));
            const auto token =
                files.authorize(input.path, 7, Purpose::RoutingProfile, Clock::now() + 60s);
            QVERIFY(token);
            const AuthorizedFileRead request{*token, 7, Purpose::RoutingProfile};
            QVERIFY(files.readProfileFile(request, {}) ==
                    ProfileFileResult{ReadFailure::InvalidInput});
            QVERIFY(files.readProfileFile(request, {}) ==
                    ProfileFileResult{ReadFailure::Unauthorized});
            QVERIFY(input.canOpenExclusively());
        }
    }

    void profileRevocationCancellationAndReplacementNeverAllowReplay() {
        InputFixture input;
        const auto filename = QStringLiteral("Rules.conf");
        QVERIFY(input.write("MATCH,PROXY", filename));
        SelectedImportFiles files;
        const auto grant = [&] {
            return files.authorize(input.path, 7, Purpose::RoutingProfile, Clock::now() + 60s);
        };
        const auto revoked = grant();
        const auto cancelled = grant();
        const auto replaced = grant();
        QVERIFY(revoked && cancelled && replaced);
        files.revoke(*revoked);
        const ProfileFileResult denied = ReadFailure::Unauthorized;
        QVERIFY(files.readProfileFile({*revoked, 7, Purpose::RoutingProfile}, {}) == denied);
        const AuthorizedFileRead first{*cancelled, 7, Purpose::RoutingProfile};
        std::stop_source stop;
        stop.request_stop();
        QVERIFY(files.readProfileFile(first, stop.get_token()) ==
                ProfileFileResult{ReadFailure::Cancelled});
        QVERIFY(files.readProfileFile(first, {}) == denied);
        std::error_code error;
        std::filesystem::rename(input.path, input.path.parent_path() / "original", error);
        QVERIFY(!error && input.write("MATCH,WRONG", filename));
        const AuthorizedFileRead second{*replaced, 7, Purpose::RoutingProfile};
        QVERIFY(files.readProfileFile(second, {}) == ProfileFileResult{ReadFailure::Unavailable});
        QVERIFY(files.readProfileFile(second, {}) == denied);
        QVERIFY(input.canOpenExclusively());
    }

    void invalidSelectionsAndBindingsCannotIssueGrants() {
        InputFixture input;
        QVERIFY(input.write("[]"));
        SelectedImportFiles files;
        const auto expires = Clock::now() + 60s;
        const auto root = input.path.parent_path();
        QVERIFY(!files.authorize({}, 7, Purpose::NodeList, expires));
        QVERIFY(!files.authorize(root, 7, Purpose::NodeList, expires));
        QVERIFY(!files.authorize(root / "missing", 7, Purpose::NodeList, expires));
        QVERIFY(!files.authorize(input.path, 0, Purpose::NodeList, expires));
        QVERIFY(!files.authorize(input.path, 7, static_cast<Purpose>(9), expires));
        QVERIFY(!files.authorize(input.path, 7, Purpose::NodeList, Clock::now()));
        QVERIFY(input.canOpenExclusively());
    }

    void wrongInstanceOrPurposeLeavesReadOnlyGrantAvailableOnce() {
        InputFixture input;
        QVERIFY(input.write("rules"));
        QVERIFY(SetFileAttributesW(input.path.c_str(), FILE_ATTRIBUTE_READONLY));
        const auto restore =
            qScopeGuard([&] { SetFileAttributesW(input.path.c_str(), FILE_ATTRIBUTE_NORMAL); });
        SelectedImportFiles files;
        const auto token =
            files.authorize(input.path, 7, Purpose::RoutingProfile, Clock::now() + 60s);
        QVERIFY(token && token->value);
        QVERIFY(input.canOpenExclusively());
        const AuthorizedFileRead request{*token, 7, Purpose::RoutingProfile};
        const SourceContent denied = ReadFailure::Unauthorized;
        QVERIFY(files.readFile({*token, 8, Purpose::RoutingProfile}, {}) == denied);
        QVERIFY(files.readFile({*token, 7, Purpose::NodeList}, {}) == denied);
        QVERIFY(files.readFile(request, {}) == SourceContent{std::string{"rules"}});
        QVERIFY(files.readFile(request, {}) == denied);
        QVERIFY(input.canOpenExclusively());
    }

    void concurrentReadersDeliverOneCompleteInput() {
        InputFixture input;
        const std::string bytes(limitBytes, 'x');
        QVERIFY(input.write(bytes));
        SelectedImportFiles files;
        const auto token = files.authorize(input.path, 7, Purpose::NodeList, Clock::now() + 60s);
        QVERIFY(token);
        const AuthorizedFileRead request{*token, 7, Purpose::NodeList};
        std::barrier ready(2);
        auto read = [&] {
            ready.arrive_and_wait();
            return files.readFile(request, {});
        };
        auto worker = std::async(std::launch::async, read);
        const auto first = read();
        const auto second = worker.get();
        const SourceContent denied = ReadFailure::Unauthorized;
        const SourceContent expected = bytes;
        QVERIFY((first == expected && second == denied) || (first == denied && second == expected));
        QVERIFY(files.readFile(request, {}) == denied);
        QVERIFY(input.canOpenExclusively());
    }

    void cancelledReadConsumesOnlyItsOwnGrant() {
        InputFixture input;
        QVERIFY(input.write("[]"));
        SelectedImportFiles files;
        const auto expires = Clock::now() + 60s;
        const auto first = files.authorize(input.path, 7, Purpose::NodeList, expires);
        const auto second = files.authorize(input.path, 7, Purpose::NodeList, expires);
        QVERIFY(first && second && first != second);
        const AuthorizedFileRead request{*first, 7, Purpose::NodeList};
        std::stop_source stop;
        stop.request_stop();
        QVERIFY(files.readFile(request, stop.get_token()) == SourceContent{ReadFailure::Cancelled});
        QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Unauthorized});
        QVERIFY(input.canOpenExclusively());
        QVERIFY(files.readFile({*second, 7, Purpose::NodeList}, {}) ==
                SourceContent{std::string{"[]"}});
    }

    void expiredReadReleasesInputAndCannotBeReplayed() {
        InputFixture input;
        QVERIFY(input.write("[]"));
        SelectedImportFiles files;
        const auto expires = Clock::now() + 250ms;
        const auto token = files.authorize(input.path, 7, Purpose::NodeList, expires);
        QVERIFY(token);
        const AuthorizedFileRead request{*token, 7, Purpose::NodeList};
        // MinGW 定时等待可能提前返回。以签发令牌使用的同一单调时钟为准。
        while (Clock::now() < expires)
            std::this_thread::sleep_until(expires);
        QVERIFY(Clock::now() >= expires);
        QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Expired});
        QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Unauthorized});
        QVERIFY(input.canOpenExclusively());
    }

    void revocationInvalidatesOnlyTheSelectedToken() {
        InputFixture input;
        QVERIFY(input.write("[]"));
        SelectedImportFiles files;
        const auto expires = Clock::now() + 60s;
        const auto first = files.authorize(input.path, 7, Purpose::NodeList, expires);
        const auto second = files.authorize(input.path, 7, Purpose::NodeList, expires);
        QVERIFY(first && second);
        files.revoke(*first);
        files.revoke(*first);
        QVERIFY(files.readFile({*first, 7, Purpose::NodeList}, {}) ==
                SourceContent{ReadFailure::Unauthorized});
        QVERIFY(input.canOpenExclusively());
        QVERIFY(files.readFile({*second, 7, Purpose::NodeList}, {}) ==
                SourceContent{std::string{"[]"}});
    }

    void sameNameAndSizeCannotSubstituteAnotherFile() {
        InputFixture input;
        QVERIFY(input.write("old"));
        SelectedImportFiles files;
        const auto token = files.authorize(input.path, 7, Purpose::NodeList, Clock::now() + 60s);
        QVERIFY(token);
        const AuthorizedFileRead request{*token, 7, Purpose::NodeList};
        // 保留原文件，防止文件系统重用已删除文件的标识。
        std::error_code error;
        std::filesystem::rename(input.path, input.path.parent_path() / "original", error);
        QVERIFY(!error);
        QVERIFY(input.write("new"));
        QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Unavailable});
        QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Unauthorized});
        QVERIFY(input.canOpenExclusively());
    }

    void byteLimitIsCheckedAtReadForBothPurposes() {
        for (auto purpose : {Purpose::NodeList, Purpose::RoutingProfile}) {
            for (auto size : {limitBytes - 1, limitBytes, limitBytes + 1}) {
                InputFixture input;
                std::string bytes(size, 'x');
                bytes[65535] = '\0';
                bytes.back() = 'z';
                QVERIFY(input.write(bytes));
                SelectedImportFiles files;
                const auto token = files.authorize(input.path, 7, purpose, Clock::now() + 60s);
                QVERIFY(token);
                const AuthorizedFileRead request{*token, 7, purpose};
                const auto result = files.readFile(request, {});
                if (size > limitBytes)
                    QVERIFY(result == SourceContent{ReadFailure::TooLarge});
                else
                    QVERIFY(result == SourceContent{bytes});
                QVERIFY(files.readFile(request, {}) == SourceContent{ReadFailure::Unauthorized});
                QVERIFY(input.canOpenExclusively());
            }
        }
    }

    void validTokenIsConsumedEvenWhenCancelled() {
        NodeListSource source({7}, 20, "[]");
        QCOMPARE(std::get<ReadFailure>(source.readNodeList({8}, 10, false)),
                 ReadFailure::Unauthorized);
        QCOMPARE(std::get<ReadFailure>(source.readNodeList({7}, 10, true)), ReadFailure::Cancelled);
        QCOMPARE(std::get<ReadFailure>(source.readNodeList({7}, 11, false)),
                 ReadFailure::Unauthorized);
    }

    void enforcesLimitOnActualBytes() {
        constexpr std::size_t limit = 1024 * 1024;
        NodeListSource allowed({1}, 10, std::string(limit, 'x'));
        QCOMPARE(std::get<std::string>(allowed.readNodeList({1}, 9, false)).size(), limit);
        NodeListSource tooLarge({2}, 10, std::string(limit + 1, 'x'));
        QCOMPARE(std::get<ReadFailure>(tooLarge.readNodeList({2}, 9, false)),
                 ReadFailure::TooLarge);
    }
};

QTEST_APPLESS_MAIN(ImportSourceReaderTests)
#include "import-source-reader.unit-tests.moc"
