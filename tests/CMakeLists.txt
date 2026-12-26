# E03 · 生产目标、编号与测试路径须一致。缺文件直接配置失败，隔离 Widgets 与无窗口 SDK。
# Windows 无终端时 Qt Test 可能只向调试器输出，另存逐条断言的机器可读结果。
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/results")
function(register_suite name source label kind)
    add_executable(${name} ${source})
    nuclearboat_compile(${name})
    target_link_libraries(${name} PRIVATE Qt6::Test ${ARGN})
    set_target_properties(${name} PROPERTIES AUTOMOC ON)
    add_test(NAME ${name} COMMAND ${name} -o -,txt -o "results/${name}.xml,xml")
    set_tests_properties(${name} PROPERTIES TIMEOUT 25 LABELS "${label};${kind}"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")
endfunction()

get_property(modules GLOBAL PROPERTY nuclearboat_modules)
foreach(target IN LISTS modules)
    get_target_property(path ${target} MODULE_PATH)
    get_target_property(links ${target} MODULE_LINKS)
    get_filename_component(module "${path}" NAME)
    get_filename_component(layer "${path}" DIRECTORY)
    file(STRINGS "${PROJECT_SOURCE_DIR}/src/${path}/${module}.contract.md" heading
        LIMIT_COUNT 1 ENCODING UTF-8)
    string(REGEX MATCH "M[0-9][0-9]" id "${heading}")
    if(NOT id OR id IN_LIST ids)
        message(FATAL_ERROR "Missing or duplicate module ID in ${path}")
    endif()
    list(APPEND ids "${id}")
    string(MAKE_C_IDENTIFIER "${layer}" key)
    list(APPEND layer_${key} ${target})
    list(APPEND links_${key} ${links})
    register_suite(${target}_unit_tests ${path}/${module}.unit-tests.cpp ${id} unit
        ${target} ${links})
endforeach()
include(contract/standalone-headers.cmake)
# D00.1 记录实际载入模块，与配置期的导入库和版本记录相互核对。
register_suite(nuclearboat_windows_kit_runtime windows-kit-runtime.cpp D00.1 toolchain Qt6::Core)
target_include_directories(nuclearboat_windows_kit_runtime SYSTEM PRIVATE "${NUCLEARBOAT_SQLITE_INCLUDE_DIR}")
if(NUCLEARBOAT_BUILD_DESKTOP)
    target_link_libraries(nuclearboat_windows_kit_runtime PRIVATE Qt6::Widgets Qt6::Svg)
endif()
set_property(TEST nuclearboat_windows_kit_runtime APPEND PROPERTY ENVIRONMENT
    "NB_EXPECTED_QT_BIN=${qt_bin}" "NB_EXPECTED_GCC_BIN=${compiler_bin}"
    "NB_RUNTIME_REPORT=${CMAKE_BINARY_DIR}/kit-runtime.txt")
add_test(NAME windows_kit_rejects_mixed_tools
    COMMAND "${CMAKE_COMMAND}" "-Dsrc=${PROJECT_SOURCE_DIR}"
        "-Dprobe=${CMAKE_BINARY_DIR}/reject-mixed-tools"
        "-Dcompiler=${CMAKE_CXX_COMPILER}" "-Dninja=${CMAKE_MAKE_PROGRAM}"
        "-Dcompat=${NUCLEARBOAT_ALLOW_COMPATIBILITY_KIT}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-rejected-kit.cmake")
set_tests_properties(windows_kit_rejects_mixed_tools PROPERTIES LABELS "D00.1;toolchain" TIMEOUT 55)
# U22 使用独立读连接制造提交忙锁。SQLite 声明不向其他测试或端口传播。
target_include_directories(nuclearboat_sdk_adapters_local_storage_unit_tests SYSTEM PRIVATE
    "${NUCLEARBOAT_SQLITE_INCLUDE_DIR}")

function(register_layer id layer)
    string(MAKE_C_IDENTIFIER "${layer}" key)
    get_filename_component(name "${layer}" NAME)
    register_suite(nuclearboat_${key}_integration_tests
        ${layer}/${name}.integration-tests.cpp ${id} layer ${layer_${key}} ${links_${key}})
endfunction()

function(register_boundary name)
    string(SUBSTRING "${name}" 0 3 id)
    string(MAKE_C_IDENTIFIER "${name}" key)
    register_suite(nuclearboat_${key}_integration_tests
        boundaries/${name}.integration-tests.cpp ${id} boundary ${ARGN})
endfunction()

register_layer(I5 contract)
register_layer(I6 sdk/application)
register_layer(I7 sdk/domain)
register_layer(I8 sdk/adapters)
register_layer(I9 foundation)
register_layer(I10 bootstrap)
register_suite(nuclearboat_B07_remote_source_integration_tests
    boundaries/B07-remote-source.integration-tests.cpp B07 boundary
    nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_adapters_import_source_reader Qt6::Network)
target_link_libraries(nuclearboat_bootstrap_desktop_lifecycle_unit_tests PRIVATE ${layer_contract})
target_link_libraries(nuclearboat_bootstrap_integration_tests PRIVATE ${layer_contract})

# B07 由适配器传播各自所需的端口，不能把完整应用实现引入测试。
register_boundary(B05-sdk-application-to-contract ${layer_sdk_application} ${layer_contract})
register_boundary(B06-sdk-application-to-sdk-domain ${layer_sdk_application} ${layer_sdk_domain})
register_boundary(B07-sdk-adapters-to-sdk-application ${layer_sdk_adapters})
register_suite(nuclearboat_http_delay_tests sdk/adapters/proxy-core/http-delay.unit-tests.cpp
    U20 native-endpoint nuclearboat_sdk_adapters_proxy_core Qt6::Network)
register_suite(nuclearboat_controller_import_isolation_tests
    sdk/adapters/controller-import-isolation.integration-tests.cpp
    I8-1 native-endpoint nuclearboat_sdk_adapters_proxy_core
    nuclearboat_sdk_adapters_import_source_reader Qt6::Network)
register_suite(nuclearboat_parallel_probe_tests sdk/adapters/parallel-probe.integration-tests.cpp
    I8-4 native-endpoint nuclearboat_sdk_adapters_proxy_core
    nuclearboat_sdk_adapters_endpoint_probe Qt6::Network)
register_suite(nuclearboat_B07_endpoint_measurement_tests boundaries/B07-endpoint-measurement.integration-tests.cpp
    B07 native-endpoint nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests
    nuclearboat_sdk_adapters_endpoint_probe Qt6::Network)
register_boundary(B07-session-observations nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_adapters_network_status
    nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_adapters_proxy_core
    nuclearboat_sdk_adapters_system_proxy_lease nuclearboat_sdk_adapters_local_storage)
register_boundary(B08-sdk-application-to-foundation ${layer_sdk_application} ${layer_foundation})
register_boundary(B09-sdk-adapters-to-foundation ${layer_sdk_adapters} ${layer_foundation})
register_boundary(B11-bootstrap-to-contract ${layer_bootstrap} ${layer_contract})
register_boundary(B12-bootstrap-to-sdk-application ${layer_bootstrap} ${layer_sdk_application})
register_boundary(B13-bootstrap-to-sdk-adapters ${layer_bootstrap} ${layer_sdk_adapters}
    nuclearboat_contract_desktop_events nuclearboat_sdk_application_catalog_changes)
# 使用与守护相同的核查函数，但目录固定为带标记的测试工作目录，正式程序不接受目录参数。
add_executable(nuclearboat_guard_inspection_probe support/guard-inspection-probe.cpp)
nuclearboat_compile(nuclearboat_guard_inspection_probe)
target_include_directories(nuclearboat_guard_inspection_probe PRIVATE
    "${PROJECT_SOURCE_DIR}/src/bootstrap/desktop-lifecycle")
target_link_libraries(nuclearboat_guard_inspection_probe PRIVATE nuclearboat_sdk_adapters_system_proxy_lease)
set(guard_boundary nuclearboat_B13_bootstrap_to_sdk_adapters_integration_tests)
add_dependencies(${guard_boundary} nuclearboat_guard_inspection_probe)
set(session_boundary nuclearboat_B07_session_observations_integration_tests)
add_dependencies(${session_boundary} nuclearboat_guard_inspection_probe)
set_property(TEST ${session_boundary} APPEND PROPERTY ENVIRONMENT
    "NB_GUARD_PROBE=$<TARGET_FILE:nuclearboat_guard_inspection_probe>")
set_property(TEST ${guard_boundary} APPEND PROPERTY ENVIRONMENT
    "NB_GUARD_PROBE=$<TARGET_FILE:nuclearboat_guard_inspection_probe>")
register_boundary(B14-bootstrap-to-foundation ${layer_bootstrap} ${layer_foundation})
# 无数据面和控制面，仅用锁定副本执行短时任务。独立进程持有临时目录和受控环境。
register_suite(nuclearboat_managed_core_inspection_tests e2e/managed-core-inspection.e2e-tests.cpp
    D02.1 native-core ${layer_bootstrap} nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_adapters_proxy_core nuclearboat_sdk_adapters_system_proxy_lease)
set_tests_properties(nuclearboat_managed_core_inspection_tests PROPERTIES TIMEOUT 75 RUN_SERIAL TRUE)
register_suite(nuclearboat_managed_control_tests e2e/managed-control.e2e-tests.cpp
    D02.2 native-core ${layer_bootstrap} nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_adapters_proxy_core nuclearboat_sdk_adapters_system_proxy_lease nuclearboat_sdk_adapters_local_storage Qt6::Network)
set_tests_properties(nuclearboat_managed_control_tests PROPERTIES TIMEOUT 75 RUN_SERIAL TRUE)
set_property(TEST nuclearboat_managed_control_tests APPEND PROPERTY LABELS D02.3 D04.1 E2E-18)
register_suite(nuclearboat_local_proxy_tests e2e/local-proxy.e2e-tests.cpp
    D04.2 native-core ${layer_bootstrap} nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_adapters_proxy_core nuclearboat_sdk_adapters_system_proxy_lease
    nuclearboat_sdk_adapters_local_storage nuclearboat_sdk_adapters_import_source_reader
    nuclearboat_sdk_adapters_endpoint_probe Qt6::Network)
set_tests_properties(nuclearboat_local_proxy_tests PROPERTIES TIMEOUT 85 RUN_SERIAL TRUE)
# 测试进程的临时 CA 只交给 Qt OpenSSL。产品使用随包的 Windows Schannel。
if(EXISTS "C:/Program Files/Git/mingw64/bin/libssl-3-x64.dll")
    set_property(TEST nuclearboat_local_proxy_tests APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_append:C:/Program Files/Git/mingw64/bin")
endif()
register_suite(nuclearboat_managed_forwarding_tests e2e/managed-forwarding.e2e-tests.cpp
    D04.2 native-core ${layer_bootstrap} nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_application_desktop_requests
    nuclearboat_sdk_adapters_proxy_core nuclearboat_sdk_adapters_system_proxy_lease
    nuclearboat_sdk_adapters_local_storage Qt6::Network bcrypt)
set_tests_properties(nuclearboat_managed_forwarding_tests PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE)

# D19.3 · 只有隔离回环套件需要此测试对端。离线构建只使用本机 Go 标准库，
# 私钥在测试进程内生成。与生产可执行文件分目录，避免随发行包分发。
set(trojan_peer_root "${CMAKE_CURRENT_BINARY_DIR}/loopback-peer")
add_test(NAME nuclearboat_build_trojan_test_peer
    COMMAND "${CMAKE_COMMAND}" -E env GO111MODULE=off GOPROXY=off GOTOOLCHAIN=local
        GOENV=off GOFLAGS= CGO_ENABLED=0 GOTELEMETRY=off
        "GOCACHE=${CMAKE_CURRENT_BINARY_DIR}/test-peer-cache"
        go build -trimpath -buildvcs=false -o "${trojan_peer_root}/nuclearboat-trojan-peer.exe"
        "${CMAKE_CURRENT_SOURCE_DIR}/support/loopback-trojan.go")
set_tests_properties(nuclearboat_build_trojan_test_peer PROPERTIES
    LABELS "D19.3;native-core" FIXTURES_SETUP trojan_loopback_peer TIMEOUT 180)
set_tests_properties(nuclearboat_managed_forwarding_tests PROPERTIES
    FIXTURES_REQUIRED trojan_loopback_peer TIMEOUT 240)
register_suite(nuclearboat_previous_lease_tests e2e/previous-lease.e2e-tests.cpp
    D05.3 process ${layer_bootstrap} nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_adapters_system_proxy_lease)
add_test(NAME guard_read_only COMMAND nuclearboat-proxy-guard --self-check)
add_test(NAME guard_refuses_unbound_watch COMMAND nuclearboat-proxy-guard --watch)
set_tests_properties(guard_read_only guard_refuses_unbound_watch
    PROPERTIES LABELS "B13;process" TIMEOUT 5)
set_tests_properties(guard_refuses_unbound_watch PROPERTIES WILL_FAIL TRUE)

if(NUCLEARBOAT_BUILD_DESKTOP)
    register_layer(I1 ui/presentation)
    register_layer(I2 ui/pages)
    register_layer(I3 ui/containers)
    register_layer(I4 ui/components)
    register_boundary(B01-ui-presentation-to-ui-pages ${layer_ui_presentation} ${layer_ui_pages})
    register_boundary(B02-ui-pages-to-ui-containers ${layer_ui_pages} ${layer_ui_containers})
    register_boundary(B03-ui-containers-to-ui-components ${layer_ui_containers} ${layer_ui_components})
    register_boundary(B04-ui-presentation-to-contract nuclearboat_ui_presentation_sdk_client ${layer_contract})
    register_boundary(B10-bootstrap-to-ui-presentation ${layer_bootstrap} nuclearboat_desktop_binding)
    # 解析与写入延后。该夹具只给已有页面注入临时文件选择，检查取消与核销。
    register_suite(nuclearboat_desktop_file_selection_tests e2e/desktop-file-selection.e2e-tests.cpp
        D10.4 smoke nuclearboat_ui_pages_home nuclearboat_ui_pages_config nuclearboat_ui_presentation_sdk_client
        nuclearboat_contract_desktop_queries nuclearboat_bootstrap_desktop_lifecycle
        nuclearboat_sdk_adapters_import_source_reader nuclearboat_sdk_application_catalog_changes
        nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage iphlpapi
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_file_selection_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_file_selection_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_file_selection_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_node_export_tests e2e/desktop-node-export.e2e-tests.cpp
        D25.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_sdk_adapters_local_storage nuclearboat_sdk_application_catalog_changes
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_node_export_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_node_export_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_node_export_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_routing_profiles_tests e2e/desktop-routing-profiles.e2e-tests.cpp
        D12.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_routing_profiles_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_routing_profiles_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_routing_profiles_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_local_proxy_tests e2e/desktop-local-proxy.e2e-tests.cpp
        D27.1 native-core nuclearboat_sdk_application_activity_history nuclearboat_desktop_binding
        nuclearboat_ui_presentation_sdk_client nuclearboat_bootstrap_desktop_lifecycle
        nuclearboat_sdk_adapters_import_source_reader nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_adapters_proxy_core nuclearboat_sdk_adapters_system_proxy_lease
        nuclearboat_sdk_adapters_endpoint_probe nuclearboat_sdk_application_catalog_changes
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests Qt6::Network)
    target_include_directories(nuclearboat_desktop_local_proxy_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_local_proxy_tests PRIVATE ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_local_proxy_tests PROPERTIES AUTORCC ON)
    set_tests_properties(nuclearboat_desktop_local_proxy_tests PROPERTIES TIMEOUT 125 RUN_SERIAL TRUE)
    register_suite(nuclearboat_desktop_traffic_stats_tests e2e/desktop-traffic-stats.e2e-tests.cpp
        D27.1 smoke nuclearboat_sdk_application_activity_history nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_traffic_stats_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_traffic_stats_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_traffic_stats_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_activity_logs_tests e2e/desktop-activity-logs.e2e-tests.cpp
        D26.1 smoke nuclearboat_sdk_application_activity_history nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_activity_logs_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_activity_logs_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_activity_logs_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_clear_all_tests e2e/desktop-clear-all.e2e-tests.cpp
        D25.2 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_clear_all_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_clear_all_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_clear_all_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_network_status_tests e2e/desktop-network-status.e2e-tests.cpp
        D23.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_network_status_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_network_status_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_network_status_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_pause_connection_tests e2e/desktop-pause-connection.e2e-tests.cpp
        D22.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_pause_connection_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_pause_connection_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_pause_connection_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_fallback_exit_tests e2e/desktop-fallback-exit.e2e-tests.cpp
        D21.3 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_fallback_exit_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_fallback_exit_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_fallback_exit_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_fallback_policy_tests e2e/desktop-fallback-policy.e2e-tests.cpp
        D21.2 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_fallback_policy_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_fallback_policy_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_fallback_policy_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_interruption_retry_tests e2e/desktop-interruption-retry.e2e-tests.cpp
        D21.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_interruption_retry_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_interruption_retry_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_interruption_retry_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_scene_routing_tests e2e/desktop-scene-routing.e2e-tests.cpp
        D20.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_scene_routing_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_scene_routing_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_scene_routing_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_delete_subscription_tests e2e/desktop-delete-subscription.e2e-tests.cpp
        D16.2 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_delete_subscription_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_delete_subscription_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_delete_subscription_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_removal_confirmation_tests e2e/desktop-removal-confirmation.e2e-tests.cpp
        D16.0 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_removal_confirmation_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_removal_confirmation_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_removal_confirmation_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_route_prediction_tests e2e/desktop-route-prediction.e2e-tests.cpp
        D14.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_route_prediction_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_route_prediction_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_route_prediction_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_direct_routing_tests e2e/desktop-direct-routing.e2e-tests.cpp
        D13.2 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_direct_routing_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_direct_routing_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_direct_routing_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_route_mode_tests e2e/desktop-route-mode.e2e-tests.cpp
        D13.1 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_route_mode_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_route_mode_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_route_mode_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_default_profile_tests e2e/desktop-default-profile.e2e-tests.cpp
        D12.5 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_default_profile_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_default_profile_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_default_profile_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_activate_profile_tests e2e/desktop-activate-profile.e2e-tests.cpp
        D12.4 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_activate_profile_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_activate_profile_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_activate_profile_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_subscriptions_tests e2e/desktop-subscriptions.e2e-tests.cpp
        D10.2 smoke nuclearboat_desktop_binding nuclearboat_ui_presentation_sdk_client
        nuclearboat_sdk_adapters_import_source_reader
        nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
        nuclearboat_sdk_application_desktop_requests)
    target_include_directories(nuclearboat_desktop_subscriptions_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui")
    target_sources(nuclearboat_desktop_subscriptions_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_subscriptions_tests PROPERTIES AUTORCC ON)
    # 离屏交互不要求系统端点表权限。独立验收需要完整表读取权，访问失败必须报错。
    add_test(NAME nuclearboat_demo_receiver_endpoints COMMAND nuclearboat_desktop_file_selection_tests
        demoListThroughDesktop -o -,txt -o results/nuclearboat_demo_receiver_endpoints.xml,xml)
    set_tests_properties(nuclearboat_demo_receiver_endpoints PROPERTIES LABELS "D24.4;native-endpoint"
        RUN_SERIAL TRUE TIMEOUT 40 ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts;NB_VERIFY_SAMPLE_ENDPOINTS=1")
    # D01.1 的首屏测量必须在独立进程中进行。只使用协议替身，不链接 SDK 或真实存储。
    register_suite(nuclearboat_desktop_startup_tests performance/desktop-startup.cpp
        D01.1 baseline nuclearboat_desktop_binding psapi)
    target_sources(nuclearboat_desktop_startup_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_startup_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_node_list_rendering_tests performance/node-list-rendering.cpp
        D01.2 baseline nuclearboat_ui_presentation_view_state psapi)
    target_sources(nuclearboat_node_list_rendering_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_node_list_rendering_tests PROPERTIES AUTORCC ON)
    # 每个缩放比例需要独立的 QApplication，防止复用先前进程的屏幕缓存。
    function(register_scaled_suites step)
        foreach(suite IN LISTS ARGN)
            foreach(scale IN ITEMS 1.25 1.5 2)
                set(scaled_name "${suite}_scale_${scale}")
                add_test(NAME "${scaled_name}" COMMAND nuclearboat_${suite}_tests -o -,txt
                    -o "results/${scaled_name}.xml,xml")
                set_tests_properties("${scaled_name}" PROPERTIES LABELS "${step};scale" TIMEOUT 40
                    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=${scale};QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")
            endforeach()
        endforeach()
    endfunction()
    register_scaled_suites(D01.2 ui_components_integration ui_containers_integration
        ui_components_input_controls_unit B03_ui_containers_to_ui_components_integration node_list_rendering)
    register_scaled_suites(D01.3 ui_containers_form_dialog_unit ui_containers_form_fields_unit
        ui_presentation_view_state_unit B01_ui_presentation_to_ui_pages_integration
        B02_ui_pages_to_ui_containers_integration)
    # U11 的桌面截图需与正式装配使用同一套品牌和地区图标。
    target_sources(nuclearboat_ui_presentation_view_state_unit_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_ui_presentation_view_state_unit_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_interaction_tests e2e/desktop-interaction.e2e-tests.cpp
        D01.4 e2e nuclearboat_desktop_binding)
    target_sources(nuclearboat_desktop_interaction_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_interaction_tests PROPERTIES AUTORCC ON)
    register_scaled_suites(D01.4 desktop_interaction)
    configure_file(e2e/desktop-screenshots.html results/desktop-visual/index.html COPYONLY)
    # 单独的固定数据宿主由 UI Automation 跨进程操作，不向普通 CTest 添加交互窗口。
    add_executable(nuclearboat_desktop_accessibility_host e2e/desktop-accessibility-host.cpp)
    nuclearboat_compile(nuclearboat_desktop_accessibility_host)
    target_link_libraries(nuclearboat_desktop_accessibility_host PRIVATE
        nuclearboat_ui_presentation_view_state)
    add_test(NAME desktop_shell_150_percent
        COMMAND nuclearboat_ui_containers_desktop_shell_unit_tests -o -,txt
            -o "results/desktop_shell_150_percent.xml,xml")
    set_tests_properties(desktop_shell_150_percent PROPERTIES LABELS "M05;D01.1" TIMEOUT 25
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")
    register_suite(nuclearboat_desktop_smoke_tests e2e/desktop-connection-recovery.e2e-tests.cpp
        desktop-shell smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_smoke_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_smoke_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_tcp_fast_open_tests e2e/desktop-tcp-fast-open.e2e-tests.cpp
        D19.7 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_tcp_fast_open_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_tcp_fast_open_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_connection_cycle_tests e2e/desktop-connection-cycle.e2e-tests.cpp
        D06.1 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_connection_cycle_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_connection_cycle_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_replace_source_tests e2e/desktop-replace-source.e2e-tests.cpp
        D11.4 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_replace_source_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_replace_source_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_refresh_batch_tests e2e/desktop-refresh-batch.e2e-tests.cpp
        D11.3 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_refresh_batch_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_refresh_batch_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_refresh_stop_tests e2e/desktop-refresh-stop.e2e-tests.cpp
        D11.2 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_refresh_stop_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_refresh_stop_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_subscription_refresh_tests e2e/desktop-subscription-refresh.e2e-tests.cpp
        D11.1 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_subscription_refresh_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_subscription_refresh_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_online_subscription_tests e2e/desktop-online-subscription.e2e-tests.cpp
        D10.5 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_online_subscription_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_online_subscription_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_online_append_tests e2e/desktop-online-append.e2e-tests.cpp
        D07.5 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_online_append_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_online_append_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_connection_rates_tests e2e/desktop-connection-rates.e2e-tests.cpp
        D07.4 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_connection_rates_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_connection_rates_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_selection_recovery_tests e2e/desktop-selection-recovery.e2e-tests.cpp
        D07.3 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_selection_recovery_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_selection_recovery_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_online_selection_tests e2e/desktop-online-selection.e2e-tests.cpp
        D07.2 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_online_selection_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_online_selection_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_release_retry_tests e2e/desktop-release-retry.e2e-tests.cpp
        D06.3 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_release_retry_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_release_retry_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_connection_interruptions_tests e2e/desktop-connection-interruptions.e2e-tests.cpp
        D06.2 smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_connection_interruptions_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_connection_interruptions_tests PROPERTIES AUTORCC ON)
    register_suite(nuclearboat_desktop_preferences_tests e2e/desktop-preferences.e2e-tests.cpp
        desktop-preferences smoke nuclearboat_desktop_binding nuclearboat_sdk_adapters_local_storage
        nuclearboat_sdk_application_connection_session nuclearboat_sdk_application_desktop_requests)
    target_sources(nuclearboat_desktop_preferences_tests PRIVATE
        ../src/bootstrap/desktop-lifecycle/desktop-resources.qrc)
    set_target_properties(nuclearboat_desktop_preferences_tests PROPERTIES AUTORCC ON)
endif()

add_test(NAME binary_import_boundaries
    COMMAND "${CMAKE_COMMAND}" "-Dobjdump=${CMAKE_OBJDUMP}"
        "-Dguard=$<TARGET_FILE:nuclearboat-proxy-guard>"
        "-Dapplication=$<TARGET_FILE:nuclearboat_sdk_application_integration_tests>"
        "-Dentry=$<TARGET_FILE:nuclearboat_B05_sdk_application_to_contract_integration_tests>"
        "-Ddesktop=${NUCLEARBOAT_BUILD_DESKTOP}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-binary-imports.cmake")
set_tests_properties(binary_import_boundaries PROPERTIES LABELS "architecture" TIMEOUT 20)

if(NUCLEARBOAT_BUILD_DESKTOP)
    add_subdirectory(preview)
endif()
