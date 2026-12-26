// M29 → M22 · 字节数只在同一存储流中按有序水位累计，桶以 UTC 整小时编号。验证 U29、B07。
#pragma once
#include <cstdint>
#include <optional>
#include <vector>
namespace nuclearboat::sdk::application {
struct TrafficHour {
    std::uint64_t utcHour{}, uploadBytes{}, downloadBytes{};
    bool gap{}, measured{};
    bool operator==(const TrafficHour&) const = default;
};
struct TrafficWrite {
    std::uint64_t streamId{}, runtimeGeneration{}, sampleId{};
    TrafficHour hour{};
    bool operator==(const TrafficWrite&) const = default;
};
class TrafficStore {
public:
    virtual ~TrafficStore() = default;
    [[nodiscard]] virtual std::optional<std::uint64_t> beginStream() = 0;
    // 成功也包含同一写入回执丢失后的幂等重投。写入与水位必须同一事务。
    [[nodiscard]] virtual bool accumulate(const TrafficWrite& write) = 0;
    // 只返回已记录小时，范围为左闭右开，最多 168 小时。
    [[nodiscard]] virtual std::optional<std::vector<TrafficHour>> readHours(std::uint64_t first,
                                                                            std::uint64_t end) = 0;
};
} // namespace nuclearboat::sdk::application
