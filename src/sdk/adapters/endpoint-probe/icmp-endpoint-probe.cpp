// M33 · ICMP 回显只测已授权单个端点，共用域名解析和回显的截止时间。
// 验证　U33、I8、B07-7。仅报告端点结果，不改变路由或测量方法。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include <iphlpapi.h>

#include <icmpapi.h>

#include "endpoint-probe.hpp"
#include "icmp-exchange.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QTimer>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string_view>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace icmp {
namespace {
using namespace std::chrono;

// 不把无效的 IP 字面量、路径、带作用域的地址或数字缩写转交系统名称解析。
bool validName(std::string_view name) {
    bool hasName = false;
    for (;;) {
        const auto dot = name.find('.');
        const auto label = name.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
            label.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != label.npos)
            return false;
        const bool hex = label.size() > 2 && (label.starts_with("0x") || label.starts_with("0X")) &&
                         label.substr(2).find_first_not_of("0123456789abcdefABCDEF") == label.npos;
        hasName |= !hex && label.find_first_not_of("0123456789") != label.npos;
        if (dot == name.npos)
            return hasName;
        name.remove_prefix(dot + 1);
    }
}

bool singleDestination(const QHostAddress& address) {
    if (address.isNull() || address.isMulticast() || address.isBroadcast())
        return false;
    if (address.protocol() == QHostAddress::IPv4Protocol) {
        const auto value = address.toIPv4Address();
        return value >= 0x01000000u && value < 0xe0000000u;
    }
    if (address.protocol() != QHostAddress::IPv6Protocol || !address.scopeId().isEmpty() ||
        address.isLinkLocal())
        return false;
    // 不让映射或兼容 IPv4 地址绕开单播检查。::1 是独立的 IPv6 回环。
    const auto bytes = address.toIPv6Address();
    return address == QHostAddress::LocalHostIPv6 ||
           std::any_of(bytes.c, bytes.c + 10, [](auto byte) { return byte != 0; });
}

int remainingMs(Deadline deadline) {
    const auto now = Clock::now();
    if (now >= deadline)
        return 0;
    return static_cast<int>(std::min<milliseconds::rep>(ceil<milliseconds>(deadline - now).count(),
                                                        std::numeric_limits<int>::max()));
}

QHostAddress resolveFirst(const QString& host, Deadline deadline, std::stop_token stop) {
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    std::stop_callback cancel(
        stop, [&] { QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection); });
    QHostAddress first;
    const int budget = remainingMs(deadline);
    if (!budget || stop.stop_requested())
        return {};
    timer.start(budget);
    bool answered = false;
    const auto lookup = QHostInfo::lookupHost(host, &loop, [&](const QHostInfo& answer) {
        answered = true;
        if (answer.error() == QHostInfo::NoError && !answer.addresses().isEmpty())
            first = answer.addresses().front();
        loop.quit();
    });
    if (lookup >= 0 && !answered) {
        loop.exec();
        if (!answered)
            QHostInfo::abortHostLookup(lookup);
    }
    return first;
}

struct EchoHandle {
    explicit EchoHandle(bool ipv4) : value(ipv4 ? IcmpCreateFile() : Icmp6CreateFile()) {}
    EchoHandle(const EchoHandle&) = delete;
    EchoHandle& operator=(const EchoHandle&) = delete;
    ~EchoHandle() {
        if (value && value != INVALID_HANDLE_VALUE)
            IcmpCloseHandle(value);
    }
    HANDLE value;
};

// Windows 需要响应头、原数据和额外的 8 字节 ICMP 错误空间。按响应结构对齐。
template <class Header> struct EchoBuffer {
    Header header{};
    std::array<unsigned char, 16> tail{};
};

// Windows SDK 将 IPV6_ADDRESS_EX 按 1 字节打包，当前 MinGW 在端口后补了两字节。
// 只读取回显地址与状态，显式核对系统 ABI，避免把 ::1 的成功响应当作异源回包。
struct WindowsV6EchoReply {
    std::array<unsigned char, 6> portAndFlow;
    std::array<unsigned char, 16> address;
    std::array<unsigned char, 4> scope;
    ULONG status;
    ULONG roundTripTime;
};
static_assert(offsetof(WindowsV6EchoReply, address) == 6);
static_assert(offsetof(WindowsV6EchoReply, status) == 28);
static_assert(sizeof(WindowsV6EchoReply) == 36);

