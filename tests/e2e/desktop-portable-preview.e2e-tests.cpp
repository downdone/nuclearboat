// D28.1 · portableStartup 在隔离的 Windows 进程环境验证已打包预览、故障拒绝和独立守护。
// D28.2 · portableMaintenance 只在临时副本内核验整包升级、迁移事务、回退与卸载。
// D28.3 · portablePerformance 独立测量首次初始化和六次重开。每次调用用单独的 Job 核查退出。
// D28.4 · portableRelease 核对重新解压的候选包，实际运行仅在独立副本内完成。
// 仅对临时副本注入故障。子进程不继承开发环境，不调用接管、恢复或真实内核入口。
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "../support/desktop-screenshot.hpp"
#include "connection-session.hpp"
#include "portable-maintenance.hpp"
#include "sqlite-catalog-store.hpp"
#include "system-proxy-lease.hpp"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>
#include <QtTest/QTest>

#include <sqlite3.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <filesystem>
#include <system_error>
#include <vector>

namespace {
using nuclearboat::bootstrap::LeaseProof;
using nuclearboat::bootstrap::PortableMaintenance;
using Path = PortableMaintenance::Path;
namespace adapters = nuclearboat::sdk::adapters;
namespace app = nuclearboat::sdk::application;

bool copyDirectory(const QDir& source, const QDir& target) {
    if (!source.isReadable() || !target.mkpath("."))
        return false;
    const auto files =
        source.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const auto& file : files) {
        if (file.isSymLink() || file.isJunction())
            return false;
        const auto path = target.filePath(file.fileName());
        if (file.isDir()) {
            if (!copyDirectory(QDir(file.absoluteFilePath()), QDir(path)))
                return false;
        } else if (!file.isFile() || !QFile::copy(file.absoluteFilePath(), path)) {
            return false;
        }
    }
    return true;
}

struct LaunchObservation {
    qint64 elapsedUs{};
    SIZE_T peakJobBytes{};
    DWORD totalProcesses{}, activeProcesses{};
    int exitCode{-1};
    bool timedOut{};
    QStringList images;
};

// 仅查看本轮私有 Job 中的进程。取得句柄后再次核实归属，避免短命进程退出后 PID 被复用。
void observeGuardJob(HANDLE job, QStringList& images) {
    struct ProcessList {
        DWORD assigned, count;
        ULONG_PTR ids[8];
    } list{};
    static_assert(offsetof(ProcessList, ids) ==
                  offsetof(JOBOBJECT_BASIC_PROCESS_ID_LIST, ProcessIdList));
    QElapsedTimer timer;
    timer.start();
    do {
        if (!QueryInformationJobObject(job, JobObjectBasicProcessIdList, &list, sizeof(list),
                                       nullptr) ||
            !list.count)
            break;
        for (DWORD i = 0; i < list.count; ++i) {
            const auto process =
                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(list.ids[i]));
            if (!process)
                continue;
            const auto close = qScopeGuard([&] { CloseHandle(process); });
            BOOL belongs{};
            wchar_t path[32768];
            DWORD length = DWORD(std::size(path));
            if (IsProcessInJob(process, job, &belongs) && belongs &&
                QueryFullProcessImageNameW(process, 0, path, &length)) {
                const auto image = QFileInfo(QString::fromWCharArray(path, length)).fileName();
                if (!images.contains(image, Qt::CaseInsensitive))
                    images.push_back(image);
            }
        }
        QThread::msleep(1);
    } while (timer.elapsed() < 250);
}

class PortablePreview final {
public:
    explicit PortablePreview(const QString& directory)
        : root(QDir(directory).filePath("便携 预览")), work(QDir(directory).filePath("work")) {}

    bool prepare(const QDir& source) {
        const auto system = qEnvironmentVariable("SystemRoot");
        if (system.isEmpty() || source.exists("Data") || !source.exists("nuclearboat.exe") ||
            !source.exists("runtime/nuclearboat-proxy-guard.exe") || !work.mkpath("."))
            return false;
        // 复制目的地不能落在源目录内，否则复制时会递归进入刚创建的副本。
        if (work.canonicalPath().startsWith(source.canonicalPath() + '/', Qt::CaseInsensitive) ||
            !copyDirectory(source, root))
            return false;
        const auto isolated = QDir::toNativeSeparators(work.absolutePath());
        environment.insert("SystemRoot", system);
        environment.insert("WINDIR", system);
        environment.insert("PATH", system + "\\System32;" + system);
        for (const auto* key : {"TEMP", "TMP", "USERPROFILE", "HOME", "APPDATA", "LOCALAPPDATA"})
            environment.insert(key, isolated);
        return true;
    }

    bool run(const QString& option, int expectedExitCode = 0) const {
        return runIn(root, option, expectedExitCode);
    }

