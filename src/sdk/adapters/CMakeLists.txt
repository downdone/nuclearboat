# 适配层 · 每个实现只看到必要的端口。守护可单独装配 M21。验证 I8、B07。
set(core_lock "${PROJECT_SOURCE_DIR}/core/mihomo.lock.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${core_lock}")
file(READ "${core_lock}" core_metadata)
foreach(key IN ITEMS sourceRoot relativePath sha256 version os arch go)
    string(JSON pinned_${key} GET "${core_metadata}" ${key})
endforeach()
string(JSON pinned_tag_count LENGTH "${core_metadata}" tags)
if(NOT pinned_tag_count EQUAL 1)
    message(FATAL_ERROR "Review M20 build tag constraints before changing the core lock")
endif()
string(JSON pinned_tag GET "${core_metadata}" tags 0)
configure_file(proxy-core/pinned-core.hpp.in pinned-core.hpp @ONLY)
nuclearboat_module(proxy-core PUBLIC
    nuclearboat_sdk_application_network_metrics_ports
    nuclearboat_sdk_application_activity_history_ports
    nuclearboat_sdk_application_connection_session_ports
    nuclearboat_foundation_error_codes PRIVATE Qt6::Core Qt6::Network iphlpapi
    SOURCES local-proxy-runtime.hpp local-proxy-runtime.cpp isolated-core.hpp isolated-core.cpp inspection-process.hpp inspection-process.cpp
        managed-control.hpp managed-control.cpp managed-activity-source.hpp managed-activity-source.cpp
        managed-traffic-source.hpp managed-traffic-source.cpp
        controller-channel.hpp controller-channel.cpp)
target_include_directories(nuclearboat_sdk_adapters_proxy_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
# 当前 Windows 工具链的标准链接库已包含 shell32、ole32、uuid。
nuclearboat_module(system-proxy-lease PUBLIC nuclearboat_sdk_application_connection_session_ports
    nuclearboat_foundation_diagnostics
    PRIVATE wininet crypt32 SOURCES guard-watch.hpp guard-watch.cpp guard-restore.cpp protected-journal.hpp protected-journal.cpp
         lease-transaction.hpp lease-transaction.cpp
        default-connection.hpp default-connection.cpp startup-lease-inspection.hpp startup-lease-inspection.cpp)
nuclearboat_module(local-storage PUBLIC nuclearboat_sdk_application_catalog_changes_ports
    nuclearboat_sdk_application_desktop_preferences_ports
    nuclearboat_sdk_application_activity_history_ports
    PRIVATE crypt32 bcrypt SOURCES sqlite-database-private.hpp
        sqlite-catalog-store.hpp sqlite-catalog-store.cpp
        sqlite-activity-store.hpp sqlite-activity-store.cpp
        sqlite-traffic-store.hpp sqlite-traffic-store.cpp
        selected-export-files.hpp selected-export-files.cpp
        subscription-source.hpp subscription-source.cpp
        sqlite-preference-store.hpp node-authentication.hpp node-authentication.cpp)
# 只引用 C API 声明。运行时在 System32 加载 winsqlite3.dll，不能引入套件的旧静态库。
get_filename_component(compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_path(NUCLEARBOAT_SQLITE_INCLUDE_DIR sqlite3.h
    HINTS "${compiler_bin}/../opt/include" NO_DEFAULT_PATH REQUIRED)
set(sqlite_header "${NUCLEARBOAT_SQLITE_INCLUDE_DIR}/sqlite3.h")
require_kit_directory("SQLite C header" "${sqlite_header}" "${compiler_bin}/../opt/include")
file(STRINGS "${sqlite_header}" sqlite_version_line REGEX "^#define SQLITE_VERSION +")
string(REGEX MATCH "[0-9]+[.][0-9]+[.][0-9]+" sqlite_header_version "${sqlite_version_line}")
file(APPEND "${CMAKE_BINARY_DIR}/kit.txt" "SQLite header ${sqlite_header_version} ${sqlite_header}\n")
target_include_directories(nuclearboat_sdk_adapters_local_storage SYSTEM PRIVATE
    "${NUCLEARBOAT_SQLITE_INCLUDE_DIR}")
nuclearboat_module(network-status PUBLIC nuclearboat_sdk_application_connection_session_ports
    PRIVATE Qt6::Network SOURCES network-observation.hpp network-observation.cpp platform-network.cpp)
nuclearboat_module(import-source-reader PUBLIC nuclearboat_sdk_application_catalog_changes_ports
    PRIVATE bcrypt Qt6::Network SOURCES selected-import-files.hpp selected-import-files.cpp
        https-import-reader.hpp https-import-reader-private.hpp https-import-reader.cpp)
nuclearboat_module(endpoint-probe PUBLIC nuclearboat_sdk_application_network_metrics_ports
    PRIVATE Qt6::Network iphlpapi SOURCES tcp-endpoint-probe.cpp icmp-exchange.hpp
        icmp-endpoint-probe.cpp)
