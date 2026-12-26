// M21 · DPAPI 保护版本化恢复记录，先刷写临时文件，再同目录替换。验证 U21、B13。
// 任何锁冲突、记录损坏、截断或重解析点都不能等同于无记录。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "protected-journal.hpp"
#include <atomic>
#include <cstring>
#include <span>
#include <vector>
#include <windows.h>

// 先引入 MinGW 的 Win32 类型，再包含 DPAPI 声明。
#include <wincrypt.h>

namespace nuclearboat::sdk::adapters {
namespace {
constexpr DWORD maxBytes = 512 * 1024;
constexpr DWORD format = 0x014C424E;
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    void close() noexcept {
        if (value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
            value = INVALID_HANDLE_VALUE;
        }
    }
    ~Handle() { close(); }
    bool regular() const {
        BY_HANDLE_FILE_INFORMATION info{};
        return value != INVALID_HANDLE_VALUE && GetFileInformationByHandle(value, &info) &&
               !(info.dwFileAttributes &
                 (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
               info.nNumberOfLinks == 1;
    }
};
struct Blob {
    DATA_BLOB data{};
    ~Blob() {
        if (data.pbData) {
            SecureZeroMemory(data.pbData, data.cbData);
            LocalFree(data.pbData);
        }
    }
};
struct Encoding {
    std::vector<BYTE> bytes;
    ~Encoding() {
        if (!bytes.empty())
            SecureZeroMemory(bytes.data(), bytes.size());
    }
    void integer(std::uint64_t n) {
        for (int i = 0; i < 8; ++i) {
            bytes.push_back(static_cast<BYTE>(n));
            n >>= 8;
        }
    }
    bool settings(const DefaultConnection& value) {
        integer(value.flags);
        for (auto* str : {&value.address, &value.bypass, &value.autoConfigUrl}) {
            if (str->size() > 32768 || str->find(L'\0') != str->npos)
                return false;
            integer(str->size());
            auto* begin = reinterpret_cast<const BYTE*>(str->data());
            bytes.insert(bytes.end(), begin, begin + str->size() * sizeof(wchar_t));
        }
        return true;
    }
};
struct Decoder {
    std::span<const BYTE> bytes;
    bool valid = true;
    std::uint64_t integer(std::uint64_t max = UINT64_MAX) {
        if (bytes.size() < 8) {
            valid = false;
            return 0;
        }
        std::uint64_t n{};
        for (unsigned i = 0; i < 8; ++i)
            n |= std::uint64_t(bytes[i]) << (i * 8);
        bytes = bytes.subspan(8);
        if (n > max) {
            valid = false;
            return 0;
        }
        return n;
    }
    bool settings(DefaultConnection& value) {
        value.flags = static_cast<std::uint32_t>(integer(UINT32_MAX));
        for (auto* str : {&value.address, &value.bypass, &value.autoConfigUrl}) {
            auto size = integer(32768);
            auto count = size * sizeof(wchar_t);
            if (!valid || count > bytes.size())
                return false;
            str->resize(size);
            if (count)
                std::memcpy(str->data(), bytes.data(), count);
            if (str->find(L'\0') != str->npos)
                return false;
            bytes = bytes.subspan(count);
        }
        return true;
    }
};
bool protect(const RecoveryRecord& record, Blob& output) {
    if (!validRecoveryRecord(record))
        return false;
    Encoding encoder;
    encoder.bytes.reserve(maxBytes);
    encoder.integer(format);
    const auto& id = record.binding;
    encoder.integer(id.leaseId);
    encoder.integer(id.generation);
    encoder.integer(id.watchId);
    encoder.integer(id.controlPort);
    encoder.integer(id.httpPort);
    encoder.integer(static_cast<unsigned>(record.phase));
    encoder.integer(record.externalChange);
    encoder.integer(record.watchReleaseAllowed);
    if (!encoder.settings(record.original) || !encoder.settings(record.planned))
        return false;
    DATA_BLOB input{static_cast<DWORD>(encoder.bytes.size()), encoder.bytes.data()};
    return CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &output.data) &&
           output.data.cbData && output.data.cbData <= maxBytes;
}
bool decode(DATA_BLOB encrypted, RecoveryRecord& record) {
    Blob plain;
    if (!CryptUnprotectData(&encrypted, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &plain.data))
        return false;
    Decoder decoder{{plain.data.pbData, plain.data.cbData}};
    if (decoder.integer() != format)
        return false;
    record.binding = {decoder.integer(), decoder.integer(), decoder.integer(),
                      static_cast<std::uint16_t>(decoder.integer(UINT16_MAX)),
                      static_cast<std::uint16_t>(decoder.integer(UINT16_MAX))};
    record.phase =
        static_cast<LeasePhase>(decoder.integer(static_cast<unsigned>(LeasePhase::Settled)));
    record.externalChange = decoder.integer(1) != 0;
    record.watchReleaseAllowed = decoder.integer(1) != 0;
    return decoder.settings(record.original) && decoder.settings(record.planned) &&
           decoder.bytes.empty() && decoder.valid && validRecoveryRecord(record);
}
} // namespace

struct ProtectedJournal::State {
    std::filesystem::path root, file;
    Handle guard;
};
ProtectedJournal::ProtectedJournal(std::filesystem::path directory)
    : state_(std::make_unique<State>()) {
    state_->root = std::move(directory);
    state_->file = state_->root / L"proxy-lease.record";
}
ProtectedJournal::~ProtectedJournal() = default;
std::shared_ptr<void> ProtectedJournal::holdWatchSlot() const {
    if (!state_->root.is_absolute())
        return {};
    const auto attr = GetFileAttributesW(state_->root.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        return {};
    const auto path = state_->root / L"proxy-guard.lock";
    auto slot = std::make_shared<Handle>();
    slot->value = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (!slot->regular())
        return {};
    return slot;
}
bool ProtectedJournal::lock() {
    if (!state_->root.is_absolute() || state_->guard.value != INVALID_HANDLE_VALUE)
        return false;
    const auto attr = GetFileAttributesW(state_->root.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
    const auto path = state_->root / L"proxy-lease.lock";
    // 断管唤醒与宿主恢复可能同时出现。只在获取锁之前等待，不重放任何写。
    const auto started = GetTickCount64();
    for (;;) {
        state_->guard.value =
            CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (state_->guard.value != INVALID_HANDLE_VALUE)
            break;
        if (GetLastError() != ERROR_SHARING_VIOLATION || GetTickCount64() - started >= 350)
            return false;
        Sleep(5);
    }
    if (state_->guard.regular())
        return true;
    unlock();
    return false;
}
void ProtectedJournal::unlock() noexcept {
    state_->guard.close();
}
bool ProtectedJournal::load(std::optional<RecoveryRecord>& result) {
    result.reset();
    if (!state_->guard.regular())
        return false;
    Handle file{CreateFileW(state_->file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                            nullptr)};
    if (file.value == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    LARGE_INTEGER length{};
    if (!file.regular() || !GetFileSizeEx(file.value, &length) || length.QuadPart <= 0 ||
        length.QuadPart > maxBytes)
        return false;
    std::vector<BYTE> bytes(static_cast<std::size_t>(length.QuadPart));
    DWORD count{};
    RecoveryRecord decoded;
    if (!ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) ||
        count != bytes.size() || !decode({count, bytes.data()}, decoded))
        return false;
    result = std::move(decoded);
    return true;
}
bool ProtectedJournal::save(const RecoveryRecord& record) {
    std::optional<RecoveryRecord> previous;
    if (!load(previous) || (previous && previous->binding != record.binding) ||
        (!previous && record.phase != LeasePhase::Prepared))
        return false;
    Blob encrypted;
    if (!protect(record, encrypted))
        return false;
    static std::atomic<unsigned long long> next{};
    auto temp = state_->file;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(++next);
    Handle file{CreateFileW(
        temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (!file.regular())
        return false;
    DWORD written{};
    const auto complete =
        WriteFile(file.value, encrypted.data.pbData, encrypted.data.cbData, &written, nullptr) &&
        written == encrypted.data.cbData && FlushFileBuffers(file.value);
    file.close();
    if (complete && MoveFileExW(temp.c_str(), state_->file.c_str(),
                                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}
bool ProtectedJournal::clearFinished(application::LeaseBinding binding) {
    std::optional<RecoveryRecord> current;
    return load(current) && current && current->binding == binding &&
           current->phase == LeasePhase::Settled && current->watchReleaseAllowed &&
           DeleteFileW(state_->file.c_str());
}
} // namespace nuclearboat::sdk::adapters
