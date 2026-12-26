// M29 · 先差分再按样本结束小时入桶。跨代重建基准，回执丢失只重交原水位。验证 U29、B07。
#include "hourly-traffic-history.hpp"
#include <chrono>
#include <ctime>
#include <limits>
#include <utility>
namespace nuclearboat::sdk::application {
HourlyTrafficHistory::HourlyTrafficHistory(std::shared_ptr<TrafficStore> store, Clock nowUtcMs,
                                           std::optional<int> offsetHours)
    : store_(std::move(store)), now_(std::move(nowUtcMs)), offsetHours_(offsetHours) {
}
std::uint64_t HourlyTrafficHistory::nowUtcMs() const {
    if (now_)
        return now_();
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}
namespace {
// 源数据按 UTC 整小时聚合。采用查询时的固定偏移，避免重复或缺失一个横轴位置。
// 半小时时区不能精确拆桶，改用可准确显示的 UTC 并随结果交付偏移。
int currentOffset(std::uint64_t now) {
    using namespace std::chrono;
    const auto secondsNow = static_cast<std::time_t>(now / 1000);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &secondsNow) != 0)
        return 0;
#else
    if (!localtime_r(&secondsNow, &local))
        return 0;
#endif
    const auto midnight = sys_days{year{local.tm_year + 1900} / (local.tm_mon + 1) / local.tm_mday};
    const auto wall =
        midnight + hours{local.tm_hour} + minutes{local.tm_min} + seconds{local.tm_sec};
    const auto delta = wall.time_since_epoch().count() - secondsNow;
    return delta % 3600 == 0 ? static_cast<int>(delta / 3600) : 0;
}
bool addBytes(std::uint64_t& total, std::uint64_t count) {
    if (total > std::numeric_limits<std::uint64_t>::max() - count)
        return false;
    total += count;
    return true;
}
} // namespace
std::optional<TrafficWindow> HourlyTrafficHistory::summarize(bool sevenDays) {
    const auto now = nowUtcMs();
    if (now < 168 * 3600000ULL || now > 253402300799999ULL)
        return {};
    const auto offset = offsetHours_ ? *offsetHours_ : currentOffset(now);
    if (offset < -12 || offset > 14)
        return {};
    const auto hour = static_cast<std::int64_t>(now / 3600000);
    const auto today = (hour + offset) / 24 * 24 - offset;
    const auto first = static_cast<std::uint64_t>(today - (sevenDays ? 144 : 0));
    const auto width = sevenDays ? 24u : 1u;
    const auto rows = hours(first, static_cast<std::uint64_t>(hour + 1));
    if (!rows)
        return {};
    TrafficWindow report{first, offset, 0, 0, {}};
    report.points.resize(sevenDays ? 7 : 24);
    for (std::size_t i = 0; i < report.points.size(); ++i)
        report.points[i].utcHour = first + i * width;
    for (const auto& row : *rows) {
        auto& point = report.points[(row.utcHour - first) / width];
        point.gap |= row.gap;
        point.measured |= row.measured;
        if (!addBytes(report.uploadBytes, row.uploadBytes) ||
            !addBytes(report.downloadBytes, row.downloadBytes) ||
            !addBytes(point.uploadBytes, row.uploadBytes) ||
            !addBytes(point.downloadBytes, row.downloadBytes))
            return {};
    }
    return report;
}
void HourlyTrafficHistory::observe(TimedTrafficSample sample) noexcept {
    std::lock_guard guard(mutex_);
    if (!store_)
        return;
    const auto delta = counter_.observe(sample);
    if (!delta)
        return;
    try {
        if (!stream_)
            stream_ = store_->beginStream();
        if (!stream_ || !*stream_) {
            missing_ = true;
            return;
        }
        const auto hour = nowUtcMs() / 3600000;
        const TrafficWrite write{
            *stream_,
            sample.runtimeGeneration,
            sample.sampleId,
            {hour, delta->uploadBytes, delta->downloadBytes, delta->gap || missing_, !delta->gap}};
        // 最多补交一次。写端以流、代次和样本序号去重，双失败把缺口带入下一次可用记录。
        missing_ = !store_->accumulate(write) && !store_->accumulate(write);
    } catch (...) {
        missing_ = true;
    }
}
std::optional<std::vector<TrafficHour>> HourlyTrafficHistory::hours(std::uint64_t first,
                                                                    std::uint64_t end) {
    if (!store_ || end <= first || end - first > 168)
        return {};
    std::lock_guard guard(mutex_);
    auto rows = store_->readHours(first, end);
    if (!rows || rows->size() > end - first)
        return {};
    auto floor = first;
    for (const auto& row : *rows) {
        if (row.utcHour < floor || row.utcHour >= end ||
            (!row.measured && (!row.gap || row.uploadBytes || row.downloadBytes)))
            return {};
        floor = row.utcHour + 1;
    }
    return rows;
}
} // namespace nuclearboat::sdk::application
