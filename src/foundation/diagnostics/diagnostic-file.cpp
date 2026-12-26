// M24 · 按字节上限轮转一份诊断文件。输出故障不递归记录。验证见 U24。
#include "diagnostic-file.hpp"

#include <fstream>
#include <optional>
#include <utility>

namespace nuclearboat::foundation {
namespace {

// 不跟随链接，也不向另一个文件的硬链接追加。目录由装配方独占。
std::optional<std::uintmax_t> diagnosticSizeBytes(const std::filesystem::path& path) {
    const auto status = std::filesystem::symlink_status(path);
    if (status.type() == std::filesystem::file_type::not_found) {
        return 0;
    }
    if (!std::filesystem::is_regular_file(status) || std::filesystem::hard_link_count(path) != 1) {
        return std::nullopt;
    }
    return std::filesystem::file_size(path);
}

} // namespace

DiagnosticFile::DiagnosticFile(std::filesystem::path path, std::uintmax_t limitBytes)
    : path_(std::move(path)), limitBytes_(limitBytes) {
}

bool DiagnosticFile::write(std::string_view line) noexcept try {
    // 内嵌空字符会截断系统看到的文件名，使主文件与备份指向同一目标。
    if (!path_.has_filename() ||
        path_.native().find('\0') != std::filesystem::path::string_type::npos) {
        return false;
    }
    if (line.size() >= limitBytes_ || !std::in_range<std::streamsize>(line.size()) ||
        line.find_first_of("\r\n") != std::string_view::npos) {
        return false;
    }
    const auto sizeBytes = diagnosticSizeBytes(path_);
    if (!sizeBytes) {
        return false;
    }
    // 先为 LF 留一个字节。先减后比较，避免把已有文件大小与新行长度相加溢出。
    if (*sizeBytes > limitBytes_ - line.size() - 1) {
        auto backup = path_;
        backup += ".1";
        if (!diagnosticSizeBytes(backup)) {
            return false;
        }
        // 直接替换，改名失败时保留原备份。
        std::filesystem::rename(path_, backup);
    }

    std::ofstream output(path_, std::ios::binary | std::ios::app);
    output << line << '\n';
    output.close();
    return output.good();
} catch (...) {
    return false;
}

} // namespace nuclearboat::foundation
