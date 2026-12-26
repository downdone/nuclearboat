# M05–M08、M34 · 只使用组件，不链接兄弟容器。验证见 tests/ui/containers 与 B03。
nuclearboat_module(desktop-shell SOURCES window-frame.cpp window-frame.hpp reference-reader.cpp reference-reader.hpp PUBLIC Qt6::Widgets PRIVATE nuclearboat_ui_components_input_controls)
nuclearboat_module(connection-controls PUBLIC Qt6::Widgets PRIVATE
    nuclearboat_ui_components_list_row nuclearboat_ui_components_input_controls)
nuclearboat_module(grouped-list SOURCES node-list.hpp node-list.cpp
    node-tree-model.hpp node-tree-model.cpp
    node-accessibility.hpp node-accessibility.cpp
    PUBLIC Qt6::Widgets PRIVATE
    nuclearboat_ui_components_list_row nuclearboat_ui_components_input_controls)
nuclearboat_module(form-dialog PUBLIC Qt6::Widgets PRIVATE nuclearboat_ui_components_input_controls)
nuclearboat_module(form-fields SOURCES vless-fields.hpp vless-fields.cpp PUBLIC Qt6::Widgets PRIVATE nuclearboat_ui_components_input_controls)
