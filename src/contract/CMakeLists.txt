# M13、M14、M30 · 公开值和窄接口。协议只向事件公共类型依赖，见 I5。
nuclearboat_module(desktop-events HEADER_ONLY)
nuclearboat_module(desktop-commands HEADER_ONLY PUBLIC nuclearboat_contract_desktop_events)
nuclearboat_module(desktop-queries HEADER_ONLY PUBLIC nuclearboat_contract_desktop_events)
