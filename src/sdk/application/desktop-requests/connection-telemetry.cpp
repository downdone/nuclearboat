// M26 · 每个详情窗口独立持有差分基线。外部订阅、通知及释放均在锁外执行。
// 验证 U26、I6 与 desktop-connection-rates.e2e-tests.cpp。
#include "connection-telemetry.hpp"

#include "hourly-traffic-history.hpp"
#include "network-metrics.hpp"

#include <algorithm>
#include <utility>

namespace nuclearboat::sdk::application {
using namespace contract;

struct ConnectionTelemetry::Listener {
    std::mutex mutex;
    bool closed{};
    TrafficRateMeter meter;
    std::uint64_t lastSampleId{};
    Subscription upstream;

    void attach(Subscription lease) {
        std::lock_guard lock(mutex);
        if (!closed)
            upstream = std::move(lease);
        // 若在建立过程中切代，形参析构自动退订刚返回的源。
    }

    void close() noexcept {
        Subscription lease;
        {
            std::lock_guard lock(mutex);
            closed = true;
            lease = std::move(upstream);
        }
    }

    std::optional<ConnectionRateSample> consume(SubscribeToTelemetry request,
                                                TimedTrafficSample sample) {
        std::lock_guard lock(mutex);
        if (closed || sample.runtimeGeneration != request.runtimeGeneration.value ||
            sample.sampleId <= lastSampleId)
            return {};
        lastSampleId = sample.sampleId;
        ConnectionRateSample event{request.sdkInstanceId, request.runtimeGeneration,
                                   sample.sampleId};
        if (const auto rate = meter.observe(sample))
            event.rates = TrafficRates{rate->uploadBytesPerSecond, rate->downloadBytesPerSecond};
        return event;
    }
};

ConnectionTelemetry::ConnectionTelemetry(std::shared_ptr<TrafficSampleSource> source,
                                         std::shared_ptr<HourlyTrafficHistory> history)
    : source_(std::move(source)), history_(std::move(history)) {
}
ConnectionTelemetry::~ConnectionTelemetry() {
    setGeneration({});
}

void ConnectionTelemetry::setGeneration(RuntimeGeneration generation) noexcept {
    std::vector<std::weak_ptr<Listener>> retired;
    {
        std::lock_guard lock(mutex_);
        if (generation == current_)
            return;
        current_ = generation;
        listeners_.swap(retired);
    }
    for (auto& weak : retired)
        if (auto listener = weak.lock())
            listener->close();
    // 仅决策队列切换代次。先撤销旧回调资格再退订，详情句柄没有统计订阅的释放权。
    demand_.reset();
    statistics_ = {};
    if (source_ && history_ && generation.valid()) {
        try {
            demand_ = std::make_shared<int>(0);
            statistics_ = Subscription{source_->subscribe(
                generation.value, [live = std::weak_ptr{demand_}, ledger = std::weak_ptr{history_},
                                   generation](TimedTrafficSample sample) {
                    if (sample.runtimeGeneration != generation.value || live.expired())
                        return;
                    if (auto active = ledger.lock())
                        active->observe(sample);
                })};
        } catch (...) {
            demand_.reset();
        }
    }
}

Subscription ConnectionTelemetry::subscribe(SubscribeToTelemetry request,
                                            std::function<void(ConnectionRateSample)> receive) {
    if (!source_ || !receive || !request.valid())
        return {};
    auto listener = std::make_shared<Listener>();
    {
        std::lock_guard lock(mutex_);
        if (current_ != request.runtimeGeneration)
            return {};
        std::erase_if(listeners_, [](const auto& entry) { return entry.expired(); });
        listeners_.push_back(listener);
    }
    try {
        auto release =
            source_->subscribe(request.runtimeGeneration.value,
                               [weak = std::weak_ptr{listener}, request,
                                receive = std::move(receive)](TimedTrafficSample sample) {
                                   if (auto active = weak.lock()) {
                                       if (auto event = active->consume(request, sample)) {
                                           try {
                                               receive(*event);
                                           } catch (...) {
                                               // 展示端异常不能使计数源退出或生成可靠故障事件。
                                           }
                                       }
                                   }
                               });
        listener->attach(Subscription{std::move(release)});
    } catch (...) {
        listener->close();
        return {};
    }
    return Subscription{[listener = std::move(listener)] { listener->close(); }};
}
} // namespace nuclearboat::sdk::application
