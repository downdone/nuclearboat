// M16 · 节点与配置候选分用途核销。保留已确认目录、预览和最多一个未明写入。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp、B07
#pragma once

#include "error-codes.hpp"
#include "ports/local-catalog-store.hpp"
#include "ports/remote-source-port.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace nuclearboat::sdk::application {

struct ManualNodeDetails {
    std::uint64_t revision;
    std::uint64_t id;
    std::string name;
    bool favorite;
    std::optional<bool> udpForwarding{};
    std::optional<bool> tcpFastOpen{};
    std::string host{};
    int port{};
    bool authenticated{};
    std::optional<LocalVlessOptions> vless{};
    LocalPasswordProtocol passwordProtocol{LocalPasswordProtocol::Http};
    std::uint64_t subscriptionId{};
    std::string certificateName{};
};

struct ManualPreview {
    std::uint64_t token;
    std::string name;
    std::uint32_t ruleCount{};
    std::uint64_t sizeBytes{};
    std::uint32_t nodeCount{};
};

class ManualCatalog final {
public:
    using Time = std::chrono::steady_clock::time_point;
    explicit ManualCatalog(std::unique_ptr<LocalCatalogStore> store);

    [[nodiscard]] std::optional<foundation::ErrorCode> load();
    [[nodiscard]] bool loaded() const noexcept;
    // 仅连续的默认引用变更不重载。旧计划的其他证据仍须由 M15 逐项核实。
    [[nodiscard]] bool samePlanRevision(std::uint64_t catalogRevision) const noexcept;
    [[nodiscard]] std::optional<foundation::ErrorCode> check(CatalogVersions expected) const;
    // 调用者先核对 load 或 check，引用仅在本次串行操作内有效。
    [[nodiscard]] const LocalCatalog& current() const;

    [[nodiscard]] std::variant<ManualNodeDetails, foundation::ErrorCode>
    details(std::uint64_t revision, std::uint64_t nodeId) const;

    [[nodiscard]] std::variant<ManualPreview, foundation::ErrorCode>
    preview(std::string host, int port, std::string remark, Time now, std::string_view user = {},
            std::string_view password = {}, std::optional<LocalNodeEdit> edit = {},
            std::optional<LocalVlessOptions> vless = {},
            LocalPasswordProtocol passwordProtocol = LocalPasswordProtocol::Http,
            std::string certificateName = {}, bool passwordTcpFastOpen = false,
            std::uint64_t onlineGeneration = 0);
    [[nodiscard]] std::optional<LocalNode> redeem(std::uint64_t token, Time now);
    // 在线重载只接受当前双版本下的新手动 HTTP 节点，失败也核销本次候选。
    [[nodiscard]] std::variant<LocalNode, foundation::ErrorCode>
    redeemOnlineHttp(std::uint64_t token, Time now, std::uint64_t generation);
    [[nodiscard]] std::optional<foundation::ErrorCode> checkSubscription(std::string_view name,
                                                                         Time now);
    [[nodiscard]] std::variant<ManualPreview, foundation::ErrorCode>
    previewSubscription(std::string name, RemoteSource source, std::string body, std::string filter,
                        std::uint32_t limit, Time now, std::stop_token stop,
                        std::uint64_t onlineGeneration = 0);
    // 仅组装完整追加候选。M15 决定首选，调用 save 后才进入持久化。
    [[nodiscard]] std::variant<LocalCatalog, foundation::ErrorCode>
    redeemSubscription(std::uint64_t token, Time now, std::uint64_t updatedAtUtc,
                       std::uint64_t onlineGeneration = 0);
    // 只准备指定来源的完整替换。M15 核实运行结果后才可按原双版本保存。
    [[nodiscard]] std::variant<LocalCatalog, foundation::ErrorCode>
    prepareRefresh(std::uint64_t id, CatalogVersions expected, RemoteSourceReader& reader,
                   std::stop_token stop);
    [[nodiscard]] std::variant<ManualPreview, foundation::ErrorCode>
    previewReplacement(std::uint64_t id, std::string_view url, CatalogVersions expected,
                       RemoteSourceReader& reader, Time now, std::stop_token stop,
                       std::uint64_t generation = 0);
    [[nodiscard]] std::variant<LocalCatalog, foundation::ErrorCode>
    redeemReplacement(std::uint64_t id, std::uint64_t token, CatalogVersions expected,
                      std::uint64_t generation, Time now);
    [[nodiscard]] std::optional<foundation::ErrorCode> saveRefresh(std::uint64_t id,
                                                                   LocalCatalog candidate,
                                                                   bool replaceSource = false);
    [[nodiscard]] std::optional<foundation::ErrorCode>
    renameSubscription(std::uint64_t id, std::string_view name, CatalogVersions expected);
    // 远程读取前检查名称与剩余容量。此处不预占候选位，读取完成后须再检查。
    [[nodiscard]] std::variant<std::string, foundation::ErrorCode>
    checkProfileName(std::string_view name, Time now);
    [[nodiscard]] std::variant<ManualPreview, foundation::ErrorCode>
    previewProfile(std::string name, std::string rules, Time now);
    [[nodiscard]] std::optional<LocalRoutingProfile> redeemProfile(std::uint64_t token, Time now,
                                                                   std::uint64_t updatedAtUtc);
    [[nodiscard]] bool discard(std::uint64_t token, Time now);
    void discardPreviews() noexcept;

