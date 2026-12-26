// M20 · 每次请求均核对端口归属。Qt 网络循环专用于控制端，禁止从 UI 线程进入。
// 验证 U20、managed_control。拒绝重定向、超时、超限与不完整响应，不记录原文。
#include "controller-channel.hpp"
#include "pinned-core.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <limits>
#include <memory>
#include <variant>

namespace nuclearboat::sdk::adapters::control {
std::optional<std::uint16_t> advertisedPort(std::string_view text) noexcept {
    constexpr std::string_view hint = "RESTful API listening at: 127.0.0.1:";
    const auto index = text.find(hint);
    if (index == text.npos)
        return {};
    text.remove_prefix(index + hint.size());
    std::uint16_t port{};
    const auto end = text.data() + text.size();
    auto parsed = std::from_chars(text.data(), end, port);
    if (parsed.ec != std::errc{} || !port || parsed.ptr == end)
        return {};
    switch (*parsed.ptr) {
    case '\r':
    case '\n':
    case '"':
    case ' ':
        return port;
    default:
        return {};
    }
}

using namespace application;
namespace {
QString memberName(ControlMember value) {
    switch (value) {
    case ControlMember::Reject:
        return "REJECT";
    case ControlMember::Drop:
        return "REJECT-DROP";
    case ControlMember::Pass:
        return "PASS";
    }
    return {};
}
QString modeName(ControlMode mode) {
    switch (mode) {
    case ControlMode::Rule:
        return "rule";
    case ControlMode::Global:
        return "global";
    case ControlMode::Direct:
        return "direct";
    }
    return {};
}
std::optional<ControlMember> parseMember(const QJsonValue& text) {
    for (auto item : {ControlMember::Reject, ControlMember::Drop, ControlMember::Pass})
        if (text == memberName(item))
            return item;
    return {};
}
class Requests final {
    using Clock = std::chrono::steady_clock;
    struct Reply {
        int status;
        bool complete;
        QByteArray body;
    };
    enum class Failure { Unavailable, Failed, Cancelled, Timeout };

public:
    explicit Requests(const Channel& channel) : channel_(channel) {
        manager_.setProxy(QNetworkProxy::NoProxy);
        manager_.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    }
    std::optional<QJsonObject> sample(std::stop_token stop) {
        auto result = send("/traffic", true, {}, {}, {}, stop);
        const auto* reply = std::get_if<Reply>(&result);
        if (!reply || reply->status != 200 || !reply->complete)
            return {};
        return QJsonDocument::fromJson(reply->body).object();
    }
    std::optional<QJsonObject> get(const QString& resource, bool authorized = true) {
        return exchange(resource, authorized, {}, {});
    }
    WriteResponse write(const QByteArray& method, const QString& resource,
                        const QJsonObject& data) {
        const auto payload = QJsonDocument(data).toJson(QJsonDocument::Compact);
        const auto result = exchange(resource, true, method, payload);
        if (!result)
            return WriteResponse::Unknown;
        return result->value("accepted").toBool() ? WriteResponse::Accepted
                                                  : WriteResponse::Rejected;
    }
    LatencyResult delay(const QString& resource, const ProbeTask& task, std::stop_token stop) {
        const auto fail = [&](LatencyStatus status) {
            return LatencyResult{task.identity, status, {}};
        };
        const auto response = send(resource, true, {}, {}, task.deadline, stop);
        if (const auto* failure = std::get_if<Failure>(&response)) {
            switch (*failure) {
            case Failure::Unavailable:
                return fail(LatencyStatus::Unavailable);
            case Failure::Cancelled:
                return fail(LatencyStatus::Cancelled);
            case Failure::Timeout:
                return fail(LatencyStatus::Timeout);
            case Failure::Failed:
                return fail(LatencyStatus::Failed);
            }
        }
        const auto& reply = std::get<Reply>(response);
        // Qt 也把 HTTP 503 和 504 归入网络错误，必须先按控制端真实状态码分类。
        if (reply.status == 504)
            return fail(LatencyStatus::Timeout);
        if (reply.status == 401 || reply.status == 403 || reply.status == 404)
            return fail(LatencyStatus::Unavailable);
        if (reply.status != 200 || !reply.complete)
            return fail(LatencyStatus::Failed);
        const auto delay = QJsonDocument::fromJson(reply.body).object().value("delay").toInt(-1);
        // 锁定内核的 URLTest 返回 uint16。无效值不能由本机等待时间代替。
        if (delay <= 0 || delay > std::numeric_limits<std::uint16_t>::max())
            return fail(LatencyStatus::Failed);
        return {task.identity, LatencyStatus::Success, static_cast<std::uint32_t>(delay)};
    }

private:
    // 所有控制请求共享归属校验、禁代理与响应上限。只有 delay 传入采样截止时间。
    std::variant<Reply, Failure> send(QString resource, bool authorized, const QByteArray& method,
                                      const QByteArray& payload,
                                      std::optional<Clock::time_point> deadline = {},
                                      std::stop_token stop = {}) {
        using namespace std::chrono;
        if (!channel_.verified())
            return Failure::Unavailable;
        const auto now = Clock::now();
        const auto until =
            deadline ? std::min(*deadline, now + seconds(5)) : now + milliseconds(2500);
        if (stop.stop_requested())
            return Failure::Cancelled;
        if (now >= until)
            return Failure::Timeout;
        // hub/route/proxies.go 按有符号 16 位解析 timeout，单次上限 5000 毫秒。
        if (deadline)
            resource += "&timeout=" + QString::number(ceil<milliseconds>(until - now).count());
        QNetworkRequest request(
            QUrl("http://127.0.0.1:" + QString::number(channel_.port) + resource));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,
                             QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        if (authorized)
            request.setRawHeader("Authorization", "Bearer " + channel_.secret);
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        if (!method.isEmpty())
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        std::unique_ptr<QNetworkReply> reply(
            method.isEmpty() ? manager_.get(request)
                             : manager_.sendCustomRequest(request, method, payload));
        if (!reply)
            return Failure::Failed;
        const bool streaming = resource == "/traffic";
        const qint64 limit = (deadline || streaming) ? 4096 : 128 * 1024;
        reply->setReadBufferSize(limit + 1);
        QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, [&] {
            if (streaming && reply->canReadLine())
                loop.quit();
            if (reply->bytesAvailable() > limit)
                reply->abort();
        });
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        // 取消线程只投递唤醒，不读取或释放 Qt 对象。工作者先退出等待再中止本次请求。
        std::stop_callback cancel(stop, [&] {
            QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
        });
        // Windows 的 Qt 计时器与 steady_clock 可能有亚毫秒偏差。唤醒不等于到期，
        // 否则过早 abort 会将仍在等待的请求误判为网络失败，并读取已关闭的响应。
        while (!stop.stop_requested() && !reply->isFinished() &&
               !(streaming && reply->canReadLine())) {
            const auto remaining = ceil<milliseconds>(until - Clock::now());
            if (remaining.count() <= 0 || QCoreApplication::closingDown())
                break;
            timer.start(remaining);
            if (loop.exec(QEventLoop::ExcludeUserInputEvents) != 0)
                break;
        }
        // /traffic 是持续 JSON 行流。只取首条累计快照，避免读取带访问明细的 /connections。
        if (streaming && reply->canReadLine() && reply->bytesAvailable() <= limit &&
            !stop.stop_requested() && Clock::now() < until && channel_.verified()) {
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            auto body = reply->readLine(limit);
            reply->abort();
            return Reply{status, true, std::move(body)};
        }
        if (!reply->isFinished())
            reply->abort();
        if (stop.stop_requested())
            return Failure::Cancelled;
        if (Clock::now() >= until)
            return Failure::Timeout;
        if (!channel_.verified())
            return Failure::Unavailable;
        if (stop.stop_requested())
            return Failure::Cancelled;
        if (Clock::now() >= until)
            return Failure::Timeout;
        if (!reply->isFinished() || !reply->isOpen() || reply->bytesAvailable() > limit)
            return Failure::Failed;
        return Reply{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
                     reply->error() == QNetworkReply::NoError, reply->readAll()};
    }
    std::optional<QJsonObject> exchange(const QString& resource, bool authorized,
                                        const QByteArray& method, const QByteArray& payload) {
        const auto response = send(resource, authorized, method, payload);
        const auto* reply = std::get_if<Reply>(&response);
        if (!reply)
            return {};
        const auto status = reply->status;
        if (!authorized)
            return status == 401 ? std::optional<QJsonObject>{QJsonObject{}} : std::nullopt;
        if (!method.isEmpty()) {
            if (status == 400)
                return QJsonObject{{"accepted", false}};
            if (status == 204 && reply->complete)
                return QJsonObject{{"accepted", true}};
            return {};
        }
        if (!reply->complete || status != 200)
            return {};
        const auto body = QJsonDocument::fromJson(reply->body);
        if (!body.isObject())
            return {};
        return body.object();
    }

private:
    const Channel& channel_;
    QNetworkAccessManager manager_;
};
bool validContext(const Channel& channel) {
    auto* application = QCoreApplication::instance();
    return application && QThread::currentThread() != application->thread() &&
           !QThread::currentThread()->loopLevel() && channel.port && channel.verified &&
           channel.secret.size() == 64 && channel.verified();
}
bool expectedListeners(const QJsonObject& object, std::uint16_t httpPort = 0) {
    if (object.value("port").toInt(-1) != httpPort)
        return false;
    for (const auto* key : {"mixed-port", "socks-port", "redir-port", "tproxy-port"})
        if (object.value(key).toInt(-1) != 0)
            return false;
    return !object.value("allow-lan").toBool(true) &&
           !object.value("tun").toObject().value("enable").toBool(true);
}
} // namespace
bool authenticate(const Channel& channel) {
    if (!validContext(channel))
        return false;
    Requests requests(channel);
    if (!requests.get("/version", false))
        return false;
    const auto version = requests.get("/version");
    if (!version || version->value("version").toString() != QLatin1String(pinned::version))
        return false;
    const auto config = requests.get("/configs");
    return config && expectedListeners(*config, channel.httpPort);
}

