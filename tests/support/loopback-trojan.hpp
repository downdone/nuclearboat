// D19.3、D19.6–7 · 仅供 managed-forwarding.e2e-tests 使用。计划编制后测试进程才能追加本轮根。
// 预检、Job、监听归属、控制鉴权和 M15 的停止许可沿用正式实现。警告只提取错误类别。
#pragma once

#include "controller-channel.hpp"
#include "inspection-process.hpp"
#include "isolated-core.hpp"
#include "managed-credentials.hpp"
#include "node-authentication.hpp"
#include "ports/control-service-port.hpp"
#include "ports/managed-route-plan.hpp"
#include <QByteArray>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace nuclearboat::sdk::adapters {
class TrojanTestControl final : public application::ControlServicePort {
    const std::filesystem::path root_;
    const quint16 entry_;
    QByteArray secret_, plan_;
    IsolatedCore checks_;
    inspection::Process process_;
    std::optional<application::ControlIdentity> identity_;
    QTcpSocket warnings_;
    bool attempted_{};
    bool tcpFastOpen_{};

    TrojanTestControl(const std::filesystem::path& root, quint16 entry)
        : root_(root), entry_(entry), checks_(root) {
        std::array<quint32, 8> random{};
        QRandomGenerator::system()->fillRange(random.data(), random.size());
        secret_ = QByteArray(reinterpret_cast<const char*>(random.data()), sizeof(random)).toHex();
    }

public:
    enum class CertificateError { None, Untrusted, WrongHost, NoWarning, Controller,
                                  OtherCertificate, Transport, OtherWarning, WrongName };

    static std::unique_ptr<TrojanTestControl>
    create(const std::filesystem::path& root, quint16 entry, quint16 upstream,
           const QByteArray& credential, const QByteArray& testRoot, bool vless,
           const std::string& certificateName, bool tcpFastOpen) {
        using namespace application;
        if (entry < 1024 || upstream < 1024 || entry == upstream ||
            credential.size() != (vless ? 36 : 32))
            return {};
        LocalNode node{2, "127.0.0.1", upstream, "fixture"};
        node.certificateName = certificateName;
        ManagedProxyMember member{2, node.host, upstream};
        member.certificateName = certificateName;
        if (vless) {
            node.vless = LocalVlessOptions{};
            node.vless->tcpFastOpen = tcpFastOpen;
            member.vless = ManagedVlessOptions{};
            member.vless->tcpFastOpen = tcpFastOpen;
        } else {
            node.passwordProtocol = LocalPasswordProtocol::TrojanTls;
            node.passwordTcpFastOpen = tcpFastOpen;
            member.passwordProtocol = ManagedPasswordProtocol::TrojanTls;
            member.passwordTcpFastOpen = tcpFastOpen;
        }
        const auto sealed = protectNodeAuthentication(node, {}, credential.toStdString());
        if (!sealed)
            return {};
        member.authentication = *sealed;
        const ManagedRoutePlan plan{2, 2, 1, 2, {member}};
        auto service = std::unique_ptr<TrojanTestControl>(new TrojanTestControl(root, entry));
        service->tcpFastOpen_ = tcpFastOpen;
        auto& candidate = service->plan_;
        candidate = control::compilePlan(service->secret_, plan,
                                         nuclearboat::bootstrap::readMemberCredentials, entry);
        if (candidate.isEmpty())
            return {};
        if (!testRoot.isEmpty()) {
            if (testRoot.size() > 4096 || !testRoot.startsWith("-----BEGIN CERTIFICATE-----\n") ||
                !testRoot.endsWith("-----END CERTIFICATE-----\n") ||
                testRoot.count("-----BEGIN") != 1)
                return {};
            auto config = QJsonDocument::fromJson(candidate).object();
            if (config.isEmpty() || config.contains("tls"))
                return {};
            // 字段拼写以锁定源码 config/config.go 的 RawTLS 为准。只传公开根证书。
            config.insert("tls", QJsonObject{{"custom-certifactes",
                                              QJsonArray{QString::fromLatin1(testRoot)}}});
            candidate = QJsonDocument(config).toJson(QJsonDocument::Compact);
        }
        service->checks_.bindCandidate(std::string_view(candidate));
        return service;
    }

