// M25 · 仅为构建受管计划绑定 M20 只读回调与 M22 当前用户凭据解包。
// 验证 managed_control。空名称和收藏不参与认证绑定，不引入适配器之间的链接。
#pragma once
#include "node-authentication.hpp"
#include "ports/managed-route-plan.hpp"

namespace nuclearboat::bootstrap {
inline bool readMemberCredentials(const sdk::application::ManagedProxyMember& member,
                                  const sdk::application::ReceiveNodeCredentials& receive) {
    sdk::application::LocalNode node{member.id, member.host, member.port,
                                     {},        false,       member.authentication};
    node.certificateName = member.certificateName;
    node.passwordTcpFastOpen = member.passwordTcpFastOpen;
    // 两个端口独立定义密码协议。按语义转换，不允许未知值落入旧 HTTP 上下文。
    switch (member.passwordProtocol) {
    case sdk::application::ManagedPasswordProtocol::Http:
        node.passwordProtocol = sdk::application::LocalPasswordProtocol::Http;
        break;
    case sdk::application::ManagedPasswordProtocol::Socks5:
        if (member.vless)
            return false;
        node.passwordProtocol = sdk::application::LocalPasswordProtocol::Socks5;
        break;
    case sdk::application::ManagedPasswordProtocol::ShadowsocksAes128Gcm:
        if (member.vless)
            return false;
        node.passwordProtocol = sdk::application::LocalPasswordProtocol::ShadowsocksAes128Gcm;
        break;
    case sdk::application::ManagedPasswordProtocol::TrojanTls:
        if (member.vless)
            return false;
        node.passwordProtocol = sdk::application::LocalPasswordProtocol::TrojanTls;
        break;
    default:
        return false;
    }
    if (member.vless)
        node.vless = sdk::application::LocalVlessOptions{
            member.vless->tls, member.vless->vision, member.vless->multiplex,
            member.vless->tcpFastOpen, member.vless->xudp};
    return sdk::adapters::readNodeAuthentication(node, receive);
}
} // namespace nuclearboat::bootstrap
