// M16 · D10.1 仅向显式注入的读取端交付合规来源。内部读取不创建候选或保存目录。
// 验证 U16-5、B07-7。
#pragma once

#include "ports/remote-source-port.hpp"

namespace nuclearboat::sdk::application {

[[nodiscard]] RemoteReadResult readRemoteSource(RemoteSourceReader& reader,
                                                const RemoteSource& source,
                                                std::stop_token stop) noexcept;

} // namespace nuclearboat::sdk::application
