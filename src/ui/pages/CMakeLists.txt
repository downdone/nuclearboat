# M01–M04 · 页面只组合容器，验证见 tests/ui/pages 与 B02。
nuclearboat_module(home PUBLIC Qt6::Widgets PRIVATE
    nuclearboat_ui_containers_desktop_shell nuclearboat_ui_containers_connection_controls
    nuclearboat_ui_containers_grouped_list nuclearboat_ui_containers_form_fields
    nuclearboat_ui_containers_form_dialog)
nuclearboat_module(config PUBLIC Qt6::Widgets PRIVATE nuclearboat_ui_containers_grouped_list)
nuclearboat_module(data PUBLIC Qt6::Widgets PRIVATE nuclearboat_ui_containers_grouped_list)
nuclearboat_module(settings PUBLIC Qt6::Widgets PRIVATE nuclearboat_ui_containers_grouped_list
    nuclearboat_ui_containers_desktop_shell)

# 资料只在编译时取自仓库。文档变更必须使构建系统更新嵌入的副本。
function(read_reference variable path)
    set(source "${PROJECT_SOURCE_DIR}/${path}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" content)
    string(FIND "${content}" ")nbdoc\"" delimiter)
    if(NOT delimiter EQUAL -1)
        message(FATAL_ERROR "Reference contains raw string terminator: ${source}")
    endif()
    set(${variable} "${content}" PARENT_SCOPE)
endfunction()
read_reference(feature_baseline docs/product/desktop-feature-baseline.md)
read_reference(visual_guide design/vi-spec.md)
read_reference(reference_analysis design/reference.md)
read_reference(feature_baseline_english src/ui/pages/settings/desktop-feature-baseline.en.md)
read_reference(visual_guide_english src/ui/pages/settings/vi-spec.en.md)
read_reference(reference_analysis_english src/ui/pages/settings/reference.en.md)
configure_file(settings/desktop-references.hpp.in embedded/desktop-references.hpp @ONLY)
target_include_directories(nuclearboat_ui_pages_settings PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/embedded")

# 四页共享的正文所有权类型，单独导出，避免把整个页面层加入搜索路径。
configure_file(page-content.hpp include/page-content.hpp COPYONLY)
# 单选页只在 M03、M04 内部使用，不向呈现层公开其容器依赖。
configure_file(single-choice-page.hpp choices/single-choice-page.hpp COPYONLY)
foreach(page IN ITEMS data settings)
    target_include_directories(nuclearboat_ui_pages_${page} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/choices")
endforeach()
foreach(page IN ITEMS home config data settings)
    target_include_directories(nuclearboat_ui_pages_${page} PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/include")
endforeach()
