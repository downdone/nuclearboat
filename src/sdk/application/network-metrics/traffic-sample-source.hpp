// M17 → M20 · 只按已请求的运行代次采样，流量为累计字节数。验证 U17、I6。
#pragma once

#include <cstdint>
#include <functional>

namespace nuclearboat::sdk::application {

struct TimedTrafficSample {
    std::uint64_t runtimeGeneration{}, sampleId{};
    std::uint64_t uploadBytes{}, downloadBytes{}, monotonicMs{};
    bool gap{}; // 明确断流，不携带可信计数。下一次实采样本只建立基准。
};

class TrafficSampleSource {
public:
    virtual ~TrafficSampleSource() = default;
    // 一次订阅只关注一个代次。释放停止后续采样，已经发出的回调由接收方判旧。
    [[nodiscard]] virtual std::function<void()>
    subscribe(std::uint64_t generation, std::function<void(TimedTrafficSample)> receive) = 0;
};

} // namespace nuclearboat::sdk::application
