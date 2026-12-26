// M20 · 版本、预检和隔离启动各用独立身份。只允许经过验证的固定顺序。
// 验证　proxy-core.unit-tests.cpp、B07。对象应由独立核查宿主持有，未决期间不得销毁。
#include "isolated-core.hpp"
#include "inspection-process.hpp"

#include <atomic>
#include <chrono>
#include <utility>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {
std::atomic<std::uint64_t> nextInspection{1};
}

struct IsolatedCore::State {
    std::filesystem::path root;
    InspectionMetrics metrics;
    std::string_view boundCandidate;
    std::optional<InspectionPurpose> next{InspectionPurpose::Version};
    std::optional<InspectionIdentity> identity;
    std::unique_ptr<inspection::Process> process;
};

IsolatedCore::IsolatedCore(const std::filesystem::path& root) : state_(std::make_unique<State>()) {
    state_->root = root;
}
IsolatedCore::~IsolatedCore() = default;
void IsolatedCore::bindCandidate(std::string_view text) {
    state_->boundCandidate = text;
}
bool IsolatedCore::prepared() const noexcept {
    return state_->next == InspectionPurpose::IsolatedStartup && !active();
}
bool IsolatedCore::matchesPinnedImage(const std::filesystem::path& path) {
    return inspection::verifyImage(path);
}
InspectionResult IsolatedCore::inspect(InspectionPurpose purpose) {
    if (active() || state_->next != purpose ||
        (!state_->boundCandidate.empty() && purpose == InspectionPurpose::IsolatedStartup))
        return InspectionResult::WrongOrder;
    state_->next.reset();
    const auto& root = state_->root;
    std::error_code error;
    if (!root.is_absolute() || !std::filesystem::is_directory(root, error) || error ||
        std::filesystem::is_symlink(root, error) || error ||
        (purpose == InspectionPurpose::Version &&
         (!std::filesystem::is_empty(root, error) || error)))
        return InspectionResult::InvalidDirectory;
    state_->identity = InspectionIdentity{nextInspection.fetch_add(1), purpose};
    state_->process = std::make_unique<inspection::Process>();
    const auto begin = std::chrono::steady_clock::now();
    const auto result =
        state_->process->run(root, purpose, state_->metrics, state_->boundCandidate);
    state_->process->report(state_->metrics);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - begin)
                             .count();
    auto& metrics = state_->metrics;
    if (purpose == InspectionPurpose::Version)
        metrics.versionMs = elapsed;
    else if (purpose == InspectionPurpose::Preflight)
        metrics.preflightMs = elapsed;
    else
        metrics.startupMs = elapsed;
    if (!state_->process->active()) {
        state_->process.reset();
        state_->identity.reset();
    }
    if (result == InspectionResult::Passed) {
        if (purpose == InspectionPurpose::Version)
            state_->next = InspectionPurpose::Preflight;
        if (purpose == InspectionPurpose::Preflight)
            state_->next = InspectionPurpose::IsolatedStartup;
    }
    return result;
}
std::optional<InspectionIdentity> IsolatedCore::active() const noexcept {
    return state_->identity;
}
bool IsolatedCore::noListeners(InspectionIdentity target) const noexcept {
    return active() == target && state_->process && state_->process->noListeners();
}
bool IsolatedCore::stop(InspectionStopPermit permit) noexcept {
    const auto begin = std::chrono::steady_clock::now();
    if (!active() || !permit.consume(*active()) || !state_->process || !state_->process->reclaim())
        return false;
    state_->process.reset();
    state_->identity.reset();
    state_->metrics.reclaimMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - begin)
                                    .count();
    ++state_->metrics.reclaimed;
    return true;
}
InspectionMetrics IsolatedCore::metrics() const noexcept {
    return state_->metrics;
}
} // namespace nuclearboat::sdk::adapters
