// D19.2 · 仅用于 managed-forwarding.e2e-tests 的单次回环 HTTP 探针。
// 目标和端口由测试创建，永远不按报文拨号。认证失败、格式错误与 CNG 失败分别计数。
#pragma once

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QNetworkProxy>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUuid>
#include <QtCore/qt_windows.h>
#include <QtEndian>
#include <array>
#include <memory>
#include <utility>

// MinGW 的 bcrypt.h 必须排在 Windows 基础类型之后。
#include <bcrypt.h>

namespace nuclearboat::tests {
class LoopbackShadowsocks {
    static constexpr int saltSize = 16;
    static constexpr int tagSize = 16;
    static constexpr int maxBytes = 8192;

    // 仅验证锁定内核的传统 aes-128-gcm。收发方向各自使用独立的盐和记录序号。
    class Stream {
        BCRYPT_ALG_HANDLE algorithm_{};
        BCRYPT_KEY_HANDLE key_{};
        quint64 sequence_{};

    public:
        Stream() = default;
        Stream(const Stream&) = delete;
        Stream& operator=(const Stream&) = delete;
        ~Stream() {
            if (key_)
                BCryptDestroyKey(key_);
            if (algorithm_)
                BCryptCloseAlgorithmProvider(algorithm_, 0);
        }

        bool initialize(const QByteArray& password, const QByteArray& salt) {
            if (salt.size() != saltSize || algorithm_)
                return false;
            // SIP004 传统口令派生只需一个 16 字节块，HKDF-SHA1 只取首块的前 16 字节。
            const auto master = QCryptographicHash::hash(password, QCryptographicHash::Md5);
            const auto prk = QMessageAuthenticationCode::hash(master, salt, QCryptographicHash::Sha1);
            auto subkey =
                QMessageAuthenticationCode::hash("ss-subkey\x01", prk, QCryptographicHash::Sha1)
                    .left(saltSize);
            wchar_t mode[] = BCRYPT_CHAIN_MODE_GCM;
            return master.size() == saltSize && prk.size() == 20 && subkey.size() == saltSize &&
                   BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_AES_ALGORITHM, nullptr, 0) == 0 &&
                   BCryptSetProperty(algorithm_, BCRYPT_CHAINING_MODE,
                                     reinterpret_cast<PUCHAR>(mode), sizeof(mode), 0) == 0 &&
                   BCryptGenerateSymmetricKey(algorithm_, &key_, nullptr, 0,
                                              reinterpret_cast<PUCHAR>(subkey.data()),
                                              saltSize, 0) == 0;
        }

        // 只在 CNG 返回成功且输出长度正确时交付数据。标签错误不能进入 HTTP 解析。
        QByteArray record(QByteArray input, bool seal, bool& denied) {
            const auto size = input.size() - (seal ? 0 : tagSize);
            if (!key_ || size <= 0 || size > maxBytes)
                return {};
            std::array<UCHAR, 12> nonce{};
            qToLittleEndian(sequence_++, nonce.data());
            QByteArray output(size + (seal ? tagSize : 0), Qt::Uninitialized);
            auto* src = reinterpret_cast<PUCHAR>(input.data());
            auto* dest = reinterpret_cast<PUCHAR>(output.data());
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info{};
            BCRYPT_INIT_AUTH_MODE_INFO(info);
            info.pbNonce = nonce.data();
            info.cbNonce = nonce.size();
            info.pbTag = (seal ? dest : src) + size;
            info.cbTag = tagSize;
            ULONG written{};
            const auto bytes = static_cast<ULONG>(size);
            const auto status = seal ? BCryptEncrypt(key_, src, bytes, &info, nullptr, 0, dest,
                                                      bytes, &written, 0)
                                     : BCryptDecrypt(key_, src, bytes, &info, nullptr, 0, dest,
                                                      bytes, &written, 0);
            // Windows STATUS_AUTH_TAG_MISMATCH。当前 MinGW 头文件没有该常量。
            denied = !seal && static_cast<ULONG>(status) == 0xC000A002UL;
            return status == 0 && written == bytes ? output : QByteArray{};
        }
    };

    struct Incoming {
        Stream stream;
        QByteArray wire, request;
        bool initialized{};
        quint16 length{};
    };

