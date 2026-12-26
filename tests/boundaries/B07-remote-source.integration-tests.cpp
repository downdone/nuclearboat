// B07-7 · 只替换网络收发，经过 M16 输入校验与 M32 的真实请求、读取和中止流程。
// 每个片段由事件循环投递，避免内存流一次性完成绕开取消、截止和逐跳检查。
#include "../support/controlled-import-reply.hpp"
#include "https-import-reader-private.hpp"
#include "read-remote-source.hpp"
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSslConfiguration>
#include <QTest>
#include <QTimer>
#include <cstring>
#include <deque>
#include <windows.h>

namespace {
using namespace nuclearboat::sdk;
using namespace application;
using namespace std::chrono_literals;
using Failure = RemoteReadFailure;
using namespace nuclearboat::tests::importReply;
class ControlledSource final : public QNetworkAccessManager, public RemoteSourceReader {
public:
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        return adapters::detail::readHttps(*this, source, stop, budget);
    }
    RemoteReadResult read(std::stop_token token = {}) {
        return readRemoteSource(*this, {"https://source.invalid/in?code=test", "test-client"},
                                token);
    }
    Counts counts;
    std::chrono::milliseconds budget = 5s;
    std::deque<Response> responses;
    QList<Request> requests;

protected:
    QNetworkReply* createRequest(Operation op, const Request& request, QIODevice* body) override {
        if (op != GetOperation || body || responses.empty())
            qFatal("Unexpected HTTP request");
        requests.append(request);
        auto response = std::move(responses.front());
        responses.pop_front();
        return new Stream(request, std::move(response), counts, this);
    }
};
DWORD handleCount() {
    DWORD n = 0;
    if (!GetProcessHandleCount(GetCurrentProcess(), &n))
        qFatal("Missing handle count");
    return n;
}
class RemoteSourceBoundary final : public QObject {
    Q_OBJECT
private slots:
    void redirectUsesFreshRequest() {
        ControlledSource reader;
        reader.responses = {
            {307, "redirect", "/two"}, {301, "", "https://source.invalid:443/three"}, {}};
        QCOMPARE(reader.read(), RemoteReadResult(std::string("rules")));
        QCOMPARE(reader.requests.size(), 3);
        QCOMPARE(reader.requests.last().url().path(), QStringLiteral("/three"));
        QCOMPARE(reader.proxy().type(), QNetworkProxy::NoProxy);
        for (const auto& request : reader.requests) {
            QCOMPARE(request.sslConfiguration().peerVerifyMode(), QSslSocket::VerifyPeer);
            QCOMPARE(request.attribute(Request::RedirectPolicyAttribute).toInt(),
                     int(Request::ManualRedirectPolicy));
            for (auto control :
                 {Request::CookieLoadControlAttribute, Request::CookieSaveControlAttribute,
                  Request::AuthenticationReuseAttribute})
                QCOMPARE(request.attribute(control).toInt(), int(Request::Manual));
            QVERIFY(!request.attribute(Request::UseCredentialsAttribute, true).toBool());
            QCOMPARE(request.attribute(Request::CacheLoadControlAttribute).toInt(),
                     int(Request::AlwaysNetwork));
            QVERIFY(!request.attribute(Request::CacheSaveControlAttribute, true).toBool());
            for (auto header : {"Cookie", "Authorization", "Proxy-Authorization", "Referer"})
                QVERIFY(!request.hasRawHeader(header));
            QCOMPARE(request.rawHeader("User-Agent"), QByteArray("test-client"));
        }
        QCOMPARE(reader.counts.live, 0);
    }
    void neverFollowsBeyondGrant() {
        for (auto url : {"http://source.invalid", "//other.invalid", "//source.invalid:444/",
                         "//name@source.invalid/", "/other#key", "/bad%00"}) {
            ControlledSource reader;
            reader.responses = {{302, "", url}};
            QCOMPARE(reader.read(), RemoteReadResult(Failure::Unauthorized));
            QCOMPARE(reader.requests.size(), 1);
        }
        ControlledSource reader;
        reader.responses.assign(4, Response{308, "", "/again"});
        QCOMPARE(reader.read(), RemoteReadResult(Failure::Unauthorized));
        QCOMPARE(reader.requests.size(), 4);
    }
    void sharedBodyBudget() {
        ControlledSource reader;
        const QByteArray exact(maxRemoteBodyBytes - 10, 'x');
        reader.responses = {{303, "0123456789", "/done"}, {200, exact}};
        QCOMPARE(reader.read(), RemoteReadResult(exact.toStdString()));
        reader.responses = {{303, "01234567890", "/done"}, {200, exact}};
        QCOMPARE(reader.read(), RemoteReadResult(Failure::TooLarge));
        reader.responses = {{200, "", "", maxRemoteBodyBytes + 1}};
        QCOMPARE(reader.read(), RemoteReadResult(Failure::TooLarge));
        QCOMPARE(reader.counts.live, 0);
        QCOMPARE(reader.counts.peak, 1);
        qInfo() << "Maximum injected chunk in bytes" << reader.counts.buffered
                << "peak live replies" << reader.counts.peak;
    }
    void failuresDiscardPartialContent() {
        ControlledSource reader;
        reader.responses = {
            {403, "not rules"}, {200, "short", "", 20}, {200, "rules", "", -1, false, true}};
        for (int i = 0; i < 3; ++i)
            QCOMPARE(reader.read(), RemoteReadResult(Failure::Unavailable));
        reader.budget = 25ms;
        reader.responses = {{200, "partial", "", -1, true}};
        QCOMPARE(reader.read(), RemoteReadResult(Failure::Expired));
        QCOMPARE(reader.counts.aborted, 1);
    }
    void cancellationReleasesReplies() {
        ControlledSource reader;
        DWORD before = 0;
        for (int i = 0; i < 41; ++i) {
            reader.responses = {{200, "partial", "", -1, true}};
            std::stop_source cancel;
            QTimer::singleShot(2, &reader, [cancel] { cancel.request_stop(); });
            QCOMPARE(reader.read(cancel.get_token()), RemoteReadResult(Failure::Cancelled));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCOMPARE(reader.counts.live, 0);
            if (i == 0)
                before = handleCount();
        }
        QCOMPARE(reader.counts.aborted, 41);
        const auto after = handleCount();
        qInfo() << "Process handles after warm-up and 40 cancellations" << before << after;
        QVERIFY(after <= before + 4);
    }
};
} // namespace
QTEST_GUILESS_MAIN(RemoteSourceBoundary)
#include "B07-remote-source.integration-tests.moc"