    // M15 已决定选中引用。这里只计算版本并提交，不能重新选择目标。
    [[nodiscard]] std::optional<foundation::ErrorCode> save(LocalCatalog candidate);
    [[nodiscard]] std::variant<LocalCatalog, foundation::ErrorCode>
    prepareSubscriptionDeletion(std::uint64_t id, CatalogVersions expected) const;
    [[nodiscard]] std::optional<foundation::ErrorCode>
    saveSubscriptionDeletion(std::uint64_t id, LocalCatalog candidate);
    [[nodiscard]] CommitState reconcile();
    // 原写已确认，M27 尚未确认发布。核对当前写入身份，禁止反向应用先前的目录。
    [[nodiscard]] bool verifyPublication(CatalogVersions versions) const;
    [[nodiscard]] bool settled() const noexcept;

private:
    struct Candidate {
        LocalNode node;
        CatalogVersions versions;
        Time expires;
        std::uint64_t onlineGeneration{};
    };
    struct ProfileCandidate {
        std::string name;
        std::string rules;
        CatalogVersions versions;
        Time expires;
    };
    struct SubscriptionCandidate {
        std::string name;
        RemoteSource source;
        std::string filter;
        std::uint32_t limit;
        std::vector<LocalNode> nodes;
        CatalogVersions versions;
        Time expires;
        std::uint64_t onlineGeneration{};
    };
    struct ReplacementCandidate {
        std::uint64_t subscriptionId;
        CatalogVersions versions;
        std::uint64_t generation;
        Time expires;
        ProtectedAuthentication source;
        std::vector<LocalNode> nodes;
    };
    struct Pending {
        CatalogWrite write;
        LocalCatalog candidate;
    };

    void finish(CommitState outcome);
    [[nodiscard]] std::variant<LocalCatalog, foundation::ErrorCode>
    prepareGroup(std::uint64_t id, CatalogVersions expected, RemoteSourceReader& reader,
                 std::stop_token stop, std::optional<std::string_view> replacement);
    [[nodiscard]] std::optional<foundation::ErrorCode> persist(LocalCatalog candidate);
    bool hasPreviewSlot(Time now);

    std::unique_ptr<LocalCatalogStore> store_;
    std::optional<LocalCatalog> current_;
    std::uint64_t firstPlanRevision_{};
    std::unordered_map<std::uint64_t, Candidate> previews_;
    std::unordered_map<std::uint64_t, ProfileCandidate> profilePreviews_;
    std::unordered_map<std::uint64_t, SubscriptionCandidate> subscriptionPreviews_;
    std::unordered_map<std::uint64_t, ReplacementCandidate> replacementPreviews_;
    std::optional<Pending> pending_;
    std::optional<CatalogWrite> lastCommitted_;
};

} // namespace nuclearboat::sdk::application
