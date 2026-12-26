// M22 · 订阅来源仅按订阅身份解包，视图只在回调期间有效，禁止进入目录快照和错误。
// 验证 U22-1、U22-7。写入口为 SqliteCatalogStore::protectSubscriptionSource。
#pragma once

#include "ports/local-catalog-store.hpp"

#include <cstdint>
#include <functional>
#include <string_view>

namespace nuclearboat::sdk::adapters {

using SubscriptionSourceReader =
    std::function<void(std::string_view url, std::string_view userAgent, std::string_view filter,
                       std::uint32_t limit)>;
[[nodiscard]] bool readSubscriptionSource(const application::LocalSubscription& subscription,
                                          const SubscriptionSourceReader& read);

} // namespace nuclearboat::sdk::adapters
