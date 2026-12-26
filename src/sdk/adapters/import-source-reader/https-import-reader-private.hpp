// M32 · 适配器内部读取流程。离线测试注入同线程的独立请求管理器，只能缩短期限。
// 验证 U32、I8、B07。生产入口由 HttpsImportReader 自建请求管理器。
#pragma once

#include "ports/remote-source-port.hpp"

#include <chrono>

class QNetworkAccessManager;

namespace nuclearboat::sdk::adapters::detail {

[[nodiscard]] bool validHttpsSource(const application::RemoteSource& source);

[[nodiscard]] application::RemoteReadResult readHttps(QNetworkAccessManager& manager,
                                                      const application::RemoteSource& source,
                                                      std::stop_token stop,
                                                      std::chrono::milliseconds budget);

} // namespace nuclearboat::sdk::adapters::detail
