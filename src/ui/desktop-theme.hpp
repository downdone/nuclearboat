// SYS-01、SET-04 · 仅 GUI 线程读取已确认的外观，用同一组颜色绘制样式表、图标和自绘内容。
// 深色为既有默认值。焦点、告警和上传下载的颜色独立，主题不改变行高。验证 desktop_preferences。
#pragma once

namespace nuclearboat::ui::theme {
inline thread_local bool light = false;
inline bool isLight() noexcept {
    return light;
}
inline void setLight(bool enabled) noexcept {
    light = enabled;
}

inline const char* canvas() noexcept {
    return light ? "#f3f5f8" : "#101113";
}
inline const char* sidebar() noexcept {
    return light ? "#e9edf3" : "#1c1e22";
}
inline const char* surface() noexcept {
    return light ? "#ffffff" : "#1a1c20";
}
inline const char* border() noexcept {
    return light ? "#d7dfe8" : "#31343a";
}
inline const char* text() noexcept {
    return light ? "#172436" : "#edeff2";
}
inline const char* accent() noexcept {
    return light ? "#095fb9" : "#72b1fc";
}
inline const char* secondary() noexcept {
    return light ? "#536579" : "#9ba4b1";
}
inline const char* control() noexcept {
    return light ? "#34485f" : "#c3cad3";
}
inline const char* error() noexcept {
    return light ? "#b42336" : "#ff8989";
}
inline const char* fieldIcon() noexcept {
    return light ? "#376497" : "#91abd0";
}
inline const char* icon() noexcept {
    return light ? "#35679b" : "#8ba9cf";
}
inline const char* selection() noexcept {
    return light ? "#d2e5fc" : "#293443";
}
inline const char* disabled() noexcept {
    return light ? "#748192" : "#858e9b";
}
inline const char* thumb() noexcept {
    return light ? "#b1bdcc" : "#464a50";
}
inline const char* progress() noexcept {
    return light ? "#405672" : "#bdc7d3";
}
inline const char* hover() noexcept {
    return light ? "#e8eff9" : "#272a30";
}
inline const char* grid() noexcept {
    return light ? "#d6deea" : "#34373e";
}
inline const char* editorFocus() noexcept {
    return light ? "#f1f6ff" : "#14171b";
}
inline const char* checked() noexcept {
    return light ? "#176bc6" : "#437bc4";
}
inline const char* track() noexcept {
    return light ? "#aebaca" : "#444950";
}
inline const char* marker() noexcept {
    return light ? "#e08300" : "#f4a332";
}
inline const char* timeout() noexcept {
    return light ? "#b32030" : "#ff8178";
}
inline const char* label() noexcept {
    return light ? "#506178" : "#a9b3c1";
}
inline const char* axis() noexcept {
    return light ? "#536378" : "#a8b0bc";
}
inline const char* hint() noexcept {
    return light ? "#58677a" : "#a8b1bf";
}
inline const char* value() noexcept {
    return light ? "#4b6078" : "#b7c4d3";
}
inline const char* tabText() noexcept {
    return light ? "#075cad" : "#9ccbff";
}
inline const char* tabLabel() noexcept {
    return light ? "#374e68" : "#c4cbd5";
}
inline const char* missing() noexcept {
    return light ? "#778aa2" : "#59616e";
}
inline const char* handle() noexcept {
    return light ? "#78889e" : "#68717e";
}
inline const char* upload() noexcept {
    return light ? "#1267bd" : "#62afff";
}
inline const char* gap() noexcept {
    return light ? "#985200" : "#ffb05c";
}
inline const char* download() noexcept {
    return light ? "#06765d" : "#54d7b2";
}
inline const char* success() noexcept {
    return light ? "#087555" : "#52c99a";
}
inline const char* switchOff() noexcept {
    return light ? "#afbacc" : "#505156";
}
inline const char* switchOn() noexcept {
    return light ? "#206ec4" : "#4276b9";
}
inline const char* power() noexcept {
    return light ? "#176bc6" : "#347acb";
}
inline const char* highlight() noexcept {
    return light ? "#c4dfff" : "#31547d";
}
inline const char* tabHover() noexcept {
    return light ? "#e6effd" : "#314056";
}
inline const char* activeRow() noexcept {
    return light ? "#dfeafa" : "#2a2d32";
}
inline const char* tab() noexcept {
    return light ? "#ffffff" : "#24272e";
}
inline const char* activeTab() noexcept {
    return light ? "#d8eaff" : "#213a57";
}
inline const char* outline() noexcept {
    return light ? "#6a7c93" : "#89919b";
}
inline const char* star() noexcept {
    return light ? "#9c6000" : "#ffc071";
}
inline const char* knob() noexcept {
    return light ? "#ffffff" : "#ffffff";
}
} // namespace nuclearboat::ui::theme
