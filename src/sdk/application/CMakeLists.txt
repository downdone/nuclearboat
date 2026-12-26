# 应用层 · 端口随消费者定义，适配器只链接 _ports。验证 I6、B06、B07。
nuclearboat_ports(connection-session local-proxy-port.hpp online-reload-port.hpp online-selection-port.hpp session-start.hpp proxy-core-port.hpp managed-route-plan.hpp control-service-port.hpp control-selection-port.hpp core-inspection-port.hpp proxy-lease-port.hpp lease-recovery-port.hpp network-status-monitor.hpp active-exit-check.hpp)
nuclearboat_ports(catalog-changes proxy-catalog-store.hpp import-source-port.hpp local-catalog-store.hpp export-node-list-port.hpp remote-source-port.hpp)
# 两个端口共享一个值类型，M22 不应因此获得运行控制头文件。
set(mode_include "${CMAKE_CURRENT_BINARY_DIR}/ports/routing-mode")
configure_file(connection-session/control-mode.hpp "${mode_include}/ports/control-mode.hpp" COPYONLY)
target_include_directories(nuclearboat_sdk_application_catalog_changes_ports INTERFACE "${mode_include}")
target_include_directories(nuclearboat_sdk_application_connection_session_ports INTERFACE "${mode_include}")
nuclearboat_ports(network-metrics node-latency-probe.hpp traffic-sample-source.hpp)
target_link_libraries(nuclearboat_sdk_application_connection_session_ports INTERFACE nuclearboat_sdk_application_network_metrics_ports)
nuclearboat_ports(desktop-preferences preference-store.hpp)
target_link_libraries(nuclearboat_sdk_application_desktop_preferences_ports INTERFACE nuclearboat_sdk_application_network_metrics_ports)
nuclearboat_module(catalog-changes PUBLIC
    nuclearboat_sdk_application_catalog_changes_ports
    nuclearboat_sdk_domain_proxy_catalog nuclearboat_sdk_domain_route_policy nuclearboat_foundation_error_codes
    SOURCES manual-catalog.hpp manual-catalog.cpp read-import-file.cpp demo-node-list.hpp demo-node-list.cpp
        demo-list-catalog.hpp demo-list-catalog.cpp export-node-list.hpp export-node-list.cpp
        read-remote-source.hpp read-remote-source.cpp)
nuclearboat_module(connection-session PUBLIC
    nuclearboat_sdk_application_connection_session_ports
    nuclearboat_foundation_error_codes
    nuclearboat_sdk_domain_route_policy nuclearboat_sdk_application_catalog_changes
    PRIVATE nuclearboat_sdk_application_network_metrics
    SOURCES local-proxy-session.hpp local-proxy-session.cpp network-resume.hpp network-work-gate.hpp pause-schedule.hpp pause-schedule.cpp fallback-selection.hpp fallback-selection.cpp offline-catalog.hpp offline-catalog.cpp session-admission.hpp session-admission.cpp
    loopback-forwarding.hpp loopback-forwarding.cpp lease-release.hpp lease-release.cpp
    core-inspection.hpp core-inspection.cpp control-session.hpp control-session.cpp control-selection.hpp control-selection.cpp)
nuclearboat_module(network-metrics PUBLIC nuclearboat_sdk_application_network_metrics_ports
    SOURCES latency-batch.hpp latency-batch.cpp)
nuclearboat_module(desktop-preferences PUBLIC nuclearboat_sdk_application_desktop_preferences_ports)
nuclearboat_ports(activity-history activity-store.hpp traffic-store.hpp)
nuclearboat_module(activity-history PUBLIC nuclearboat_sdk_application_network_metrics nuclearboat_sdk_application_activity_history_ports
    SOURCES activity-journal.hpp activity-journal.cpp hourly-traffic-history.hpp hourly-traffic-history.cpp)
nuclearboat_module(desktop-state-stream PUBLIC
    nuclearboat_contract_desktop_commands nuclearboat_contract_desktop_events
    PRIVATE nuclearboat_sdk_domain_proxy_catalog nuclearboat_foundation_error_codes)
nuclearboat_module(desktop-requests PUBLIC
    nuclearboat_contract_desktop_commands nuclearboat_contract_desktop_queries
    nuclearboat_contract_desktop_events nuclearboat_sdk_application_network_metrics_ports
    nuclearboat_sdk_application_desktop_preferences_ports nuclearboat_sdk_application_connection_session_ports
    PRIVATE nuclearboat_sdk_application_activity_history nuclearboat_sdk_application_desktop_preferences nuclearboat_sdk_application_desktop_state_stream nuclearboat_sdk_application_network_metrics
    nuclearboat_foundation_error_codes nuclearboat_sdk_application_connection_session
    SOURCES connection-telemetry.hpp connection-telemetry.cpp)