    QByteArray reply(const QByteArray& response) const {
        std::array<quint32, 4> words{};
        QRandomGenerator::system()->fillRange(words.data(), words.size());
        const QByteArray salt(reinterpret_cast<const char*>(words.data()), sizeof(words));
        Stream outgoing;
        if (!outgoing.initialize(password, salt) || response.isEmpty() || response.size() > maxBytes)
            return {};
        QByteArray length(2, Qt::Uninitialized);
        qToBigEndian(static_cast<quint16>(response.size()), length.data());
        bool denied = false;
        auto header = outgoing.record(length, true, denied);
        auto body = outgoing.record(response, true, denied);
        return header.isEmpty() || body.isEmpty() ? QByteArray{} : salt + header + body;
    }

    void forward(QTcpSocket* socket, quint16 target, QByteArray request, const QByteArray& stamp) {
        auto* remote = new QTcpSocket(socket);
        remote->setProxy(QNetworkProxy::NoProxy);
        request.insert(request.indexOf("\r\n\r\n"), "\r\nX-Test-Hop: " + stamp);
        QObject::connect(remote, &QTcpSocket::connected, socket,
                         [remote, request = std::move(request)] { remote->write(request); });
        QObject::connect(remote, &QTcpSocket::readyRead, socket,
                         [this, socket, remote, stamp, received = QByteArray{}]() mutable {
                             received += remote->readAll();
                             if (received.size() > maxBytes) {
                                 ++malformed;
                                 return socket->abort();
                             }
                             if (!received.endsWith("\r\n\r\n" + stamp))
                                 return;
                             const auto encrypted = reply(received);
                             if (encrypted.isEmpty() || socket->write(encrypted) != encrypted.size()) {
                                 ++errors;
                                 return socket->abort();
                             }
                             ++replies;
                             socket->disconnectFromHost();
                         });
        remote->connectToHost(QHostAddress::LocalHost, target);
    }

public:
    const QByteArray password = QUuid::createUuid().toByteArray(QUuid::Id128);
    int rejected{}, malformed{}, errors{}, replies{};

    void accept(QTcpSocket* socket, quint16 target, const QByteArray& stamp, auto verified) {
        auto destination = QByteArray::fromHex("017f000001");
        destination.append(char(target >> 8)).append(char(target & 255));
        auto input = std::make_shared<Incoming>();
        QObject::connect(socket, &QTcpSocket::readyRead, socket,
                         [this, socket, input, destination, target, stamp, verified] {
            auto reject = [&](int& reason) {
                ++reason;
                socket->abort();
            };
            auto& wire = input->wire;
            if (socket->bytesAvailable() + wire.size() > maxBytes + 1024)
                return reject(malformed);
            wire += socket->readAll();
            if (!input->initialized) {
                if (wire.size() < saltSize)
                    return;
                if (!input->stream.initialize(password, wire.left(saltSize)))
                    return reject(errors);
                input->initialized = true;
                wire.remove(0, saltSize);
            }
            // 目标地址和 GET 可以分属不同块，长度与数据的认证标签也可能分多次到达。
            while (!wire.isEmpty()) {
                const auto bytes = (input->length ? input->length : 2) + tagSize;
                if (wire.size() < bytes)
                    return;
                bool denied = false;
                const auto part = input->stream.record(wire.left(bytes), false, denied);
                if (part.isEmpty())
                    return reject(denied ? rejected : errors);
                wire.remove(0, bytes);
                if (!input->length) {
                    input->length = qFromBigEndian<quint16>(part.constData());
                    if (!input->length || input->request.size() + input->length > maxBytes)
                        return reject(malformed);
                    continue;
                }
                input->length = 0;
                input->request += part;
                if (!input->request.contains("\r\n\r\n"))
                    continue;
                if (!input->request.startsWith(destination + "GET /probe ") ||
                    !input->request.endsWith("\r\n\r\n") || !wire.isEmpty())
                    return reject(malformed);
                QObject::disconnect(socket, &QTcpSocket::readyRead, nullptr, nullptr);
                verified();
                forward(socket, target, input->request.sliced(destination.size()), stamp);
                return;
            }
        });
    }
};
} // namespace nuclearboat::tests