namespace {
// 端口只接受 M19 的受限文法，重新构造每条内核规则。禁止透传用户配置节和自由策略名称。
QJsonArray encodeRules(std::string_view source) {
    QJsonArray result;
    if (source.empty() || source.size() > 32 * 1024)
        return {};
    while (!source.empty()) {
        if (result.size() >= 512)
            return {};
        const auto end = source.find('\n');
        auto line = source.substr(0, end);
        source = end == source.npos ? std::string_view{} : source.substr(end + 1);
        if (end != line.npos && line.ends_with('\r'))
            line.remove_suffix(1);
        const auto comma = line.rfind(',');
        if (comma == line.npos)
            return {};
        const auto action = line.substr(comma + 1);
        if (action != "PROXY" && action != "DIRECT" && action != "REJECT")
            return {};
        const auto condition = line.substr(0, comma);
        if (condition == "MATCH") {
            if (!source.empty())
                return {};
        } else {
            if (source.empty() ||
                (!condition.starts_with("DOMAIN,") && !condition.starts_with("DOMAIN-SUFFIX,")))
                return {};
            auto host = condition.substr(condition.find(',') + 1);
            if (host.empty() || host.size() > 253 || host.back() == '.' ||
                host.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") ==
                    host.npos)
                return {};
            bool numericAddress = true;
            while (!host.empty()) {
                const auto dot = host.find('.');
                const auto label = host.substr(0, dot);
                if (label.empty() || label.size() > 63 || label.front() == '-' ||
                    label.back() == '-' ||
                    label.find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") !=
                        label.npos)
                    return {};
                const bool hex =
                    label.size() > 2 && (label.starts_with("0x") || label.starts_with("0X")) &&
                    label.substr(2).find_first_not_of("0123456789abcdefABCDEF") == label.npos;
                numericAddress &= hex || label.find_first_not_of("0123456789") == label.npos;
                host = dot == host.npos ? std::string_view{} : host.substr(dot + 1);
            }
            if (numericAddress)
                return {};
        }
        const auto target = action == "PROXY" ? QStringLiteral("NB-SELECT")
                                              : QString::fromLatin1(action.data(), action.size());
        result.append(QString::fromLatin1(condition.data(), condition.size()) + ',' + target);
    }
    return result;
}

bool sameRules(const QJsonArray& actual, std::string_view source) {
    const auto expected = encodeRules(source);
    if (expected.isEmpty() || actual.size() != expected.size())
        return false;
    for (qsizetype i = 0; i < expected.size(); ++i) {
        const auto parts = expected.at(i).toString().split(',');
        const auto entry = actual.at(i).toObject();
        const auto type = parts.front() == "MATCH"    ? "Match"
                          : parts.front() == "DOMAIN" ? "Domain"
                                                      : "DomainSuffix";
        const auto domain = parts.size() == 3 ? parts.at(1) : QString{};
        if (entry.value("type") != type || entry.value("proxy") != parts.back() ||
            entry.value("payload").toString().compare(domain, Qt::CaseInsensitive) != 0 ||
            entry.value("disabled").toBool())
            return false;
    }
    return true;
}

QJsonObject basePlan(const QByteArray& secret, const QJsonArray& members, const QString& selected,
                     int halfCloseSeconds) {
    QJsonObject group{{"name", "NB-SELECT"},
                      {"type", "select"},
                      {"proxies", members},
                      {"empty-fallback", "REJECT"},
                      {"default-selected", selected}};
    QJsonObject global{{"name", "GLOBAL"},
                       {"type", "select"},
                       {"proxies", QJsonArray{"NB-SELECT"}},
                       {"empty-fallback", "REJECT"}};
    QJsonObject plan{
        {"external-controller", "127.0.0.1:0"},
        {"secret", QString::fromLatin1(secret)},
        {"allow-lan", false},
        {"port", 0},
        {"socks-port", 0},
        {"mixed-port", 0},
        {"redir-port", 0},
        {"tproxy-port", 0},
        {"geo-auto-update", false},
        {"mode", "rule"},
        {"log-level", "info"},
        {"tun", QJsonObject{{"enable", false}}},
        {"dns", QJsonObject{{"enable", false}}},
        {"profile", QJsonObject{{"store-selected", false}}},
        {"tcp-half-close-timeout", QJsonObject{{"client", halfCloseSeconds}, {"server", 0}}},
        {"proxy-groups", QJsonArray{group, global}},
        {"rules", QJsonArray{"MATCH,NB-SELECT"}}};
    return plan;
}
QString proxyName(std::uint64_t id) {
    return "nb-" + QString::number(id);
}

// 指定身份仅用于 TLS。空值沿用连接主机，显式值不允许地址、端口或通配符。
bool validCertificateName(const ManagedProxyMember& member) {
    std::string_view name = member.certificateName;
    if (name.empty())
        return true;
    if (member.passwordProtocol != ManagedPasswordProtocol::TrojanTls &&
        !(member.vless && member.vless->tls))
        return false;
    if (name.size() > 253 || name.find('.') == name.npos)
        return false;
    while (true) {
        const auto dot = name.find('.');
        const auto label = name.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
            label.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != label.npos)
            return false;
        if (dot == name.npos)
            return label.find_first_not_of("0123456789-") != label.npos;
        name.remove_prefix(dot + 1);
    }
}
} // namespace

