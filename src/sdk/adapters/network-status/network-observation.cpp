// M31 · 取消先使本次订阅失效，再释放平台注册。不同订阅不共用缓存。
// 验证　network-status.unit-tests.cpp、B07-session-observations.integration-tests.cpp
#include "network-observation.hpp"
#include "network-status.hpp"

#include <chrono>
#include <mutex>
#include <utility>

namespace nuclearboat::sdk::adapters {
using application::NetworkSample;
using application::NetworkState;

struct NetworkObservation::State {
    std::mutex mutex;
    // 每次装配都创建不同的弱引用控制块，平台重用数字 ID 也无法复活旧回调。
    NetworkStatus observed{1};
    Receive changed;
    void accept(NetworkSample sample) {
        Receive notify;
        {
            std::lock_guard lock(mutex);
            if (!observed.observe(1, sample))
                return;
            notify = changed;
        }
        // 允许调用者在通知中读回样本，不能持锁进入其他模块。
        if (notify)
            notify(sample);
    }
};

NetworkObservation::NetworkObservation(Attach attach, Receive change)
    : state_(std::make_shared<State>()) {
    try {
        if (attach)
            detach_ = attach([weak = std::weak_ptr<State>(state_)](NetworkSample sample) {
                if (auto state = weak.lock())
                    state->accept(sample);
            });
    } catch (...) {
        // 注册失败也可能遗留旧回调。没有注销句柄就不能接受这一代的任何采样。
        detach_ = {};
    }
    if (!detach_)
        state_ = std::make_shared<State>();
    if (!latest()) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        state_->accept({NetworkState::Unknown,
                        static_cast<std::uint64_t>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(now).count())});
    }
    // 只有注册成功或明确取得未知结果之后才向上交付首值，避免短暂误报在线。
    state_->changed = std::move(change);
    try {
        if (state_->changed)
            state_->changed(*latest());
    } catch (...) {
        cancel();
        throw;
    }
}

NetworkObservation::~NetworkObservation() {
    cancel();
}

std::optional<NetworkSample> NetworkObservation::latest() const noexcept {
    std::lock_guard lock(state_->mutex);
    return state_->observed.latest();
}

void NetworkObservation::cancel() noexcept {
    {
        std::lock_guard lock(state_->mutex);
        state_->observed.cancel();
        state_->changed = {};
    }
    if (auto detach = std::exchange(detach_, {})) {
        try {
            detach();
        } catch (...) {
            // 身份已注销。平台资源清理失败也不能让旧通知触达会话。
        }
    }
}
} // namespace nuclearboat::sdk::adapters
