// M33 · 在当前测量工作者中只连接一个获准的 TCP 端点。DNS 与握手共用一个期限。
// 验证　U33、I8-4、B07-7、B13-4。只核对建立连接，不向目标发送应用数据。
#include "endpoint-probe.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QHostInfo>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QTimer>
#include <algorithm>

namespace nuclearboat::sdk::adapters {
using namespace application;
using namespace std::chrono_literals;

bool checkTcpService(std::string_view host, std::uint16_t port, std::stop_token stop) {
    if (!QCoreApplication::instance() || host.empty() || host.size() > 253 ||
        host.find('\0') != host.npos || !port || stop.stop_requested())
        return false;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QTcpSocket::connected, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QTcpSocket::errorOccurred, &loop, &QEventLoop::quit);
    std::stop_callback cancel(
        stop, [&] { QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection); });
    timeout.start(4000);
    // 由 Qt 在同一截止时间内按可用地址尝试连接，凭据与代理请求始终留在内核。
    socket.connectToHost(QString::fromUtf8(host.data(), static_cast<qsizetype>(host.size())), port);
    if (socket.state() == QAbstractSocket::ConnectingState ||
        socket.state() == QAbstractSocket::HostLookupState)
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    const bool ready = socket.state() == QAbstractSocket::ConnectedState && timeout.isActive() &&
                       !stop.stop_requested();
    socket.abort();
    return ready;
}

LatencyResult measureTcpEndpoint(const ProbeTask& task, std::stop_token stop) {
    using Clock = std::chrono::steady_clock;
    const auto& [id, target, deadline] = task;
    const auto began = Clock::now();
    const auto failure = [&](LatencyStatus status) { return LatencyResult{id, status, {}}; };
    if (!QCoreApplication::instance() || id.method != ProbeMethod::Tcp ||
        id.purpose != ProbePurpose::Manual || id.generation != 0 || !id.catalogRevision ||
        !id.batchId || !id.sampleId || !target.nodeId ||
        id.nodeId != std::to_string(target.nodeId) || !target.port || target.host.empty() ||
        target.host.find('\0') != std::string::npos)
        return failure(LatencyStatus::Unavailable);
    if (stop.stop_requested())
        return failure(LatencyStatus::Cancelled);
    if (began >= deadline)
        return failure(LatencyStatus::Timeout);

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    std::optional<LatencyStatus> outcome;
    const auto finish = [&](LatencyStatus value) {
        if (outcome)
            return;
        if (stop.stop_requested())
            value = LatencyStatus::Cancelled;
        else if (Clock::now() >= deadline)
            value = LatencyStatus::Timeout;
        outcome = value;
        loop.quit();
    };
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { finish(LatencyStatus::Timeout); });
    QObject::connect(&socket, &QTcpSocket::connected, &loop,
                     [&] { finish(LatencyStatus::Success); });
    QObject::connect(
        &socket, &QTcpSocket::errorOccurred, &loop, [&](QAbstractSocket::SocketError error) {
            finish(error == QAbstractSocket::SocketTimeoutError ? LatencyStatus::Timeout
                                                                : LatencyStatus::Failed);
        });
    // 注销回调早于销毁事件循环，取消线程不直接读取或销毁套接字。
    std::stop_callback cancel(stop, [&] {
        QMetaObject::invokeMethod(
            &loop, [&] { finish(LatencyStatus::Cancelled); }, Qt::QueuedConnection);
    });
    const auto connect = [&](const QHostAddress& address) {
        if (outcome || stop.stop_requested() || Clock::now() >= deadline) {
            finish(LatencyStatus::Timeout);
            return;
        }
        socket.connectToHost(address, target.port);
    };
    const auto host = QString::fromStdString(target.host);
    int lookup = -1;
    timer.start(std::chrono::ceil<std::chrono::milliseconds>(deadline - began));
    if (QHostAddress address(host); !address.isNull()) {
        connect(address);
    } else {
        lookup = QHostInfo::lookupHost(host, &loop, [&](const QHostInfo& answer) {
            lookup = -1;
            if (answer.error() != QHostInfo::NoError || answer.addresses().isEmpty())
                finish(LatencyStatus::Failed);
            else
                connect(answer.addresses().front());
        });
        if (lookup < 0 && !outcome && socket.state() == QAbstractSocket::UnconnectedState)
            finish(LatencyStatus::Unavailable);
    }
    if (!outcome)
        loop.exec();
    if (lookup >= 0)
        QHostInfo::abortHostLookup(lookup);
    timer.stop();
    const auto status = outcome.value_or(LatencyStatus::Unavailable);
    socket.disconnect(&loop);
    socket.abort();
    if (status != LatencyStatus::Success)
        return failure(status);
    const auto elapsed = std::chrono::ceil<std::chrono::milliseconds>(Clock::now() - began);
    return {id, status, static_cast<std::uint32_t>(std::max(1ms, elapsed).count())};
}
} // namespace nuclearboat::sdk::adapters
