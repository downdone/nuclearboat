// D00.1 · 在真实测试进程内核查加载路径。验证入口 ctest -L toolchain，不启动业务窗口。
#include <QtTest/QTest>

#include <QDir>
#include <QFileInfo>
#include <QOperatingSystemVersion>
#include <QSaveFile>
#include <QTextStream>
#ifdef QT_SVG_LIB
#include <QSvgRenderer>
#endif
#include <sqlite3.h>
#include <windows.h>

#include <array>
#include <bit>
#include <memory>
#include <type_traits>

namespace {
QString loadedPath(HMODULE module) {
    if (!module)
        return {};
    std::array<wchar_t, 32768> buffer{};
    const auto count = GetModuleFileNameW(module, buffer.data(), buffer.size());
    if (!count || count == buffer.size())
        return {};
    return QFileInfo(QString::fromWCharArray(buffer.data(), count)).canonicalFilePath();
}

bool matches(const QString& actual, const QString& directory, const QString& name) {
    const auto expected = QFileInfo(QDir(directory).filePath(name)).canonicalFilePath();
    return !actual.isEmpty() && !expected.isEmpty() &&
           actual.compare(expected, Qt::CaseInsensitive) == 0;
}
} // namespace

class WindowsKitRuntime final : public QObject {
    Q_OBJECT
private slots:
    void verifyLoadedModules() {
        static_assert(sizeof(void*) == 8);
        const auto qtBin = qEnvironmentVariable("NB_EXPECTED_QT_BIN");
        const auto gccBin = qEnvironmentVariable("NB_EXPECTED_GCC_BIN");
        QSaveFile report(qEnvironmentVariable("NB_RUNTIME_REPORT"));
        QVERIFY(report.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream log(&report);
        const auto os = QOperatingSystemVersion::current();
        QCOMPARE(os.type(), QOperatingSystemVersion::Windows);
        QCOMPARE(QSysInfo::currentCpuArchitecture(), "x86_64");
        log << "Windows " << os.version().toString() << " " << QSysInfo::currentCpuArchitecture()
            << "\nQt " << qVersion() << "\nGCC " << __VERSION__ << "\n";
        QCOMPARE(QString::fromLatin1(qVersion()), QStringLiteral(QT_VERSION_STR));
        QStringList libraries{"Qt6Core.dll", "Qt6Test.dll"};
#ifdef QT_SVG_LIB
        QSvgRenderer renderer;
        QVERIFY(!renderer.isValid());
        libraries << "Qt6Gui.dll" << "Qt6Widgets.dll" << "Qt6Svg.dll";
#endif
        libraries << "libgcc_s_seh-1.dll" << "libstdc++-6.dll" << "libwinpthread-1.dll";
        for (const auto& name : libraries) {
            const auto actual = loadedPath(GetModuleHandleW(name.toStdWString().c_str()));
            const auto& required = name.startsWith("Qt") ? qtBin : gccBin;
            QVERIFY2(
                matches(actual, required, name),
                qPrintable(
                    QString("Unexpected %1 from %2, expected %3").arg(name, actual, required)));
            QVERIFY(!matches(actual, required == gccBin ? qtBin : gccBin, name));
            log << name << " " << actual << "\n";
        }

        // 与 M22 一样只从系统目录加载，不使用工具链自带的静态实现。
        std::array<wchar_t, MAX_PATH> system{};
        const auto length = GetSystemDirectoryW(system.data(), system.size());
        QVERIFY(length && length < system.size());
        const auto directory = QString::fromWCharArray(system.data(), length);
        const auto path = loadedPath(GetModuleHandleW(L"kernel32.dll"));
        QVERIFY(matches(path, directory, "kernel32.dll"));
        log << "Windows " << path << "\n";
        auto close = [](HMODULE module) { FreeLibrary(module); };
        std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(close)> sqlite{
            LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), close};
        QVERIFY(sqlite);
        const auto actual = loadedPath(sqlite.get());
        QVERIFY(matches(actual, directory, "winsqlite3.dll"));
        const auto version = std::bit_cast<decltype(&sqlite3_libversion)>(
            GetProcAddress(sqlite.get(), "sqlite3_libversion"));
        QVERIFY(version && version()[0]);
        log << "SQLite " << version() << " " << actual << " (header " << SQLITE_VERSION << ")\n";
        log.flush();
        QVERIFY(report.commit());
    }
};
QTEST_MAIN(WindowsKitRuntime)
#include "windows-kit-runtime.moc"
