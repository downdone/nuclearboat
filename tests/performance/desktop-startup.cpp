// D01.1 · 首次快照、首个可响应的已绘制窗口、四页和空闲资源。每次样本独立进程。
// 验证　CTest D01.1 与 tools/measure-desktop-startup.ps1。进程不链接 SDK 或存储。
#include "../support/desktop-protocol-double.hpp"
#include "desktop-binding.hpp"

#include <QAbstractEventDispatcher>
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QtTest/QTest>

#include <vector>
#include <windows.h>

// MinGW 的进程统计声明依赖 windows.h 中的系统类型。
#include <psapi.h>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
namespace {
quint64 ticks(FILETIME time) {
    return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

struct Resources {
    FILETIME creation{}, exit{}, kernel{}, user{};
    PROCESS_MEMORY_COUNTERS_EX memory{};
    IO_COUNTERS io{};
    DWORD handles{};

    bool sample() {
        auto process = GetCurrentProcess();
        memory.cb = sizeof(memory);
        return GetProcessTimes(process, &creation, &exit, &kernel, &user) &&
               GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                    sizeof(memory)) &&
               GetProcessHandleCount(process, &handles) && GetProcessIoCounters(process, &io);
    }

    double cpuMs() const { return (ticks(kernel) + ticks(user)) / 10000.0; }
};

double processAgeMs(const Resources& resources) {
    FILETIME time{};
    GetSystemTimePreciseAsFileTime(&time);
    return (ticks(time) - ticks(resources.creation)) / 10000.0;
}

// 在 CPU 和 I/O 采样完成后再枚举驻留页，独立统计不可共享部分。
qint64 privateWorkingSetBytes(const Resources& end) {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto pages = end.memory.WorkingSetSize / info.dwPageSize;
    std::vector<PSAPI_WORKING_SET_BLOCK> blocks(pages + 1024);
    if (!QueryWorkingSet(GetCurrentProcess(), blocks.data(),
                         static_cast<DWORD>(blocks.size() * sizeof(blocks.front())))) {
        return -1;
    }
    // PSAPI_WORKING_SET_INFORMATION 首字为条目数，随后是逐页标记。
    const auto count = blocks.front().Flags;
    if (count >= blocks.size()) {
        return -1;
    }
    qint64 bytes = 0;
    for (size_t i = 1; i <= count; ++i) {
        if (!blocks[i].Shared) {
            bytes += info.dwPageSize;
        }
    }
    return bytes;
}

QJsonObject idleSample(int durationMs) {
    Resources start, end;
    if (!start.sample()) {
        return {};
    }
    int wakes = 0;
    QElapsedTimer timer;
    QEventLoop loop;
    QObject::connect(QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::awake, &loop,
                     [&] { ++wakes; });
    timer.start();
    QTimer::singleShot(durationMs, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
    if (!end.sample()) {
        return {};
    }
    return {{"durationMs", timer.elapsed()},
            {"cpuMs", end.cpuMs() - start.cpuMs()},
            {"guiWakeups", wakes},
            {"workingSetBytes", qint64(end.memory.WorkingSetSize)},
            {"privateWorkingSetBytes", privateWorkingSetBytes(end)},
            {"privateCommitBytes", qint64(end.memory.PrivateUsage)},
            {"peakWorkingSetBytes", qint64(end.memory.PeakWorkingSetSize)},
            {"handles", int(end.handles)},
            {"handleDelta", int(end.handles) - int(start.handles)},
            {"readBytes", qint64(end.io.ReadTransferCount - start.io.ReadTransferCount)},
            {"writeBytes", qint64(end.io.WriteTransferCount - start.io.WriteTransferCount)}};
}
} // namespace

class DesktopStartup final : public QObject {
    Q_OBJECT
    bool painted_{};
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint)
            painted_ = true;
        return false;
    }
