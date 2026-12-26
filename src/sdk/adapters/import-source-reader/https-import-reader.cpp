// M32 · 每次导入独占请求管理器，重定向只在最初授权的 HTTPS 同源内逐跳进行。
// 验证 U32、I8、B07。截止时间、实收预算和取消贯穿整次读取，失败不交付部分内容。
#include "https-import-reader.hpp"
#include "https-import-reader-private.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <utility>

namespace nuclearboat::sdk::adapters {
namespace {
using namespace application;
using Clock = std::chrono::steady_clock;
using Failure = RemoteReadFailure;
constexpr auto maxDuration = std::chrono::milliseconds{15000};
constexpr unsigned maxRedirects = 3;
constexpr qint64 bufferSize = 64 * 1024;

bool allowedUrl(const QUrl& url) {
    if (!url.isValid() || url.scheme() != QStringLiteral("https") || url.host().isEmpty() ||
        url.port(443) <= 0 || url.hasFragment() || url.authority(QUrl::FullyEncoded).contains('@'))
        return false;
    const auto encoded = url.toEncoded();
    if (encoded.size() > static_cast<qsizetype>(maxRemoteUrlBytes))
        return false;
    // 解析器会保留已转义的路径字符。控制字符即使经百分号编码，也不能转交给后续请求。
    const auto decoded = QUrl::fromPercentEncoding(encoded);
    return std::ranges::none_of(
        decoded, [](QChar c) { return c.category() == QChar::Other_Control || c == QChar(u'\\'); });
}

std::optional<QUrl> parseSource(const RemoteSource& source) {
    if (!validRemoteSource(source))
        return {};
    const auto authority = std::string_view(source.url).substr(8);
    if (authority.substr(0, authority.find_first_of("/?")).ends_with(':'))
        return {};
    auto url = QUrl::fromEncoded(QByteArray::fromStdString(source.url), QUrl::StrictMode);
    if (!allowedUrl(url))
        return {};
    return url;
}

std::optional<QUrl> redirectTarget(const QNetworkReply& reply, const QUrl& origin,
                                   const QUrl& current) {
    QUrl relative;
    if (reply.hasRawHeader("Location")) {
        const auto raw = reply.rawHeader("Location");
        if (raw.size() > static_cast<qsizetype>(maxRemoteUrlBytes))
            return {};
        relative = QUrl::fromEncoded(raw, QUrl::StrictMode);
    } else {
        relative = reply.attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    }
    if (!relative.isValid() || relative.isEmpty())
        return {};
    auto target = current.resolved(relative);
    if (!allowedUrl(target) || target.host(QUrl::FullyEncoded) != origin.host(QUrl::FullyEncoded) ||
        target.port(443) != origin.port(443))
        return {};
    return target;
}

QNetworkRequest makeRequest(const QUrl& url, const std::string& userAgent) {
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::UseCredentialsAttribute, false);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setAttribute(QNetworkRequest::AutoDeleteReplyOnFinishAttribute, false);
    request.setRawHeader("Accept-Encoding", "identity");
    if (!userAgent.empty())
        request.setRawHeader("User-Agent", QByteArray::fromStdString(userAgent));
    auto ssl = request.sslConfiguration();
    ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
    request.setSslConfiguration(ssl);
    return request;
}

struct Budget {
    Clock::time_point deadline;
    std::stop_token stop;
    std::size_t remaining = maxRemoteBodyBytes;

