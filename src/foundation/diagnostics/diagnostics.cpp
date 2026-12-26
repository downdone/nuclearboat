// M24 · 诊断只在短临界区复制值。竞争、无效输入和队满均单独计入丢弃总数。验证见 U24。
#include "diagnostics.hpp"

#include <string>

namespace nuclearboat::foundation {
namespace {

std::string_view originFields(DiagnosticOrigin origin) noexcept {
    switch (origin) {
    case DiagnosticOrigin::DesktopStartup:
        return "module=M25 operation=startup";
    case DiagnosticOrigin::DesktopShutdown:
        return "module=M25 operation=shutdown";
    case DiagnosticOrigin::Dispatch:
        return "module=M26 operation=dispatch";
    case DiagnosticOrigin::Connection:
        return "module=M15 operation=connection";
    case DiagnosticOrigin::Recovery:
        return "module=M15 operation=recovery";
    case DiagnosticOrigin::Catalog:
        return "module=M16 operation=catalog";
    case DiagnosticOrigin::Core:
        return "module=M20 operation=core";
    case DiagnosticOrigin::Lease:
        return "module=M21 operation=lease";
    }
    return {};
}

std::string formatFailure(const DiagnosticEvent& event) {
    const auto time =
        std::chrono::duration_cast<std::chrono::milliseconds>(event.occurredAt.time_since_epoch());
    std::string line{"timeMs="};
    line += std::to_string(time.count());
    line += " level=error ";
    line += originFields(event.origin);
    line += " result=failed stage=";
    line += stableStage(event.failure.stage);
    line += " code=";
    line += stableCode(event.failure.code);
    line += " elapsedMs=";
    line += std::to_string(event.elapsed.count());
    const auto append = [&](std::string_view field, std::optional<std::uint64_t> value) {
        if (value) {
            line += field;
            line += std::to_string(*value);
        }
    };
    append(" operationId=", event.operationId);
    append(" sdkInstanceId=", event.sdkInstanceId);
    append(" requestId=", event.requestId);
    append(" leaseId=", event.leaseId);
    append(" changeId=", event.changeId);
    append(" catalogRevision=", event.catalogRevision);
    append(" runtimeGeneration=", event.runtimeGeneration);
    append(" runtimeRevision=", event.runtimeRevision);
    append(" eventSequence=", event.eventSequence);
    return line;
}
} // namespace

void DiagnosticEvent::stamp(std::chrono::steady_clock::time_point start,
                            std::chrono::steady_clock::time_point end,
                            std::chrono::system_clock::time_point wall) noexcept {
    occurredAt = wall;
    elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
}

DiagnosticBuffer::DiagnosticBuffer(std::size_t capacity) : events_(capacity) {
}

void DiagnosticBuffer::record(DiagnosticEvent event) noexcept {
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock || count_ == events_.size() || !event.operationId || event.requestId == 0 ||
        event.changeId == 0 || event.leaseId == 0 || event.elapsed.count() < 0 ||
        event.sdkInstanceId == 0 || stableStage(event.failure.stage).empty() ||
        originFields(event.origin).empty()) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    events_[(first_ + count_) % events_.size()] = event;
    ++count_;
    lock.unlock();
    available_.notify_one();
}

std::optional<DiagnosticEvent> DiagnosticBuffer::take() {
    std::lock_guard lock(mutex_);
    if (count_ == 0) {
        return std::nullopt;
    }
    const auto event = events_[first_];
    first_ = (first_ + 1) % events_.size();
    --count_;
    return event;
}

std::uint64_t DiagnosticBuffer::dropped() const noexcept {
    return dropped_.load(std::memory_order_relaxed);
}

bool DiagnosticBuffer::drainOne(DiagnosticOutput& output) noexcept {
    const auto event = take();
    if (!event) {
        return false;
    }
    // 先移出事件再接触可能阻塞的介质。记录输出错误本身会引发递归。
    try {
        if (output.write(formatFailure(*event))) {
            return true;
        }
    } catch (...) {
    }
    dropped_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void DiagnosticBuffer::consume(std::stop_token stop, DiagnosticOutput& output) {
    for (;;) {
        std::unique_lock lock(mutex_);
        if (!available_.wait(lock, stop, [&] { return count_ != 0; })) {
            return;
        }
        lock.unlock();
        drainOne(output);
    }
}

DiagnosticWriter::DiagnosticWriter(DiagnosticBuffer& buffer, DiagnosticOutput& output)
    : worker_([&buffer, &output](std::stop_token stop) { buffer.consume(stop, output); }) {
}

} // namespace nuclearboat::foundation
