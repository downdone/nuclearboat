// M11 · ui/presentation/view-state · SYS-01、SYS-03　按窗口管理导航，只接收已转译的确认值。
// 验证　tests/ui/presentation/view-state/view-state.unit-tests.cpp
#include "view-state.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"
#include <QLocale>
#include <QStringList>

#include "config.hpp"
#include "data.hpp"
#include "home.hpp"
#include "settings.hpp"

#include <QWidget>

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <utility>
#include <variant>

namespace nuclearboat::ui::presentation {
using pages::DataEntry;
using pages::DemoConflictChoice;
using pages::NodeEditorStart;
using pages::RootPage;
using pages::SettingsEntry;
namespace {
struct PasswordBinding {
    pages::PasswordPageProtocol page;
    PasswordViewProtocol view;
    const char* name;
};
constexpr std::array passwordBindings{
    PasswordBinding{pages::PasswordPageProtocol::Http, PasswordViewProtocol::Http, "HTTP"},
    PasswordBinding{pages::PasswordPageProtocol::Socks5, PasswordViewProtocol::Socks5, "SOCKS5"},
    PasswordBinding{pages::PasswordPageProtocol::ShadowsocksAes128Gcm,
                    PasswordViewProtocol::ShadowsocksAes128Gcm, "Shadowsocks"},
    PasswordBinding{pages::PasswordPageProtocol::TrojanTls, PasswordViewProtocol::TrojanTls,
                    "Trojan"}};

// 方法页可从首页和设置进入，失败提示只属于发起保存的那个入口。
struct ProbeMethodOrigin {
    RootPage root;
};
constexpr std::array probeMethods{std::pair{ProbeChoice::Tcp, pages::LatencyMethod::Tcp},
                                  std::pair{ProbeChoice::Http, pages::LatencyMethod::Http},
                                  std::pair{ProbeChoice::Icmp, pages::LatencyMethod::Icmp}};

// 双向映射共用一份，页面枚举与展示协议无需保持相同的整数顺序。
constexpr std::array retentionOptions{
    std::pair{RetentionChoice::Off, pages::LogRetention::Off},
    std::pair{RetentionChoice::Hours24, pages::LogRetention::Hours24},
    std::pair{RetentionChoice::Days7, pages::LogRetention::Days7},
    std::pair{RetentionChoice::Days30, pages::LogRetention::Days30}};

// 同一绑定决定标题、读取字段和命令目标，避免相邻两个更新项错写。
struct UpdatePreference {
    SettingsEntry entry;
    UpdateTarget target;
    UpdateFrequency PreferenceView::* value;
};
constexpr UpdatePreference profileUpdates{SettingsEntry::ProfileUpdate, UpdateTarget::Profiles,
                                          &PreferenceView::profileUpdate};
constexpr UpdatePreference subscriptionUpdates{SettingsEntry::SubscriptionUpdate,
                                               UpdateTarget::Subscriptions,
                                               &PreferenceView::subscriptionUpdate};
constexpr UpdatePreference regionUpdates{SettingsEntry::RegionDatabaseUpdate,
                                         UpdateTarget::RegionDatabase,
                                         &PreferenceView::regionDatabaseUpdate};

QString predictionText(PredictedAction action) {
    switch (action) {
    case PredictedAction::Proxy:
        return uiText("代理", "Proxy");
    case PredictedAction::Direct:
        return uiText("直连", "Direct");
    case PredictedAction::Reject:
        return uiText("拒绝", "Reject");
    case PredictedAction::Unknown:
        return uiText("无法判定", "Undetermined");
    }
    return {};
}

QString predictionSummary(const std::string& name, const RoutePredictionView& result) {
    QStringList lines{QString::fromStdString(name)};
    if (result.ruleLine) {
        lines << QString::fromStdString(result.host)
              << QString(uiText("命中第 %1 行 · %2", "Rule %1 · %2"))
                     .arg(result.ruleLine)
                     .arg(predictionText(result.matched));
        if (result.mode == RouteViewMode::Profile)
            lines << uiText("路由 · 配置", "Routing · Profile");
        else
            lines << QString(uiText("模式覆盖 · %1", "Override · %1"))
                         .arg(predictionText(result.effective));
        lines << QString(uiText("预测结果 · %1", "Result · %1"))
                     .arg(predictionText(result.effective));
    } else {
        lines << predictionText(PredictedAction::Unknown);
    }
    lines << QString(uiText("目录 %1 · 运行 %2", "Catalog %1 · Runtime %2"))
                 .arg(result.catalogRevision)
                 .arg(result.runtimeRevision);
    return lines.join('\n');
}

pages::UpdateInterval displayInterval(UpdateFrequency frequency) {
    switch (frequency) {
    case UpdateFrequency::Manual:
        return pages::UpdateInterval::Manual;
    case UpdateFrequency::Hours6:
        return pages::UpdateInterval::Hours6;
    case UpdateFrequency::Daily:
        return pages::UpdateInterval::Daily;
    case UpdateFrequency::Weekly:
        return pages::UpdateInterval::Weekly;
    }
    return pages::UpdateInterval::Manual;
}
} // namespace

class ViewState::Navigation {
public:
    explicit Navigation(std::function<void()> requestClose)
        : desktop([this](RootPage page) { select(page); },
                  [this, close = std::move(requestClose)] {
                      closing_ = true;
                      cancelActivity();
                      cancelRuleTest();
                      retest_.reset();
                      pendingExportCount_.reset();
                      cancelSubscription();
                      cancelProfile();
                      cancelDemoList();
                      cancelDetails();
                      desktop.dismissSubscriptionName();
                      desktop.dismissConfirmation();
                      discardPreview();
                      ++generation_;
                      actions_ = {};
                      if (close)
                          close();
                  }) {
        select(RootPage::Home);
    }

    ~Navigation() {
        cancelActivity();
        cancelRuleTest();
        cancelSubscription();
        cancelProfile();
        cancelDemoList();
        cancelDetails();
        desktop.dismissConfirmation();
    }

    void setDisconnectedConfirmed(bool confirmed) {
        if (disconnected_ == confirmed) {
            return;
        }
        disconnected_ = confirmed;
        desktop.dismissInterruption();
        desktop.dismissNodeClear();
        desktop.dismissSubscriptionName();
        cancelRuleTest();
        retest_.reset();
        if (closing_)
            return;
        if (routingPage() && catalog_.routingAvailable)
            return refreshRouting();
        if (!confirmed || onlineEditor_) {
            pendingExportCount_.reset();
            const bool submitted =
                onlineEditor_ && subscription_ && subscription_->stage == Stage::Committing;
            if (!submitted)
                cancelSubscription();
            cancelProfile();
            cancelDemoList();
            if (!submitted)
                desktop.dismissConfirmation();
            discardPreview();
        }
        refresh();
    }

    void bindCatalog(CatalogActions actions) {
        cancelActivity();
        desktop.dismissInterruption();
        cancelRuleTest();
        retest_.reset();
        desktop.dismissSubscriptionName();
        if (onlineEditor_ && stage_ != Stage::Committing)
            select(RootPage::Home);
        if (showingConnection_)
            desktop.dismissConfirmation();
        cancelSubscription();
        cancelProfile();
        cancelDemoList();
        awaitingDemoResult_ = false;
        pendingExportCount_.reset();
        cancelDetails();
        actions_ = std::move(actions);
        if (body_ == Body::Data || body_ == Body::Activity)
            showData(dataAnchor_);
        if (body_ == Body::Config)
            showConfig();
        if (routingPage())
            refreshRouting();
        refresh();
    }

    void presentCatalog(CatalogView state) {
        if (closing_) {
            // 仍投影运行事实。迟到的写入结果不能重新打开预览或重新授予编辑。
            catalog_ = std::move(state);
            if (body_ == Body::Nodes)
                presentNodes();
            return;
        }
        // 成功通知只属于本窗刚确认的写入。相同四项统计可以来自两次独立操作。
        const auto demoResult = std::exchange(state.demoListResult, {});
        const auto exported = std::exchange(state.exportedList, {});
        const bool changed = state.catalogRevision != catalog_.catalogRevision ||
                             state.runtimeRevision != catalog_.runtimeRevision;
        if (catalog_.interruption &&
            (changed || state.interruption != catalog_.interruption || !state.canToggleConnection ||
             state.selected != catalog_.selected || !state.available || state.busy ||
             state.connection || state.connectionGeneration || !sameNodeScope(state)))
            desktop.dismissInterruption();
        // 同名出口和同版本的新实例也会使确认失效，不能只比较显示文字。
        if (state.clearScope != catalog_.clearScope || state.selected != catalog_.selected ||
            (body_ == Body::Data && catalog_.clearScope && !sameNodeScope(state)))
            desktop.dismissNodeClear();
        const bool connectionChanged =
            state.connectionGeneration != catalog_.connectionGeneration ||
            bool(state.connection) != bool(catalog_.connection) ||
            (state.connection &&
             (state.selected != catalog_.selected ||
              state.connection->activeNodeId != catalog_.connection->activeNodeId ||
              state.connection->active != catalog_.connection->active ||
              state.connection->route != catalog_.connection->route));
        const bool previousChanged =
            state.connection && catalog_.connection &&
            state.connection->previousNodeId != catalog_.connection->previousNodeId;
        if (showingConnection_ && catalog_.canPauseConnection &&
            (changed || !state.canPauseConnection))
            desktop.revokeConnectionSwitch();
        if (body_ == Body::Data && (exportEnabled_ || pendingExportCount_) &&
            (changed || !state.available || !sameNodeScope(state))) {
            pendingExportCount_.reset();
            desktop.dismissConfirmation();
        }
        if (changed || !state.available || state.busy)
            leaveListEditing();
        const bool routingChanged =
            changed || connectionChanged || catalog_.routing != state.routing ||
            (catalog_.routing.fallback &&
             (state.selected != catalog_.selected || !sameNodeScope(state))) ||
            catalog_.busy != state.busy || catalog_.available != state.available;
        if (state.groups != catalog_.groups || state.measurementPending || connectionChanged ||
            (actions_.deleteSubscription &&
             (changed || state.busy || state.disconnecting ||
              state.subscriptionRemovals != catalog_.subscriptionRemovals ||
              state.clearScope != catalog_.clearScope || state.selected != catalog_.selected ||
              (body_ == Body::Nodes && catalog_.clearScope && !sameNodeScope(state)))) ||
            state.canRefreshSubscription != catalog_.canRefreshSubscription)
            desktop.dismissSubscriptionName();
        const bool profilesChanged = catalog_.profiles != state.profiles;
        const bool preferenceChanged = catalog_.preferences != state.preferences;
        const bool activityChanged = catalog_.activityInstance != state.activityInstance;
        const bool preferencePageChanged =
            preferenceChanged || catalog_.canChangePreferences != state.canChangePreferences;
        catalog_ = std::move(state);
        if (ruleTest_ &&
            (changed || profilesChanged || connectionChanged || routingChanged || !canTestRules()))
            cancelRuleTest();
        // 预览查询会发布同版本的忙碌状态。只撤下失效对象或与本轮查询无关的占用。
        if (subscription_ && subscription_->stage != Stage::Committing &&
            (changed || catalog_.offline() ||
             (subscription_->replacement ? connectionChanged || !replacementCurrent()
              : onlineEditor_
                  ? connectionChanged || (!catalog_.busy && !onlineSubscriptionAuthorized())
                  : !catalog_.available) ||
             (catalog_.busy && subscription_->stage != Stage::Previewing)))
            cancelSubscription();
        if (profile_ && (changed || profilesChanged || !catalog_.available ||
                         (catalog_.offline() && profile_->source == ProfileSource::Url) ||
                         (catalog_.busy && profile_->stage != Stage::Previewing)))
            cancelProfile();
        // 只接受冻结快照中的偏好。受理、超时和写失败都不能改变显示语言。
        if (preferenceChanged && catalog_.preferences) {
            const auto choice = catalog_.preferences->language;
            const bool english = choice == LanguageChoice::English ||
                                 (choice == LanguageChoice::Default &&
                                  QLocale::system().language() != QLocale::Chinese);
            const bool light = catalog_.preferences->lightMode;
            if (usesEnglish() != english || theme::isLight() != light) {
                theme::setLight(light);
                setEnglish(english);
                desktop.retranslate();
                if (body_ == Body::Empty || body_ == Body::Other || body_ == Body::Config) {
                    switchBody(Body::Other);
                    select(root_);
                } else if (body_ == Body::About) {
                    showAbout({});
                } else if (body_ == Body::Reference) {
                    showReference(topic_);
                } else if (routingPage()) {
                    refreshRouting();
                }
            }
        }
        if ((profilesChanged || changed) && body_ == Body::Config)
            showConfig();
        if ((preferenceChanged || activityChanged) &&
            (body_ == Body::Data || body_ == Body::Activity))
            showData(dataAnchor_);
        else if (preferencePageChanged && body_ == Body::LogRetention)
            showLogRetention();
        else if (preferencePageChanged && body_ == Body::ProbeMethod)
            showProbeMethod();
        if (preferencePageChanged &&
            (body_ == Body::Settings || body_ == Body::Language || body_ == Body::Frequency)) {
            if (body_ == Body::Language && catalog_.preferences)
                showLanguage();
            else if (body_ == Body::Frequency && catalog_.preferences)
                showFrequency(frequency_);
            else
                showSettings(catalog_.preferences ? settingsAnchor_ : std::nullopt);
        }
        if (body_ == Body::Settings || body_ == Body::Language || body_ == Body::Frequency)
            showPreferenceFeedback();
        if (catalog_.routingAvailable &&
            ((routingPage() && routingChanged) ||
             (body_ == Body::Groups && !catalog_.routing.groupsAvailable))) {
            refreshRouting();
            return;
        }
        if (editing_ && (changed || !catalog_.available) && stage_ != Stage::Committing) {
            editing_.reset();
            select(RootPage::Home);
            return;
        }
        // 在线表单不借用断开后的通用写入权。提交后仍等原请求的结果或核查事实。
        if (onlineEditor_ && !catalog_.busy &&
            (!subscription_ || subscription_->stage != Stage::Committing) &&
            (onlineEditor_ != onlineEditorStart() ||
             (stage_ != Stage::Committing && (connectionChanged || changed)))) {
            if (stage_ == Stage::Committing)
                stage_ = Stage::Idle;
            select(RootPage::Home);
            return;
        }
        if (!catalog_.busy &&
            (catalog_.error.empty() || (!catalog_.available && !catalog_.connection))) {
            feedbackOwner_.reset();
        }
        if (detailsTarget_ && (changed || previousChanged || connectionChanged ||
                               !canSelectOnline() || !findNode(*detailsTarget_))) {
            detailsTarget_.reset();
            desktop.revokeConnectionSwitch();
        }
        if ((!catalog_.available && !catalog_.connection) || (changed && !showingConnection_) ||
            catalog_.busy || connectionChanged || (showingConnection_ && !catalog_.connection) ||
            (stage_ == Stage::Confirming && !catalog_.previewName)) {
            cancelDemoList();
            cancelDetails();
            // 只撤下过期展示。版本校验和候选释放仍由 M12 完成。
            if (!profile_ && !subscription_)
                desktop.dismissConfirmation();
            if (stage_ == Stage::Confirming) {
                stage_ = Stage::Idle;
            }
        }
        if (!catalog_.busy) {
            if (stage_ == Stage::Committing) {
                stage_ = Stage::Idle;
                if (body_ == Body::Editor && (catalog_.available || onlineEditor_) &&
                    !catalog_.previewName && catalog_.error.empty()) {
                    select(RootPage::Home);
                    return;
                }
            } else if (stage_ == Stage::Previewing) {
                if (body_ == Body::Editor && editorAuthorized() && catalog_.previewName &&
                    catalog_.error.empty() && !changed) {
                    stage_ = Stage::Confirming;
                    // 编辑页的保存即确认。只核销刚取得的同版令牌，不再弹出新增确认。
                    if (editing_) {
                        finishPreview(true);
                        return;
                    }
                    desktop.previewNode(QString::fromStdString(*catalog_.previewName),
                                        [this](bool accepted) { finishPreview(accepted); });
                } else if (catalog_.previewName) {
                    discardPreview();
                } else {
                    stage_ = Stage::Idle;
                }
            }
        }
        std::erase_if(groupExpansion_, [&](const auto& entry) {
            return std::ranges::find(catalog_.groups, entry.first, &CatalogGroupView::id) ==
                   catalog_.groups.end();
        });
        if (catalog_.nodes.empty() && catalog_.groups.empty()) {
            // 即使仍在数据页，后续导入也不能恢复已清空目录的行焦点。
            homePosition_.reset();
            if (dataAnchor_ == DataEntry::ClearNodes)
                dataAnchor_.reset();
            query_.clear();
            favoritesOnly_ = false;
            expanded_ = true;
        }
        if (subscription_ && subscription_->stage == Stage::Committing && !catalog_.busy) {
            const bool saved = subscriptionSaved();
            onlineSubscriptionCancelled_ = onlineEditor_ && catalog_.subscriptionCancelled;
            auto remark = std::move(subscription_->quickRemark);
            subscription_.reset();
            desktop.dismissConfirmation();
            if (saved || (onlineEditor_ && onlineEditor_ != onlineEditorStart())) {
                select(RootPage::Home);
                return;
            }
            // 普通编辑页仍在原位置。快速入口离开摘要后仅恢复备注，不能重放网址。
            if (body_ == Body::Empty && catalog_.groups.empty() && catalog_.nodes.empty() &&
                canPreviewSubscription())
                openSubscription(std::move(remark));
        }
        refresh();
        if (retest_ && !catalog_.busy) {
            // 仅确认的本次模式切换可触发一次复测，换文件、切页或断开都不补发。
            const auto prior = std::exchange(retest_, {});
            if (body_ == Body::Config && catalog_.error.empty() && canTestRules() &&
                prior->profileId == activeProfileId() &&
                prior->catalog == catalog_.catalogRevision &&
                prior->runtime + 1 == catalog_.runtimeRevision &&
                prior->generation == catalog_.connectionGeneration &&
                std::ranges::any_of(catalog_.routing.choices, [](const auto& row) {
                    return row.selected && row.mode == RouteViewMode::Profile;
                }))
                openRuleTest(prior->host);
        }
        if (exported) {
            const auto expected = std::exchange(pendingExportCount_, {});
            if (body_ == Body::Data && canExportNodeList() && catalog_.error.empty() &&
                expected == exported->count)
                desktop.showExportedNodeList(exported->count, exported->bytes);
        } else if (!catalog_.busy && !catalog_.error.empty()) {
            pendingExportCount_.reset();
        }
        if (awaitingDemoResult_ && demoResult && !closing_) {
            awaitingDemoResult_ = false;
            (void)desktop.showDemoListSummary(demoSummary(*demoResult));
        } else if (!catalog_.busy && (!catalog_.available || !catalog_.error.empty())) {
            awaitingDemoResult_ = false;
        }
    }

