// D19.1 · 仅接受本轮固定样本和指定的 IPv4 回环 CONNECT，不按客户端地址拨号。
// 验证 managed-forwarding.e2e-tests 的匿名、密码与错密三行。错密和异常帧分开计数。
#pragma once

#include <QByteArray>
#include <QTcpSocket>

namespace nuclearboat::tests {
struct LoopbackSocks5 {
    bool requirePassword{};
    int authenticated{}, denied{}, malformed{};

    void accept(QTcpSocket* socket, quint16 targetPort, auto connected) {
        enum class Step { Greeting, Password, Connect };
        auto destination = QByteArray::fromHex("050100017f000001");
        destination.append(char(targetPort >> 8)).append(char(targetPort & 255));
        // 锁定内核每一步等待服务端回复。允许同一帧拆包，拒绝额外方法、地址或命令。
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, destination,
                         connected, frame = QByteArray{}, step = Step::Greeting]() mutable {
            const auto reject = [this, socket] {
                ++malformed;
                socket->abort();
            };
            if (socket->bytesAvailable() + frame.size() > 32)
                return reject();
            frame += socket->readAll();
            if (step == Step::Greeting) {
                const auto greeting = QByteArray::fromHex(requirePassword ? "050102" : "050100");
                if (!greeting.startsWith(frame))
                    return reject();
                if (frame == greeting) {
                    frame.clear();
                    step = requirePassword ? Step::Password : Step::Connect;
                    socket->write(QByteArray::fromHex(requirePassword ? "0502" : "0500"));
                }
                return;
            }
            if (step == Step::Password) {
                const auto user = QByteArray::fromHex("0107") + "fixture";
                const auto valid = user + char(4) + "test";
                const auto wrong = user + char(3) + "bad";
                if (frame == wrong) {
                    ++denied;
                    socket->write(QByteArray::fromHex("0101"));
                    socket->disconnectFromHost();
                    return;
                }
                if (!valid.startsWith(frame) && !wrong.startsWith(frame))
                    return reject();
                if (frame == valid) {
                    ++authenticated;
                    frame.clear();
                    step = Step::Connect;
                    socket->write(QByteArray::fromHex("0100"));
                }
                return;
            }
            if (!destination.startsWith(frame))
                return reject();
            if (frame == destination) {
                QObject::disconnect(socket, &QTcpSocket::readyRead, nullptr, nullptr);
                connected();
            }
        });
    }
};
} // namespace nuclearboat::tests