LatencyResult measureHttpDelay(const Channel& channel, const ProbeTask& task,
                               std::uint16_t targetPort, std::stop_token stop,
                               std::uint64_t activeGeneration, std::uint64_t fallbackTarget) {
    const auto& [id, target, deadline] = task;
    const auto failure = [&](LatencyStatus status) { return LatencyResult{id, status, {}}; };
    if (stop.stop_requested())
        return failure(LatencyStatus::Cancelled);
    if (std::chrono::steady_clock::now() >= deadline)
        return failure(LatencyStatus::Timeout);
    if (id.method != ProbeMethod::Http || id.generation != activeGeneration ||
        id.probeTargetId != fallbackTarget || (fallbackTarget && !activeGeneration) ||
        id.purpose != (fallbackTarget     ? ProbePurpose::Fallback
                       : activeGeneration ? ProbePurpose::ActiveExit
                                          : ProbePurpose::Manual) ||
        !id.catalogRevision || !id.batchId || !id.sampleId || !target.nodeId ||
        id.nodeId != std::to_string(target.nodeId) || !target.host.empty() || target.port ||
        targetPort < 1024 || targetPort == channel.port || targetPort == channel.httpPort ||
        !validContext(channel))
        return failure(LatencyStatus::Unavailable);
    const auto url =
        QUrl::toPercentEncoding("http://127.0.0.1:" + QString::number(targetPort) + "/probe");
    const auto resource =
        "/proxies/" + proxyName(target.nodeId) + "/delay?url=" + QString::fromLatin1(url);
    return Requests(channel).delay(resource, task, stop);
}

