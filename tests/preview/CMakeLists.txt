# D28 · 隔离预览装配独立于生产入口。仅显式构建，受控服务不得进入正式宿主。
set(CMAKE_RC_COMPILER "${compiler_bin}/windres.exe")
enable_language(RC)
set(host "${PROJECT_SOURCE_DIR}/src/bootstrap/desktop-lifecycle")
configure_file(preview-icon.rc.in preview-icon.rc @ONLY)
add_executable(nuclearboat-portable-launcher WIN32 EXCLUDE_FROM_ALL
    "${host}/portable-launcher.cpp" "${CMAKE_CURRENT_BINARY_DIR}/preview-icon.rc")
nuclearboat_compile(nuclearboat-portable-launcher)
target_link_options(nuclearboat-portable-launcher PRIVATE -static)
target_link_libraries(nuclearboat-portable-launcher PRIVATE bcrypt shell32)

add_executable(nuclearboat-live-launcher WIN32 EXCLUDE_FROM_ALL
    "${host}/portable-launcher.cpp" "${CMAKE_CURRENT_BINARY_DIR}/preview-icon.rc")
nuclearboat_compile(nuclearboat-live-launcher)
target_compile_definitions(nuclearboat-live-launcher PRIVATE NUCLEARBOAT_LIVE)
target_link_options(nuclearboat-live-launcher PRIVATE -static)
target_link_libraries(nuclearboat-live-launcher PRIVATE bcrypt shell32)

add_executable(nuclearboat-preview WIN32 EXCLUDE_FROM_ALL preview-main.cpp
    "${host}/desktop-resources.qrc" "${CMAKE_CURRENT_BINARY_DIR}/preview-icon.rc")
set_target_properties(nuclearboat-preview PROPERTIES AUTORCC ON)
nuclearboat_compile(nuclearboat-preview)
target_include_directories(nuclearboat-preview PRIVATE "${PROJECT_SOURCE_DIR}/src/ui")
target_link_libraries(nuclearboat-preview PRIVATE Qt6::Core Qt6::Network Qt6::Gui Qt6::Widgets
    nuclearboat_desktop_binding nuclearboat_bootstrap_desktop_lifecycle
    nuclearboat_ui_presentation_sdk_client nuclearboat_ui_presentation_view_state nuclearboat_sdk_adapters_local_storage
    nuclearboat_sdk_application_activity_history nuclearboat_sdk_application_desktop_preferences
    nuclearboat_sdk_application_catalog_changes nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_application_desktop_requests)
# 必须给定已打包的目录，避免常规 CTest 从开发环境推断便携性。
add_executable(nuclearboat_desktop_portable_preview_tests EXCLUDE_FROM_ALL
    ../e2e/desktop-portable-preview.e2e-tests.cpp)
nuclearboat_compile(nuclearboat_desktop_portable_preview_tests)
set_target_properties(nuclearboat_desktop_portable_preview_tests PROPERTIES AUTOMOC ON)
target_link_libraries(nuclearboat_desktop_portable_preview_tests PRIVATE Qt6::Test Qt6::Gui Qt6::Widgets
    nuclearboat_bootstrap_desktop_lifecycle nuclearboat_sdk_application_connection_session
    nuclearboat_sdk_adapters_system_proxy_lease nuclearboat_sdk_adapters_local_storage)
target_include_directories(nuclearboat_desktop_portable_preview_tests SYSTEM PRIVATE
    "${NUCLEARBOAT_SQLITE_INCLUDE_DIR}")
