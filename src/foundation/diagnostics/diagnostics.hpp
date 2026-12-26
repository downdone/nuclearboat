// M24 · 诊断端口。只接受受限值，不接收业务字符串、路径或异常。
// 验证　tests/foundation/diagnostics/diagnostics.unit-tests.cpp、B14
#pragma once

#include "error-codes.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace nuclearboat::foundation {

enum class DiagnosticOrigin {
    DesktopStartup,
    DesktopShutdown,
    Dispatch,
    Connection,
    Recovery,
    Catalog,
    Core,
    Lease
};

struct DiagnosticEvent {
    std::uint64_t operationId;
    Failure failure;
    std::optional<std::uint64_t> requestId{};
    std::optional<std::uint64_t> leaseId{};
    std::optional<std::uint64_t> changeId{};
    std::chrono::system_clock::time_point occurredAt{std::chrono::system_clock::now()};
    std::chrono::milliseconds elapsed{};
    std::optional<std::uint64_t> runtimeGeneration{};
    std::optional<std::uint64_t> runtimeRevision{};
    DiagnosticOrigin origin{DiagnosticOrigin::Dispatch};
    std::optional<std::uint64_t> sdkInstanceId{};
    std::optional<std::uint64_t> catalogRevision{};
    std::optional<std::uint64_t> eventSequence{};

    void
    stamp(std::chrono::steady_clock::time_point start,
          std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now(),
          std::chrono::system_clock::time_point wall = std::chrono::system_clock::now()) noexcept;
};

class DiagnosticOutput {
public:
    virtual ~DiagnosticOutput() = default;
    // 只在消费线程内借用一行。实现自行添加行分隔符。
    virtual bool write(std::string_view line) = 0;
};

class DiagnosticEventSink {
public:
    virtual ~DiagnosticEventSink() = default;
    virtual void record(DiagnosticEvent event) noexcept = 0;
};

class DiagnosticBuffer final : public DiagnosticEventSink {
public:
    // 在装配时分配全部空间。消费端再慢也不等待其输出完成。
    explicit DiagnosticBuffer(std::size_t capacity);
    void record(DiagnosticEvent event) noexcept override;
    [[nodiscard]] std::optional<DiagnosticEvent> take();
    bool drainOne(DiagnosticOutput& output) noexcept;
    [[nodiscard]] std::uint64_t dropped() const noexcept;

private:
    friend class DiagnosticWriter;
    void consume(std::stop_token stop, DiagnosticOutput& output);
    std::condition_variable_any available_;
    std::mutex mutex_;
    std::vector<DiagnosticEvent> events_;
    std::size_t first_{};
    std::size_t count_{};
    std::atomic<std::uint64_t> dropped_{};
};

class DiagnosticWriter final {
public:
    // 两个端口均由装配方持有，生产者退出后再请求排空并回收线程。
    DiagnosticWriter(DiagnosticBuffer& buffer, DiagnosticOutput& output);

private:
    std::jthread worker_;
};

} // namespace nuclearboat::foundation