    pages::DesktopPages desktop;

private:
    enum class Stage { Idle, Previewing, Confirming, Committing };
    // 子页保留进入时的根页。再次进入同一页面也必须换代，排队中的旧动作不能借新页提交。
    enum class Body {
        Other,
        Settings,
        Language,
        ProbeMethod,
        Frequency,
        About,
        Reference,
        Empty,
        Config,
        Data,
        Activity,
        LogRetention,
        Nodes,
        Editor,
        Routing,
        Scenes,
        SceneMode,
        Groups
    };

    template <class Action> auto onCurrentBody(Action action) {
        return [this, generation = generation_, action = std::move(action)](auto... args) {
            if (generation_ == generation) {
                action(std::move(args)...);
            }
        };
    }

    void leaveListEditing() {
        listEditing_ = false;
        markedNodes_.clear();
    }

    void switchBody(Body body) {
        if (body != Body::Activity)
            cancelActivity();
        cancelRuleTest();
        if (body != Body::Config)
            retest_.reset();
        leaveListEditing();
        cancelSubscription();
        cancelProfile();
        cancelDemoList();
        cancelDetails();
        ++generation_;
        body_ = body;
        if (body != Body::Data)
            pendingExportCount_.reset();
        if (body != Body::Editor) {
            editing_.reset();
            onlineEditor_.reset();
            onlineSubscriptionCancelled_ = false;
        }
    }

    void rememberPosition() {
        if (body_ == Body::Nodes) {
            homePosition_ = desktop.position();
        }
    }

    bool canChangeRoute() const {
        return catalog_.routingAvailable && catalog_.routing.canChangeMode &&
               !catalog_.routing.changingMode && actions_.setRouteMode && canChangeProfile();
    }

    void showRoutingFeedback() {
        if (catalog_.routing.changingFallback)
            return desktop.setProgress(
                catalog_.error.empty()
                    ? QString::fromUtf8(uiText("正在保存回退设置", "Saving fallback settings"))
                    : QString::fromStdString(catalog_.error));
        if (catalog_.routing.changingMode)
            return desktop.setProgress(
                catalog_.error.empty()
                    ? QString::fromUtf8(uiText("正在切换路由", "Switching routing mode"))
                    : QString::fromStdString(catalog_.error));
        desktop.setFeedback(
            feedbackOwner_ == RootPage::Home ? QString::fromStdString(catalog_.error) : QString{});
    }

    bool routingPage() const {
        return body_ == Body::Routing || body_ == Body::Scenes || body_ == Body::SceneMode ||
               body_ == Body::Groups;
    }

    void refreshRouting() {
        if (body_ == Body::SceneMode)
            return openScenes(sceneEditor_);
        if (body_ == Body::Scenes)
            return openScenes();
        if (body_ == Body::Groups && catalog_.routing.groupsAvailable)
            return openFallbackGroups();
        openRouting(false, fallbackFocus_);
    }

    bool canSetScene() const {
        return canChangeRoute() && actions_.selectScene && actions_.setSceneMode;
    }

    const SceneView* selectedScene() const {
        const auto& scenes = catalog_.routing.scenes;
        const auto found = std::ranges::find(scenes, true, &SceneView::selected);
        return found == scenes.end() ? nullptr : &*found;
    }

    void openScenes(std::optional<SceneViewId> edit = {}, std::optional<SceneViewId> restore = {}) {
        const auto& scenes = catalog_.routing.scenes;
        if (scenes.empty())
            return openRouting();
        const auto catalog = catalog_.catalogRevision;
        const auto runtime = catalog_.runtimeRevision;
        const auto current = [this, catalog, runtime] {
            return canSetScene() && catalog_.catalogRevision == catalog &&
                   catalog_.runtimeRevision == runtime;
        };
        std::vector<pages::RoutingChoice> choices;
        const auto& modes = catalog_.routing.choices;
        if (edit) {
            const auto scene = std::ranges::find(scenes, *edit, &SceneView::id);
            if (scene == scenes.end())
                return openScenes();
            switchBody(Body::SceneMode);
            sceneEditor_ = *edit;
            for (const auto& mode : modes) {
                if (!mode.mode)
                    continue;
                const bool mapped = scene->mode == *mode.mode;
                pages::RoutingChoice choice{QString::fromStdString(mode.name), mapped,
                                            mapped && scene->selected && mode.effective};
                if (!mapped && canSetScene())
                    choice.choose = onCurrentBody(
                        [this, id = *edit, mode = *mode.mode, catalog, runtime, current] {
                            if (!current())
                                return;
                            feedbackOwner_ = RootPage::Home;
                            auto set = actions_.setSceneMode;
                            set(id, mode, catalog, runtime);
                        });
                choices.push_back(std::move(choice));
            }
            desktop.present(pages::HomePage::sceneRouting(
                onCurrentBody([this, edit] { openScenes({}, edit); }), std::move(choices),
                QString::fromStdString(scene->name)));
        } else {
            switchBody(Body::Scenes);
            int editRow = -1;
            for (const auto& scene : scenes) {
                const auto policy = std::ranges::find(modes, scene.mode, &RouteChoiceView::mode);
                if (policy == modes.end())
                    continue;
                pages::RoutingChoice choice{QString::fromStdString(scene.name), scene.selected,
                                            scene.selected && policy->effective};
                choice.value = QString::fromStdString(policy->name);
                if (canSetScene()) {
                    if (!scene.selected)
                        choice.choose =
                            onCurrentBody([this, id = scene.id, catalog, runtime, current] {
                                if (!current())
                                    return;
                                feedbackOwner_ = RootPage::Home;
                                auto select = actions_.selectScene;
                                select(id, catalog, runtime);
                            });
                    choice.edit = onCurrentBody([this, id = scene.id] { openScenes(id); });
                }
                if (scene.id == restore)
                    editRow = static_cast<int>(choices.size());
                choices.push_back(std::move(choice));
            }
            desktop.present(pages::HomePage::sceneRouting(
                onCurrentBody([this] { openRouting(true); }), std::move(choices), {}, editRow));
        }
        showRoutingFeedback();
    }

    bool hasFallback() const {
        return catalog_.routing.fallback.has_value() && !catalog_.routing.showLayout &&
               actions_.setFallbackPolicy;
    }

    bool canChangeFallback(bool enable) const {
        return hasFallback() && catalog_.routing.canChangeFallback &&
               !catalog_.routing.changingFallback && !catalog_.routing.changingMode &&
               canChangeProfile() &&
               (!enable || (catalog_.selected && findNode(*catalog_.selected)));
    }

    std::function<void()> fallbackAction(bool enable, std::optional<std::uint64_t> group = {}) {
        if (!canChangeFallback(enable))
            return {};
        return onCurrentBody([this, enable, group, catalog = catalog_.catalogRevision,
                              runtime = catalog_.runtimeRevision] {
            if (!canChangeFallback(enable) || catalog_.catalogRevision != catalog ||
                catalog_.runtimeRevision != runtime ||
                (body_ == Body::Groups && !catalog_.routing.groupsAvailable))
                return;
            fallbackFocus_ = body_ == Body::Routing ? 0 : 1;
            feedbackOwner_ = RootPage::Home;
            auto request = actions_.setFallbackPolicy;
            request(enable, group, catalog, runtime);
        });
    }

    void openFallbackGroups() {
        if (!catalog_.routing.groupsAvailable)
            return;
        switchBody(Body::Groups);
        if (!hasFallback()) {
            desktop.present(pages::HomePage::groups(onCurrentBody([this] { openRouting(); })));
            return;
        }
        std::vector<pages::RoutingChoice> choices;
        auto add = [&](QString name, std::optional<std::uint64_t> group) {
            pages::RoutingChoice row{std::move(name), catalog_.routing.fallbackGroupId == group,
                                     false};
            if (!row.selected)
                row.choose = fallbackAction(true, group);
            choices.push_back(std::move(row));
        };
        add(uiText("当前节点所在分组", "Current node’s group"), {});
        std::set<std::uint64_t> populated;
        for (const auto& node : catalog_.nodes)
            if (node.groupId)
                populated.insert(node.groupId);
        for (const auto& group : catalog_.groups)
            if (populated.erase(group.id))
                add(groupLabel(group), group.id);
        desktop.present(pages::HomePage::groups(onCurrentBody([this] { openRouting(false, 1); }),
                                                std::move(choices)));
        showRoutingFeedback();
    }

    void openRouting(bool focusScene = false, int fallbackFocus = -1) {
        if (!catalog_.routingAvailable) {
            return;
        }
        rememberPosition();
        switchBody(Body::Routing);
        fallbackFocus_ = fallbackFocus;
        std::vector<pages::RoutingChoice> choices;
        for (const auto& option : catalog_.routing.choices) {
            pages::RoutingChoice choice{QString::fromStdString(option.name), option.selected,
                                        option.effective};
            if (!option.selected && canChangeRoute() &&
                (option.mode == RouteViewMode::Profile || option.mode == RouteViewMode::Proxy ||
                 option.mode == RouteViewMode::Direct)) {
                choice.choose =
                    onCurrentBody([this, mode = *option.mode, catalog = catalog_.catalogRevision,
                                   runtime = catalog_.runtimeRevision] {
                        if (!canChangeRoute() || catalog_.catalogRevision != catalog ||
                            catalog_.runtimeRevision != runtime)
                            return;
                        feedbackOwner_ = RootPage::Home;
                        fallbackFocus_ = -1;
                        auto request = actions_.setRouteMode;
                        request(mode, catalog, runtime);
                    });
            }
            choices.push_back(std::move(choice));
        }
        if (!catalog_.routing.scenes.empty()) {
            const auto* selected = selectedScene();
            pages::RoutingChoice scene{uiText("场景", "Scene"), selected != nullptr, false};
            scene.opensPage = true;
            if (selected)
                scene.value = QString::fromStdString(selected->name);
            if (canSetScene())
                scene.choose = onCurrentBody([this] { openScenes(); });
            choices.push_back(std::move(scene));
        }
        std::function<void()> openGroups;
        const auto& routing = catalog_.routing;
        if (routing.groupsAvailable && !hasFallback())
            openGroups = onCurrentBody([this] { openFallbackGroups(); });
        auto page = pages::HomePage::routing(onCurrentBody([this] {
                                                 select(RootPage::Home);
                                                 desktop.focusRouting();
                                             }),
                                             std::move(openGroups), std::move(choices),
                                             hasFallback() ? std::nullopt : routing.fallback,
                                             routing.showLayout, focusScene);
        if (hasFallback()) {
            pages::FallbackActions policy;
            policy.enabled = *routing.fallback;
            policy.focusRow = fallbackFocus;
            policy.toggle = fallbackAction(!policy.enabled);
            if (routing.groupsAvailable) {
                if (!routing.fallbackGroupId)
                    policy.scope = uiText("当前节点所在分组", "Current node’s group");
                else {
                    const auto group = std::ranges::find(catalog_.groups, *routing.fallbackGroupId,
                                                         &CatalogGroupView::id);
                    if (group != catalog_.groups.end())
                        policy.scope = groupLabel(*group);
                }
                if (canChangeFallback(true))
                    policy.openScope = onCurrentBody([this] { openFallbackGroups(); });
            }
            page = pages::HomePage::withFallback(std::move(page), std::move(policy));
        }
        desktop.present(std::move(page));
        showRoutingFeedback();
    }

    [[nodiscard]] bool catalogReady() const {
        return !closing_ && catalog_.available && !catalog_.busy && stage_ == Stage::Idle;
    }

    [[nodiscard]] bool canWrite() const { return disconnected_ && catalogReady(); }

    [[nodiscard]] bool onlineAppendAuthorized() const {
        return !closing_ && !disconnected_ && !catalog_.offline() && !listEditing_ &&
               catalog_.connection && catalog_.connectionGeneration &&
               catalog_.canAppendHttpOnline && actions_.preview && actions_.confirm &&
               actions_.discard;
    }

    [[nodiscard]] bool onlineSubscriptionAuthorized() const {
        return !closing_ && !disconnected_ && !catalog_.offline() && !listEditing_ &&
               catalog_.connection && catalog_.connectionGeneration &&
               catalog_.canAppendSubscriptionOnline && actions_.prepareSubscription &&
               actions_.resolveSubscription;
    }