    bool measure(const QString& option, LaunchObservation& result,
                 bool consoleTrace = false) const {
        // 创建时即绑定整棵进程树，不能在启动后再追溯或误查其他安装实例。
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (!job)
            return false;
        const auto close = qScopeGuard([&] { CloseHandle(job); });
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                     sizeof(limits)))
            return false;
        SIZE_T bytes{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (!bytes)
            return false;
        std::vector<unsigned char> buffer(bytes);
        STARTUPINFOEXW info{};
        info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &bytes))
            return false;
        const auto cleanup =
            qScopeGuard([&] { DeleteProcThreadAttributeList(info.lpAttributeList); });
        if (!UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                       &job, sizeof(job), nullptr, nullptr))
            return false;
        QProcess child;
        child.setProcessEnvironment(environment);
        child.setWorkingDirectory(work.absolutePath());
        child.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments* args) {
            info.StartupInfo = *args->startupInfo;
            info.StartupInfo.cb = sizeof(info);
            args->startupInfo = &info.StartupInfo;
            args->flags |= EXTENDED_STARTUPINFO_PRESENT;
            // 独立守护是控制台程序，自检无需系统为其再创建控制台宿主。
            if (option == "--self-check") {
                args->flags &= ~(CREATE_NEW_CONSOLE | CREATE_NO_WINDOW | DETACHED_PROCESS);
                args->flags |= consoleTrace ? CREATE_NO_WINDOW : DETACHED_PROCESS;
            }
        });
        const auto program =
            option == "--self-check" ? "runtime/nuclearboat-proxy-guard.exe" : "nuclearboat.exe";
        QElapsedTimer clock;
        clock.start();
        child.start(root.absoluteFilePath(program), {option});
        const bool started = child.waitForStarted(5000);
        if (started && option == "--self-check") {
            observeGuardJob(job, result.images);
            qInfo() << "D28.4" << (consoleTrace ? "CREATE_NO_WINDOW" : "DETACHED_PROCESS")
                    << "job images" << result.images;
        }
        const auto remaining = std::max<qint64>(0, 30000 - clock.elapsed());
        const bool finished = started && (child.state() == QProcess::NotRunning ||
                                          child.waitForFinished(int(remaining)));
        result.elapsedUs = clock.nsecsElapsed() / 1000;
        if (!finished) {
            result.timedOut = child.error() == QProcess::Timedout;
            if (child.state() != QProcess::NotRunning) {
                child.kill();
                child.waitForFinished(5000);
            }
            return false;
        }
        result.exitCode = child.exitCode();
        // 退出和 Job 记账有先后。仅在计时结束后短暂等候记账，不能依靠关闭 Job 来通过。
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        for (int i = 0;; ++i) {
            if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &accounting,
                                           sizeof(accounting), nullptr))
                return false;
            if (!accounting.ActiveProcesses || i == 100)
                break;
            QThread::msleep(10);
        }
        result.activeProcesses = accounting.ActiveProcesses;
        result.totalProcesses = accounting.TotalProcesses;
        if (!QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                       sizeof(limits), nullptr))
            return false;
        result.peakJobBytes = limits.PeakJobMemoryUsed;
        const bool single = option == "--verify" || (option == "--self-check" && !consoleTrace);
        return child.exitStatus() == QProcess::NormalExit && !result.exitCode &&
               !result.activeProcesses && result.totalProcesses == (single ? 1u : 2u);
    }

    bool runIn(const QDir& directory, const QString& option, int expectedExitCode = 0) const {
        const auto program =
            option == "--self-check" ? "runtime/nuclearboat-proxy-guard.exe" : "nuclearboat.exe";
        QProcess child;
        child.setWorkingDirectory(work.absolutePath());
        child.setProcessEnvironment(environment);
        QElapsedTimer elapsed;
        elapsed.start();
        child.start(directory.absoluteFilePath(program), {option});
        if (!child.waitForStarted(5000))
            return false;
        if (child.state() != QProcess::NotRunning && !child.waitForFinished(30000)) {
            child.kill();
            child.waitForFinished(5000);
            return false;
        }
        qInfo() << QTest::currentTestFunction() << option << "exit" << child.exitCode() << "ms"
                << elapsed.elapsed();
        return child.exitStatus() == QProcess::NormalExit && child.exitCode() == expectedExitCode;
    }

    QImage capture(const QString& locale, const QString& screenshot, bool reopen = false) const {
        const auto stem = "capture-" + locale;
        const auto path = root.filePath(stem + ".png");
        if (QFile::exists(path) || !run((reopen ? "--reopen-" : "--capture-") + locale))
            return {};
        const auto image = QImage(path, "PNG").convertToFormat(QImage::Format_ARGB32);
        if (image.width() < 996 || image.height() < 662)
            return {};
        // 文件尺寸正确仍可能只有纯色背景。要求图像中实际绘制出不同像素。
        const auto background = image.pixel(0, 0);
        for (int y = 0; y < image.height(); y += 8)
            for (int x = 0; x < image.width(); x += 8)
                if (image.pixel(x, y) != background)
                    return nuclearboat::tests::recordScreenshot(screenshot, image) ? image
                                                                                   : QImage{};
        return {};
    }

    const QDir root;