    ~TrojanTestControl() override {
        plan_.fill(0);
        secret_.fill(0);
    }
    application::CoreInspectionPort& preflight() noexcept override { return checks_; }
    application::ControlResult launch(std::uint64_t generation) override {
        using namespace application;
        if (!generation || attempted_ || !checks_.prepared())
            return ControlResult::Rejected;
        attempted_ = true;
        InspectionMetrics metrics{};
        quint16 controller{};
        const inspection::Process::EmbeddedRootsOnly testRoots;
        const auto result = process_.run(root_, InspectionPurpose::IsolatedStartup, metrics,
                                         std::string_view(plan_), &controller, entry_, &testRoots);
        plan_.fill(0);
        if (!process_.active())
            return ControlResult::Rejected;
        identity_ = ControlIdentity{generation, controller,
                                    result == InspectionResult::PortInUse ? quint16{} : entry_};
        if (result == InspectionResult::PortInUse)
            return ControlResult::PortInUse;
        if (result != InspectionResult::Passed || !controller || metrics.inJob != 1 ||
            !metrics.standardInputClosed || !metrics.environmentRestricted)
            return ControlResult::Unverified;
        const auto owned = [this] { return identity_ && ownsController(*identity_); };
        const control::Channel channel{controller, secret_, owned, entry_};
        if (!control::authenticate(channel))
            return ControlResult::Unverified;
        // 只订阅本代已鉴权的内核。其警告流直到首个事件产生才发送响应头。
        warnings_.setProxy(QNetworkProxy::NoProxy);
        warnings_.setReadBufferSize(32768);
        warnings_.connectToHost(QHostAddress::LocalHost, controller);
        if (!warnings_.waitForConnected(1500) || !owned())
            return ControlResult::Unverified;
        const auto request = "GET /logs?level=warning HTTP/1.1\r\nHost: 127.0.0.1:" +
                             QByteArray::number(controller) + "\r\nAuthorization: Bearer " +
                             secret_ + "\r\nConnection: close\r\n\r\n";
        if (warnings_.write(request) != request.size() ||
            (warnings_.bytesToWrite() && !warnings_.waitForBytesWritten(1500)))
            return ControlResult::Unverified;
        // 在同一内核对照相反预期和正确预期，防止控制核查遗漏 tfo。
        if (control::verifyRouting(channel, {2, {2}, !tcpFastOpen_}) ||
            !control::verifyRouting(channel, {2, {2}, tcpFastOpen_}))
            return ControlResult::Unverified;
        return ControlResult::Ready;
    }

    // HTTP 转发失败和服务端断开本身都不足以证明证书校验生效。
    CertificateError certificateError() {
        QElapsedTimer deadline;
        deadline.start();
        QByteArray buffer;
        while (deadline.elapsed() < 2000 && buffer.size() < 32768) {
            if (!warnings_.bytesAvailable() && !warnings_.waitForReadyRead(250))
                continue;
            buffer += warnings_.read(32768 - buffer.size());
            if (!buffer.startsWith("HTTP/1.1 200 ") || !identity_ || !ownsController(*identity_))
                continue;
            if (buffer.contains("x509: certificate signed by unknown authority"))
                return CertificateError::Untrusted;
            if (buffer.contains("x509: certificate is valid for 127.0.0.2, not 127.0.0.1"))
                return CertificateError::WrongHost;
            if (buffer.contains("x509: certificate is valid for peer.invalid, not wrong.invalid"))
                return CertificateError::WrongName;
        }
        if (buffer.isEmpty())
            return CertificateError::NoWarning;
        if (!buffer.startsWith("HTTP/1.1 200 ") || !identity_ || !ownsController(*identity_))
            return CertificateError::Controller;
        if (buffer.contains("x509:") || buffer.contains("certificate"))
            return CertificateError::OtherCertificate;
        if (buffer.contains("timeout") || buffer.contains("EOF") || buffer.contains("reset"))
            return CertificateError::Transport;
        return CertificateError::OtherWarning;
    }

    std::optional<application::ControlIdentity> activeService() const noexcept override {
        return identity_;
    }
    bool ownsController(application::ControlIdentity target) const noexcept override {
        return identity_ == target && target.generation &&
               process_.ownsController(target.controlPort, target.httpPort);
    }
    bool listenersAccountedFor(application::ControlIdentity target) const noexcept override {
        return identity_ == target && (ownsController(target) || process_.noListeners());
    }
    bool stopService(application::ControlStopPermit permit) noexcept override {
        warnings_.abort();
        if (!identity_ || !permit.consume(*identity_) || !listenersAccountedFor(*identity_) ||
            !process_.reclaim(identity_->controlPort, identity_->httpPort))
            return false;
        identity_.reset();
        return true;
    }
};
} // namespace nuclearboat::sdk::adapters
