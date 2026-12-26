// 桌面文案只由 GUI 线程按已确认偏好切换。验证 U11、桌面语言往返验收。
#pragma once

namespace nuclearboat::ui {
inline thread_local bool englishEnabled = false;
inline bool usesEnglish() noexcept {
    return englishEnabled;
}
inline void setEnglish(bool value) noexcept {
    englishEnabled = value;
}
inline const char* uiText(const char* chinese, const char* english) noexcept {
    return usesEnglish() ? english : chinese;
}
} // namespace nuclearboat::ui