private:
    const QDir work;
    QProcessEnvironment environment;
};

bool damageCopy(const QString& path) {
    // 保持文件长度，确保校验真正覆盖内容变更。
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) || file.size() < 2)
        return false;
    const auto offset = file.size() / 2;
    char byte{};
    return file.seek(offset) && file.getChar(&byte) && file.seek(offset) &&
           file.putChar(static_cast<char>(byte ^ 1)) && file.flush();
}

QByteArray readFile(const Path& path) {
    QFile file(QString::fromStdWString(path.wstring()));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool overwrite(const Path& path, const QByteArray& bytes) {
    QFile file(QString::fromStdWString(path.wstring()));
    return file.open(QIODevice::ExistingOnly | QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size() && file.flush();
}

// 同一套件的两个虚构发布版本，仅在候选 qt.conf 追加空行并更新其清单摘要。
bool distinguishCandidate(const Path& candidate) {
    const auto config = candidate / L"runtime/qt.conf";
    const auto manifest = candidate / L"SHA256SUMS";
    const auto old = readFile(config);
    auto records = readFile(manifest);
    const auto record = [](const QByteArray& value) {
        return QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex() +
               "  runtime/qt.conf\n";
    };
    if (old.isEmpty() || records.count(record(old)) != 1)
        return false;
    const auto next = old + '\n';
    return overwrite(config, next) &&
           overwrite(manifest, records.replace(record(old), record(next)));
}

// 与 U22 相同，仅从系统目录加载 SQLite C API。触发器只在迁移副本的回执写入点拒写。
bool rejectReceipt(const Path& catalog) {
    const auto module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module)
        return false;
    const auto release = qScopeGuard([&] { FreeLibrary(module); });
    const auto open =
        std::bit_cast<decltype(&sqlite3_open16)>(GetProcAddress(module, "sqlite3_open16"));
    const auto close =
        std::bit_cast<decltype(&sqlite3_close_v2)>(GetProcAddress(module, "sqlite3_close_v2"));
    const auto exec =
        std::bit_cast<decltype(&sqlite3_exec)>(GetProcAddress(module, "sqlite3_exec"));
    if (!open || !close || !exec)
        return false;
    sqlite3* db{};
    const auto cleanup = qScopeGuard([&] {
        if (db)
            close(db);
    });
    return open(catalog.c_str(), &db) == SQLITE_OK &&
           exec(db,
                "CREATE TRIGGER reject_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                "SELECT RAISE(ABORT,'fixture'); END;",
                nullptr, nullptr, nullptr) == SQLITE_OK;
}

quint32 catalogVersion(const Path& catalog) {
    // SQLite 文件头偏移 60 是用户版本。库已关闭，核对它不会再次触发迁移。
    const auto bytes = readFile(catalog);
    return bytes.size() >= 100 ? qFromBigEndian<quint32>(bytes.constData() + 60) : 0;
}

struct InstalledFiles {
    QByteArray manifest, config, catalog, activity, traffic;
    explicit InstalledFiles(const Path& root)
        : manifest(readFile(root / L"SHA256SUMS")), config(readFile(root / L"runtime/qt.conf")),
          catalog(readFile(root / L"Data/catalog.sqlite")),
          activity(readFile(root / L"Data/activity.sqlite")),
          traffic(readFile(root / L"Data/traffic.sqlite")) {}
    bool operator==(const InstalledFiles&) const = default;
};

LeaseProof proof(adapters::RecoveryEvidence& evidence) {
    const adapters::SystemProxyInspection inspection(evidence);
    if (app::ConnectionSession::canStartDesktop(inspection))
        return LeaseProof::Safe;
    return inspection.inspectLease().endpointReference == app::EndpointReference::Present
               ? LeaseProof::Referenced
               : LeaseProof::Unconfirmed;
}
} // namespace