    [[nodiscard]] std::optional<NodeEditorStart> onlineEditorStart() const {
        if (onlineSubscriptionAuthorized())
            return onlineAppendAuthorized() ? NodeEditorStart::OnlineSubscriptionAndHttp
                                            : NodeEditorStart::OnlineSubscription;
        if (onlineAppendAuthorized())
            return NodeEditorStart::OnlineHttp;
        return {};
    }

    [[nodiscard]] bool editorAuthorized() const {
        return onlineEditor_ ? *onlineEditor_ != NodeEditorStart::OnlineSubscription &&
                                   onlineAppendAuthorized()
                             : disconnected_ && catalog_.available;
    }

    [[nodiscard]] bool canSaveNode() const {
        return !closing_ && !catalog_.busy && stage_ == Stage::Idle && editorAuthorized();
    }

    // 手动测速只读当前目录，已核实的在线会话无需取得目录写权限。
    [[nodiscard]] bool canMeasureLatency() const {
        return !closing_ && !listEditing_ && !catalog_.offline() && !catalog_.busy &&
               !catalog_.disconnecting && !catalog_.measurementPending && stage_ == Stage::Idle &&
               (disconnected_ ? catalog_.available
                              : catalog_.canMeasureOnline && catalog_.connection &&
                                    catalog_.connectionGeneration);
    }

    [[nodiscard]] bool canSelectOnline() const {
        return !closing_ && !listEditing_ && !disconnected_ && !catalog_.offline() &&
               !catalog_.busy && stage_ == Stage::Idle && catalog_.connection &&
               catalog_.connectionGeneration && catalog_.canSelectOnline && actions_.select;
    }

    [[nodiscard]] bool usingFallback() const {
        const auto& connection = catalog_.connection;
        return connection && connection->active && connection->activeNodeId && catalog_.selected &&
               connection->activeNodeId != catalog_.selected &&
               findNode(*connection->activeNodeId) && findNode(*catalog_.selected);
    }

    void selectNode(std::uint64_t id) {
        if (!listEditing_ && (canWrite() || canSelectOnline()) && actions_.select && id &&
            findNode(id) && (catalog_.selected != id || (canSelectOnline() && usingFallback()))) {
            feedbackOwner_ = RootPage::Home;
            actions_.select(id);
        }
    }

    [[nodiscard]] const NodeView* findNode(std::uint64_t id) const {
        const auto it = std::ranges::find(catalog_.nodes, id, &NodeView::id);
        return it == catalog_.nodes.end() ? nullptr : &*it;
    }

    [[nodiscard]] pages::HomeNode project(const NodeView& node) const {
        return {node.id,
                QString::fromStdString(node.name),
                QString::fromStdString(node.protocol),
                node.favorite,
                catalog_.selected == node.id,
                QString::fromStdString(node.latency),
                {},
                QString::fromStdString(node.regionCode),
                {},
                {},
                node.latencyMs};
    }

    void discardPreview() {
        if (stage_ != Stage::Previewing && stage_ != Stage::Confirming) {
            return;
        }
        stage_ = Stage::Idle;
        if (actions_.discard) {
            actions_.discard();
        }
    }

    void finishPreview(bool accepted) {
        if (body_ != Body::Editor || stage_ != Stage::Confirming) {
            return;
        }
        if (!accepted || !catalog_.previewName || catalog_.busy || !editorAuthorized() ||
            !actions_.confirm) {
            discardPreview();
            refresh();
            return;
        }
        stage_ = Stage::Committing;
        desktop.setCanEdit(false);
        feedbackOwner_ = RootPage::Home;
        actions_.confirm();
    }

    void editNode(NodeEditorStart start, std::optional<pages::LocalNodeEditor> existing = {}) {
        const bool online = start == NodeEditorStart::OnlineHttp ||
                            start == NodeEditorStart::OnlineSubscription ||
                            start == NodeEditorStart::OnlineSubscriptionAndHttp;
        if (body_ == Body::Editor || catalog_.busy || stage_ != Stage::Idle ||
            (online ? existing || onlineEditorStart() != start : !disconnected_)) {
            return;
        }
        rememberPosition();
        switchBody(Body::Editor);
        if (online)
            onlineEditor_ = start;
        if (existing)
            editing_ = NodeEditTarget{existing->node.id, catalog_.catalogRevision,
                                      existing->node.favorite};
        desktop.editNode(
            start, onCurrentBody([this] { select(RootPage::Home); }),
            onCurrentBody([this](pages::NodeSubmission input) {
                const auto binding = std::ranges::find(passwordBindings, input.passwordProtocol,
                                                       &PasswordBinding::page);
                if (!canSaveNode() || !actions_.preview || binding == passwordBindings.end() ||
                    (onlineEditor_ &&
                     (editing_ || input.vless || binding->view != PasswordViewProtocol::Http)) ||
                    (input.vless &&
                     (binding->view != PasswordViewProtocol::Http || input.passwordTcpFastOpen))) {
                    return;
                }
                if (editing_) {
                    if (editing_->revision != catalog_.catalogRevision || !findNode(editing_->id))
                        return;
                    if (input.favoriteOnly && actions_.favorite) {
                        stage_ = Stage::Committing;
                        desktop.setCanEdit(false);
                        feedbackOwner_ = RootPage::Home;
                        actions_.favorite(editing_->id, input.favorite);
                        return;
                    }
                    editing_->favorite = input.favorite;
                }
                stage_ = Stage::Previewing;
                onlineSubscriptionCancelled_ = false;
                desktop.setCanEdit(false);
                desktop.setFeedback({});
                feedbackOwner_ = RootPage::Home;
                ManualNodeInput values{input.server.toStdString(),   input.port,
                                       input.remark.toStdString(),   input.username.toStdString(),
                                       input.password.toStdString(), editing_};
                values.passwordProtocol = binding->view;
                values.certificateName = input.certificateName.toStdString();
                values.passwordTcpFastOpen = input.passwordTcpFastOpen;
                if (input.vless)
                    values.vless = VlessViewOptions{input.vless->tls, input.vless->vision,
                                                    input.vless->multiplex,
                                                    input.vless->tcpFastOpen, input.vless->xudp};
                actions_.preview(std::move(values));
            }),
            std::move(existing));
        if (!editing_)
            desktop.setEditorRemark(std::exchange(editorRemark_, {}));
        refresh();
    }

    void select(RootPage page) {
        rememberPosition();
        if (body_ == Body::Editor) {
            // 切页只留备注。明确返回、提交成功或已交给 SDK 的写入不再恢复草稿。
            if (!editing_ && page != RootPage::Home && stage_ != Stage::Committing) {
                editorRemark_ = desktop.editorRemark();
            }
            desktop.dismissConfirmation();
            discardPreview();
        }
        if (page != root_ ||
            (body_ != Body::Nodes && body_ != Body::Empty && body_ != Body::Data)) {
            switchBody(Body::Other);
        }
        root_ = page;
        switch (page) {
        case RootPage::Home:
        case RootPage::Config:
        case RootPage::Data:
            refresh();
            break;
        case RootPage::Settings:
            showSettings();
            break;
        }
    }

    bool canRenameSubscription() const {
        return !closing_ && !listEditing_ && !catalog_.measurementPending && canWrite() &&
               actions_.renameSubscription;
    }

    bool canReplaceSource(const CatalogGroupView& group) const {
        return group.replaceSource && group.refresh == GroupRefresh::Failed &&
               group.subscriptionId.value_or(0) && canRefreshSubscription() &&
               actions_.prepareSubscriptionReplacement && actions_.resolveSubscriptionReplacement;
    }

    bool canDeleteSubscription() const {
        return body_ == Body::Nodes && !listEditing_ && !catalog_.measurementPending &&
               stage_ == Stage::Idle && actions_.deleteSubscription && hasRemovalScope();
    }

    bool currentRemoval(const SubscriptionRemovalScope& scope) const {
        if (!canDeleteSubscription() || catalog_.clearScope != scope.catalog ||
            !scope.subscriptionId || !scope.groupId)
            return false;
        const auto group = std::ranges::find(catalog_.groups, scope.groupId, &CatalogGroupView::id);
        const auto grant = catalog_.subscriptionRemovals.find(scope.groupId);
        if (grant == catalog_.subscriptionRemovals.end() || grant->second != scope ||
            group == catalog_.groups.end() || group->subscriptionId != scope.subscriptionId ||
            group->refresh == GroupRefresh::Checking ||
            std::ranges::count(catalog_.nodes, scope.groupId, &NodeView::groupId) != scope.count)
            return false;
        const auto includes = [&](const auto& id) {
            const auto* node = id ? findNode(*id) : nullptr;
            return node && node->groupId == scope.groupId;
        };
        const bool selected = includes(scope.catalog.selected);
        return selected == scope.clearsSelection &&
               scope.disconnectFirst ==
                   (scope.catalog.generation && (selected || includes(scope.catalog.active)));
    }

    bool replacementCurrent() const {
        return !closing_ && !listEditing_ && stage_ == Stage::Idle &&
               actions_.prepareSubscriptionReplacement && actions_.resolveSubscriptionReplacement &&
               (disconnected_ ? catalog_.available
                              : catalog_.connection && catalog_.connectionGeneration) &&
               std::ranges::any_of(catalog_.groups, [this](const auto& group) {
                   return group.subscriptionId == subscription_->replacement &&
                          group.replaceSource && group.refresh == GroupRefresh::Failed;
               });
    }

    void renameSubscription(std::uint64_t groupId) {
        const auto group = std::ranges::find(catalog_.groups, groupId, &CatalogGroupView::id);
        if (group == catalog_.groups.end() || !group->subscriptionId.value_or(0))
            return;
        std::vector<QString> others;
        for (const auto& item : catalog_.groups)
            if (item.id != groupId)
                others.push_back(QString::fromStdString(item.name));
        // 行操作以组 ID 定位，命令只接受订阅 ID。版本绑定弹窗打开时的对象。
        std::function<void(QString)> save;
        if (canRenameSubscription())
            save = onCurrentBody([this, id = *group->subscriptionId,
                                  revision = catalog_.catalogRevision,
                                  runtime = catalog_.runtimeRevision](QString name) {
                if (!canRenameSubscription() || revision != catalog_.catalogRevision ||
                    runtime != catalog_.runtimeRevision)
                    return;
                feedbackOwner_ = RootPage::Home;
                auto rename = actions_.renameSubscription;
                rename(id, name.toStdString(), revision, runtime);
            });
        std::function<void()> replace;
        if (canReplaceSource(*group))
            replace = onCurrentBody([this, id = *group->subscriptionId,
                                     revision = catalog_.catalogRevision,
                                     runtime = catalog_.runtimeRevision] {
                const auto current =
                    std::ranges::find(catalog_.groups, id, &CatalogGroupView::subscriptionId);
                if (revision == catalog_.catalogRevision && runtime == catalog_.runtimeRevision &&
                    current != catalog_.groups.end() && canReplaceSource(*current))
                    openSubscription({}, id);
            });
        const auto name = QString::fromStdString(group->name);
        std::function<void()> remove;
        const auto grant = catalog_.subscriptionRemovals.find(groupId);
        if (grant != catalog_.subscriptionRemovals.end() && currentRemoval(grant->second))
            remove = onCurrentBody([this, name, scope = grant->second] {
                if (!currentRemoval(scope))
                    return;
                desktop.confirmDeleteSubscription(name, scope.count, scope.disconnectFirst,
                                                  onCurrentBody([this, scope] {
                                                      if (!currentRemoval(scope))
                                                          return;
                                                      feedbackOwner_ = RootPage::Home;
                                                      auto remove = actions_.deleteSubscription;
                                                      remove(scope);
                                                  }));
            });
        desktop.renameSubscription(name, std::move(others), std::move(save), std::move(replace),
                                   std::move(remove));
    }

    bool canPreviewSubscription() const {
        if (catalog_.offline())
            return false;
        if (subscription_ && subscription_->replacement)
            return !catalog_.busy && replacementCurrent();
        if (onlineEditor_)
            return *onlineEditor_ != NodeEditorStart::OnlineHttp && !editing_ && !catalog_.busy &&
                   stage_ == Stage::Idle && onlineSubscriptionAuthorized();
        return !closing_ && !editing_ && canWrite() && actions_.prepareSubscription &&
               actions_.resolveSubscription;
    }

    void cancelSubscription() {
        if (!subscription_)
            return;
        const bool submitted = subscription_->stage == Stage::Committing;
        const bool replacement = subscription_->replacement.has_value();
        subscription_.reset();
        desktop.dismissConfirmation();
        // 保存已转交后，重绑或退出只能撤下本窗展示，不能重复核销令牌。
        if (submitted)
            return;
        auto resolve =
            replacement ? actions_.resolveSubscriptionReplacement : actions_.resolveSubscription;
        resolve(false);
    }

    void openSubscription(std::optional<QString> retryRemark = {},
                          std::optional<std::uint64_t> replacement = {}) {
        if (subscription_ || catalog_.offline())
            return;
        if (!replacement && !canPreviewSubscription()) {
            desktop.openSubscription();
            return;
        }
        subscription_ = std::make_shared<SubscriptionLifetime>();
        subscription_->replacement = replacement;
        const auto alive = std::weak_ptr{subscription_};
        const bool opened = desktop.editSubscription(
            [this, alive](pages::SubscriptionSubmission input) {
                if (!alive.expired())
                    prepareSubscription(std::move(input));
            },
            [this, alive] {
                if (!alive.expired())
                    cancelSubscription();
            },
            std::move(retryRemark), replacement.has_value());
        if (!opened)
            subscription_.reset();
    }

    void readSubscription(pages::SubscriptionSubmission input) {
        if (subscription_ || !canPreviewSubscription())
            return;
        subscription_ = std::make_shared<SubscriptionLifetime>();
        if (!desktop.readSubscription([this, alive = std::weak_ptr{subscription_}] {
                if (!alive.expired())
                    cancelSubscription();
            })) {
            subscription_.reset();
            return;
        }
        prepareSubscription(std::move(input));
    }

    void prepareSubscription(pages::SubscriptionSubmission input) {
        if (!subscription_ || !canPreviewSubscription() || subscription_->stage != Stage::Idle)
            return;
        subscription_->stage = Stage::Previewing;
        onlineSubscriptionCancelled_ = false;
        if (onlineEditor_)
            desktop.setFeedback({});
        if (body_ == Body::Empty)
            subscription_->quickRemark = input.name;
        const auto attempt = ++subscription_->attempt;
        auto ready = [this, alive = std::weak_ptr{subscription_},
                      attempt](std::optional<SubscriptionPreviewView> preview) {
            if (alive.expired() || subscription_->attempt != attempt ||
                subscription_->stage != Stage::Previewing)
                return;
            if (!preview) {
                // 快速表单留在同一弹窗，可继续更正。普通表单退回添加页。
                if (body_ == Body::Editor)
                    subscription_.reset();
                else
                    subscription_->stage = Stage::Idle;
                desktop.showSubscriptionError();
                return;
            }
            subscription_->stage = Stage::Confirming;
            desktop.showSubscriptionPreview(
                QString::fromStdString(preview->name), preview->nodeCount,
                [this, alive, expected = *preview] {
                    if (alive.expired() || subscription_->stage != Stage::Confirming)
                        return;
                    if (!canPreviewSubscription())
                        return cancelSubscription();
                    if (subscription_->replacement) {
                        subscription_.reset();
                        desktop.dismissConfirmation();
                        feedbackOwner_ = RootPage::Home;
                        auto resolve = actions_.resolveSubscriptionReplacement;
                        resolve(true);
                        return;
                    }
                    subscription_->stage = Stage::Committing;
                    subscription_->expected = expected;
                    subscription_->revision = catalog_.catalogRevision;
                    for (const auto& group : catalog_.groups)
                        subscription_->existingGroups.insert(group.id);
                    feedbackOwner_ = RootPage::Home;
                    auto resolve = actions_.resolveSubscription;
                    resolve(true);
                });
        };
        if (subscription_->replacement) {
            auto prepare = actions_.prepareSubscriptionReplacement;
            prepare(*subscription_->replacement, input.url.toStdString(), std::move(ready));
        } else {
            auto prepare = actions_.prepareSubscription;
            prepare({input.name.toStdString(), input.url.toStdString(),
                     input.userAgent.toStdString(), input.filter.toStdString(), input.limit},
                    std::move(ready));
        }
    }

