# M25 · 桌面绑定与独立守护分别选择最小依赖。验证见 I10、B10–B14 和宿主冒烟。
nuclearboat_module(desktop-lifecycle PUBLIC nuclearboat_foundation_diagnostics
    SOURCES desktop-startup.hpp portable-maintenance.hpp portable-maintenance.cpp)
set(lifecycle nuclearboat_bootstrap_desktop_lifecycle)
set(assembly desktop-lifecycle)

add_executable(nuclearboat-proxy-guard ${assembly}/proxy-guard-main.cpp)
nuclearboat_compile(nuclearboat-proxy-guard)
target_link_libraries(nuclearboat-proxy-guard PRIVATE nuclearboat_sdk_adapters_system_proxy_lease)

if(NUCLEARBOAT_BUILD_DESKTOP)
    # 将只依赖窄接口的装配单独编译，B10 可用协议替身而不链接 SDK。
    add_library(nuclearboat_desktop_binding STATIC ${assembly}/desktop-binding.cpp)
    nuclearboat_compile(nuclearboat_desktop_binding)
    target_link_libraries(nuclearboat_desktop_binding PUBLIC ${lifecycle}
        nuclearboat_ui_presentation_view_state nuclearboat_ui_presentation_sdk_client
        nuclearboat_contract_desktop_commands nuclearboat_contract_desktop_queries
        nuclearboat_contract_desktop_events PRIVATE Qt6::Svg)

    add_executable(nuclearboat WIN32 ${assembly}/desktop-main.cpp ${assembly}/desktop-resources.qrc)
    set_target_properties(nuclearboat PROPERTIES AUTORCC ON)
    nuclearboat_compile(nuclearboat)
    target_link_libraries(nuclearboat PRIVATE nuclearboat_desktop_binding
        nuclearboat_sdk_adapters_proxy_core nuclearboat_sdk_application_activity_history
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_sdk_adapters_local_storage nuclearboat_sdk_adapters_system_proxy_lease
        nuclearboat_sdk_adapters_network_status nuclearboat_sdk_adapters_endpoint_probe
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat PRIVATE "${PROJECT_SOURCE_DIR}/src/ui")
    # 本地启动器仅对本进程设置工具链，不复制 DLL，也不修改系统 PATH。
    file(TO_NATIVE_PATH "${compiler_bin}" native_compiler_bin)
    file(TO_NATIVE_PATH "${qt_bin}" native_qt_bin)
    configure_file("${PROJECT_SOURCE_DIR}/cmake/run-desktop.cmd.in"
        "${CMAKE_BINARY_DIR}/run-desktop.cmd" @ONLY NEWLINE_STYLE CRLF)
endif()