class DesktopPortablePreviewTests final : public QObject {
    Q_OBJECT

private slots:
    void portableStartup() {
        if (qgetenv("NUCLEARBOAT_PREVIEW_ROOT").isEmpty())
            QSKIP("NUCLEARBOAT_PREVIEW_ROOT is unset. A packaged preview is required.");
        const QDir source(qEnvironmentVariable("NUCLEARBOAT_PREVIEW_ROOT"));
        const QDir results(QCoreApplication::applicationDirPath() + "/../tests/results");
        QVERIFY(results.mkpath("."));
        QTemporaryDir temporary(results.absoluteFilePath("portable-XXXXXX"));
        QVERIFY(temporary.isValid());
        PortablePreview preview(temporary.path());
        QVERIFY(preview.prepare(source));
        QVERIFY(preview.run("--verify"));
        QVERIFY(preview.run("--self-check"));
        const auto noCapture = [&] {
            return !preview.root.exists("capture-zh.png") && !preview.root.exists("capture-en.png");
        };
        QVERIFY(noCapture());
        constexpr int invalidArguments = 2;
        constexpr int invalidPackage = 3;
        QVERIFY(preview.run("--unexpected", invalidArguments));
        QVERIFY(noCapture());
        const auto rejected = [&] {
            // 不能把子进程启动异常、系统加载失败当成启动器已经拒绝坏包。
            return preview.run("--verify", invalidPackage) &&
                   preview.run("--capture-zh", invalidPackage) && noCapture() &&
                   preview.run("--self-check");
        };

        const QString platform = "runtime/platforms/qwindows.dll";
        for (const QString& part :
             QStringList{platform, "runtime/Qt6Gui.dll", "runtime/mihomo.exe"}) {
            qInfo() << "D28.1" << "fault" << part;
            const auto path = preview.root.filePath(part);
            const bool missing = part == platform;
            QVERIFY(missing ? QFile::remove(path) : damageCopy(path));
            QVERIFY(rejected());
            if (!missing)
                QVERIFY(QFile::remove(path));
            QVERIFY(QFile::copy(source.filePath(part), path));
            QVERIFY(preview.run("--verify"));
        }

        for (const auto* part : {"runtime/extra.dll", "extra.DLL"}) {
            qInfo() << "D28.1" << "unexpected file" << part;
            QFile extra(preview.root.filePath(part));
            QVERIFY(extra.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QVERIFY(extra.write("fixture") == 7);
            extra.close();
            QVERIFY(rejected());
            QVERIFY(extra.remove());
            QVERIFY(preview.run("--verify"));
        }

        QFile manifest(preview.root.filePath("SHA256SUMS"));
        QVERIFY(manifest.open(QIODevice::ReadOnly));
        const auto original = manifest.readAll();
        manifest.close();
        const auto endOfFirst = original.indexOf('\n');
        QVERIFY(endOfFirst > 66 && original.endsWith('\n'));
        const auto replaceManifest = [&](const QByteArray& bytes) {
            if (!manifest.open(QIODevice::WriteOnly | QIODevice::ExistingOnly |
                               QIODevice::Truncate))
                return false;
            const bool ok = manifest.write(bytes) == bytes.size() && manifest.flush();
            manifest.close();
            return ok;
        };
        const auto malformed = [&](const char* reason, const QByteArray& bytes) {
            qInfo() << "D28.1" << "manifest" << reason;
            return bytes != original && replaceManifest(bytes) && rejected() &&
                   replaceManifest(original) && preview.run("--verify");
        };
        QVERIFY(malformed("BOM", QByteArray::fromHex("efbbbf") + original));
        QVERIFY(malformed("uppercase", original.left(64).toUpper() + original.mid(64)));
        QVERIFY(malformed("duplicate", original + original.left(endOfFirst + 1)));

        const auto zh = preview.capture("zh", "native-portable-preview/zh-startup.png");
        QVERIFY(!zh.isNull());
        const auto en = preview.capture("en", "native-portable-preview/en-startup.png");
        QVERIFY(!en.isNull());
        QCOMPARE(zh.size(), en.size());
        QVERIFY(zh != en);
        QVERIFY(preview.run("--verify"));
        QVERIFY(preview.run("--self-check"));
        QVERIFY(temporary.remove());
    }

    void portableMaintenance() {
        if (qgetenv("NUCLEARBOAT_PREVIEW_ROOT").isEmpty())
            QSKIP("NUCLEARBOAT_PREVIEW_ROOT is unset. A packaged preview is required.");
        const QDir source(qEnvironmentVariable("NUCLEARBOAT_PREVIEW_ROOT"));
        const QDir results(QCoreApplication::applicationDirPath() + "/../tests/results");
        QVERIFY(results.mkpath("."));
        QTemporaryDir temporary(results.absoluteFilePath("maintenance-XXXXXX"));
        QVERIFY(temporary.isValid());
        PortablePreview preview(temporary.path());
        QVERIFY(preview.prepare(source));
        const auto installed = Path(preview.root.canonicalPath().toStdWString()).lexically_normal();
        const auto candidate = installed.parent_path() / L"升级 候选";
        const auto backup = Path(installed.wstring() + L".rollback");
        const auto catalog = installed / L"Data/catalog.sqlite";
        QVERIFY(copyDirectory(source, QDir(QString::fromStdWString(candidate.wstring()))));
        QVERIFY(distinguishCandidate(candidate));
        QVERIFY(preview.run("--verify"));
        QVERIFY(preview.run("--reopen-zh"));
        QVERIFY(QFile::remove(preview.root.filePath("capture-zh.png")));
        const InstalledFiles before(installed);
        const InstalledFiles next(candidate);
        QVERIFY(!before.catalog.isEmpty() && !before.activity.isEmpty() &&
                !before.traffic.isEmpty());
        QVERIFY(next.config != before.config && next.manifest != before.manifest &&
                next.catalog.isEmpty());
        const auto original = adapters::SqliteCatalogStore(catalog).readCatalog();
        QVERIFY(original && original->nodes.size() == 20 && original->selected &&
                !original->fallbackEnabled);
        const auto oldVersion = catalogVersion(catalog);
        QCOMPARE(oldVersion, 8u);
        auto migrated = *original;
        migrated.fallbackEnabled = true;
        ++migrated.versions.runtimeRevision;
        const app::CatalogWrite write{"preview-migration", original->versions, migrated.versions};

        adapters::RecoveryEvidence safe{adapters::LeasePhase::Settled,
                                        adapters::SettingsMatch::Original,
                                        app::EndpointReference::Absent, true, true};
        auto referenced = safe;
        referenced.endpointReference = app::EndpointReference::Present;
        adapters::RecoveryEvidence unknown;
        QCOMPARE(proof(safe), LeaseProof::Safe);
        QCOMPARE(proof(unknown), LeaseProof::Unconfirmed);
        QCOMPARE(proof(referenced), LeaseProof::Referenced);
        auto evidence = safe;
        unsigned checks{}, verifications{}, migrations{}, commits{};
        const auto inspect = [&] {
            ++checks;
            return proof(evidence);
        };
        bool candidateRejected{};
        const auto verify = [&](const Path& path) {
            if (path.parent_path() != installed.parent_path())
                return false;
            ++verifications;
            const bool ok =
                preview.runIn(QDir(QString::fromStdWString(path.wstring())), "--verify");
            if (!ok && path == candidate)
                candidateRejected = true;
            return ok;
        };
        PortableMaintenance maintenance(installed, inspect, verify);
        bool failReceipt{}, transactionRolledBack{}, referenceAfterMigration{};
        const auto migrate = [&](const Path& data) {
            ++migrations;
            const auto staged = data / L"catalog.sqlite";
            std::error_code error;
            if (data.filename() != L"Data" ||
                data.parent_path().parent_path() != installed.parent_path() ||
                std::filesystem::equivalent(staged, catalog, error) || error ||
                readFile(staged) != before.catalog || (failReceipt && !rejectReceipt(staged)))
                return false;
            adapters::SqliteCatalogStore store(staged);
            if (store.readCatalog() != original)
                return false;
            const auto result = store.saveCatalog(write, migrated);
            if (failReceipt) {
                transactionRolledBack = result == app::CommitState::NotCommitted &&
                                        catalogVersion(staged) == oldVersion &&
                                        store.readCatalog() == original;
                return false;
            }
            if (result != app::CommitState::Committed || catalogVersion(staged) != 17 ||
                store.readCatalog() != migrated)
                return false;
            ++commits;
            if (referenceAfterMigration)
                evidence = referenced;
            return true;
        };
        const auto noStaging = [&] {
            for (const auto* suffix : {L".upgrading", L".retired", L".maintenance.lock"})
                if (std::filesystem::exists(Path(installed.wstring() + suffix)))
                    return false;
            return true;
        };
        const auto unchanged = [&] {
            return noStaging() && !std::filesystem::exists(backup) &&
                   InstalledFiles(installed) == before && InstalledFiles(candidate) == next;
        };
        for (const auto& blocked : {unknown, referenced}) {
            evidence = blocked;
            QVERIFY(!maintenance.upgrade(candidate, migrate));
            QVERIFY(!maintenance.uninstall());
            QVERIFY(unchanged());
        }
        evidence = safe;
        QLockFile servicing(preview.root.absolutePath() + ".maintenance.lock");
        QVERIFY(servicing.tryLock(0));
        QVERIFY(preview.run("--verify"));
        QVERIFY(preview.run("--reopen-zh", 3));
        QVERIFY(!preview.root.exists("capture-zh.png"));
        QVERIFY(!maintenance.upgrade(candidate, migrate));
        QVERIFY(!maintenance.uninstall());
        servicing.unlock();
        QVERIFY(unchanged());
        QLockFile active(preview.root.filePath("Data/preview.lock"));
        QVERIFY(active.tryLock(0));
        QVERIFY(!maintenance.upgrade(candidate, migrate));
        QVERIFY(!maintenance.uninstall());
        active.unlock();
        QVERIFY(unchanged());
        const auto badConfig = candidate / L"runtime/qt.conf";
        QVERIFY(damageCopy(QString::fromStdWString(badConfig.wstring())));
        QVERIFY(!maintenance.upgrade(candidate, migrate));
        QVERIFY(candidateRejected && overwrite(badConfig, next.config));
        QVERIFY(unchanged() && verify(candidate));
        QCOMPARE(migrations, 0u);

        failReceipt = true;
        QVERIFY(!maintenance.upgrade(candidate, migrate));
        QVERIFY(transactionRolledBack && unchanged() && verify(installed));
        failReceipt = false;
        // 已迁移的副本不能覆盖随后又被系统引用的安装。
        referenceAfterMigration = true;
        QVERIFY(!maintenance.upgrade(candidate, migrate));
        QVERIFY(commits == 1 && unchanged() && proof(evidence) == LeaseProof::Referenced);
        referenceAfterMigration = false;
        evidence = safe;
        QVERIFY(maintenance.upgrade(candidate, migrate));
        const InstalledFiles upgraded(installed);
        QVERIFY(upgraded.config == next.config && upgraded.manifest == next.manifest &&
                upgraded.activity == before.activity && upgraded.traffic == before.traffic);
        QVERIFY(adapters::SqliteCatalogStore(catalog).readCatalog() == migrated &&
                catalogVersion(catalog) == 17);
        QVERIFY(verify(installed) && verify(backup) && InstalledFiles(backup) == before &&
                noStaging());
        QVERIFY(preview.run("--reopen-en"));
        QVERIFY(QFile::remove(preview.root.filePath("capture-en.png")));
        QVERIFY(!maintenance.upgrade(candidate, migrate));
        for (const auto& blocked : {unknown, referenced}) {
            evidence = blocked;
            QVERIFY(!maintenance.rollback());
            QVERIFY(!maintenance.uninstall());
        }
        evidence = safe;
        QVERIFY(active.tryLock(0));
        QVERIFY(!maintenance.rollback());
        QVERIFY(!maintenance.uninstall());
        active.unlock();
        QVERIFY(InstalledFiles(installed) == upgraded && InstalledFiles(backup) == before &&
                noStaging());
        QVERIFY(maintenance.rollback());
        QVERIFY(unchanged() && verify(installed) && catalogVersion(catalog) == oldVersion);
        const auto zh = preview.capture("zh", "native-portable-maintenance/zh-rollback.png", true);
        QVERIFY(!zh.isNull());
        const auto en = preview.capture("en", "native-portable-maintenance/en-rollback.png", true);
        QVERIFY(!en.isNull() && zh != en && zh.size() == en.size());
        // 996 × 662 的路由值在语言预投影时生成。只替换导航或标题不能使这一项通过。
        const QRect routingValue(884, 113, 78, 28);
        QCOMPARE(zh.size(), QSize(996, 662));
        QVERIFY(zh.copy(routingValue) != en.copy(routingValue));
        QVERIFY(unchanged() && adapters::SqliteCatalogStore(catalog).readCatalog() == original);
        QVERIFY(maintenance.upgrade(candidate, migrate));
        QVERIFY(maintenance.uninstall());
        QVERIFY(!std::filesystem::exists(installed) && !std::filesystem::exists(backup) &&
                noStaging());
        QVERIFY(InstalledFiles(candidate) == next && verify(candidate));
        QCOMPARE(migrations, 4u);
        QCOMPARE(commits, 3u);
        qInfo() << "D28.2" << "schema" << oldVersion << "to 17" << "inspections" << checks
                << "verifications" << verifications << "migrations" << migrations << "commits"
                << commits;
        QVERIFY(temporary.remove());
    }

    void portablePerformance() {
        if (qgetenv("NUCLEARBOAT_PREVIEW_ROOT").isEmpty())
            QSKIP("NUCLEARBOAT_PREVIEW_ROOT is unset. A packaged preview is required.");
        const QDir source(qEnvironmentVariable("NUCLEARBOAT_PREVIEW_ROOT"));
        const QDir results(QCoreApplication::applicationDirPath() + "/../tests/results");
        QVERIFY(results.mkpath("."));
        QTemporaryDir temporary(results.absoluteFilePath("performance-XXXXXX"));
        QVERIFY(temporary.isValid());
        PortablePreview preview(temporary.path());
        QVERIFY(preview.prepare(source));
        const auto installed = Path(preview.root.canonicalPath().toStdWString()).lexically_normal();
        const auto clean = [&] {
            return !preview.root.exists("Data/preview.lock") &&
                   !QFileInfo::exists(preview.root.absolutePath() + ".maintenance.lock") &&
                   !preview.root.exists("capture-zh.png") && !preview.root.exists("capture-en.png");
        };
        unsigned attempts{}, failures{}, cancellations{};
        SIZE_T peakBytes{};
        const auto summary = qScopeGuard([&] {
            qInfo() << "D28.3" << "runs" << attempts << "failures" << failures << "cancellations"
                    << cancellations << "peakJobBytes" << peakBytes;
        });
        const auto launch = [&](const QString& option, qint64& elapsed) {
            LaunchObservation result;
            const bool ok = preview.measure(option, result);
            ++attempts;
            failures += !ok && !result.timedOut;
            cancellations += result.timedOut;
            elapsed = result.elapsedUs;
            peakBytes = std::max<SIZE_T>(peakBytes, result.peakJobBytes);
            qInfo() << "D28.3" << "run" << attempts << option << "us" << elapsed << "exit"
                    << result.exitCode << "processes" << result.totalProcesses << "residual"
                    << result.activeProcesses << "peakJobBytes" << result.peakJobBytes;
            return ok;
        };
        const auto readCapture = [&](const QString& locale) {
            const auto path = preview.root.filePath("capture-" + locale + ".png");
            const auto image = QImage(path, "PNG").convertToFormat(QImage::Format_ARGB32);
            return QFile::remove(path) && image.size() == QSize(996, 662) ? image : QImage{};
        };
        qint64 verification{}, initialization{};
        QVERIFY(clean() && !preview.root.exists("Data"));
        QVERIFY(launch("--verify", verification));
        QVERIFY(clean() && !preview.root.exists("Data"));
        QVERIFY(launch("--reopen-zh", initialization));
        const auto initial = readCapture("zh");
        QVERIFY(!initial.isNull() && clean());
        const InstalledFiles before(installed);
        QVERIFY(!before.catalog.isEmpty() && !before.activity.isEmpty() &&
                !before.traffic.isEmpty());
        const auto catalog =
            adapters::SqliteCatalogStore(installed / L"Data/catalog.sqlite").readCatalog();
        QVERIFY(catalog && catalog->nodes.size() == 20 && catalog->selected);

        std::array<qint64, 6> warm{};
        QImage zh, en;
        const QRect routingValue(884, 113, 78, 28);
        for (std::size_t i = 0; i < warm.size(); ++i) {
            const bool english = i % 2 == 0;
            QVERIFY(launch(english ? "--reopen-en" : "--reopen-zh", warm[i]));
            auto& image = english ? en : zh;
            image = readCapture(english ? "en" : "zh");
            QVERIFY(!image.isNull() && clean());
            QCOMPARE(image.copy(routingValue) != initial.copy(routingValue), english);
            QVERIFY(InstalledFiles(installed) == before);
        }
        QVERIFY(zh.copy(routingValue) != en.copy(routingValue));
        QVERIFY(
            nuclearboat::tests::recordScreenshot("native-portable-performance/zh-reopen.png", zh));
        QVERIFY(
            nuclearboat::tests::recordScreenshot("native-portable-performance/en-reopen.png", en));
        std::ranges::sort(warm);
        const auto median = (warm[2] + warm[3]) / 2.0;
        const auto p95 = warm[(95 * warm.size() + 99) / 100 - 1];
        qInfo() << "D28.3" << "verifyUs" << verification << "initializationUs" << initialization
                << "warmMedianUs" << median << "warmP95Us" << p95 << "warmPeakUs" << warm.back();
        QCOMPARE(attempts, 8u);
        QCOMPARE(failures, 0u);
        QCOMPARE(cancellations, 0u);
        QVERIFY(peakBytes > 0);
        QVERIFY(temporary.remove());
        QVERIFY(initialization <= 20000000);
        QVERIFY(p95 <= 5000000);
    }

    void portableRelease() {
        if (qgetenv("NUCLEARBOAT_PREVIEW_ROOT").isEmpty())
            QSKIP("NUCLEARBOAT_PREVIEW_ROOT is unset. An extracted preview ZIP is required.");
        const QDir source(qEnvironmentVariable("NUCLEARBOAT_PREVIEW_ROOT"));
        const auto clean = [](QDir package) {
            package.refresh();
            auto names = package.entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                           QDir::NoDotAndDotDot);
            names.sort();
            return names == QStringList{"Notices", "README.txt", "SHA256SUMS", "nuclearboat.exe",
                                        "runtime"} &&
                   !package.exists("Data") &&
                   !QFileInfo::exists(package.absolutePath() + ".maintenance.lock");
        };
        QVERIFY(clean(source));
        const QDir results(QCoreApplication::applicationDirPath() + "/../tests/results");
        QVERIFY(results.mkpath("."));
        QTemporaryDir temporary(results.absoluteFilePath("release-XXXXXX"));
        QVERIFY(temporary.isValid());
        PortablePreview preview(temporary.path());
        QVERIFY(preview.prepare(source) && clean(preview.root));
        const auto package = Path(preview.root.canonicalPath().toStdWString()).lexically_normal();
        const auto notices = package / L"Notices";
        const auto readme = readFile(package / L"README.txt");
        QVERIFY(readme.contains("nuclearboat.exe") && readme.contains("预览") &&
                readme.contains("preview") && readme.contains("Data"));
        const auto components = readFile(notices / L"COMPONENTS.txt");
        QVERIFY(components.contains("Qt 6.12.1") && components.contains("GCC 15.1.0") &&
                components.contains("mihomo v1.19.32-halfclose.1"));
        QVERIFY(readFile(notices / L"mihomo-LICENSE.txt").contains("GNU GENERAL PUBLIC LICENSE"));
        QVERIFY(readFile(notices / L"GPL-3.0-only.txt").contains("GNU GENERAL PUBLIC LICENSE"));
        QVERIFY(
            readFile(notices / L"LGPL-3.0-only.txt").contains("GNU LESSER GENERAL PUBLIC LICENSE"));
        QVERIFY(
            readFile(notices / L"gcc/COPYING.RUNTIME").contains("GCC RUNTIME LIBRARY EXCEPTION"));
        QVERIFY(readFile(notices / L"qtbase-6.12.1.spdx").contains("DocumentName: qtbase-6.12.1"));
        QVERIFY(readFile(notices / L"qtsvg-6.12.1.spdx").contains("DocumentName: qtsvg-6.12.1"));
        for (const auto* license :
             {L"gcc/COPYING", L"gcc/COPYING.LIB", L"gcc/COPYING3", L"gcc/COPYING3.LIB",
              L"mingw-w64/COPYING", L"mingw-w64/COPYING.MinGW-w64-runtime.txt",
              L"mingw-w64/COPYING.MinGW-w64.txt"})
            QVERIFY2(!readFile(notices / license).isEmpty(),
                     qPrintable(QString::fromWCharArray(license)));
        const auto kit =
            QJsonDocument::fromJson(readFile(notices / L"windows-kit.lock.json")).object();
        for (const auto* name : {"qtbase.7z", "qtsvg.7z", "mingw1510.7z"})
            QCOMPARE(kit.value(name).toObject().value("sha256").toString().size(), 64);

        // 与目录内清单独立的固定值，避免同时替换锁和源码快照仍被误判为相符。
        const auto lock = QJsonDocument::fromJson(readFile(notices / L"mihomo.lock.json")).object();
        const QByteArray head = "4ec827bcef5df96560a00dfe71d6945527a07ee3";
        const QByteArray archiveHash =
            "39211a6d3ddfc405bf763c6ad12cb434a222823551f2fb9fe73ba575031995e1";
        const QByteArray coreHash =
            "951bfd2f513ac7de486e53f2bbf1bf804e0a903bb19b237a744d11ca49023755";
        const auto digest = [](const Path& path) {
            return QCryptographicHash::hash(readFile(path), QCryptographicHash::Sha256).toHex();
        };
        QVERIFY(components.contains(head));
        QCOMPARE(lock.value("observedSourceHead").toString().toLatin1(), head);
        QCOMPARE(lock.value("sha256").toString().toLatin1(), coreHash);
        QCOMPARE(digest(notices / ("mihomo-" + head.toStdString() + ".zip")), archiveHash);
        QCOMPARE(digest(package / L"runtime/mihomo.exe"), coreHash);
        QVERIFY(readFile(package / L"nuclearboat.exe").startsWith("MZ"));
        qInfo() << "D28.4" << "source" << head << "sourceZipSha256" << archiveHash
                << "launcherSha256" << digest(package / L"nuclearboat.exe");

        const auto launch = [&](const QString& option) {
            LaunchObservation result;
            const bool ok = preview.measure(option, result);
            qInfo() << "D28.4" << option << "exit" << result.exitCode << "us" << result.elapsedUs
                    << "processes" << result.totalProcesses << "residual" << result.activeProcesses;
            return ok;
        };
        QVERIFY(launch("--verify") && clean(preview.root));
        if (qgetenv("NUCLEARBOAT_PREVIEW_CONSOLE_TRACE") == "1") {
            LaunchObservation trace;
            QVERIFY(preview.measure("--self-check", trace, true));
            QVERIFY(trace.images.contains("conhost.exe", Qt::CaseInsensitive));
        }
        QVERIFY(launch("--self-check") && clean(preview.root));
        QImage zh, en;
        for (const QString& locale : QStringList{"zh", "en"}) {
            QVERIFY(launch("--capture-" + locale));
            const auto path = preview.root.filePath("capture-" + locale + ".png");
            auto& image = locale == "zh" ? zh : en;
            image = QImage(path, "PNG").convertToFormat(QImage::Format_ARGB32);
            QCOMPARE(image.size(), QSize(996, 662));
            QVERIFY(QFile::remove(path) && clean(preview.root));
        }
        const QRect routingValue(884, 113, 78, 28);
        QVERIFY(zh.copy(routingValue) != en.copy(routingValue));
        QVERIFY(nuclearboat::tests::recordScreenshot("native-portable-release/zh-release.png", zh));
        QVERIFY(nuclearboat::tests::recordScreenshot("native-portable-release/en-release.png", en));
        QVERIFY(clean(source) && temporary.remove());
    }
};

QTEST_GUILESS_MAIN(DesktopPortablePreviewTests)
#include "desktop-portable-preview.e2e-tests.moc"
