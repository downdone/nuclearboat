// M16 · D10.1 校验读取前后的边界。取消优先于迟到响应，读取端异常不跨越端口。
// 验证 U16-5、B07-7。
#include "read-remote-source.hpp"

namespace nuclearboat::sdk::application {

RemoteReadResult readRemoteSource(RemoteSourceReader& reader, const RemoteSource& source,
                                  std::stop_token stop) noexcept {
    if (stop.stop_requested())
        return RemoteReadFailure::Cancelled;
    if (!validRemoteSource(source))
        return RemoteReadFailure::InvalidInput;
    try {
        auto result = reader.readRemote(source, stop);
        if (stop.stop_requested())
            return RemoteReadFailure::Cancelled;
        if (const auto* bytes = std::get_if<std::string>(&result);
            bytes && bytes->size() > maxRemoteBodyBytes)
            return RemoteReadFailure::TooLarge;
        return result;
    } catch (...) {
        // 异常文本可能包含完整地址、认证或部分正文。
        return stop.stop_requested() ? RemoteReadFailure::Cancelled
                                     : RemoteReadFailure::Unavailable;
    }
}

} // namespace nuclearboat::sdk::application