    bool subscriptionSaved() const {
        // 快照可能先于终态。仅版本前进不足以证明保存了用户刚确认的订阅。
        if ((!catalog_.available && !(onlineEditor_ && catalog_.connection)) ||
            catalog_.subscriptionCancelled || !catalog_.error.empty() ||
            catalog_.catalogRevision <= subscription_->revision)
            return false;
        const auto& expected = subscription_->expected;
        return std::ranges::any_of(catalog_.groups, [&](const auto& group) {
            return group.id && group.subscriptionId.value_or(0) && !group.updatedAt.empty() &&
                   !subscription_->existingGroups.contains(group.id) &&
                   group.name == expected.name &&
                   std::ranges::count(catalog_.nodes, group.id, &NodeView::groupId) ==
                       expected.nodeCount;
        });
    }

    enum class ProfileSource { Editor, File, Url };

    bool canAddProfile() const {
        // 内置项占一行，另有最多 64 份自建配置。
        return !closing_ && canWrite() && actions_.resolveProfile &&
               (actions_.prepareProfile || actions_.prepareProfileFile ||
                (actions_.prepareProfileUrl && !catalog_.offline())) &&
               !catalog_.profiles.empty() && catalog_.profiles.size() <= 64;
    }

    void finishProfile(bool accepted) {
        const bool commit = accepted && profile_->stage == Stage::Confirming && canAddProfile();
        if (profile_->source == ProfileSource::File)
            desktop.setCanAddProfile(canAddProfile());
        profile_.reset();
        if (commit)
            feedbackOwner_ = RootPage::Config;
        auto resolve = actions_.resolveProfile;
        resolve(commit);
    }

    void cancelProfile() {
        if (!profile_)
            return;
        if (profile_->source != ProfileSource::File || profile_->stage == Stage::Confirming)
            desktop.dismissConfirmation();
        finishProfile(false);
    }

    void prepareProfile(QString name, QString input) {
        auto prepare = profile_->source == ProfileSource::Url ? actions_.prepareProfileUrl
                                                              : actions_.prepareProfile;
        if (!canAddProfile() || !prepare || profile_->stage != Stage::Idle)
            return;
        profile_->stage = Stage::Previewing;
        const auto attempt = ++profile_->attempt;
        prepare(name.toStdString(), input.toStdString(),
                [this, alive = std::weak_ptr{profile_},
                 attempt](std::optional<ProfilePreviewView> preview) {
                    // 同一张表单可更正后重试。上一轮的回复不能替代后一次输入。
                    if (alive.expired() || profile_->attempt != attempt ||
                        profile_->stage != Stage::Previewing)
                        return;
                    if (!preview) {
                        profile_->stage = Stage::Idle;
                        desktop.showProfileError();
                        return;
                    }
                    profile_->stage = Stage::Confirming;
                    desktop.showProfilePreview(QString::fromStdString(preview->name),
                                               preview->ruleCount, preview->sizeBytes);
                });
    }

    void editProfile(ProfileSource source) {
        const bool remote = source == ProfileSource::Url;
        if (profile_ || !canAddProfile() || (remote && catalog_.offline()) ||
            !(remote ? actions_.prepareProfileUrl : actions_.prepareProfile))
            return;
        profile_ = std::make_shared<ProfileLifetime>();
        profile_->source = source;
        auto alive = std::weak_ptr{profile_};
        const bool opened = desktop.editProfile(
            [this, alive](QString name, QString input) {
                if (!alive.expired())
                    prepareProfile(std::move(name), std::move(input));
            },
            [this, alive](bool accepted) {
                if (!alive.expired())
                    finishProfile(accepted);
            },
            remote);
        if (!opened)
            profile_.reset();
    }

    void importProfileFile() {
        if (profile_ || !canAddProfile() || !actions_.prepareProfileFile)
            return;
        // 保存当前表单资格后再打开可能重入的文件选择器。页面从不接收路径或规则。
        profile_ = std::make_shared<ProfileLifetime>();
        profile_->source = ProfileSource::File;
        profile_->stage = Stage::Previewing;
        desktop.setCanAddProfile(false);
        auto prepare = actions_.prepareProfileFile;
        prepare([this, alive = std::weak_ptr{profile_}](std::optional<ProfilePreviewView> preview,
                                                        bool cancelled) {
            if (alive.expired() || profile_->stage != Stage::Previewing)
                return;
            if (cancelled || !preview) {
                profile_.reset();
                desktop.setCanAddProfile(canAddProfile());
                if (!cancelled)
                    desktop.showProfileFileError();
                return;
            }
            profile_->stage = Stage::Confirming;
            const bool opened = desktop.previewProfileFile(QString::fromStdString(preview->name),
                                                           preview->ruleCount, preview->sizeBytes,
                                                           [this, alive](bool accepted) {
                                                               if (!alive.expired())
                                                                   finishProfile(accepted);
                                                           });
            if (!opened)
                finishProfile(false);
        });
    }

    std::uint64_t activeProfileId() const {
        const auto item = std::ranges::find(catalog_.profiles, true, &RoutingProfileView::active);
        return item == catalog_.profiles.end() ? 0 : item->id;
    }

    bool canTestRules() const {
        return actions_.predictDomainRoute && catalog_.routingAvailable && activeProfileId() &&
               canChangeProfile();
    }

    void cancelRuleTest() {
        if (!ruleTest_)
            return;
        const bool reading = ruleTest_->stage == Stage::Previewing;
        ruleTest_.reset();
        if (reading && actions_.cancelDetails)
            actions_.cancelDetails();
        desktop.dismissConfirmation();
    }

    void predict(QString destination) {
        if (!ruleTest_ || ruleTest_->stage != Stage::Idle || !canTestRules())
            return;
        ruleTest_->stage = Stage::Previewing;
        const auto attempt = ++ruleTest_->attempt;
        auto request = actions_.predictDomainRoute;
        request(ruleTest_->profileId, destination.toStdString(),
                [this, alive = std::weak_ptr{ruleTest_},
                 attempt](std::optional<RoutePredictionView> result) {
                    if (alive.expired() || ruleTest_->attempt != attempt ||
                        ruleTest_->stage != Stage::Previewing)
                        return;
                    const auto profile = std::ranges::find(catalog_.profiles, ruleTest_->profileId,
                                                           &RoutingProfileView::id);
                    if (!result || !canTestRules() || profile == catalog_.profiles.end() ||
                        !profile->active || result->profileId != profile->id ||
                        result->catalogRevision != catalog_.catalogRevision ||
                        result->runtimeRevision != catalog_.runtimeRevision ||
                        !(selectedScene()
                              ? selectedScene()->mode == result->mode
                              : std::ranges::any_of(catalog_.routing.choices, [&](const auto& row) {
                                    return row.selected && row.mode == result->mode;
                                }))) {
                        ruleTest_->stage = Stage::Idle;
                        desktop.showPredictionError();
                        return;
                    }
                    ruleTest_->stage = Stage::Confirming;
                    const bool offer = result->ruleLine && !result->host.empty() &&
                                       result->mode != RouteViewMode::Profile && canChangeRoute();
                    if (offer)
                        ruleTest_->host = QString::fromStdString(result->host);
                    desktop.showPrediction(predictionSummary(profile->name, *result), offer);
                });
    }

    void openRuleTest(const QString& host = {}) {
        if (ruleTest_ || body_ != Body::Config || !canTestRules())
            return;
        cancelDetails();
        ruleTest_ = std::make_shared<RuleTestLifetime>();
        ruleTest_->profileId = activeProfileId();
        ruleTest_->catalog = catalog_.catalogRevision;
        ruleTest_->runtime = catalog_.runtimeRevision;
        ruleTest_->generation = catalog_.connectionGeneration;
        const auto alive = std::weak_ptr{ruleTest_};
        const bool opened = desktop.testRules(
            [this, alive](QString input) {
                if (!alive.expired())
                    predict(std::move(input));
            },
            [this, alive](bool accepted) {
                if (alive.expired())
                    return;
                const auto test = std::exchange(ruleTest_, {});
                if (test->stage == Stage::Previewing && actions_.cancelDetails)
                    actions_.cancelDetails();
                if (!accepted || test->stage != Stage::Confirming || test->host.isEmpty() ||
                    body_ != Body::Config || !canChangeRoute() ||
                    test->profileId != activeProfileId() ||
                    test->catalog != catalog_.catalogRevision ||
                    test->runtime != catalog_.runtimeRevision ||
                    test->generation != catalog_.connectionGeneration)
                    return;
                feedbackOwner_ = RootPage::Config;
                retest_ = *test;
                auto submit = actions_.setRouteMode;
                submit(RouteViewMode::Profile, test->catalog, test->runtime);
            },
            !host.isEmpty());
        if (!opened)
            ruleTest_.reset();
        else if (!host.isEmpty())
            predict(host);
    }

    bool canReadProfile() const {
        return !closing_ && !catalog_.busy && !profile_ && actions_.requestProfileDetails &&
               (disconnected_ ? catalog_.available
                              : catalog_.connection && catalog_.connectionGeneration);
    }

    bool canActivateProfile() const {
        return catalog_.canActivateProfile && actions_.activateProfile && canChangeProfile();
    }

    bool canSetDefaultProfile() const {
        return catalog_.canActivateProfile && actions_.setDefaultProfile && canChangeProfile();
    }

    bool canChangeProfile() const {
        return !closing_ && !catalog_.busy && !profile_ &&
               (canWrite() || (!disconnected_ && !catalog_.offline() && catalog_.connection &&
                               catalog_.connectionGeneration));
    }

    void restoreDefaultProfile() {
        if (!catalog_.canActivateProfile || !actions_.restoreDefaultProfile ||
            !canChangeProfile() || body_ != Body::Config)
            return;
        const auto target =
            std::ranges::find(catalog_.profiles, true, &RoutingProfileView::isDefault);
        if (target == catalog_.profiles.end() || !target->id || target->active ||
            std::ranges::count(catalog_.profiles, true, &RoutingProfileView::isDefault) != 1)
            return;
        cancelDetails();
        desktop.confirmRestoreProfile(
            QString::fromStdString(target->name),
            onCurrentBody([this, id = target->id, catalog = catalog_.catalogRevision,
                           runtime = catalog_.runtimeRevision] {
                if (!catalog_.canActivateProfile || !actions_.restoreDefaultProfile ||
                    !canChangeProfile() || catalog != catalog_.catalogRevision ||
                    runtime != catalog_.runtimeRevision)
                    return;
                const auto current =
                    std::ranges::find(catalog_.profiles, id, &RoutingProfileView::id);
                if (current == catalog_.profiles.end() || !current->isDefault || current->active)
                    return;
                feedbackOwner_ = RootPage::Config;
                auto restore = actions_.restoreDefaultProfile;
                restore(id, catalog, runtime);
            }));
    }

    void activateProfile(std::uint64_t id) {
        if (!id || !canActivateProfile() || body_ != Body::Config)
            return;
        const auto profile = std::ranges::find(catalog_.profiles, id, &RoutingProfileView::id);
        if (profile == catalog_.profiles.end() || profile->active)
            return;
        cancelDetails();
        feedbackOwner_ = RootPage::Config;
        auto activate = actions_.activateProfile;
        activate(id, catalog_.catalogRevision, catalog_.runtimeRevision);
    }

    void showProfileDetails(std::uint64_t id) {
        if (!id || !canReadProfile() || body_ != Body::Config)
            return;
        const auto profile = std::ranges::find(catalog_.profiles, id, &RoutingProfileView::id);
        if (profile == catalog_.profiles.end())
            return;
        cancelDetails();
        feedbackOwner_ = RootPage::Config;
        detailsLifetime_ = std::make_shared<DetailsLifetime>();
        auto request = actions_.requestProfileDetails;
        request(id, [this, alive = std::weak_ptr{detailsLifetime_},
                     target = *profile](std::vector<std::string> rules) {
            if (alive.expired() || !canReadProfile() || rules.empty())
                return;
            detailsLifetime_.reset();
            QStringList lines;
            for (const auto& rule : rules)
                lines.push_back(QString::fromStdString(rule));
            std::function<void()> activate;
            if (!target.active && canActivateProfile())
                activate = onCurrentBody([this, id = target.id] { activateProfile(id); });
            std::function<void()> setDefault;
            if (!target.isDefault && canSetDefaultProfile())
                setDefault = onCurrentBody([this, id = target.id] {
                    if (!canSetDefaultProfile())
                        return;
                    const auto current =
                        std::ranges::find(catalog_.profiles, id, &RoutingProfileView::id);
                    if (current == catalog_.profiles.end() || current->isDefault)
                        return;
                    feedbackOwner_ = RootPage::Config;
                    auto submit = actions_.setDefaultProfile;
                    submit(id, catalog_.catalogRevision, catalog_.runtimeRevision);
                });
            desktop.showProfileDetails(QString::fromStdString(target.name), lines.join('\n'),
                                       std::move(activate), std::move(setDefault));
        });
    }

    void showConfig() {
        switchBody(Body::Config);
        std::vector<pages::ConfigProfile> profiles;
        profiles.reserve(catalog_.profiles.size());
        for (const auto& item : catalog_.profiles)
            profiles.push_back({item.id, QString::fromStdString(item.name), item.updatedAtUtc,
                                item.sizeBytes, item.isDefault, item.active});
        pages::ConfigActions actions{};
        profileActivationEnabled_ = canActivateProfile();
        profileDefaultEnabled_ = canSetDefaultProfile();
        profileDetailsEnabled_ = canReadProfile();
        ruleTestEnabled_ = canTestRules();
        if (ruleTestEnabled_)
            actions.testRules = onCurrentBody([this] { openRuleTest(); });
        if (catalog_.canActivateProfile && actions_.restoreDefaultProfile && canChangeProfile())
            actions.restoreDefault = onCurrentBody([this] { restoreDefaultProfile(); });
        if (actions_.requestProfileDetails) {
            actions.showDetails = onCurrentBody([this](quint64 id) { showProfileDetails(id); });
            actions.detailsEnabled = profileDetailsEnabled_;
        }
        if (profileActivationEnabled_)
            actions.activate = onCurrentBody([this](quint64 id) { activateProfile(id); });
        actionEnabled_ = canAddProfile();
        if (actionEnabled_ && actions_.prepareProfile)
            actions.addProfile = onCurrentBody([this] { editProfile(ProfileSource::Editor); });
        if (actionEnabled_ && actions_.prepareProfileFile)
            actions.importProfileFile = onCurrentBody([this] { importProfileFile(); });
        profileUrlEnabled_ = actionEnabled_ && actions_.prepareProfileUrl && !catalog_.offline();
        if (profileUrlEnabled_)
            actions.importProfileUrl = onCurrentBody([this] { editProfile(ProfileSource::Url); });
        desktop.present(pages::ConfigPage::build(std::move(actions), profiles));
    }

