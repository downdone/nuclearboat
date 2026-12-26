// M32 · sdk/adapters/import-source-reader ·
// 一次性消费已授权只读清单缓冲，取消、过期、超限均不交付部分内容。
// 验证　tests/sdk/adapters/import-source-reader/import-source-reader.unit-tests.cpp
#pragma once

#include "ports/import-source-port.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace nuclearboat::sdk::adapters {

// 只接受宿主已绑定到清单用途的内存输入。单个实例持有一个授权，读操作串行执行。
// 不提供打开路径、远程下载或向文件写入的能力。
class NodeListSource final : public application::ImportSourceReader {
public:
    NodeListSource(application::FileToken token, std::uint64_t expiresAtMs, std::string content);
    NodeListSource(const NodeListSource&) = delete;
    NodeListSource& operator=(const NodeListSource&) = delete;
    [[nodiscard]] application::SourceContent
    readNodeList(application::FileToken token, std::uint64_t nowMs, bool cancelled) override;

private:
    std::optional<application::FileToken> token_;
    std::uint64_t expiresAtMs_;
    std::string content_;
};

} // namespace nuclearboat::sdk::adapters
