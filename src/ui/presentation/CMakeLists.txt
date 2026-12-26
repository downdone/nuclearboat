# M11 · 窗口投影只依赖四页，验证见 tests/ui/presentation 与 B01。
nuclearboat_module(view-state PUBLIC Qt6::Widgets PRIVATE
    nuclearboat_ui_pages_home nuclearboat_ui_pages_config
    nuclearboat_ui_pages_data nuclearboat_ui_pages_settings)
# M12 独占协议入口。Qt Core 只用于向界面线程投递，验证见 B04。
nuclearboat_module(sdk-client SOURCES catalog-client.hpp catalog-client.cpp import-file-selection.hpp export-file-selection.hpp PRIVATE Qt6::Core
    nuclearboat_contract_desktop_commands nuclearboat_contract_desktop_queries
    nuclearboat_contract_desktop_events)
# M11 和 M12 仅共用呈现值，不向 M11 导出协议头。
configure_file(desktop-catalog-view.hpp include/desktop-catalog-view.hpp COPYONLY)
foreach(module view_state sdk_client)
    target_include_directories(nuclearboat_ui_presentation_${module} PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/include")
endforeach()
