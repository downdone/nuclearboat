// M24 · 串行写入已筛选的诊断行。只使用指定文件及同目录的 .1 备份。
// 验证　tests/foundation/diagnostics/diagnostics.unit-tests.cpp
#pragma once

#include "diagnostics.hpp"

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace nuclearboat::foundation {

class DiagnosticFile final : public DiagnosticOutput {
public:
    // 装配方提供已有的受控目录和专用文件名。每个文件的上限包含换行字节。
    explicit DiagnosticFile(std::filesystem::path path, std::uintmax_t limitBytes = 256 * 1024);

    // 只由输出线程调用。关闭文件成功才确认写入，失败由消费端计数，不重试。
    [[nodiscard]] bool write(std::string_view line) noexcept override;

private:
    std::filesystem::path path_;
    std::uintmax_t limitBytes_;
};

} // namespace nuclearboat::foundation
