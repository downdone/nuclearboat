// M11 · ui/presentation/view-state · SYS-01、SYS-03　按窗口管理导航，只接收已转译的确认值。
// 验证　tests/ui/presentation/view-state/view-state.unit-tests.cpp
#pragma once

#include "desktop-catalog-view.hpp"

#include <functional>
#include <memory>

class QWidget;

namespace nuclearboat::ui::presentation {
class ViewState final {
public:
    // 由宿主在 GUI 线程创建与释放，窗口只在宿主确认本次退出后关闭。
    explicit ViewState(std::function<void()> requestClose);
    ~ViewState();
    void show();
    void allowClose();
    void setCloseRetry(std::function<void()> retry);
    void setCloseFailure(bool failed);
    // 补同步、协议错误和未确认故障时须撤回依赖断开事实的操作。
    void setDisconnectedConfirmed(bool confirmed);
    // GUI 线程绑定界面动作。受理、快照及终态由 M12 转译，窗口不重发写请求。
    void bindCatalog(CatalogActions actions);
    void presentCatalog(CatalogView state);
    [[nodiscard]] QWidget* window() const;

private:
    class Navigation;
    std::unique_ptr<Navigation> navigation_;
};
} // namespace nuclearboat::ui::presentation