QByteArray candidatePlan(const QByteArray& secret, ControlReload profile) {
    const auto plan = basePlan(secret, {"REJECT", "REJECT-DROP", "PASS"},
                               memberName(profile.selected), profile.clientHalfCloseSeconds);
    return QJsonDocument(plan).toJson(QJsonDocument::Compact);
}

// M15 已验证目录。此处再次校验适配器边界，缺少凭据不能降级为无认证。
QByteArray compilePlan(const QByteArray& secret, const ManagedRoutePlan& plan,
                       const ReadMemberCredentials& read, std::uint16_t httpPort) {
    constexpr auto maxId = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (secret.size() != 64 || !plan.catalogRevision || !plan.runtimeRevision ||
        plan.catalogRevision > maxId || plan.runtimeRevision > maxId || plan.builtinRevision != 1 ||
        !plan.selectedId || plan.members.empty() || plan.members.size() > 500)
        return {};
    if (!plan.activeProfileId || plan.activeProfileId > plan.catalogRevision ||
        (plan.activeProfileId == 1 && plan.routingRules != "MATCH,PROXY\n"))
        return {};
    const auto encodedRules = encodeRules(plan.routingRules);
    if (encodedRules.isEmpty())
        return {};
    QJsonArray members{"REJECT"}, proxies;
    std::uint64_t previous = 0;
    // 刷新可移除前置成员。最多每个目录修订发出 500 个 ID，与存储端口的上界一致。
    const auto upper =
        plan.catalogRevision - 1 > (maxId - 1) / 500 ? maxId : 1 + (plan.catalogRevision - 1) * 500;
    for (const auto& member : plan.members) {
        // 只有回环 HTTP 入口。即使是不在当前选择中的旧 XUDP 成员，也先拒绝整份计划，
        // 不读取任一成员的凭据，避免把用户未确认的降级送进内核。
        if ((member.vless && member.vless->xudp) || member.id <= previous || member.id > maxId ||
            member.id > upper || member.port < 1 || member.port > 65535 || member.host.empty() ||
            member.host.size() > 253 ||
            member.host.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-") !=
                std::string::npos ||
            member.authentication.size() > 4096 || !validCertificateName(member) ||
            (member.vless && (member.passwordProtocol != ManagedPasswordProtocol::Http ||
                              member.passwordTcpFastOpen)))
            return {};
        switch (member.passwordProtocol) {
        case ManagedPasswordProtocol::Http:
        case ManagedPasswordProtocol::Socks5:
            break;
        case ManagedPasswordProtocol::ShadowsocksAes128Gcm:
        case ManagedPasswordProtocol::TrojanTls:
            if (member.authentication.empty() || !read)
                return {};
            break;
        default:
            return {};
        }
        previous = member.id;
        members.append(proxyName(member.id));
    }
    const auto selected = proxyName(plan.selectorId());
    if (!members.contains(selected) || !members.contains(proxyName(plan.selectedId)) ||
        (plan.fallbackNodeId && plan.routeMode == ControlMode::Direct))
        return {};
    for (const auto& member : plan.members) {
        const bool shadowsocks =
            member.passwordProtocol == ManagedPasswordProtocol::ShadowsocksAes128Gcm;
        const bool trojan = member.passwordProtocol == ManagedPasswordProtocol::TrojanTls;
        const bool passwordOnly = shadowsocks || trojan;
        QJsonObject proxy{{"name", proxyName(member.id)},
                          {"server", QString::fromStdString(member.host)},
                          {"port", member.port}};
        // 只允许固定方法。口令不会参与协议、插件或传输选项的选择。
        if (shadowsocks) {
            proxy.insert("type", "ss");
            proxy.insert("cipher", "aes-128-gcm");
        } else if (trojan) {
            // 锁定内核的 Trojan TCP 自带 TLS。sni 传给 TLS，拨号仍使用 server。
            proxy.insert("type", "trojan");
            proxy.insert("network", "tcp");
            proxy.insert("sni", QString::fromStdString(member.certificateName.empty()
                                                           ? member.host
                                                           : member.certificateName));
        } else if (member.passwordProtocol == ManagedPasswordProtocol::Socks5) {
            proxy.insert("type", "socks5");
        } else if (!member.vless) {
            proxy.insert("type", "http");
        }
        if (member.vless || member.passwordProtocol != ManagedPasswordProtocol::Http)
            proxy.insert("udp", false);
        // 旧的密码协议候选默认省略 tfo。VLESS 保持原来的独立布尔字段。
        if (member.passwordTcpFastOpen)
            proxy.insert("tfo", true);
        if (member.vless) {
            const auto& options = *member.vless;
            if (member.authentication.empty() || !read ||
                (options.vision && (!options.tls || options.multiplex)))
                return {};
            proxy.insert("type", "vless");
            proxy.insert("network", "tcp");
            proxy.insert("tls", options.tls);
            // VLESS TCP 的同一字段名为 servername，省略时内核从拨号地址取主机。
            if (!member.certificateName.empty())
                proxy.insert("servername", QString::fromStdString(member.certificateName));
            proxy.insert("tfo", options.tcpFastOpen);
            if (options.vision)
                proxy.insert("flow", "xtls-rprx-vision");
            // SingMux 默认会自行报告 UDP 能力。only-tcp 才会沿用底层关闭状态。
            if (options.multiplex)
                proxy.insert(
                    "smux",
                    QJsonObject{{"enabled", true}, {"protocol", "smux"}, {"only-tcp", true}});
            unsigned calls = 0;
            if (!read(member,
                      [&](std::string_view user, std::string_view secretValue) {
                          if (++calls != 1 || !user.empty() || secretValue.size() != 36)
                              return;
                          auto uuid = QString::fromLatin1(secretValue.data(), 36);
                          if (!QUuid::fromString(uuid).isNull())
                              proxy.insert("uuid", uuid);
                      }) ||
                calls != 1 || !proxy.contains("uuid"))
                return {};
        } else if (!member.authentication.empty()) {
            unsigned calls = 0;
            if (!read ||
                !read(member,
                      [&](std::string_view user, std::string_view password) {
                          if (++calls != 1 || user.empty() != passwordOnly || password.empty() ||
                              user.size() > 128 || password.size() > 128 ||
                              user.find_first_of(":\r\n\0", 0, 4) != user.npos ||
                              password.find_first_of("\r\n\0", 0, 3) != password.npos)
                              return;
                          const auto passwordText =
                              QString::fromUtf8(password.data(), password.size());
                          if (passwordText.toUtf8() !=
                              QByteArrayView(password.data(), password.size()))
                              return;
                          if (!passwordOnly) {
                              const auto username = QString::fromUtf8(user.data(), user.size());
                              if (username.toUtf8() != QByteArrayView(user.data(), user.size()))
                                  return;
                              proxy.insert("username", username);
                          }
                          proxy.insert("password", passwordText);
                      }) ||
                calls != 1 || !proxy.contains("password"))
                return {};
        }
        proxies.append(proxy);
    }
    auto candidate = basePlan(secret, members, selected, 0);
    if (plan.routeMode != ControlMode::Rule && plan.routeMode != ControlMode::Global &&
        plan.routeMode != ControlMode::Direct)
        return {};
    candidate.insert("mode", modeName(plan.routeMode));
    candidate.insert("rules", encodedRules);
    // 仅对受管计划的两个 select 组禁止 UDP。控制夹具的重载候选保持原样。
    auto groups = candidate.value("proxy-groups").toArray();
    for (qsizetype i = 0; i < groups.size(); ++i) {
        auto group = groups.at(i).toObject();
        if (group.value("type") != "select")
            return {};
        group.insert("disable-udp", true);
        groups.replace(i, group);
    }
    candidate.insert("proxy-groups", groups);
    candidate.insert("proxies", proxies);
    candidate.insert("port", httpPort);
    return QJsonDocument(candidate).toJson(QJsonDocument::Compact);
}

