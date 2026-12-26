// D07.4 · 手动推进累计计数。没有本代有效订阅时零唤醒，回调始终在锁外交付。
// 验证 I6 及双语整窗速率、换代、关闭和已释放句柄的迟到回调。
#pragma once

#include "ports/traffic-sample-source.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>
#include <utility>
#include <vector>

namespace nuclearboat::tests {
class ControlledTrafficSource final : public sdk::application::TrafficSampleSource {
    using Sample = sdk::application::TimedTrafficSample;
    using Receiver = std::function<void(Sample)>;
    struct Target {
        std::uint64_t generation;
        Receiver receive;
    };
    struct Registry {
        std::mutex mutex;
        std::condition_variable_any demandChanged;
        std::map<std::uint64_t, Target> targets;
        std::uint64_t next{};
        std::atomic_uint32_t active{}, releases{};
    };
    const std::shared_ptr<Registry> registry_ = std::make_shared<Registry>();

public:
    std::atomic_uint32_t& active{registry_->active};
    std::atomic_uint32_t& releases{registry_->releases};
    std::atomic_uint32_t subscriptions{}, wakeups{}, deliveries{};

    [[nodiscard]] std::function<void()> subscribe(std::uint64_t generation,
                                                  Receiver receive) override {
        if (!generation || !receive)
            return {};
        std::lock_guard lock(registry_->mutex);
        const auto id = ++registry_->next;
        registry_->targets.emplace(id, Target{generation, std::move(receive)});
        ++active;
        ++subscriptions;
        if (registry_->targets.size() == 1)
            registry_->demandChanged.notify_all();
        return [registry = std::weak_ptr<Registry>(registry_), id] {
            if (auto state = registry.lock()) {
                Receiver released;
                std::lock_guard guard(state->mutex);
                if (auto entry = state->targets.extract(id)) {
                    released = std::move(entry.mapped().receive);
                    ++state->releases;
                    --state->active;
                    if (state->targets.empty())
                        state->demandChanged.notify_all();
                }
            }
        };
    }

    // D28.3 · 仅预览计时线程调用。无订阅时无限等待，停机和最后一次退订均能打断计时。
    // 订阅和等待条件共用同一把锁，避免检查与入睡之间丢失通知。投递仍按代次核查。
    [[nodiscard]] bool waitForSample(std::stop_token stop, std::chrono::milliseconds interval) {
        if (interval.count() <= 0)
            return false;
        std::unique_lock lock(registry_->mutex);
        auto& change = registry_->demandChanged;
        while (!stop.stop_requested()) {
            if (!change.wait(lock, stop, [&] { return !registry_->targets.empty(); }))
                return false;
            if (!change.wait_for(lock, stop, interval, [&] { return registry_->targets.empty(); }))
                return !stop.stop_requested();
        }
        return false;
    }

    // 有需求时唤醒采样源一次，多个句柄分别投递。
    std::size_t push(Sample sample) {
        std::vector<Receiver> targets;
        {
            std::lock_guard lock(registry_->mutex);
            for (const auto& [id, entry] : registry_->targets)
                if (entry.generation == sample.runtimeGeneration)
                    targets.push_back(entry.receive);
        }
        if (!targets.empty())
            ++wakeups;
        for (auto& receive : targets) {
            ++deliveries;
            receive(sample);
        }
        return targets.size();
    }

    // 复制最近一次订阅的回调，模拟退订前已取出、退订后才到达的样本。
    [[nodiscard]] Receiver snapshot() const {
        std::lock_guard lock(registry_->mutex);
        return registry_->targets.empty() ? Receiver{}
                                          : registry_->targets.rbegin()->second.receive;
    }
};
} // namespace nuclearboat::tests