    pages::DisplayLanguage currentLanguage() const {
        if (catalog_.preferences->language == LanguageChoice::English)
            return pages::DisplayLanguage::English;
        if (catalog_.preferences->language == LanguageChoice::SimplifiedChinese)
            return pages::DisplayLanguage::Chinese;
        return pages::DisplayLanguage::System;
    }

    void showPreferenceFeedback() {
        // 保存期间用户可以返回或改看另一项，旧请求的提示只能回到它的发起项。
        if (body_ == Body::ProbeMethod) {
            const auto* source = std::get_if<ProbeMethodOrigin>(&submittedPreference_);
            const bool failed =
                catalog_.preferenceSaveUnconfirmed && source && source->root == root_;
            desktop.setFeedback(failed ? uiText("测试方法未确认，请重试",
                                                "Could not confirm the test method. Try again.")
                                       : "");
            return;
        }
        if (body_ == Body::LogRetention) {
            const bool failed = catalog_.preferenceSaveUnconfirmed &&
                                std::holds_alternative<DataEntry>(submittedPreference_);
            desktop.setFeedback(failed ? uiText("自动删除设置未确认，请重试",
                                                "Could not confirm auto-delete. Try again.")
                                       : "");
            return;
        }
        const auto* submitted = std::get_if<SettingsEntry>(&submittedPreference_);
        if (body_ == Body::Settings) {
            const bool switchFailed = catalog_.preferenceSaveUnconfirmed && submitted &&
                                      *submitted == settingsAnchor_ &&
                                      (settingsAnchor_ == SettingsEntry::VpnReminder ||
                                       settingsAnchor_ == SettingsEntry::GentlePolicy ||
                                       settingsAnchor_ == SettingsEntry::ExcludeRoute ||
                                       settingsAnchor_ == SettingsEntry::LightMode);
            desktop.setFeedback(switchFailed ? uiText("设置未确认，请重试",
                                                      "Could not confirm the setting. Try again.")
                                             : "");
            return;
        }
        const auto entry = body_ == Body::Language ? SettingsEntry::Language : frequency_.entry;
        if (!catalog_.preferenceSaveUnconfirmed || !submitted || *submitted != entry) {
            desktop.setFeedback({});
            return;
        }
        desktop.setFeedback(body_ == Body::Language
                                ? uiText("语言设置未确认，请重试",
                                         "Could not confirm the language change. Try again.")
                                : uiText("更新频率未确认，请重试",
                                         "Could not confirm the update frequency. Try again."));
    }

    std::optional<pages::LogRetention> displayedRetention() const {
        if (catalog_.preferences) {
            for (const auto& [value, display] : retentionOptions)
                if (catalog_.preferences->logRetention == value)
                    return display;
        }
        return {};
    }

    void showLogRetention() {
        const auto current = displayedRetention();
        if (!current) {
            showData();
            return;
        }
        switchBody(Body::LogRetention);
        std::function<void(pages::LogRetention)> choose;
        if (catalog_.canChangePreferences && actions_.changeLogRetention) {
            choose = onCurrentBody([this](pages::LogRetention choice) {
                for (const auto& [value, display] : retentionOptions) {
                    if (choice == display) {
                        submittedPreference_ = DataEntry::LogRetention;
                        actions_.changeLogRetention(value);
                        return;
                    }
                }
            });
        }
        desktop.present(pages::DataPage::logRetention(
            *current, onCurrentBody([this] { showData(DataEntry::LogRetention); }),
            std::move(choose)));
        showPreferenceFeedback();
    }

    bool canClearNodes() const { return actions_.clear && hasRemovalScope(); }

    bool hasRemovalScope() const {
        const auto& scope = catalog_.clearScope;
        if (!scope || closing_ || catalog_.busy || catalog_.disconnecting || !scope->instance ||
            !scope->catalogRevision || !scope->runtimeRevision ||
            scope->catalogRevision != catalog_.catalogRevision ||
            scope->runtimeRevision != catalog_.runtimeRevision ||
            scope->selected != catalog_.selected || scope->count <= 0 ||
            static_cast<std::size_t>(scope->count) != catalog_.nodes.size() ||
            (scope->selected && !findNode(*scope->selected)))
            return false;
        if (!scope->generation)
            return canWrite() && !scope->active && !catalog_.connection &&
                   !catalog_.connectionGeneration;
        return !disconnected_ && catalog_.connection && catalog_.connectionGeneration &&
               scope->generation == catalog_.connectionGeneration && scope->selected &&
               scope->active.has_value() == catalog_.connection->active.has_value() &&
               (!catalog_.connection->activeNodeId ||
                scope->active == catalog_.connection->activeNodeId) &&
               (!scope->active || findNode(*scope->active));
    }

    bool canExportNodeList() const {
        return !closing_ && canWrite() && actions_.exportNodeList && !catalog_.nodes.empty() &&
               catalog_.nodes.size() <= 500;
    }

    bool sameNodeScope(const CatalogView& next) const {
        // 同数量替换对象也要撤销确认。延迟、收藏和分组更新时间不改变目标身份。
        return std::ranges::equal(catalog_.nodes, next.nodes,
                                  [](const auto& a, const auto& b) {
                                      return a.id == b.id && a.name == b.name &&
                                             a.protocol == b.protocol && a.groupId == b.groupId;
                                  }) &&
               std::ranges::equal(catalog_.groups, next.groups, [](const auto& a, const auto& b) {
                   return a.id == b.id && a.name == b.name && a.subscriptionId == b.subscriptionId;
               });
    }

    void confirmExport() {
        if (!canExportNodeList() || !exportPicker_.expired())
            return;
        const auto count = static_cast<int>(catalog_.nodes.size());
        desktop.confirmExportNodeList(
            count, onCurrentBody([this, count, catalog = catalog_.catalogRevision,
                                  runtime = catalog_.runtimeRevision] {
                if (!canExportNodeList() || !exportPicker_.expired() ||
                    catalog_.catalogRevision != catalog || catalog_.runtimeRevision != runtime ||
                    static_cast<int>(catalog_.nodes.size()) != count)
                    return;
                // 保存选择器可能重入、切页或销毁窗口。只在调用栈内占用选择权。
                const auto picker = std::make_shared<ExportPicker>();
                exportPicker_ = picker;
                pendingExportCount_ = count;
                dataAnchor_ = DataEntry::ExportNodes;
                feedbackOwner_ = RootPage::Data;
                auto selectTarget = actions_.exportNodeList;
                selectTarget();
            }));
    }

    enum class DemoSource { File, Sample };

    bool hasDemoConfirmation(DemoSource source) const {
        return actions_.resolveDemoList &&
               (source == DemoSource::File ? actions_.prepareDemoList : actions_.receiveDemoList);
    }

    bool canPreviewDemoList(DemoSource source = DemoSource::File) const {
        return !closing_ && disconnected_ && catalogReady() &&
               (hasDemoConfirmation(source) ||
                (source == DemoSource::File && actions_.previewDemoList));
    }

    struct DemoAccess {
        bool fileEnabled;
        bool sampleEnabled;
        bool hasSampleReceiver;
        bool hasPolicies;
        bool operator==(const DemoAccess&) const = default;
    };

    DemoAccess demoAccess() const {
        const bool sample = hasDemoConfirmation(DemoSource::Sample);
        return {canPreviewDemoList(), canPreviewDemoList(DemoSource::Sample), sample,
                sample || hasDemoConfirmation(DemoSource::File)};
    }

    void cancelDemoList() {
        if (!demoListLifetime_)
            return;
        // 先撤销回调资格，取消查询时即使同步返回也不能重新弹窗。
        const bool confirming = demoListLifetime_->confirming;
        demoListLifetime_.reset();
        if (confirming)
            desktop.dismissConfirmation();
        if (actions_.cancelDemoList)
            actions_.cancelDemoList();
    }

    static pages::DemoListSummary demoSummary(DemoListCounts counts) {
        return {counts.added, counts.overwritten, counts.skipped, counts.renamed};
    }

    void finishDemoList(bool accepted) {
        demoListLifetime_.reset();
        awaitingDemoResult_ = accepted;
        if (accepted)
            feedbackOwner_ = root_;
        auto resolve = actions_.resolveDemoList;
        resolve(accepted);
    }

    void prepareDemoList(DemoSource source) {
        // 模拟接收只请求内置样例，不能因缺少能力或读取失败退回文件选择器。
        auto prepare =
            source == DemoSource::Sample ? actions_.receiveDemoList : actions_.prepareDemoList;
        const auto policy = demoConflict_ == DemoConflictChoice::Overwrite
                                ? DemoListPolicy::Overwrite
                            : demoConflict_ == DemoConflictChoice::Rename ? DemoListPolicy::Rename
                                                                          : DemoListPolicy::Skip;
        prepare(policy, [this, source, alive = std::weak_ptr{demoListLifetime_}](
                            std::optional<DemoListCounts> counts) {
            if (alive.expired() || demoListLifetime_->confirming)
                return;
            if (!counts || counts->added < 0) {
                demoListLifetime_.reset();
                if (counts)
                    desktop.previewDemoList(-1);
                return;
            }
            demoListLifetime_->confirming = true;
            const auto opened = desktop.showDemoListSummary(
                demoSummary(*counts), [this, source, alive](bool accepted) {
                    if (!alive.expired())
                        finishDemoList(accepted && canPreviewDemoList(source));
                });
            // 文件读取期间可能打开了其他模态，候选未能展示也必须释放。
            if (!opened)
                finishDemoList(false);
        });
    }

    std::function<void()> demoListAction(DemoSource source = DemoSource::File) {
        if (!canPreviewDemoList(source))
            return {};
        return onCurrentBody([this, source] {
            if (demoListLifetime_ || !canPreviewDemoList(source))
                return;
            demoListLifetime_ = std::make_shared<DemoListLifetime>();
            if (hasDemoConfirmation(source)) {
                prepareDemoList(source);
                return;
            }
            // 宿主选择器可能重入并重绑窗口，调用期间独立持有本次动作。
            auto preview = actions_.previewDemoList;
            preview([this, alive = std::weak_ptr{demoListLifetime_}](int count) {
                if (alive.expired())
                    return;
                demoListLifetime_.reset();
                if (count && canPreviewDemoList())
                    desktop.previewDemoList(count);
            });
        });
    }

    bool canReadActivity() const {
        return !closing_ && catalog_.activityInstance && actions_.requestActivity &&
               actions_.cancelActivity;
    }

    void cancelActivity() {
        if (!activityOpen_)
            return;
        activityOpen_ = false;
        activityRead_.reset();
        activityPage_.reset();
        desktop.dismissConfirmation();
        if (actions_.cancelActivity)
            actions_.cancelActivity();
    }

    void confirmActivityClear(DataEntry entry) {
        if (!canReadActivity() || activityRead_ || !activityPage_ || !activityPage_->clearScope ||
            !actions_.clearActivity || catalog_.busy)
            return;
        const auto kind =
            entry == DataEntry::DnsLogs ? pages::LogCategory::Dns : pages::LogCategory::Proxy;
        desktop.confirmClearLogs(
            kind, activityPage_->clearScope,
            onCurrentBody([this, entry, kind](pages::LogCategory confirmed, std::uint64_t scope) {
                if (confirmed != kind || !canReadActivity() || activityRead_ || !activityPage_ ||
                    activityPage_->clearScope != scope || !actions_.clearActivity || catalog_.busy)
                    return;
                // 单次凭据用掉后仍保留已展示行。只有收到清空成功的终态才读取新范围。
                auto clear = actions_.clearActivity;
                activityPage_->clearScope = 0;
                activityRead_ = std::make_shared<ActivityRead>();
                renderActivity(entry);
                desktop.setProgress(uiText("正在清空日志", "Clearing logs"));
                const auto category = kind == pages::LogCategory::Dns ? ActivityCategory::Dns
                                                                      : ActivityCategory::Proxy;
                clear(category, scope,
                      [this, alive = std::weak_ptr{activityRead_}, entry](bool success) {
                          if (alive.expired())
                              return;
                          activityRead_.reset();
                          if (success)
                              return showActivity(entry);
                          renderActivity(entry);
                          desktop.setFeedback(
                              uiText("清空失败，请重试", "Could not clear logs. Try again."));
                      });
            }));
    }

    void renderActivity(DataEntry entry) {
        pages::LogPageActions controls{onCurrentBody([this, entry] { showData(entry); })};
        std::vector<pages::LogRow> rows;
        auto state = pages::LogPageState::Failed;
        if (!activityPage_) {
            controls.retry = onCurrentBody([this, entry] { showActivity(entry); });
        } else if (!activityPage_->available) {
            state = pages::LogPageState::NotCollected;
        } else {
            state = pages::LogPageState::Available;
            for (const auto& row : activityPage_->rows)
                rows.push_back({QString::fromStdString(row.localTime),
                                QString::fromStdString(row.result), row.durationMs});
            if (!activityRead_ && activityPage_->hasNext)
                controls.next =
                    onCurrentBody([this, entry] { showActivity(entry, ActivityNavigation::Next); });
            if (!activityRead_ && activityPage_->hasPrevious)
                controls.previous = onCurrentBody(
                    [this, entry] { showActivity(entry, ActivityNavigation::Previous); });
            if (!activityRead_ && activityPage_->clearScope && actions_.clearActivity)
                controls.clear = onCurrentBody([this, entry] { confirmActivityClear(entry); });
        }
        desktop.present(pages::DataPage::logs(entry, state, rows, std::move(controls)));
    }

    void showActivity(DataEntry entry, ActivityNavigation step = ActivityNavigation::First) {
        if (!canReadActivity() || activityRead_)
            return;
        switchBody(Body::Activity);
        activityOpen_ = true;
        activityPage_.reset();
        dataAnchor_ = entry;
        auto back = onCurrentBody([this, entry] { showData(entry); });
        desktop.setFeedback({});
        desktop.present(pages::DataPage::logs(entry, pages::LogPageState::Loading, {}, {back}));
        activityRead_ = std::make_shared<ActivityRead>();
        auto request = actions_.requestActivity;
        const auto category =
            entry == DataEntry::DnsLogs ? ActivityCategory::Dns : ActivityCategory::Proxy;
        request(category, step,
                [this, alive = std::weak_ptr{activityRead_},
                 entry](std::optional<ActivityPageView> page) {
                    if (alive.expired())
                        return;
                    activityRead_.reset();
                    activityPage_ = std::move(page);
                    renderActivity(entry);
                });
    }

    bool canReadStatistics() const {
        return !closing_ && catalog_.activityInstance && actions_.requestStatistics &&
               actions_.cancelActivity;
    }

    void renderStatistics(TrafficPeriod period, pages::StatisticsState state,
                          const TrafficStatsView* result = nullptr) {
        pages::TrafficSeries series;
        if (result) {
            series.firstDate = QString::fromStdString(result->firstDate);
            series.utcOffsetHours = result->utcOffsetHours;
            series.uploadBytes = result->uploadBytes;
            series.downloadBytes = result->downloadBytes;
            for (const auto& point : result->buckets)
                series.points.push_back(
                    {point.uploadBytes, point.downloadBytes, point.measured, point.gap});
        }
        const auto visible = period == TrafficPeriod::Today ? pages::TrafficPeriod::Today
                                                            : pages::TrafficPeriod::Week;
        desktop.present(pages::DataPage::statistics(
            visible, state, series,
            {onCurrentBody([this] { showData(DataEntry::Statistics); }),
             onCurrentBody([this](pages::TrafficPeriod choice) {
                 showStatistics(choice == pages::TrafficPeriod::Today ? TrafficPeriod::Today
                                                                      : TrafficPeriod::Week);
             })}));
    }

