// M20 · 同代只读一次累计样本，在锁外分发。退订、换代或失去控制归属后不续采。验证 U20-5。
#include "managed-traffic-source.hpp"

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace nuclearboat::sdk::adapters {

struct ManagedTrafficSource::State {
    using Listener = std::function<void(application::TimedTrafficSample)>;
    using Listeners = std::vector<std::shared_ptr<Listener>>;
    std::mutex mutex;
    application::ControlIdentity identity{};
    bool active{};
    std::uint64_t lastSample{};
    Listeners listeners;
};

ManagedTrafficSource::ManagedTrafficSource() : state_(std::make_shared<State>()) {
}

bool ManagedTrafficSource::begin(const application::ControlServicePort& control,
                                 std::uint64_t generation) noexcept {
    const auto active = control.activeService();
    if (!generation || !active || active->generation != generation || !active->controlPort ||
        !control.ownsController(*active))
        return false;
    State::Listeners retired;
    std::lock_guard lock(state_->mutex);
    if (generation <= state_->identity.generation)
        return false;
    retired.swap(state_->listeners);
    state_->identity = *active;
    state_->active = true;
    state_->lastSample = 0;
    return true;
}

bool ManagedTrafficSource::requested(std::uint64_t generation) const noexcept {
    std::lock_guard lock(state_->mutex);
    return state_->active && state_->identity.generation == generation &&
           !state_->listeners.empty();
}

std::function<void()>
ManagedTrafficSource::subscribe(std::uint64_t generation,
                                std::function<void(application::TimedTrafficSample)> receive) {
    if (!generation || !receive)
        return {};
    auto listener = std::make_shared<State::Listener>(std::move(receive));
    std::function<void()> release = [owner = std::weak_ptr{state_},
                                     handle = std::weak_ptr{listener}] {
        auto state = owner.lock();
        auto current = handle.lock();
        if (!state || !current)
            return;
        std::lock_guard lock(state->mutex);
        std::erase(state->listeners, current);
    };
    std::lock_guard lock(state_->mutex);
    if (!state_->active || generation != state_->identity.generation)
        return {};
    state_->listeners.push_back(std::move(listener));
    return release;
}

bool ManagedTrafficSource::record(const application::ControlServicePort& control,
                                  application::TimedTrafficSample sample) {
    application::ControlIdentity identity{};
    State::Listeners listeners;
    {
        std::lock_guard lock(state_->mutex);
        if (!state_->active || sample.runtimeGeneration != state_->identity.generation ||
            sample.sampleId <= state_->lastSample || state_->listeners.empty())
            return false;
        identity = state_->identity;
        listeners = state_->listeners;
        state_->lastSample = sample.sampleId;
    }
    if (control.activeService() != identity || !control.ownsController(identity)) {
        end(sample.runtimeGeneration);
        return false;
    }
    if (sample.gap)
        sample.uploadBytes = sample.downloadBytes = 0;
    for (const auto& listener : listeners) {
        try {
            (*listener)(sample);
        } catch (...) {
            // 单个展示端异常不得打断统计端，已发出的样本由各端按代次和序号去旧。
        }
    }
    return true;
}

void ManagedTrafficSource::end(std::uint64_t generation) noexcept {
    // 回调捕获对象可能在析构时释放其他订阅，必须在锁外销毁。
    State::Listeners retired;
    std::lock_guard lock(state_->mutex);
    if (generation == state_->identity.generation) {
        state_->active = false;
        retired.swap(state_->listeners);
    }
}

} // namespace nuclearboat::sdk::adapters
