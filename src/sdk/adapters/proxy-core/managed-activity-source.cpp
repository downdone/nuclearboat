// M20 · 在登记和落库前核对受管身份。结束后保留代次水位，拒绝旧流复活。验证 U20-5。
#include "managed-activity-source.hpp"

#include <utility>

namespace nuclearboat::sdk::adapters {

ManagedActivitySource::ManagedActivitySource(
    std::shared_ptr<application::ActivityStore> store) noexcept
    : store_(std::move(store)) {
}

bool ManagedActivitySource::begin(const application::ControlServicePort& control,
                                  std::uint64_t generation, bool proxyAvailable,
                                  bool dnsAvailable) noexcept {
    if (!store_ || generation <= identity_.generation)
        return false;
    const auto active = control.activeService();
    if (!active || active->generation != generation || !active->controlPort ||
        !control.ownsController(*active))
        return false;
    identity_ = *active;
    proxyAvailable_ = proxyAvailable;
    dnsAvailable_ = dnsAvailable;
    return proxyAvailable_ || dnsAvailable_;
}

bool ManagedActivitySource::available(application::ActivityCategory category) const noexcept {
    return (category == application::ActivityCategory::Proxy && proxyAvailable_) ||
           (category == application::ActivityCategory::Dns && dnsAvailable_);
}

bool ManagedActivitySource::record(const application::ControlServicePort& control,
                                   std::uint64_t generation, application::ActivityCategory category,
                                   const application::ActivityEntry& confirmed) {
    if (generation != identity_.generation || !available(category) ||
        !application::validActivity(category, confirmed))
        return false;
    if (control.activeService() != identity_ || !control.ownsController(identity_)) {
        end(generation);
        return false;
    }
    return store_->append(category, confirmed);
}

void ManagedActivitySource::end(std::uint64_t generation) noexcept {
    if (generation == identity_.generation) {
        proxyAvailable_ = false;
        dnsAvailable_ = false;
    }
}

} // namespace nuclearboat::sdk::adapters
