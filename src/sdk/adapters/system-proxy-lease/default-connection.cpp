// M21 · 单次只读查询同时取得配置标志、代理、绕过项和 PAC。只在工作线程调用。
// 验证 managed_forwarding。系统返回的字符串在所有退出路径由调用者释放。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "default-connection.hpp"
#include <array>
#include <windows.h>
#include <wininet.h>

namespace nuclearboat::sdk::adapters {
std::optional<DefaultConnection> readDefaultConnection() {
    struct Options {
        std::array<INTERNET_PER_CONN_OPTIONW, 4> values{};
        ~Options() {
            for (std::size_t i = 1; i < values.size(); ++i)
                if (values[i].Value.pszValue)
                    GlobalFree(values[i].Value.pszValue);
        }
    } storage;
    auto& values = storage.values;
    values[0].dwOption = INTERNET_PER_CONN_FLAGS_UI;
    values[1].dwOption = INTERNET_PER_CONN_PROXY_SERVER;
    values[2].dwOption = INTERNET_PER_CONN_PROXY_BYPASS;
    values[3].dwOption = INTERNET_PER_CONN_AUTOCONFIG_URL;
    INTERNET_PER_CONN_OPTION_LISTW list{};
    list.dwSize = sizeof(list);
    list.dwOptionCount = static_cast<DWORD>(values.size());
    list.pOptions = values.data();
    DWORD bytes = sizeof(list);
    if (!InternetQueryOptionW(nullptr, INTERNET_OPTION_PER_CONNECTION_OPTION, &list, &bytes))
        return {};
    auto value = [&](std::size_t i) {
        const auto* str = values[i].Value.pszValue;
        return str ? str : L"";
    };
    return DefaultConnection{values[0].Value.dwValue, value(1), value(2), value(3)};
}
} // namespace nuclearboat::sdk::adapters
