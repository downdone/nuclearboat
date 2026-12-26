// M32 · sdk/adapters/import-source-reader ·
// 一次性消费已授权只读清单缓冲，取消、过期、超限均不交付部分内容。
// 验证　tests/sdk/adapters/import-source-reader/import-source-reader.unit-tests.cpp
#include "import-source-reader.hpp"

#include <utility>

namespace nuclearboat::sdk::adapters {

NodeListSource::NodeListSource(application::FileToken token, std::uint64_t expiresAtMs,
                               std::string content)
    : token_(token), expiresAtMs_(expiresAtMs), content_(std::move(content)) {
}

application::SourceContent NodeListSource::readNodeList(application::FileToken token,
                                                        std::uint64_t nowMs, bool cancelled) {
    if (token != token_) {
        return application::ReadFailure::Unauthorized;
    }
    token_.reset();
    std::string content = std::move(content_);
    if (nowMs >= expiresAtMs_) {
        return application::ReadFailure::Expired;
    }
    if (cancelled) {
        return application::ReadFailure::Cancelled;
    }
    constexpr std::size_t maxNodeListBytes = 1024 * 1024;
    if (content.size() > maxNodeListBytes) {
        return application::ReadFailure::TooLarge;
    }
    return content;
}

} // namespace nuclearboat::sdk::adapters
