// B07、I8-1 · 独立的分块导入应答，不接触真实 HTTPS 服务或存储任何密钥。
// 只替换网络收发，逐事件投递内容，取消后禁止再次通知。
#pragma once
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <algorithm>
#include <cstring>
#include <utility>
namespace nuclearboat::tests::importReply {
using Request = QNetworkRequest;
struct Response {
    int status = 200;
    QByteArray body = "rules";
    QByteArray location{};
    qint64 length = -1;
    bool stall = false;
    bool tlsError = false;
};
struct Counts {
    int live = 0, peak = 0, aborted = 0;
    qint64 buffered = 0;
};
class Stream final : public QNetworkReply {
public:
    Stream(const Request& request, Response response, Counts& counts, QObject* parent)
        : QNetworkReply(parent), response_(std::move(response)), counts_(counts) {
        counts_.peak = std::max(counts_.peak, ++counts_.live);
        setOperation(QNetworkAccessManager::GetOperation);
        setRequest(request);
        setUrl(request.url());
        setAttribute(Request::HttpStatusCodeAttribute, response_.status);
        if (!response_.location.isEmpty())
            setRawHeader("Location", response_.location);
        if (response_.length >= 0)
            setHeader(Request::ContentLengthHeader, response_.length);
        open(ReadOnly | Unbuffered);
        QTimer::singleShot(0, this, [this] {
            emit metaDataChanged();
            sendNext();
        });
    }
    ~Stream() override { --counts_.live; }
    qint64 bytesAvailable() const override { return available_ + QNetworkReply::bytesAvailable(); }
    void abort() override {
        if (isFinished())
            return;
        ++counts_.aborted;
        setError(OperationCanceledError, QStringLiteral("abort"));
        setFinished(true);
        emit finished();
    }

protected:
    qint64 readData(char* data, qint64 amount) override {
        const auto n = std::min(amount, available_);
        if (n > 0)
            std::memcpy(data, response_.body.constData() + offset_, static_cast<size_t>(n));
        offset_ += n;
        available_ -= n;
        return n;
    }

private:
    void sendNext() {
        if (isFinished())
            return;
        if (offset_ < response_.body.size()) {
            available_ = std::min<qint64>(8192, response_.body.size() - offset_);
            counts_.buffered = std::max(counts_.buffered, available_);
            emit readyRead();
            QTimer::singleShot(0, this, &Stream::sendNext);
            return;
        }
        if (response_.tlsError)
            emit sslErrors({QSslError(QSslError::CertificateExpired)});
        if (response_.stall)
            return;
        setFinished(true);
        emit finished();
    }
    Response response_;
    Counts& counts_;
    qint64 offset_ = 0, available_ = 0;
};

} // namespace nuclearboat::tests::importReply