private slots:
    void firstWindow() {
        QApplication::setQuitOnLastWindowClosed(false);
        Resources initial;
        QVERIFY(initial.sample());
        tests::DesktopProtocolDouble ports;
        ports.useFirstLaunchSnapshot();
        foundation::DiagnosticBuffer log(1);
        QJsonObject result;
        int closed = 0;
        {
            DesktopBinding binding(
                {ports, ports, ports}, log, [](DesktopLifecycle::Task ready) { ready(); },
                [&] { ++closed; });
            auto* window = binding.window();
            auto* title = window->findChild<QLabel*>("pageTitle");
            auto* bar = window->findChild<QWidget*>("titleBar");
            auto* side = window->findChild<QWidget*>("sidebar");
            auto* stack = window->findChild<QStackedWidget*>();
            QVERIFY(title && bar && side && stack);
            window->installEventFilter(this);
            binding.show();
            ports.drain();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QTRY_VERIFY(binding.synchronized());
            result["snapshotMs"] = processAgeMs(initial);
            QCoreApplication::processEvents();
            QTRY_VERIFY(painted_ && window->isVisible());
            QCOMPARE(window->windowTitle(), QStringLiteral("nuclearboat"));
            QCOMPARE(window->size(), QSize(996, 662));
            QCOMPARE(title->accessibleName(), QStringLiteral("nuclearboat"));
            QCOMPARE(stack->currentWidget()->accessibleName(), QStringLiteral("节点导入"));
            const auto buttons = side->findChildren<QToolButton*>();
            QCOMPARE(buttons.size(), 4);
            const QStringList names{"首页", "配置", "数据", "设置"};
            const auto capture = qEnvironmentVariable("NUCLEARBOAT_CAPTURE_DIR");
            for (int index : {1, 2, 3, 0}) {
                auto* button = buttons[index];
                QCOMPARE(button->accessibleName(), names[index]);
                auto* before = stack->currentWidget();
                QTest::mouseClick(button, Qt::LeftButton);
                QCOMPARE(title->accessibleName(),
                         index ? names[index] : QStringLiteral("nuclearboat"));
                if (index == 1)
                    result["interactiveMs"] = processAgeMs(initial);
                QCoreApplication::processEvents();
                QCOMPARE(window, binding.window());
                QCOMPARE(side, window->findChild<QWidget*>("sidebar"));
                QCOMPARE(bar, window->findChild<QWidget*>("titleBar"));
                QVERIFY(stack->currentWidget() != before && stack->count() == 1);
                int actions = 0;
                for (auto* item : bar->findChildren<QToolButton*>()) {
                    if (item->isVisible()) {
                        ++actions;
                        QCOMPARE(item->accessibleName(),
                                 index ? QStringLiteral("添加配置") : QStringLiteral("添加节点"));
                    }
                }
                QCOMPARE(actions, index < 2 ? 1 : 0);
                if (!capture.isEmpty()) {
                    QVERIFY(window->grab().save(capture + QString("/root-%1.png").arg(index)));
                }
            }
            result["platform"] = QApplication::platformName();
            result["dpr"] = window->devicePixelRatioF();
            result["dpi"] = window->logicalDpiX();
            result["qt"] = qVersion();
            auto idle = qEnvironmentVariableIntValue("NUCLEARBOAT_IDLE_MS");
            if (idle > 0) {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                // 先初始化单次计时所用的系统资源，避免把首次创建计入空闲增量。
                QEventLoop warm;
                QTimer::singleShot(1, Qt::PreciseTimer, &warm, &QEventLoop::quit);
                warm.exec();
                result["foreground"] = idleSample(idle);
                window->showMinimized();
                QCoreApplication::processEvents();
                result["minimized"] = idleSample(idle);
                QVERIFY(!result["foreground"].toObject().isEmpty());
                QVERIFY(!result["minimized"].toObject().isEmpty());
            }
            QVERIFY(!window->close());
            QTRY_COMPARE(closed, 1);
        }
        QCOMPARE(ports.released, 1);
        QCOMPARE(ports.snapshots, 1);
        QCOMPARE(ports.writes, 0);
        const auto path = qEnvironmentVariable("NUCLEARBOAT_SAMPLE_PATH");
        if (!path.isEmpty()) {
            QFile file(path);
            QVERIFY(file.open(QFile::WriteOnly | QFile::Truncate));
            const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Compact);
            QCOMPARE(file.write(bytes), bytes.size());
        }
    }
};

QTEST_MAIN(DesktopStartup)
#include "desktop-startup.moc"
