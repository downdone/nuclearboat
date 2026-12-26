// D01.2 · 固定 V5 样例、500 和 5,000 条。统计呈现更新到下一次视口绘制的开销。
// 验证　CTest D01.2。只注入 M11 的显示值和意图，不构造协议或真实存储。
#include "view-state.hpp"
#include <QToolButton>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTreeView>
#include <QtTest/QTest>

#include <algorithm>
#include <array>
#include <windows.h>

// MinGW 需要先声明 Windows 的基础类型。
#include <psapi.h>

using namespace nuclearboat::ui::presentation;
namespace {

CatalogView makeCatalog(int count) {
    constexpr const char* names[] = {"日本 三网优化 IEPL 专线 03",
                                     "香港 BGP 中转 01",
                                     "香港 BGP 中转 02",
                                     "日本 BGP 中转 01",
                                     "新加坡 BGP 中转 01",
                                     "新加坡 BGP 中转 02",
                                     "美国 BGP 中转 01",
                                     "美国 洛杉矶专线 02",
                                     "日本 大阪专线 02",
                                     "英国 伦敦专线 01",
                                     "德国 法兰克福专线 01",
                                     "荷兰 阿姆斯特丹 01",
                                     "法国 巴黎 01",
                                     "日本 东京 04",
                                     "香港 九龙 03",
                                     "美国 西雅图 03",
                                     "新加坡 03",
                                     "德国 法兰克福 02"};
    constexpr int delays[] = {32,  18, 21,  42,  56, 59, 0,   146, 43,
                              212, 0,  185, 163, 41, 23, 152, 60,  185};
    constexpr const char* protocols[] = {"Shadowsocks", "VLESS",  "VLESS",  "VLESS",       "VLESS",
                                         "VLESS",       "VLESS",  "Trojan", "Shadowsocks", "Trojan",
                                         "Shadowsocks", "VLESS",  "Trojan", "Shadowsocks", "Trojan",
                                         "Trojan",      "Trojan", "VLESS"};
    constexpr const char* regions[] = {"JP", "HK", "HK", "JP", "SG", "SG", "US", "US", "JP",
                                       "UK", "DE", "NL", "FR", "JP", "HK", "US", "SG", "DE"};
    CatalogView state;
    state.available = state.canTestSingle = true;
    state.catalogRevision = 2;
    state.runtimeRevision = 1;
    state.selected = 1;
    state.groups = {{7, "Pacific Network", 91, "2026-10-17 21:33:10"}};
    state.nodes.reserve(count);
    for (int i = 0; i < count; i++) {
        const auto n = i % 18;
        auto name = std::string(names[n]);
        if (i >= 18) {
            name += " · " + std::to_string(i + 1);
        }
        const std::string protocol = protocols[n];
        const auto detail = protocol == "VLESS"    ? "VLESS / XTLS-RPRX-VISION / UDP"
                            : protocol == "Trojan" ? "TROJAN / TLS / UDP"
                                                   : "SHADOWSOCKS / HTTP";
        state.nodes.push_back({std::uint64_t(i + 1), std::move(name), detail, i < 2, 7,
                               delays[n] ? std::to_string(delays[n]) + " ms" : "超时", regions[n]});
    }
    return state;
}

class PaintObserver final : public QObject {
public:
    int frames{};
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            ++frames;
        }
        return false;
    }
};

} // namespace

class NodeListRendering final : public QObject {
    Q_OBJECT
private slots:
    void batchInputAndCancellation_data() {
        QTest::addColumn<int>("count");
        QTest::newRow("medium") << 500;
        QTest::newRow("large") << 5000;
    }