    void showStatistics(TrafficPeriod period) {
        if (!canReadStatistics())
            return;
        switchBody(Body::Activity);
        activityOpen_ = true;
        dataAnchor_ = DataEntry::Statistics;
        activityRead_ = std::make_shared<ActivityRead>();
        renderStatistics(period, pages::StatisticsState::Loading);
        auto request = actions_.requestStatistics;
        request(period, [this, period, alive = std::weak_ptr{activityRead_}](
                            std::optional<TrafficStatsView> result) {
            if (alive.expired())
                return;
            activityRead_.reset();
            if (!result || result->period != period)
                return renderStatistics(period, pages::StatisticsState::Failed);
            if (!result->available)
                return renderStatistics(period, pages::StatisticsState::NotCollected);
            renderStatistics(period, pages::StatisticsState::Available, &*result);
        });
    }

    void showData(std::optional<DataEntry> restore = {}) {
        switchBody(Body::Data);
        actionEnabled_ = canClearNodes();
        pages::DataActions actions{};
        if (canReadActivity()) {
            actions.proxyLogs = onCurrentBody([this] { showActivity(DataEntry::ProxyLogs); });
            actions.dnsLogs = onCurrentBody([this] { showActivity(DataEntry::DnsLogs); });
        }
        if (canReadStatistics())
            actions.statistics = onCurrentBody([this] { showStatistics(TrafficPeriod::Today); });
        exportEnabled_ = canExportNodeList();
        if (exportEnabled_)
            actions.exportNodeList = onCurrentBody([this] { confirmExport(); });
        dataDemoAccess_ = demoAccess();
        actions.importDemoList = demoListAction();
        actions.hasSampleReceiver = dataDemoAccess_.hasSampleReceiver;
        actions.receiveDemoList = demoListAction(DemoSource::Sample);
        if (dataDemoAccess_.hasPolicies) {
            actions.demoConflict = demoConflict_;
            if (dataDemoAccess_.fileEnabled || dataDemoAccess_.sampleEnabled)
                actions.toggleDemoConflict = onCurrentBody([this](DemoConflictChoice choice) {
                    const auto access = demoAccess();
                    if (!access.hasPolicies || (!access.fileEnabled && !access.sampleEnabled))
                        return;
                    cancelDemoList();
                    demoConflict_ = demoConflict_ == choice ? DemoConflictChoice::Skip : choice;
                    showData(choice == DemoConflictChoice::Overwrite
                                 ? DataEntry::OverwriteProtocol
                                 : DataEntry::RenameAutomatically);
                });
        }
        actions.logRetention = displayedRetention();
        dataAnchor_ = restore;
        if (actions.logRetention && actions_.changeLogRetention)
            actions.openLogRetention = onCurrentBody([this] { showLogRetention(); });
        if (actionEnabled_) {
            actions.clearNodes = onCurrentBody([this] {
                if (!canClearNodes())
                    return;
                const auto scope = *catalog_.clearScope;
                dataAnchor_ = DataEntry::ClearNodes;
                desktop.confirmClear(
                    scope.count, scope.generation.has_value(), onCurrentBody([this, scope] {
                        if (body_ != Body::Data || !canClearNodes() || catalog_.clearScope != scope)
                            return;
                        feedbackOwner_ = RootPage::Data;
                        auto clear = actions_.clear;
                        clear(scope);
                    }));
            });
        }
        desktop.present(pages::DataPage::build(std::move(actions), dataAnchor_));
    }

    std::optional<pages::LatencyMethod> displayedProbeMethod() const {
        if (catalog_.preferences) {
            for (const auto& [value, display] : probeMethods)
                if (catalog_.preferences->probeMethod == value)
                    return display;
        }
        return {};
    }

    void showProbeMethod() {
        const auto current = displayedProbeMethod();
        if (!current) {
            select(root_);
            return;
        }
        rememberPosition();
        switchBody(Body::ProbeMethod);
        std::function<void(pages::LatencyMethod)> choose;
        if (catalog_.canChangePreferences && actions_.changeProbeMethod) {
            choose = onCurrentBody([this](pages::LatencyMethod choice) {
                for (const auto& [value, display] : probeMethods) {
                    if (choice == display) {
                        submittedPreference_ = ProbeMethodOrigin{root_};
                        actions_.changeProbeMethod(value);
                        return;
                    }
                }
            });
        }
        auto back = onCurrentBody([this] {
            if (root_ == RootPage::Home) {
                select(RootPage::Home);
                desktop.focusProbeMethod();
            } else {
                showSettings(SettingsEntry::LatencyMethod);
            }
        });
        desktop.present(
            pages::SettingsPage::probeMethods(root_, *current, std::move(back), std::move(choose)));
        showPreferenceFeedback();
    }

    void showLanguage() {
        switchBody(Body::Language);
        std::function<void(pages::DisplayLanguage)> choose;
        if (actions_.changeLanguage && catalog_.canChangePreferences) {
            choose = onCurrentBody([this](pages::DisplayLanguage choice) {
                submittedPreference_ = SettingsEntry::Language;
                actions_.changeLanguage(
                    choice == pages::DisplayLanguage::English   ? LanguageChoice::English
                    : choice == pages::DisplayLanguage::Chinese ? LanguageChoice::SimplifiedChinese
                                                                : LanguageChoice::Default);
            });
        }
        desktop.present(pages::SettingsPage::languages(
            currentLanguage(), onCurrentBody([this] { showSettings(SettingsEntry::Language); }),
            std::move(choose)));
        showPreferenceFeedback();
    }

    void showFrequency(UpdatePreference option) {
        switchBody(Body::Frequency);
        frequency_ = option;
        std::function<void(pages::UpdateInterval)> choose;
        if (actions_.changeUpdateFrequency && catalog_.canChangePreferences) {
            choose = onCurrentBody([this, option](pages::UpdateInterval interval) {
                UpdateFrequency value{};
                switch (interval) {
                case pages::UpdateInterval::Manual:
                    value = UpdateFrequency::Manual;
                    break;
                case pages::UpdateInterval::Hours6:
                    value = UpdateFrequency::Hours6;
                    break;
                case pages::UpdateInterval::Daily:
                    value = UpdateFrequency::Daily;
                    break;
                case pages::UpdateInterval::Weekly:
                    value = UpdateFrequency::Weekly;
                    break;
                default:
                    return;
                }
                submittedPreference_ = option.entry;
                actions_.changeUpdateFrequency(option.target, value);
            });
        }
        desktop.present(pages::SettingsPage::frequencies(
            option.entry, displayInterval((*catalog_.preferences).*option.value),
            onCurrentBody([this, option] { showSettings(option.entry); }), std::move(choose)));
        showPreferenceFeedback();
    }

    void showSettings(std::optional<SettingsEntry> restore = {}) {
        switchBody(Body::Settings);
        settingsAnchor_ = restore;
        pages::SettingsActions actions{};
        if (catalog_.preferences) {
            actions.values.language = pages::SettingsPage::languageName(currentLanguage());
            if (actions_.changeLanguage)
                actions.language = onCurrentBody([this] { showLanguage(); });
            if (auto method = displayedProbeMethod()) {
                actions.values.latencyMethod = pages::SettingsPage::methodName(*method);
                if (actions_.changeProbeMethod)
                    actions.latencyMethod = onCurrentBody([this] { showProbeMethod(); });
            }
            auto bindUpdate = [this](UpdatePreference option, QString& label,
                                     std::function<void()>& open) {
                label = pages::SettingsPage::frequencyName(
                    displayInterval((*catalog_.preferences).*option.value));
                if (actions_.changeUpdateFrequency)
                    open = onCurrentBody([this, option] { showFrequency(option); });
            };
            bindUpdate(profileUpdates, actions.values.profileUpdate, actions.profileUpdate);
            bindUpdate(subscriptionUpdates, actions.values.subscriptionUpdate,
                       actions.subscriptionUpdate);
            bindUpdate(regionUpdates, actions.values.regionDatabaseUpdate,
                       actions.regionDatabaseUpdate);
            actions.values.vpnReminder = catalog_.preferences->vpnReminder;
            actions.values.gentlePolicy = catalog_.preferences->gentlePolicy;
            actions.values.excludeRoute = catalog_.preferences->excludeRoute;
            actions.values.lightMode = catalog_.preferences->lightMode;
            if (actions_.changePreferenceSwitch && catalog_.canChangePreferences) {
                auto toggle = [this](SettingsEntry entry, PreferenceSwitch target) {
                    return onCurrentBody([this, entry, target](bool next) {
                        settingsAnchor_ = entry;
                        submittedPreference_ = entry;
                        actions_.changePreferenceSwitch(target, next);
                    });
                };
                actions.vpnReminder =
                    toggle(SettingsEntry::VpnReminder, PreferenceSwitch::VpnReminder);
                actions.gentlePolicy =
                    toggle(SettingsEntry::GentlePolicy, PreferenceSwitch::GentlePolicy);
                actions.excludeRoute =
                    toggle(SettingsEntry::ExcludeRoute, PreferenceSwitch::ExcludeRoute);
                actions.lightMode = toggle(SettingsEntry::LightMode, PreferenceSwitch::LightMode);
            }
        }
        actions.about = onCurrentBody([this] { showAbout({}); });
        desktop.present(pages::SettingsPage::build(std::move(actions), restore));
    }

    void showReference(pages::ReferenceTopic topic) {
        topic_ = topic;
        switchBody(Body::Reference);
        desktop.present(pages::SettingsPage::reference(
            topic, onCurrentBody([this, topic] { showAbout(topic); })));
    }

    void showAbout(std::optional<pages::ReferenceTopic> restore) {
        switchBody(Body::About);
        desktop.present(pages::SettingsPage::about(
            onCurrentBody([this] { showSettings(SettingsEntry::About); }),
            onCurrentBody([this](pages::ReferenceTopic topic) { showReference(topic); }), restore));
    }

    void refresh() {
        if (body_ == Body::Activity)
            return;
        // 同一次订阅读取期间，保留原有表单和模态。重建空页会使正在等待的查询失效。
        if (subscription_ && onlineEditor_ && subscription_->stage == Stage::Committing) {
            std::function<void()> cancel;
            if (catalog_.canCancelSubscription && actions_.cancelSubscriptionCommit &&
                !subscription_->cancelRequested) {
                cancel = [this, alive = std::weak_ptr{subscription_}] {
                    if (alive.expired() || subscription_->cancelRequested ||
                        !catalog_.canCancelSubscription || !actions_.cancelSubscriptionCommit)
                        return;
                    subscription_->cancelRequested = true;
                    auto request = actions_.cancelSubscriptionCommit;
                    request();
                };
            }
            desktop.setSubscriptionCancellation(std::move(cancel));
            if (!catalog_.error.empty())
                return desktop.setProgress(QString::fromStdString(catalog_.error));
            return desktop.setProgress(catalog_.cancellingSubscription
                                           ? uiText("正在取消", "Cancelling")
                                           : uiText("正在添加订阅", "Adding subscription"));
        }
        if (subscription_ && (subscription_->stage == Stage::Previewing ||
                              subscription_->stage == Stage::Committing))
            return;
        // 测量进度和旁路同步不能把用户从偏好子页带回根页。
        if (body_ == Body::LogRetention || body_ == Body::ProbeMethod) {
            showPreferenceFeedback();
            return;
        }
        if (routingPage()) {
            if (!catalog_.routingAvailable) {
                select(RootPage::Home);
            } else
                showRoutingFeedback();
            return;
        }
        if (body_ == Body::Editor) {
            std::function<void(pages::SubscriptionSubmission)> previewSubscription;
            if (canPreviewSubscription())
                previewSubscription = onCurrentBody([this](pages::SubscriptionSubmission input) {
                    readSubscription(std::move(input));
                });
            desktop.setCanEdit(
                canSaveNode() && actions_.preview && actions_.confirm && actions_.discard,
                editing_ || onlineEditor_ ? std::function<void()>{} : demoListAction(),
                onCurrentBody([this] { cancelDemoList(); }), std::move(previewSubscription));
        } else if (root_ == RootPage::Home) {
            if (catalog_.nodes.empty() && catalog_.groups.empty()) {
                homePosition_.reset();
                const bool enabled = disconnected_ && !catalog_.busy && stage_ == Stage::Idle;
                if (body_ != Body::Empty || actionEnabled_ != enabled ||
                    quickSubscriptionEnabled_ != (enabled && !catalog_.offline()) ||
                    demoListEnabled_ != canPreviewDemoList()) {
                    switchBody(Body::Empty);
                    actionEnabled_ = enabled;
                    quickSubscriptionEnabled_ = enabled && !catalog_.offline();
                    pages::HomeActions actions{};
                    actions.importDemoList = demoListAction();
                    demoListEnabled_ = bool(actions.importDemoList);
                    if (enabled) {
                        actions.addNode =
                            onCurrentBody([this] { editNode(NodeEditorStart::Subscription); });
                        actions.manualNode =
                            onCurrentBody([this] { editNode(NodeEditorStart::Manual); });
                        actions.scanSample =
                            onCurrentBody([this] { editNode(NodeEditorStart::ScanSample); });
                        if (quickSubscriptionEnabled_)
                            actions.addSubscription = onCurrentBody([this] { openSubscription(); });
                    }
                    desktop.present(pages::HomePage::emptyCatalog(std::move(actions)));
                }
            } else {
                if (body_ != Body::Nodes) {
                    switchBody(Body::Nodes);
                }
                presentNodes();
                if (homePosition_) {
                    desktop.restorePosition(*homePosition_);
                    homePosition_.reset();
                }
            }
            if (catalog_.deletingSubscription)
                return desktop.setProgress(
                    catalog_.error.empty()
                        ? QString::fromUtf8(uiText("正在删除订阅", "Deleting subscription"))
                        : QString::fromStdString(catalog_.error));
            if (catalog_.pauseAction == PauseAction::Resume)
                return desktop.setProgress(uiText("正在恢复连接", "Resuming connection"));
            if (catalog_.pauseAction == PauseAction::Cancel)
                return desktop.setProgress(uiText("正在取消暂停", "Cancelling pause"));
        } else if (root_ == RootPage::Config) {
            if (!profile_ &&
                (body_ != Body::Config || actionEnabled_ != canAddProfile() ||
                 profileUrlEnabled_ !=
                     (actionEnabled_ && actions_.prepareProfileUrl && !catalog_.offline()) ||
                 profileActivationEnabled_ != canActivateProfile() ||
                 profileDefaultEnabled_ != canSetDefaultProfile() ||
                 ruleTestEnabled_ != canTestRules() || profileDetailsEnabled_ != canReadProfile()))
                showConfig();
            if (retest_ && catalog_.routing.changingMode && catalog_.error.empty())
                return desktop.setProgress(uiText("正在切换路由", "Switching routing mode"));
            if (catalog_.settingDefaultProfile && catalog_.error.empty())
                return desktop.setProgress(uiText("正在设置默认配置", "Setting default profile"));
            if (catalog_.activatingProfile && catalog_.error.empty())
                return desktop.setProgress(uiText("正在启用配置", "Activating profile"));
        } else if (root_ == RootPage::Data) {
            if (body_ != Body::Data || actionEnabled_ != canClearNodes() ||
                exportEnabled_ != canExportNodeList() || dataDemoAccess_ != demoAccess())
                showData(body_ == Body::Data ? dataAnchor_ : std::nullopt);
            if (catalog_.clearingNodes)
                return desktop.setProgress(
                    catalog_.error.empty()
                        ? QString::fromUtf8(uiText("正在删除节点", "Deleting nodes"))
                        : QString::fromStdString(catalog_.error));
        } else {
            return;
        }
        if (onlineEditor_ && stage_ == Stage::Committing && catalog_.busy && catalog_.error.empty())
            return desktop.setProgress(uiText("正在添加节点", "Adding node"));
        if (onlineSubscriptionCancelled_ && catalog_.error.empty())
            return desktop.setProgress(uiText("已取消添加订阅", "Subscription cancelled."));
        desktop.setFeedback(!feedbackOwner_ || *feedbackOwner_ == root_
                                ? QString::fromStdString(catalog_.error)
                                : QString{});
    }

