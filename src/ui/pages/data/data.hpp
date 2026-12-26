// M03 · ui/pages/data · DATA-01　代理与 DNS 日志入口互不混用。
// 验证　tests/ui/pages/data/data.unit-tests.cpp
#pragma once

#include "page-content.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace nuclearboat::ui::pages {
enum class DataEntry {
    LogRetention,
    OverwriteProtocol,
    RenameAutomatically,
    ExportNodes,
    ClearNodes,
    ProxyLogs,
    DnsLogs,
    Statistics
};
struct LogRow {
    QString localTime;
    QString result;
    quint32 durationMs{};
};
enum class LogPageState { Loading, Available, NotCollected, Failed };
enum class TrafficPeriod { Today, Week };
struct TrafficPoint {
    quint64 uploadBytes{}, downloadBytes{};
    bool measured{}, gap{};
};
struct TrafficSeries {
    QString firstDate;
    int utcOffsetHours{};
    quint64 uploadBytes{}, downloadBytes{};
    std::vector<TrafficPoint> points;
};
enum class StatisticsState { Loading, Available, NotCollected, Failed };
struct StatisticsActions {
    std::function<void()> back;
    std::function<void(TrafficPeriod)> choose;
};
struct LogPageActions {
    std::function<void()> back;
    std::function<void()> next{};
    std::function<void()> previous{};
    std::function<void()> retry{};
    std::function<void()> clear{};
};
enum class DemoConflictChoice { Skip, Overwrite, Rename };
enum class LogRetention { Off, Hours24, Days7, Days30 };
struct DataActions {
    std::function<void()> proxyLogs;
    std::function<void()> dnsLogs;
    std::function<void()> statistics;
    std::function<void()> clearNodes{};
    std::function<void()> importDemoList{};
    std::optional<LogRetention> logRetention{};
    std::function<void()> openLogRetention{};
    std::optional<DemoConflictChoice> demoConflict{};
    std::function<void(DemoConflictChoice)> toggleDemoConflict{};
    // 读取或提交期间保留演示名称，只撤回动作。
    bool hasSampleReceiver{};
    std::function<void()> receiveDemoList{};
    std::function<void()> exportNodeList{};
};

class DataPage final {
public:
    [[nodiscard]] static PageContent build(DataActions actions = {},
                                           std::optional<DataEntry> restore = {});
    [[nodiscard]] static PageContent logRetention(LogRetention current, std::function<void()> back,
                                                  std::function<void(LogRetention)> choose);
    [[nodiscard]] static PageContent logs(DataEntry entry, LogPageState state,
                                          const std::vector<LogRow>& rows, LogPageActions actions);
    [[nodiscard]] static PageContent statistics(std::function<void()> back);
    [[nodiscard]] static PageContent statistics(TrafficPeriod period, StatisticsState state,
                                                const TrafficSeries& series,
                                                StatisticsActions actions);
};
} // namespace nuclearboat::ui::pages