EchoReply sendOnce(const QHostAddress& address, Deadline deadline, std::stop_token stop) {
    const bool ipv4 = address.protocol() == QHostAddress::IPv4Protocol;
    if (ipv4 && !address.isLoopback()) {
        // 广播地址依赖本机子网掩码，不能按最后一个字节猜测。
        for (const auto& device : QNetworkInterface::allInterfaces()) {
            if (!device.flags().testFlag(QNetworkInterface::CanBroadcast))
                continue;
            for (const auto& entry : device.addressEntries())
                if (entry.prefixLength() < 31 && entry.broadcast() == address)
                    return {IP_BAD_DESTINATION};
        }
    }
    EchoHandle handle(ipv4);
    if (!handle.value || handle.value == INVALID_HANDLE_VALUE)
        return {ERROR_NOT_SUPPORTED};
    const int budget = remainingMs(deadline);
    if (!budget || stop.stop_requested())
        return {IP_REQ_TIMED_OUT};
    // 同步调用的缓冲和句柄都只属于当前工作者。取消方不跨线程关闭在用的句柄，
    // 返回时再由 measure 核对取消和期限，迟到响应不会成为成功样本。
    std::array<unsigned char, 8> payload{};
    if (ipv4) {
        const auto destination = qToBigEndian(address.toIPv4Address());
        EchoBuffer<ICMP_ECHO_REPLY> reply;
        const auto started = Clock::now();
        if (!IcmpSendEcho(handle.value, destination, payload.data(), payload.size(), nullptr,
                          &reply, sizeof(reply), budget))
            return {GetLastError()};
        return {reply.header.Status, reply.header.Address == destination, Clock::now() - started};
    }
    sockaddr_in6 source{}, destination{};
    source.sin6_family = destination.sin6_family = AF_INET6;
    const auto bytes = address.toIPv6Address();
    std::memcpy(&destination.sin6_addr, bytes.c, sizeof(bytes.c));
    EchoBuffer<WindowsV6EchoReply> reply;
    const auto started = Clock::now();
    if (!Icmp6SendEcho2(handle.value, nullptr, nullptr, nullptr, &source, &destination,
                        payload.data(), payload.size(), nullptr, &reply, sizeof(reply), budget))
        return {GetLastError()};
    return {reply.header.status,
            std::memcmp(reply.header.address.data(), bytes.c, sizeof(bytes.c)) == 0,
            Clock::now() - started};
}

LatencyStatus classify(EchoReply reply) {
    switch (reply.status) {
    case IP_SUCCESS:
        return reply.fromTarget ? LatencyStatus::Success : LatencyStatus::Failed;
    case IP_REQ_TIMED_OUT:
    case ERROR_TIMEOUT:
    case WAIT_TIMEOUT:
        return LatencyStatus::Timeout;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
    case ERROR_NOT_SUPPORTED:
    case ERROR_CALL_NOT_IMPLEMENTED:
    case ERROR_INVALID_HANDLE:
    case IP_NO_RESOURCES:
    case IP_BAD_DESTINATION:
    case IP_GENERAL_FAILURE:
        return LatencyStatus::Unavailable;
    default:
        return LatencyStatus::Failed;
    }
}
} // namespace

LatencyResult measure(const ProbeTask& task, std::stop_token stop, const Platform& platform) {
    const auto& [id, target, deadline] = task;
    const auto failure = [&](LatencyStatus status) { return LatencyResult{id, status, {}}; };
    if (!QCoreApplication::instance() || id.method != ProbeMethod::Icmp ||
        id.purpose != ProbePurpose::Manual || id.generation || !id.catalogRevision || !id.batchId ||
        !id.sampleId || !target.nodeId || !target.port ||
        id.nodeId != std::to_string(target.nodeId) || target.host.empty() ||
        target.host.size() > 253 || target.host.find('\0') != std::string::npos || !platform.now ||
        !platform.sendOnce || !platform.resolveFirst)
        return failure(LatencyStatus::Unavailable);
    if (stop.stop_requested())
        return failure(LatencyStatus::Cancelled);
    if (platform.now() >= deadline)
        return failure(LatencyStatus::Timeout);

    // 调用可能在期限后才返回。按原取消时点区分先取消和先到期，完成只交付一次。
    std::atomic<bool> cancelled{false};
    std::stop_callback observe(stop, [&] { cancelled = platform.now() < deadline; });
    const auto host = QString::fromStdString(target.host);
    QHostAddress address(host);
    if (address.isNull()) {
        if (!validName(target.host))
            return failure(LatencyStatus::Unavailable);
        address = platform.resolveFirst(host, deadline, stop);
    } else if (host != host.trimmed() ||
               (address.protocol() == QHostAddress::IPv4Protocol && address.toString() != host)) {
        return failure(LatencyStatus::Unavailable);
    }
    const auto began = platform.now();
    if (cancelled)
        return failure(LatencyStatus::Cancelled);
    if (began >= deadline)
        return failure(LatencyStatus::Timeout);
    if (!singleDestination(address))
        return failure(address.isNull() ? LatencyStatus::Failed : LatencyStatus::Unavailable);
    const auto result = platform.sendOnce(address, deadline, stop);
    const auto ended = platform.now();
    if (cancelled)
        return failure(LatencyStatus::Cancelled);
    if (ended >= deadline)
        return failure(LatencyStatus::Timeout);
    const auto status = classify(result);
    if (status != LatencyStatus::Success)
        return failure(status);
    // 系统的 RoundTripTime 会截断亚毫秒回环响应。仅向上取整实测正间隔。
    const auto elapsed = ceil<milliseconds>(result.elapsed).count();
    if (elapsed <= 0 || elapsed > std::numeric_limits<std::uint32_t>::max())
        return failure(LatencyStatus::Failed);
    return {id, status, static_cast<std::uint32_t>(elapsed)};
}
} // namespace icmp

LatencyResult measureIcmpEndpoint(const ProbeTask& task, std::stop_token stop) {
    const icmp::Platform platform{icmp::resolveFirst, icmp::sendOnce, icmp::Clock::now};
    return icmp::measure(task, stop, platform);
}
} // namespace nuclearboat::sdk::adapters