    void cancelDetails() {
        if (!detailsLifetime_)
            return;
        detailsLifetime_.reset();
        if (actions_.cancelDetails)
            actions_.cancelDetails();
    }

    void showDetails(std::uint64_t id) {
        cancelDetails();
        if (!findNode(id))
            return;
        if (!actions_.requestDetails) {
            // 只读页面装配可以直接展示已给定的行。正式 SDK 绑定始终提供查询。
            displayDetails(id, {});
            return;
        }
        detailsLifetime_ = std::make_shared<DetailsLifetime>();
        actions_.requestDetails(
            id, [this, id, alive = std::weak_ptr{detailsLifetime_}](NodeDetailsView detail) {
                // 回调可能晚于窗口释放。先检查本次查询寿命，再访问导航对象。
                if (alive.expired() || detail.id != id)
                    return;
                detailsLifetime_.reset();
                displayDetails(id, std::move(detail));
            });
    }

    void displayDetails(std::uint64_t id, std::optional<NodeDetailsView> facts) {
        const auto* node = findNode(id);
        if (!node) {
            return;
        }
        std::function<void()> favorite;
        if (canWrite() && actions_.favorite) {
            favorite = [this, id, value = !node->favorite] {
                if (canWrite() && findNode(id) && actions_.favorite) {
                    feedbackOwner_ = RootPage::Home;
                    actions_.favorite(id, value);
                }
            };
        }
        auto details = project(*node);
        if (facts) {
            details.latency = QString::fromStdString(facts->latency);
            details.udpForwarding = facts->udpForwarding;
            details.tcpFastOpen = facts->tcpFastOpen;
        }
        const auto group = std::ranges::find(catalog_.groups, node->groupId, &CatalogGroupView::id);
        if (group != catalog_.groups.end()) {
            details.groupName = groupLabel(*group);
        }
        const bool subscribed = group != catalog_.groups.end() && group->subscriptionId;
        if (!subscribed && facts && facts->editor && canWrite() && actions_.preview &&
            actions_.confirm && actions_.discard) {
            const auto& fields = *facts->editor;
            // 即使详情属于同一节点，也必须与当前列表的协议一致，才可复用已保存的认证。
            const auto binding = std::ranges::find(passwordBindings, fields.passwordProtocol,
                                                   &PasswordBinding::view);
            const bool matches =
                fields.vless
                    ? fields.passwordProtocol == PasswordViewProtocol::Http &&
                          (node->protocol == "VLESS" || node->protocol.starts_with("VLESS / "))
                    : binding != passwordBindings.end() && node->protocol == binding->name;
            const bool acceptsCertificateName =
                fields.vless ? fields.vless->tls
                             : fields.passwordProtocol == PasswordViewProtocol::TrojanTls;
            if (!matches || (fields.vless && fields.passwordTcpFastOpen) ||
                (!acceptsCertificateName && !fields.certificateName.empty())) {
                desktop.showDetails(details, std::move(favorite));
                return;
            }
            pages::LocalNodeEditor editor{details, QString::fromStdString(fields.host), fields.port,
                                          fields.authenticated};
            editor.passwordProtocol = binding->page;
            editor.certificateName = QString::fromStdString(fields.certificateName);
            editor.passwordTcpFastOpen = fields.passwordTcpFastOpen;
            if (fields.vless)
                editor.vless = pages::VlessPageOptions{
                    fields.vless->tls, fields.vless->vision, fields.vless->multiplex,
                    fields.vless->tcpFastOpen, fields.vless->xudp};
            editNode(NodeEditorStart::Manual, std::move(editor));
            return;
        }
        desktop.showDetails(details, std::move(favorite));
    }

    bool interrupted() const {
        const auto& fact = catalog_.interruption;
        return fact && fact->instance && fact->nodeId && fact->nodeId == catalog_.selected &&
               catalog_.available && disconnected_ && !catalog_.connection &&
               !catalog_.connectionGeneration && !catalog_.disconnecting && findNode(fact->nodeId);
    }

    void openInterruption() {
        if (!interrupted() || !canWrite() || !catalog_.canToggleConnection ||
            !actions_.toggleConnection || listEditing_)
            return;
        cancelDetails();
        const auto scope = *catalog_.interruption;
        const auto valid = [this, scope, catalog = catalog_.catalogRevision,
                            runtime = catalog_.runtimeRevision] {
            return body_ == Body::Nodes && !listEditing_ && interrupted() && canWrite() &&
                   catalog_.canToggleConnection && catalog_.interruption == scope &&
                   catalog_.catalogRevision == catalog && catalog_.runtimeRevision == runtime;
        };
        std::vector<pages::HomeNode> others;
        if (actions_.select) {
            for (const auto& node : catalog_.nodes) {
                if (!node.id || node.id == scope.nodeId)
                    continue;
                auto row = project(node);
                const auto group =
                    std::ranges::find(catalog_.groups, node.groupId, &CatalogGroupView::id);
                if (group != catalog_.groups.end())
                    row.groupName = groupLabel(*group);
                others.push_back(std::move(row));
            }
        }
        desktop.showInterruptedConnection(QString::fromStdString(findNode(scope.nodeId)->name),
                                          others, onCurrentBody([this, valid] {
                                              if (!valid() || !actions_.toggleConnection)
                                                  return;
                                              feedbackOwner_ = RootPage::Home;
                                              auto retry = actions_.toggleConnection;
                                              retry();
                                          }),
                                          onCurrentBody([this, valid](std::uint64_t id) {
                                              if (valid())
                                                  selectNode(id);
                                          }));
    }

    bool canResolvePause(PauseAction action) const {
        return !closing_ && !disconnected_ && !catalog_.busy && !catalog_.connection &&
               (action == PauseAction::Cancel || !catalog_.offline()) &&
               !catalog_.connectionGeneration && !catalog_.available && catalog_.pause &&
               catalog_.pause->pauseId && catalog_.pause->instance &&
               !catalog_.pause->resumeTime.empty() && catalog_.selected &&
               findNode(*catalog_.selected) && catalog_.pauseAction == PauseAction::Idle &&
               catalog_.canToggleConnection && actions_.resolvePause;
    }

    std::function<void()> pauseAction(PauseAction action) {
        if (!canResolvePause(action))
            return {};
        return onCurrentBody([this, plan = *catalog_.pause, action] {
            if (!canResolvePause(action) || catalog_.pause != plan)
                return;
            feedbackOwner_ = RootPage::Home;
            auto request = actions_.resolvePause;
            request(plan, action);
        });
    }

    void showConnection(const QString& selected) {
        if (closing_ || !catalog_.connection || showingConnection_ || catalog_.busy) {
            return;
        }
        cancelDetails();
        if (!actions_.requestConnectionDetails)
            return displayConnection(selected, *catalog_.connection);
        feedbackOwner_ = RootPage::Home;
        detailsLifetime_ = std::make_shared<DetailsLifetime>();
        actions_.requestConnectionDetails([this, selected, alive = std::weak_ptr{detailsLifetime_}](
                                              ActiveConnectionDetailsView connection) {
            if (alive.expired())
                return;
            detailsLifetime_.reset();
            displayConnection(selected, connection);
        });
    }

    void displayConnection(const QString& selected, const ActiveConnectionDetailsView& connection) {
        pages::ConnectionDetails details{selected, std::nullopt,
                                         QString::fromStdString(connection.route),
                                         QString::fromStdString(connection.duration)};
        details.localHttpPort = connection.localHttpPort;
        if (connection.active)
            details.active = QString::fromStdString(*connection.active);
        std::function<void(std::uint64_t)> switchNode;
        details.returnToSelection = usingFallback();
        const auto target =
            details.returnToSelection ? catalog_.selected : connection.previousNodeId;
        if (connection.active && target && *target && canSelectOnline() && findNode(*target) &&
            (details.returnToSelection || target != catalog_.selected)) {
            details.switchTarget = detailsTarget_ = target;
            // 冻结本次详情的所选或历史目标。同名出口的变更也会撤销这次授权。
            switchNode = onCurrentBody([this, target, generation = catalog_.connectionGeneration,
                                        catalog = catalog_.catalogRevision,
                                        runtime = catalog_.runtimeRevision](std::uint64_t id) {
                if (target == id && detailsTarget_ == id && canSelectOnline() &&
                    generation == catalog_.connectionGeneration &&
                    catalog == catalog_.catalogRevision && runtime == catalog_.runtimeRevision)
                    selectNode(id);
            });
        }
        std::function<void()> pause;
        if (catalog_.canPauseConnection && catalog_.connectionGeneration &&
            actions_.pauseConnection)
            pause = onCurrentBody([this, generation = catalog_.connectionGeneration] {
                if (closing_ || catalog_.busy || !catalog_.connection ||
                    !catalog_.canPauseConnection || catalog_.connectionGeneration != generation ||
                    !actions_.pauseConnection)
                    return;
                feedbackOwner_ = RootPage::Home;
                auto request = actions_.pauseConnection;
                request(generation);
            });
        showingConnection_ = true;
        const bool opened = desktop.showConnectionDetails(
            details, std::move(switchNode),
            [this] {
                detailsTarget_.reset();
                showingConnection_ = false;
                ratesLifetime_.reset();
                if (auto release = std::exchange(releaseRates_, {})) {
                    release();
                }
            },
            std::move(pause));
        if (!opened) {
            detailsTarget_.reset();
            showingConnection_ = false;
            return;
        }
        if (showingConnection_ && actions_.observeRates) {
            // 订阅可能同步交付故障，导致详情在取得释放动作前已关闭。
            ratesLifetime_ = std::make_shared<DetailsLifetime>();
            const auto alive = std::weak_ptr{ratesLifetime_};
            auto release =
                actions_.observeRates([this, alive](std::optional<TrafficRatesView> rates) {
                    if (alive.expired())
                        return;
                    if (!rates)
                        return desktop.setConnectionRates({});
                    desktop.setConnectionRates(pages::ConnectionRates{
                        rates->uploadBytesPerSecond, rates->downloadBytesPerSecond});
                });
            if (!alive.expired()) {
                releaseRates_ = std::move(release);
            } else if (release) {
                release();
            }
        }
    }

    static QString groupLabel(const CatalogGroupView& group) {
        if (!group.subscriptionId && group.name == "本地")
            return uiText("本地", "Local nodes");
        return QString::fromStdString(group.name);
    }

    bool canRefreshSubscription() const {
        return !closing_ && !listEditing_ && !catalog_.offline() && !catalog_.busy &&
               stage_ == Stage::Idle && catalog_.canRefreshSubscription &&
               actions_.refreshSubscription &&
               (canWrite() ||
                (!disconnected_ && catalog_.connection && catalog_.connectionGeneration));
    }

    bool canRefreshAll() const {
        if (closing_ || listEditing_ || !actions_.refreshAll || catalog_.disconnecting)
            return false;
        if (catalog_.refreshBatch != RefreshBatchState::Idle)
            return catalog_.refreshBatch == RefreshBatchState::Cancellable && catalog_.busy &&
                   actions_.cancelRefreshAll;
        return canRefreshSubscription() &&
               std::ranges::any_of(catalog_.groups, [](const auto& group) {
                   return group.subscriptionId.value_or(0) != 0;
               });
    }

    static QString refreshStatus(GroupRefresh state) {
        switch (state) {
        case GroupRefresh::Pending:
            return uiText("待更新", "Pending");
        case GroupRefresh::Updating:
        case GroupRefresh::Retrying:
            return uiText("更新中", "Updating");
        case GroupRefresh::Checking:
            return uiText("正在核查", "Checking");
        case GroupRefresh::Failed:
            return uiText("更新失败", "Update failed");
        case GroupRefresh::Cancelled:
            return uiText("更新已取消", "Update cancelled");
        case GroupRefresh::Skipped:
            return uiText("未执行", "Skipped");
        case GroupRefresh::Unconfirmed:
            return uiText("更新未确认", "Update unconfirmed");
        case GroupRefresh::Idle:
            return {};
        }
        return {};
    }

