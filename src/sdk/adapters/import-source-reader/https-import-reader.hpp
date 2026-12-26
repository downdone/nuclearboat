// M32 · 单次远程导入只持有调用方授权的 HTTPS 来源，不复用控制端网络上下文。
// 验证 U32、I8、B07。Qt 对象不穿过 M16 读取端口。
#pragma once

#include "ports/remote-source-port.hpp"

namespace nuclearboat::sdk::adapters {

class HttpsImportReader final : public application::RemoteSourceReader {
public:
    [[nodiscard]] application::RemoteReadResult readRemote(const application::RemoteSource& source,
                                                           std::stop_token stop) override;
};

} // namespace nuclearboat::sdk::adapters