std::optional<Totals> traffic(const Channel& channel, std::stop_token stop) {
    const auto sample = Requests(channel).sample(stop);
    if (!sample)
        return {};
    const auto up = sample->value("upTotal").toInteger(-1),
               down = sample->value("downTotal").toInteger(-1);
    if (up < 0 || down < 0)
        return {};
    return Totals{up, down};
}
bool install(const Channel& channel, QByteArray payload) {
    if (payload.isEmpty())
        return false;
    auto config = QJsonDocument::fromJson(payload).object();
    payload.fill(0);
    if (config.isEmpty())
        return false;
    config.insert("external-controller", "127.0.0.1:" + QString::number(channel.port));
    const auto encoded = QJsonDocument(config).toJson(QJsonDocument::Compact);
    return Requests(channel).write("PUT", "/configs?force=false",
                                   {{"payload", QString::fromUtf8(encoded)}}) ==
           WriteResponse::Accepted;
}
bool select(const Channel& channel, std::uint64_t node) {
    return Requests(channel).write("PUT", "/proxies/NB-SELECT", {{"name", proxyName(node)}}) ==
           WriteResponse::Accepted;
}
LatencyResult desktopDelay(const Channel& channel, const ProbeTask& task, std::stop_token stop) {
    // 仅用户手动测试。目标固定，订阅内容不能指定探测 URL。
    return Requests(channel).delay("/proxies/" + proxyName(task.target.nodeId) +
                                       "/delay?url=https%3A%2F%2Fwww.gstatic.com%2Fgenerate_204",
                                   task, stop);
}
bool verifyRouting(const Channel& channel, const ExpectedRouting& expected) {
    if (!validContext(channel) || !expected.selected)
        return false;
    Requests requests(channel);
    const auto config = requests.get("/configs");
    if (!config || !expectedListeners(*config, channel.httpPort) ||
        config->value("mode") != modeName(expected.mode))
        return false;
    const auto rules = requests.get("/rules");
    if (!rules)
        return false;
    auto entries = rules->value("rules").toArray();
    if (!sameRules(entries, expected.routingRules))
        return false;
    const auto global = requests.get("/proxies/GLOBAL");
    if (!global || global->value("now") != "NB-SELECT" ||
        global->value("all").toArray() != QJsonArray{"NB-SELECT"})
        return false;
    auto group = requests.get("/proxies/NB-SELECT");
    QJsonArray members{"REJECT"};
    for (auto id : expected.members)
        members.append(proxyName(id));
    const auto selected = proxyName(expected.selected);
    if (!group || !members.contains(selected) || group->value("all").toArray() != members ||
        group->value("now") != selected)
        return false;
    // 锁定内核的 Proxy.MarshalJSON 始终返回布尔 tfo。缺字段也不能当作已关闭。
    // 只回读本代实际选中的成员，不为其余目录项发请求。该值仅代表配置。
    const auto member = requests.get("/proxies/" + selected);
    if (!member || member->value("name") != selected)
        return false;
    const auto tfo = member->value("tfo");
    return tfo.isBool() && tfo.toBool() == expected.selectedTcpFastOpen;
}