    std::optional<Failure> interrupted() const {
        if (stop.stop_requested())
            return Failure::Cancelled;
        if (Clock::now() >= deadline)
            return Failure::Expired;
        return {};
    }
};

RemoteReadResult receive(QNetworkReply& reply, Budget& budget) {
    QEventLoop loop;
    QTimer timer;
    timer.setTimerType(Qt::PreciseTimer);
    timer.setSingleShot(true);
    std::optional<Failure> failure;
    std::string body;
    const auto allowance = budget.remaining;
    reply.setReadBufferSize(std::min(bufferSize, static_cast<qint64>(allowance + 1)));
    // 将失败标记置于 abort 之前，避免中止同步触发的 readyRead 或 finished 交付旧内容。
    const auto fail = [&](Failure reason) {
        if (!failure)
            failure = reason;
        loop.quit();
    };
    const auto drain = [&] {
        if (failure)
            return;
        if (auto reason = budget.interrupted())
            return fail(*reason);
        const auto declared = reply.header(QNetworkRequest::ContentLengthHeader);
        if (declared.isValid() && declared.toULongLong() > allowance)
            return fail(Failure::TooLarge);
        std::array<char, 16 * 1024> chunk;
        while (reply.bytesAvailable() > 0) {
            if (auto reason = budget.interrupted())
                return fail(*reason);
            if (reply.bytesAvailable() > static_cast<qint64>(budget.remaining))
                return fail(Failure::TooLarge);
            const auto count =
                reply.read(chunk.data(), std::min<qint64>(chunk.size(), reply.bytesAvailable()));
            if (count <= 0)
                return fail(Failure::Unavailable);
            budget.remaining -= static_cast<std::size_t>(count);
            body.append(chunk.data(), static_cast<std::size_t>(count));
        }
    };
    QObject::connect(&reply, &QNetworkReply::readyRead, &loop, drain);
    QObject::connect(&reply, &QNetworkReply::metaDataChanged, &loop, drain);
    QObject::connect(&reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&reply, &QNetworkReply::sslErrors, &loop, [&] { fail(Failure::Unavailable); });
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { fail(Failure::Expired); });
    // 外部线程只负责唤醒。读取、终止和销毁都在所属线程完成。
    std::stop_callback cancel(budget.stop, [&] {
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });
    drain();
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(budget.deadline - Clock::now());
    if (!failure && !reply.isFinished() && left.count() > 0 && !budget.stop.stop_requested()) {
        timer.start(left);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    if (auto reason = budget.interrupted())
        fail(*reason);
    if (!reply.isFinished()) {
        fail(Failure::Unavailable);
        reply.abort();
    }
    if (failure)
        return *failure;
    drain();
    if (failure)
        return *failure;
    if (reply.error() == QNetworkReply::TimeoutError)
        return Failure::Expired;
    if (reply.error() != QNetworkReply::NoError)
        return Failure::Unavailable;
    const auto declared = reply.header(QNetworkRequest::ContentLengthHeader);
    if (declared.isValid() && declared.toULongLong() != body.size())
        return Failure::Unavailable;
    return body;
}

RemoteReadResult download(QNetworkAccessManager& manager, const QUrl& origin,
                          const std::string& userAgent, Budget budget) {
    if (!QCoreApplication::instance() || manager.thread() != QThread::currentThread())
        return Failure::Unavailable;
    manager.setProxy(QNetworkProxy::NoProxy);
    manager.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    manager.setAutoDeleteReplies(false);
    auto current = origin;
    for (unsigned redirects = 0;; ++redirects) {
        if (auto reason = budget.interrupted())
            return *reason;
        const auto request = makeRequest(current, userAgent);
        if (auto reason = budget.interrupted())
            return *reason;
        std::unique_ptr<QNetworkReply> reply(manager.get(request));
        if (!reply)
            return Failure::Unavailable;
        auto result = receive(*reply, budget);
        if (auto failure = std::get_if<Failure>(&result))
            return *failure;
        if (auto reason = budget.interrupted())
            return *reason;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200)
            return result;
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
            return Failure::Unavailable;
        if (redirects >= maxRedirects)
            return Failure::Unauthorized;
        auto target = redirectTarget(*reply, origin, current);
        if (!target)
            return Failure::Unauthorized;
        current = std::move(*target);
    }
}
} // namespace

bool detail::validHttpsSource(const RemoteSource& source) {
    return parseSource(source).has_value();
}

RemoteReadResult detail::readHttps(QNetworkAccessManager& manager, const RemoteSource& source,
                                   std::stop_token stop, std::chrono::milliseconds budget) {
    if (stop.stop_requested())
        return Failure::Cancelled;
    if (budget.count() <= 0)
        return Failure::Expired;
    const auto deadline = Clock::now() + std::min(budget, maxDuration);
    const auto origin = parseSource(source);
    if (!origin)
        return Failure::InvalidInput;
    return download(manager, *origin, source.userAgent, {deadline, stop});
}

RemoteReadResult HttpsImportReader::readRemote(const RemoteSource& source, std::stop_token stop) {
    const auto deadline = Clock::now() + maxDuration;
    if (stop.stop_requested())
        return Failure::Cancelled;
    const auto origin = parseSource(source);
    if (!origin)
        return Failure::InvalidInput;
    if (!QCoreApplication::instance())
        return Failure::Unavailable;
    QNetworkAccessManager manager;
    return download(manager, *origin, source.userAgent, {deadline, stop});
}

} // namespace nuclearboat::sdk::adapters
