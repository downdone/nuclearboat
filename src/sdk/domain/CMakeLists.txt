# M18、M19 · 纯领域判定，不读取时钟、系统或 Qt。验证 I7、B06。
nuclearboat_module(proxy-catalog SOURCES demo-node-fields.hpp demo-list-merge.hpp demo-list-merge.cpp
    subscription-nodes.hpp subscription-nodes.cpp)
nuclearboat_module(route-policy PUBLIC nuclearboat_sdk_domain_proxy_catalog)