    void batchInputAndCancellation() {
        QFETCH(int, count);
        auto base = makeCatalog(count);
        base.canTestAll = true;
        auto pending = base;
        pending.busy = pending.measurementPending = pending.canCancelMeasurement = true;
        for (auto& node : pending.nodes)
            node.latency = "测试中";
        ViewState view([] {});
        PaintObserver observer;
        CatalogActions actions{};
        int starts = 0, cancels = 0;
        actions.testAll = [&] {
            ++starts;
            view.presentCatalog(pending);
        };
        actions.cancelMeasurement = [&] {
            ++cancels;
            view.presentCatalog(base);
        };
        actions.testLatency = [](auto) {};
        actions.select = [](auto) {};
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(base);
        auto* window = view.window();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        tree->viewport()->installEventFilter(&observer);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
        view.show();
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow() && observer.frames > 0);
        auto detail = model->index(0, 2, model->index(0, 0));
        tree->setCurrentIndex(detail);
        tree->setFocus();
        QCoreApplication::processEvents();
        const auto initial = observer.frames;
        changes.clear();
        QElapsedTimer timer;
        timer.start();
        QTest::keyClick(tree, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(starts, 1);
        QTRY_VERIFY(observer.frames > initial);
        const double startMs = timer.nsecsElapsed() / 1e6;
        QCOMPARE(tree->currentIndex(), detail);
        QCOMPARE(detail.siblingAtColumn(1).data().toString(), "测试中");
        const auto beforeCancel = observer.frames;
        timer.restart();
        QTest::keyClick(tree, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(cancels, 1);
        QTRY_VERIFY(observer.frames > beforeCancel);
        const double cancelMs = timer.nsecsElapsed() / 1e6;
        QCOMPARE(starts, 1);
        QCOMPARE(detail.siblingAtColumn(1).data().toString(),
                 QString::fromStdString(base.nodes.front().latency));
        QCOMPARE(tree->currentIndex(), detail);
        QVERIFY(tree->hasFocus());
        QCOMPARE(tree->model(), model);
        QCOMPARE(resets.count(), 0);
        QVERIFY(changes.size() <= 8);
        qInfo() << "rows" << count << "startMs" << startMs << "cancelMs" << cancelMs << "paints"
                << observer.frames - initial << "ranges" << changes.size() << "resets"
                << resets.size();
    }

    void updateVisibleCell_data() {
        QTest::addColumn<int>("count");
        QTest::newRow("sample") << 18;
        QTest::newRow("medium") << 500;
        QTest::newRow("large") << 5000;
    }
    void updateVisibleCell() {
        QFETCH(int, count);
        auto catalog = makeCatalog(count);
        PaintObserver observer;
        int tests = 0;
        std::uint64_t lastId{};
        CatalogActions actions{};
        actions.testLatency = [&](std::uint64_t id) {
            ++tests;
            lastId = id;
        };
        actions.refreshSubscription = [](auto) {};
        actions.refreshAll = [] {};
        actions.select = [](auto) {};
        ViewState view([] {});
        view.bindCatalog(std::move(actions));
        view.setDisconnectedConfirmed(true);
        QElapsedTimer timer;
        timer.start();
        view.presentCatalog(catalog);
        auto* window = view.window();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        tree->viewport()->installEventFilter(&observer);
        auto* model = tree->model();
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
        view.show();
        QCoreApplication::processEvents();
        QTRY_VERIFY(observer.frames > 0);
        const auto loadMs = timer.nsecsElapsed() / 1e6;
        QCOMPARE(window->size(), QSize(996, 662));
        auto* toolbar = window->findChild<QWidget*>("nodeToolbar");
        auto* controls = window->findChild<QWidget*>("connectionControls");
        QVERIFY(toolbar && controls);
        QCOMPARE(controls->height(), 114);
        QCOMPARE(toolbar->height(), 40);
        const auto group = model->index(0, 0);
        QCOMPARE(model->rowCount(group), count);
        const auto top = model->index(0, 0, group);
        const auto first = tree->visualRect(top);
        QCOMPARE(first.height(), 38);
        const auto y = tree->viewport()->mapTo(window, first.topLeft()).y();
        QCOMPARE(y, 262);
        QCOMPARE((tree->viewport()->height() - first.y()) / first.height(), 10);
        const auto latency = top.siblingAtColumn(1);
        const auto details = top.siblingAtColumn(2);
        QVERIFY(tree->visualRect(latency).right() < tree->visualRect(details).left());
        const auto dir = qEnvironmentVariable("NUCLEARBOAT_LIST_REPORT");
        if (!dir.isEmpty() && count == 18) {
            QVERIFY(window->grab().save(dir + "/nodes.png"));
        }

        const auto point = tree->visualRect(latency).center();
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, point);
        QCOMPARE(tests, 1);
        QCOMPARE(lastId, 1u);
        tree->setFocus();
        tree->setCurrentIndex(details);
        QCoreApplication::processEvents();
        changes.clear();
        std::array<double, 30> samples;
        QJsonArray raw;
        for (int round = 0; round < int(samples.size()); ++round) {
            const auto frames = observer.frames;
            timer.restart();
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, point);
            QCOMPARE(tests, round + 2);
            QCOMPARE(lastId, 1u);
            catalog.nodes[0].latency = std::to_string(60 + round) + " ms";
            view.presentCatalog(catalog);
            QCoreApplication::processEvents();
            QTRY_VERIFY(observer.frames > frames);
            samples[round] = timer.nsecsElapsed() / 1e6;
            raw.append(samples[round]);
            QCOMPARE(model->index(0, 1, group).data().toString(),
                     QString::fromStdString(catalog.nodes.front().latency));
        }
        QCOMPARE(tree->model(), model);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(changes.count(), int(samples.size()));
        for (const auto& change : changes) {
            QCOMPARE(change[0].value<QModelIndex>(), latency);
            QCOMPARE(change[1].value<QModelIndex>(), latency);
        }
        PROCESS_MEMORY_COUNTERS memory{};
        QVERIFY(GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)));
        std::ranges::sort(samples);
        const QJsonObject result{{"rows", count},
                                 {"firstY", y},
                                 {"loadMs", loadMs},
                                 {"dpr", window->devicePixelRatioF()},
                                 {"platform", QApplication::platformName()},
                                 {"peakWorkingSetBytes", qint64(memory.PeakWorkingSetSize)},
                                 {"resetCount", resets.count()},
                                 {"changedCells", changes.count()},
                                 {"samplesMs", raw},
                                 {"medianMs", (samples[14] + samples[15]) / 2},
                                 {"p95Ms", samples[28]},
                                 {"maxMs", samples[29]}};
        if (!dir.isEmpty()) {
            QFile file(dir + QString("/list-%1.json").arg(count));
            QVERIFY(file.open(QFile::WriteOnly | QFile::Truncate));
            const auto bytes = QJsonDocument(result).toJson();
            QCOMPARE(file.write(bytes), bytes.size());
        }
        qInfo() << "rows" << count << "P95 ms" << samples[28] << "model resets" << resets.count();
    }
};
QTEST_MAIN(NodeListRendering)
#include "node-list-rendering.moc"