std::optional<ControlSelection> selection(const Channel& channel) {
    if (!validContext(channel))
        return {};
    Requests requests(channel);
    auto config = requests.get("/configs");
    if (!config || !expectedListeners(*config))
        return {};
    auto ruleSet = requests.get("/rules");
    if (!ruleSet)
        return {};
    auto rules = ruleSet->value("rules").toArray();
    if (rules.isEmpty() || rules.last().toObject().value("proxy") != "NB-SELECT")
        return {};
    auto global = requests.get("/proxies/GLOBAL");
    if (!global || global->value("now") != "NB-SELECT" ||
        global->value("all").toArray() != QJsonArray{"NB-SELECT"})
        return {};
    auto group = requests.get("/proxies/NB-SELECT");
    if (!group)
        return {};
    const auto members = group->value("all").toArray();
    auto current = parseMember(group->value("now"));
    if (members != QJsonArray{"REJECT", "REJECT-DROP", "PASS"})
        return {};
    auto first = parseMember(members.first());
    const auto timeouts = config->value("tcp-half-close-timeout").toObject();
    int clientSeconds = timeouts.value("client").toInt(-1);
    if (!current || !first || !members.contains(group->value("now")) || clientSeconds < 0 ||
        timeouts.value("server").toInt(-1) != 0)
        return {};
    for (const auto mode : {ControlMode::Rule, ControlMode::Global, ControlMode::Direct}) {
        if (config->value("mode") == modeName(mode))
            return ControlSelection{mode, *current, *first, true, clientSeconds};
    }
    return {};
}

WriteResponse change(const Channel& channel, const ControlChange& update) {
    if (!validContext(channel))
        return WriteResponse::Unknown;
    Requests requests(channel);
    if (auto* mode = std::get_if<ControlMode>(&update))
        return requests.write("PATCH", "/configs", {{"mode", modeName(*mode)}});
    if (auto* member = std::get_if<ControlMember>(&update))
        return requests.write("PUT", "/proxies/NB-SELECT", {{"name", memberName(*member)}});
    const auto payload = candidatePlan(channel.secret, std::get<ControlReload>(update));
    return requests.write("PUT", "/configs?force=false", {{"payload", QString::fromUtf8(payload)}});
}
} // namespace nuclearboat::sdk::adapters::control
