// M21 · 守护只有恢复能力，不能设置新的代理。仅原宿主退出且锁内核验记录匹配才会进入写入。
// 验证 B13 的独立测试进程使用替身，真实 WinINet 写入须在 D05.3 隔离账户验证。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "guard-watch.hpp"
#include <array>
#include <windows.h>
#include <wininet.h>

namespace nuclearboat::sdk::adapters {
namespace {
class RestoreOriginal final : public ConnectionSettings {
public:
    std::optional<DefaultConnection> read() override { return readDefaultConnection(); }
    bool write(const DefaultConnection& value) override {
        // D05.1 只接管无手动代理、无 PAC 的默认连接。这里也不允许任何新地址。
        if (!value.address.empty() || !value.autoConfigUrl.empty() || (value.flags & ~9u))
            return false;
        std::array<INTERNET_PER_CONN_OPTIONW, 4> options{};
        auto bypass = value.bypass;
        wchar_t blank[] = L"";
        options[0].dwOption = INTERNET_PER_CONN_FLAGS;
        options[0].Value.dwValue = value.flags;
        options[1].dwOption = INTERNET_PER_CONN_PROXY_SERVER;
        options[1].Value.pszValue = blank;
        options[2].dwOption = INTERNET_PER_CONN_PROXY_BYPASS;
        options[2].Value.pszValue = bypass.data();
        options[3].dwOption = INTERNET_PER_CONN_AUTOCONFIG_URL;
        options[3].Value.pszValue = blank;
        INTERNET_PER_CONN_OPTION_LISTW list{};
        list.dwSize = sizeof(list);
        list.dwOptionCount = static_cast<DWORD>(options.size());
        list.pOptions = options.data();
        return InternetSetOptionW(nullptr, INTERNET_OPTION_PER_CONNECTION_OPTION, &list,
                                  sizeof(list)) != FALSE;
    }
    bool notifyRefresh() override {
        return InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0) &&
               InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
    }
};
} // namespace
int observeDefaultConnection(ProtectedJournal& journal) {
    RestoreOriginal settings;
    return observeHost(journal, settings);
}
} // namespace nuclearboat::sdk::adapters