    void presentNodes() {
        pages::HomeCatalog view;
        view.total = static_cast<int>(catalog_.nodes.size());
        view.query = query_;
        view.expanded = expanded_;
        view.order = order_;
        view.favoritesOnly = favoritesOnly_;
        view.listEditing = listEditing_;
        view.canEditList = catalogReady() && !catalog_.measurementPending;
        view.markedNodes = markedNodes_;
        view.canWrite = !listEditing_ && canWrite();
        view.canAppendHttpOnline =
            onlineAppendAuthorized() && !catalog_.busy && stage_ == Stage::Idle;
        view.canAppendSubscriptionOnline =
            onlineSubscriptionAuthorized() && !catalog_.busy && stage_ == Stage::Idle;
        // 列表在目录变更时复用，当前能力随投影更新，不以首次挂载为准。
        view.canSelectOnline = canSelectOnline();
        view.canSelect = (view.canWrite && actions_.select) || view.canSelectOnline;
        view.measurementPending = catalog_.measurementPending;
        view.canMeasure = canMeasureLatency() && catalog_.canTestSingle && actions_.testLatency;
        view.canRefreshGroup = canRefreshSubscription();
        view.canRefreshAll = canRefreshAll();
        if (catalog_.refreshBatch == RefreshBatchState::Cancellable)
            view.batchAction = uiText("取消更新", "Cancel refresh");
        else if (catalog_.refreshBatch == RefreshBatchState::Cancelling)
            view.batchAction = uiText("正在取消", "Cancelling");
        else if (catalog_.refreshBatch == RefreshBatchState::Waiting)
            view.batchAction = uiText("更新中", "Updating");
        view.canRenameSubscription = canRenameSubscription();
        view.target = disconnected_ ? uiText("未选择节点", "No node selected")
                                    : uiText("正在核查", "Checking");
        const auto filter = query_.trimmed();
        const bool deleteEnabled = canDeleteSubscription();
        std::map<std::uint64_t, std::size_t> groupIndex;
        for (const auto& source : catalog_.groups) {
            if (!source.id || !groupIndex.emplace(source.id, view.groups.size()).second) {
                continue;
            }
            const auto state = groupExpansion_.find(source.id);
            const bool open = state == groupExpansion_.end() ? expanded_ : state->second;
            const bool retrying = source.refresh == GroupRefresh::Retrying;
            view.groups.push_back(
                {source.id,
                 groupLabel(source),
                 {},
                 0,
                 open,
                 source.subscriptionId.value_or(0) != 0,
                 QString::fromStdString(source.updatedAt),
                 refreshStatus(source.refresh),
                 retrying || source.refresh == GroupRefresh::Pending ||
                     source.refresh == GroupRefresh::Updating ||
                     source.refresh == GroupRefresh::Checking,
                 retrying || source.refresh == GroupRefresh::Failed ||
                     source.refresh == GroupRefresh::Unconfirmed,
                 canReplaceSource(source),
                 deleteEnabled && catalog_.subscriptionRemovals.contains(source.id)});
        }
        if (!view.groups.empty()) {
            view.expanded = std::ranges::any_of(view.groups, &pages::HomeNodeGroup::expanded);
        }
        for (const auto& node : catalog_.nodes) {
            const auto it = groupIndex.find(node.groupId);
            if (!view.groups.empty() && it == groupIndex.end()) {
                continue;
            }
            auto* group = it == groupIndex.end() ? nullptr : &view.groups[it->second];
            if (group) {
                ++group->total;
            }
            auto row = project(node);
            if (row.selected) {
                view.canLocate = true;
                if (disconnected_ || catalog_.connection || catalog_.waitingNetwork) {
                    view.target = row.name;
                }
            }
            if ((!favoritesOnly_ || node.favorite) &&
                (row.name.contains(filter, Qt::CaseInsensitive) ||
                 row.protocol.contains(filter, Qt::CaseInsensitive) ||
                 row.regionCode.contains(filter, Qt::CaseInsensitive) ||
                 (group ? group->name : QString::fromUtf8(uiText("本地节点", "Local nodes")))
                     .contains(filter, Qt::CaseInsensitive))) {
                (group ? group->rows : view.nodes).push_back(std::move(row));
            }
        }
        if (order_ != pages::HomeOrder::Source) {
            auto before = [this](const auto& a, const auto& b) {
                if (order_ == pages::HomeOrder::Name)
                    return QString::localeAwareCompare(a.name, b.name) < 0;
                // 超时、待测和无结果没有毫秒值。在有效结果之后保持来源顺序。
                return a.latencyMs && (!b.latencyMs || *a.latencyMs < *b.latencyMs);
            };
            std::ranges::stable_sort(view.nodes, before);
            for (auto& group : view.groups)
                std::ranges::stable_sort(group.rows, before);
        }
        pages::CatalogPageActions actions;
        if (auto method = displayedProbeMethod()) {
            view.probeMethod = pages::SettingsPage::methodName(*method);
            if (actions_.changeProbeMethod)
                actions.chooseMethod = onCurrentBody([this] { showProbeMethod(); });
        }
        if (catalog_.waitingNetwork && view.canLocate && !catalog_.connection &&
            !catalog_.connectionGeneration && !catalog_.pause && !catalog_.available) {
            view.waitingNetwork = true;
            view.target =
                QString::fromUtf8(uiText("等待联网 · ", "Waiting for network · ")) + view.target;
        } else if (catalog_.pause && catalog_.pause->pauseId && catalog_.pause->instance &&
                   !catalog_.pause->resumeTime.empty()) {
            view.paused = true;
            view.target = QString::fromUtf8(uiText("暂停至 ", "Paused until ")) +
                          QString::fromStdString(catalog_.pause->resumeTime);
            actions.showConnection = pauseAction(PauseAction::Resume);
            actions.toggleConnection = pauseAction(PauseAction::Cancel);
        } else if (catalog_.pausing) {
            view.connected = catalog_.connection.has_value();
            view.target = uiText("正在暂停", "Pausing");
        } else if (catalog_.connection) {
            view.connected = true;
            const auto selected = view.target;
            if (catalog_.disconnecting)
                view.target = uiText("正在断开", "Disconnecting");
            else if (usingFallback())
                view.target = QString::fromUtf8(uiText("回退 · ", "Fallback · ")) +
                              QString::fromStdString(*catalog_.connection->active);
            if (!catalog_.busy)
                actions.showConnection =
                    onCurrentBody([this, selected] { showConnection(selected); });
        } else if (interrupted()) {
            view.target = QString::fromUtf8(uiText("连接已中断 · ", "Connection interrupted · ")) +
                          view.target;
            if (view.canWrite && !catalog_.offline() && catalog_.canToggleConnection &&
                actions_.toggleConnection)
                actions.showConnection = onCurrentBody([this] { openInterruption(); });
        }
        // 网络观察只修饰连接行。定位、搜索和详情继续使用原始节点名。
        if (!view.waitingNetwork && !catalog_.pausing && !catalog_.disconnecting &&
            (catalog_.offline() || catalog_.networkStatus == NetworkViewStatus::Unknown)) {
            const auto status =
                QString::fromUtf8(catalog_.offline() ? uiText("已离线", "Offline")
                                                     : uiText("网络状态未知", "Network unknown"));
            view.target = view.canLocate ? status + QStringLiteral(" · ") + view.target : status;
        }
        // 断开须有当前连接事实，发起连接须有已确认且仍在目录中的目标。
        // 展示权限不会点亮开关，受理也不改变连接或选中事实。
        const bool refreshing =
            catalog_.connectionGeneration &&
            (catalog_.refreshBatch != RefreshBatchState::Idle ||
             std::ranges::any_of(catalog_.groups, [](const auto& group) {
                 return group.subscriptionId && (group.refresh == GroupRefresh::Updating ||
                                                 group.refresh == GroupRefresh::Retrying ||
                                                 group.refresh == GroupRefresh::Checking);
             }));
        const bool canToggle =
            !closing_ && !catalog_.pause && !catalog_.pausing && !catalog_.disconnecting &&
            (view.connected || view.waitingNetwork
                 ? !disconnected_ && (!catalog_.busy || refreshing) && stage_ == Stage::Idle
                 : !catalog_.offline() && view.canWrite && view.canLocate);
        if (catalog_.connectionStart != ConnectionStart::Idle && !view.connected &&
            !view.waitingNetwork) {
            view.target = catalog_.connectionStart == ConnectionStart::Cancelling
                              ? uiText("正在取消", "Cancelling")
                              : uiText("正在连接", "Connecting");
            if (catalog_.connectionStart == ConnectionStart::Cancellable &&
                actions_.cancelConnectionStart && catalog_.busy && !closing_) {
                view.canCancelConnection = true;
                actions.toggleConnection = onCurrentBody([this] {
                    if (catalog_.connectionStart == ConnectionStart::Cancellable &&
                        actions_.cancelConnectionStart && !closing_)
                        actions_.cancelConnectionStart();
                });
            }
        } else if (catalog_.canToggleConnection && canToggle && actions_.toggleConnection) {
            actions.toggleConnection = onCurrentBody(
                [this, waiting = view.waitingNetwork, toggle = actions_.toggleConnection] {
                    if (waiting != catalog_.waitingNetwork || !catalog_.canToggleConnection)
                        return;
                    feedbackOwner_ = RootPage::Home;
                    toggle();
                });
        }
        if (catalog_.measurementPending) {
            if (catalog_.canCancelMeasurement && actions_.cancelMeasurement) {
                actions.testAll = onCurrentBody([this] {
                    if (catalog_.measurementPending && catalog_.canCancelMeasurement &&
                        actions_.cancelMeasurement)
                        actions_.cancelMeasurement();
                });
            }
        } else if (canMeasureLatency() && catalog_.canTestAll && view.total > 0 &&
                   actions_.testAll) {
            actions.testAll = onCurrentBody([this, test = actions_.testAll] {
                feedbackOwner_ = RootPage::Home;
                test();
            });
        }
        if (catalog_.routingAvailable) {
            const auto* scene = selectedScene();
            for (const auto& choice : catalog_.routing.choices) {
                if (scene && scene->mode == choice.mode)
                    view.routeName = QString::fromStdString(scene->name + " · " + choice.name);
                else if (!scene && choice.selected)
                    view.routeName = QString::fromStdString(choice.name);
            }
            actions.showRouting = onCurrentBody([this] { openRouting(); });
        }
        actions.editList = onCurrentBody([this](bool start) {
            if (start && (!catalogReady() || catalog_.measurementPending))
                return;
            leaveListEditing();
            listEditing_ = start;
            if (start)
                cancelDetails();
            presentNodes();
        });
        actions.markNodes = onCurrentBody([this](std::vector<std::uint64_t> ids, bool mark) {
            if (!listEditing_)
                return;
            for (const auto id : ids) {
                if (mark)
                    markedNodes_.insert(id);
                else
                    markedNodes_.erase(id);
            }
            presentNodes();
        });
        actions.addNode = onCurrentBody([this] {
            if (listEditing_)
                return;
            if (disconnected_)
                editNode(NodeEditorStart::Subscription);
            else if (const auto start = onlineEditorStart())
                editNode(*start);
        });
        actions.select = onCurrentBody([this](std::uint64_t id) { selectNode(id); });
        actions.details = onCurrentBody([this](std::uint64_t id) { showDetails(id); });
        actions.search = onCurrentBody([this](QString query) {
            query_ = std::move(query);
            presentNodes();
        });
        actions.sort = onCurrentBody([this](pages::HomeOrder order) {
            order_ = order;
            presentNodes();
        });
        actions.filterFavorites = onCurrentBody([this](bool enabled) {
            favoritesOnly_ = enabled;
            presentNodes();
        });
        actions.expand = onCurrentBody([this](bool enabled) {
            groupExpansion_.clear();
            expanded_ = enabled;
            presentNodes();
        });
        actions.expandGroup = onCurrentBody([this](std::uint64_t id, bool open) {
            groupExpansion_[id] = open;
            presentNodes();
        });
        actions.testLatency = onCurrentBody([this](std::uint64_t id) {
            if (canMeasureLatency() && catalog_.canTestSingle && actions_.testLatency &&
                findNode(id)) {
                actions_.testLatency(id);
            }
        });
        actions.renameSubscription =
            onCurrentBody([this](std::uint64_t groupId) { renameSubscription(groupId); });
        actions.refreshGroup = onCurrentBody([this](std::uint64_t id) {
            const auto group = std::ranges::find(catalog_.groups, id, &CatalogGroupView::id);
            if (canRefreshSubscription() && group != catalog_.groups.end() &&
                group->refresh != GroupRefresh::Pending &&
                group->refresh != GroupRefresh::Updating &&
                group->refresh != GroupRefresh::Retrying &&
                group->refresh != GroupRefresh::Checking && group->subscriptionId &&
                *group->subscriptionId != 0) {
                actions_.refreshSubscription(*group->subscriptionId);
            }
        });
        if (actions_.refreshAll)
            actions.refreshAll = onCurrentBody([this] {
                if (!canRefreshAll())
                    return;
                feedbackOwner_ = RootPage::Home;
                if (catalog_.refreshBatch == RefreshBatchState::Cancellable)
                    actions_.cancelRefreshAll();
                else
                    actions_.refreshAll();
            });
        actions.locate = onCurrentBody([this] {
            if (catalog_.selected && findNode(*catalog_.selected)) {
                query_.clear();
                favoritesOnly_ = false;
                // 全部折叠时保留默认值，只给目标组增加一次覆盖。无显式分组的本地列表除外。
                if (catalog_.groups.empty())
                    expanded_ = true;
                else
                    groupExpansion_[findNode(*catalog_.selected)->groupId] = true;
                presentNodes();
                desktop.locateNode(*catalog_.selected);
            }
        });
        desktop.presentNodes(std::move(view), std::move(actions));
    }

    RootPage root_ = RootPage::Home;
    SceneViewId sceneEditor_{SceneViewId::Home};
    int fallbackFocus_{-1};
    bool disconnected_ = false;
    CatalogView catalog_;
    CatalogActions actions_;
    Stage stage_ = Stage::Idle;
    pages::ReferenceTopic topic_{};
    UpdatePreference frequency_ = profileUpdates;
    std::optional<SettingsEntry> settingsAnchor_;
    std::optional<DataEntry> dataAnchor_;
    std::variant<std::monostate, SettingsEntry, DataEntry, ProbeMethodOrigin> submittedPreference_;
    Body body_ = Body::Other;
    bool actionEnabled_ = false;
    bool exportEnabled_{};
    struct ExportPicker {};
    std::weak_ptr<ExportPicker> exportPicker_;
    std::optional<int> pendingExportCount_;
    struct ActivityRead {};
    bool activityOpen_{};
    std::shared_ptr<ActivityRead> activityRead_;
    std::optional<ActivityPageView> activityPage_;
    struct SubscriptionLifetime {
        Stage stage{Stage::Idle};
        std::uint64_t attempt{};
        QString quickRemark;
        SubscriptionPreviewView expected{};
        std::uint64_t revision{};
        std::set<std::uint64_t> existingGroups;
        bool cancelRequested{};
        std::optional<std::uint64_t> replacement{};
    };
    std::shared_ptr<SubscriptionLifetime> subscription_;
    struct ProfileLifetime {
        Stage stage{Stage::Idle};
        std::uint64_t attempt{};
        ProfileSource source{ProfileSource::Editor};
    };
    std::shared_ptr<ProfileLifetime> profile_;
    struct RuleTestLifetime {
        std::uint64_t profileId{}, catalog{}, runtime{}, generation{}, attempt{};
        Stage stage{Stage::Idle};
        QString host;
    };
    std::shared_ptr<RuleTestLifetime> ruleTest_;
    std::optional<RuleTestLifetime> retest_;
    bool ruleTestEnabled_{};
    bool profileDetailsEnabled_{};
    bool profileActivationEnabled_{};
    bool profileDefaultEnabled_{};
    bool demoListEnabled_{};
    bool quickSubscriptionEnabled_{}, profileUrlEnabled_{};
    DemoAccess dataDemoAccess_{};
    bool awaitingDemoResult_{};
    DemoConflictChoice demoConflict_{DemoConflictChoice::Skip};
    bool closing_{};
    struct DemoListLifetime {
        bool confirming{};
    };
    std::shared_ptr<DemoListLifetime> demoListLifetime_;
    std::uint64_t generation_{};
    std::optional<pages::HomePosition> homePosition_;
    std::optional<NodeEditTarget> editing_;
    std::optional<NodeEditorStart> onlineEditor_;
    bool onlineSubscriptionCancelled_{};
    QString editorRemark_;
    std::optional<RootPage> feedbackOwner_;
    struct DetailsLifetime {};
    std::shared_ptr<DetailsLifetime> detailsLifetime_;
    std::shared_ptr<DetailsLifetime> ratesLifetime_;
    bool showingConnection_ = false;
    std::optional<std::uint64_t> detailsTarget_;
    std::function<void()> releaseRates_;
    QString query_;
    bool expanded_ = true;
    std::map<std::uint64_t, bool> groupExpansion_;
    bool listEditing_{};
    std::set<std::uint64_t> markedNodes_;
    bool favoritesOnly_ = false;
    pages::HomeOrder order_{pages::HomeOrder::Source};
};

ViewState::ViewState(std::function<void()> requestClose)
    : navigation_(std::make_unique<Navigation>(std::move(requestClose))) {
}

ViewState::~ViewState() = default;

void ViewState::show() {
    window()->show();
}

void ViewState::allowClose() {
    navigation_->desktop.allowClose();
}

void ViewState::setCloseRetry(std::function<void()> retry) {
    navigation_->desktop.setCloseRetry(std::move(retry));
}

void ViewState::setCloseFailure(bool failed) {
    navigation_->desktop.setCloseFailure(failed);
}

void ViewState::setDisconnectedConfirmed(bool confirmed) {
    navigation_->setDisconnectedConfirmed(confirmed);
}

void ViewState::bindCatalog(CatalogActions actions) {
    navigation_->bindCatalog(std::move(actions));
}

void ViewState::presentCatalog(CatalogView state) {
    navigation_->presentCatalog(std::move(state));
}

QWidget* ViewState::window() const {
    return navigation_->desktop.window();
}
} // namespace nuclearboat::ui::presentation
