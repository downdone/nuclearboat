// M01 · ui/pages/home · SYS-01、HOME-01　交付共用窗口与空目录、添加正文、订阅模态。
// 验证　tests/ui/pages/home/home.unit-tests.cpp
#include "home.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "connection-controls.hpp"
#include "desktop-shell.hpp"
#include "form-dialog.hpp"
#include "form-fields.hpp"
#include "grouped-list.hpp"
#include "node-list.hpp"

#include <QApplication>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QStringList>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace nuclearboat::ui::pages {
using containers::ActionGroup;
using containers::BodyPosition;
using containers::DesktopShell;
using containers::FormFields;
using containers::ItemSymbol;
using Section = DesktopShell::Section;
namespace {
QString rateText(std::uint64_t bytesPerSecond) {
    constexpr std::array units{"B/s", "KB/s", "MB/s", "GB/s", "TB/s", "PB/s", "EB/s"};
    double value = static_cast<double>(bytesPerSecond);
    std::size_t unit = 0;
    while (value >= 999.995 && unit + 1 < units.size()) {
        value /= 1000;
        ++unit;
    }
    auto number = QString::number(value, 'f', 2);
    while (number.endsWith('0'))
        number.chop(1);
    if (number.endsWith('.'))
        number.chop(1);
    return number + " " + units[unit];
}

struct PasswordBinding {
    PasswordPageProtocol page;
    containers::PasswordFormProtocol form;
};
constexpr std::array passwordBindings{
    PasswordBinding{PasswordPageProtocol::Http, containers::PasswordFormProtocol::Http},
    PasswordBinding{PasswordPageProtocol::Socks5, containers::PasswordFormProtocol::Socks5},
    PasswordBinding{PasswordPageProtocol::ShadowsocksAes128Gcm,
                    containers::PasswordFormProtocol::ShadowsocksAes128Gcm},
    PasswordBinding{PasswordPageProtocol::TrojanTls, containers::PasswordFormProtocol::TrojanTls}};
} // namespace

PageContent HomePage::emptyCatalog(HomeActions actions) {
    auto list = std::make_unique<containers::GroupedList>(std::vector<ActionGroup>{
        {{},
         {{uiText("添加订阅", "Add subscription"), ItemSymbol::Link, actions.addSubscription},
          {uiText("手动添加节点", "Add node manually"), ItemSymbol::Server,
           actions.manualNode ? actions.manualNode : actions.addNode},
          {uiText("扫描二维码（演示）", "Scan QR code (demo)"), ItemSymbol::Scan,
           actions.scanSample},
          {uiText("从文件导入", "Import from file"), ItemSymbol::Download,
           actions.importDemoList}}}});
    list->setAccessibleName(uiText("节点导入", "Import nodes"));
    return {RootPage::Home, "nuclearboat", std::move(list), std::move(actions.addNode)};
}

PageContent HomePage::addNode(std::function<void()> back) {
    auto form = std::make_unique<FormFields>(false, std::function<void(bool)>{});
    form->setEnabled(false);
    PageContent page{
        RootPage::Home, uiText("添加节点", "Add node"), std::move(form), {}, std::move(back)};
    page.showSave = true;
    return page;
}

namespace {
ActionGroup routeRows(const QString& title, const std::vector<RoutingChoice>& choices,
                      bool editPolicies = false) {
    using containers::RowIndicator;
    ActionGroup modes{title, {}};
    for (const auto& choice : choices) {
        QStringList state;
        if (!choice.value.isEmpty())
            state.push_back(choice.value);
        if (choice.selected)
            state.push_back(uiText("已选择", "Selected"));
        auto value = choice.value;
        if (choice.effective) {
            const auto active = uiText("生效中", "Active");
            state.push_back(active);
            if (!value.isEmpty())
                value += " · ";
            value += active;
        }
        containers::ActionRow row{
            choice.name,
            ItemSymbol::None,
            choice.selected && !choice.opensPage ? std::function<void()>{} : choice.choose,
            {},
            value,
            choice.selected ? RowIndicator::Selected : RowIndicator::Unselected,
            state.join(" · ")};
        if (editPolicies) {
            row.detailsName = choice.name + uiText("，编辑策略", ", edit policy");
            row.showDetails = choice.edit;
        }
        modes.rows.push_back(std::move(row));
    }
    return modes;
}

PageContent routePage(const QString& title, const QString& id, std::vector<ActionGroup> sections,
                      std::function<void()> back, int row = -1, int column = 0) {
    auto list = std::make_unique<containers::GroupedList>(std::move(sections));
    list->setAccessibleName(title);
    list->setObjectName(id);
    auto current = list->model()->index(row, column);
    for (int i = 0; !current.flags().testFlag(Qt::ItemIsEnabled) && i < list->model()->rowCount();
         ++i)
        current = list->model()->index(i, 0);
    const bool focus = current.flags().testFlag(Qt::ItemIsEnabled);
    if (focus)
        list->setCurrentIndex(current);
    PageContent page{RootPage::Home, title, std::move(list), {}, std::move(back)};
    page.focusBody = focus;
    return page;
}
} // namespace

PageContent HomePage::routing(std::function<void()> back, std::function<void()> openGroups,
                              std::vector<RoutingChoice> choices, std::optional<bool> fallback,
                              bool showLayout, bool focusScene) {
    using containers::RowIndicator;
    std::vector<ActionGroup> sections;
    if (fallback || showLayout) {
        const auto indicator = !fallback   ? RowIndicator::Default
                               : *fallback ? RowIndicator::SwitchOn
                                           : RowIndicator::SwitchOff;
        sections.push_back({{},
                            {{uiText("启用回退", "Enable fallback"),
                              ItemSymbol::None,
                              {},
                              {},
                              fallback ? "" : "—",
                              indicator,
                              fallback ? (*fallback ? uiText("开启", "On") : uiText("关闭", "Off"))
                                       : uiText("未确认", "Unconfirmed")}}});
    }
    if (showLayout && choices.empty())
        choices = {{uiText("配置", "Rule")},
                   {uiText("代理", "Proxy")},
                   {uiText("直连", "Direct")},
                   {uiText("场景", "Scenario")}};
    const auto title = uiText("全局路由", "Global routing");
    const auto sceneRow = focusScene ? static_cast<int>(choices.size() + sections.size()) - 1 : -1;
    ActionGroup settings{uiText("设置", "Settings"), {}};
    if (openGroups || showLayout)
        settings.rows.push_back(
            {uiText("分组", "Groups"), ItemSymbol::None, std::move(openGroups)});
    if (showLayout)
        settings.rows.push_back({uiText("场景", "Scenario"), ItemSymbol::None});
    sections.push_back(routeRows(title, choices));
    sections.push_back(std::move(settings));
    return routePage(title, "routingActions", std::move(sections), std::move(back), sceneRow);
}

PageContent HomePage::sceneRouting(std::function<void()> back, std::vector<RoutingChoice> choices,
                                   QString sceneName, int editRow) {
    if (sceneName.isEmpty())
        return routePage(uiText("场景", "Scene"), "sceneActions",
                         {routeRows(uiText("模拟网络", "Simulated network"), choices, true)},
                         std::move(back), editRow, 1);
    return routePage(sceneName, "sceneModeActions",
                     {routeRows(uiText("路由策略", "Routing policy"), choices)}, std::move(back));
}

PageContent HomePage::withFallback(PageContent routing, FallbackActions policy) {
    using containers::RowIndicator;
    ActionGroup rows{{},
                     {{uiText("启用回退", "Enable fallback"),
                       ItemSymbol::None,
                       std::move(policy.toggle),
                       {},
                       {},
                       policy.enabled ? RowIndicator::SwitchOn : RowIndicator::SwitchOff,
                       policy.enabled ? uiText("开启", "On") : uiText("关闭", "Off")}}};
    if (policy.enabled && !policy.scope.isEmpty())
        rows.rows.push_back({uiText("回退范围", "Fallback scope"),
                             ItemSymbol::None,
                             std::move(policy.openScope),
                             {},
                             std::move(policy.scope)});
    auto body = std::make_unique<QWidget>();
    auto* layout = new QVBoxLayout(body.get());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(13);
    auto* list = new containers::GroupedList({std::move(rows)}, body.get());
    list->setAccessibleName(uiText("回退", "Fallback"));
    list->setObjectName("fallbackActions");
    list->setFixedHeight(list->model()->rowCount() * 38);
    const auto focus = list->model()->index(policy.focusRow, 0);
    const bool restore = focus.flags().testFlag(Qt::ItemIsEnabled);
    list->setCurrentIndex(restore ? focus : list->model()->index(0, 0));
    layout->addWidget(list);
    auto* modes = routing.body.release();
    layout->addWidget(modes, 1);
    // M05 按 Tab 顺序进入正文。容器可聚焦时才会先把焦点交回模式或范围的原行。
    body->setFocusPolicy(Qt::TabFocus);
    body->setFocusProxy(restore || !routing.focusBody ? list : modes);
    routing.focusBody = routing.focusBody || list->focusPolicy() != Qt::NoFocus;
    routing.body = std::move(body);
    return routing;
}

PageContent HomePage::groups(std::function<void()> back, std::vector<RoutingChoice> scopes) {
    if (!scopes.empty())
        return routePage(uiText("回退范围", "Fallback scope"), "groupActions",
                         {routeRows(uiText("分组", "Groups"), scopes)}, std::move(back));
    auto list = std::make_unique<containers::GroupedList>(std::vector<ActionGroup>{
        {uiText("回退范围", "Fallback scope"),
         {{uiText("当前节点所在分组", "Current node’s group"), ItemSymbol::Layers}}}});
    list->setAccessibleName(uiText("分组", "Groups"));
    list->setObjectName("groupActions");
    return {RootPage::Home, uiText("分组", "Groups"), std::move(list), {}, std::move(back)};
}

class DesktopPages::Window {
public:
    Window(std::function<void(Section)> navigate, std::function<void()> requestClose)
        : shell(std::move(navigate), std::move(requestClose)) {}

    DesktopShell shell;
    QPointer<containers::NodeList> nodes;
    QPointer<containers::ConnectionControls> connection;
    QPointer<FormFields> editor;
    QPointer<FormFields> quickSubscription;
    QPointer<containers::ProfileFields> profile;
    QPointer<containers::RuleTestFields> ruleTest;
    QPointer<QTreeView> profileList;
    bool canSaveNode{};
    QPointer<containers::FormDialog> confirmation;
    QPointer<containers::FormDialog> connectionDetails;

    void open(const QString& purpose, const QString& title, std::unique_ptr<QWidget> body,
              const QString& action, std::function<void(bool)> finish,
              std::function<void()> closed = {}, std::function<bool()> restoreFocus = {},
              bool closeOnly = false, std::function<void()> preview = {}) {
        if (confirmation) {
            return;
        }
        auto* dialog = new containers::FormDialog(shell, title, std::move(body));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName(purpose);
        dialog->setConfirmText(action);
        dialog->setCanConfirm(bool(finish));
        dialog->setPreviewAction(std::move(preview));
        if (closeOnly)
            dialog->setCloseOnly();
        dialog->setFocusFallback([this] { shell.focusBody(); });
        if (restoreFocus) {
            dialog->setFocusAnchor(std::move(restoreFocus));
        } else if (nodes && nodes->isAncestorOf(shell.focusWidget())) {
            const auto anchor = shell.position();
            if (anchor.nodeId || anchor.groupId) {
                dialog->setFocusAnchor([this, list = nodes, anchor] {
                    if (!list || list != nodes) {
                        return false;
                    }
                    shell.restorePosition(anchor);
                    return true;
                });
            }
        }
        confirmation = dialog;
        QObject::connect(
            dialog, &QDialog::finished, &shell,
            [this, dialog, finish = std::move(finish), closed = std::move(closed)](int result) {
                // 撤销只收回提交资格，当前连接详情的速率展示需求仍须释放。
                if (confirmation == dialog) {
                    confirmation.clear();
                    if (finish) {
                        finish(result == QDialog::Accepted);
                    }
                }
                if (closed) {
                    closed();
                }
            },
            Qt::SingleShotConnection);
        dialog->open();
    }

    void ask(const QString& purpose, const QString& title, const QString& text,
             const QString& action, std::function<void(bool)> finish,
             std::function<void()> closed = {}, std::function<bool()> restoreFocus = {},
             bool closeOnly = false) {
        auto label = std::make_unique<QLabel>();
        label->setTextFormat(Qt::PlainText);
        label->setText(text);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setStyleSheet(QStringLiteral("color:%1;").arg(theme::text()));
        open(purpose, title, std::move(label), action, std::move(finish), std::move(closed),
             std::move(restoreFocus), closeOnly);
    }
};

DesktopPages::DesktopPages(std::function<void(RootPage)> navigate,
                           std::function<void()> requestClose) {
    auto select = [navigate = std::move(navigate)](Section section) {
        if (!navigate) {
            return;
        }
        switch (section) {
        case Section::Home:
            navigate(RootPage::Home);
            break;
        case Section::Config:
            navigate(RootPage::Config);
            break;
        case Section::Data:
            navigate(RootPage::Data);
            break;
        case Section::Settings:
            navigate(RootPage::Settings);
            break;
        }
    };
    window_ = std::make_unique<Window>(std::move(select), std::move(requestClose));
}

DesktopPages::~DesktopPages() = default;

void DesktopPages::present(PageContent page) {
    dismissConfirmation();
    // 权限、进度和勾选变化可能整体刷新配置正文。用稳定文件 ID 恢复浏览位置。
    const auto prior = window_->profileList;
    const auto anchor = prior ? prior->currentIndex() : QModelIndex{};
    const auto profileId = anchor.data(containers::GroupedList::ObjectIdRole).toULongLong();
    const bool focused = prior && prior->hasFocus();
    window_->profileList =
        page.root == RootPage::Config ? qobject_cast<QTreeView*>(page.body.get()) : nullptr;
    window_->nodes.clear();
    window_->connection.clear();
    if (auto editor = window_->editor) {
        editor->setTypeChanged({});
        editor->setImportDemoList({});
        editor->setSubscriptionPreview({});
        editor->clearSensitive();
        window_->editor.clear();
    }
    Section section = Section::Home;
    switch (page.root) {
    case RootPage::Home:
        section = Section::Home;
        break;
    case RootPage::Config:
        section = Section::Config;
        break;
    case RootPage::Data:
        section = Section::Data;
        break;
    case RootPage::Settings:
        section = Section::Settings;
        break;
    }
    containers::PageActions actions{};
    actions.add = std::move(page.add);
    actions.back = std::move(page.back);
    actions.search = std::move(page.search);
    actions.save = std::move(page.save);
    actions.showSave = page.showSave;
    actions.escape = std::move(page.escape);
    if (page.hasNodeList) {
        actions.capturePosition = [this] {
            if (const auto list = window_->nodes) {
                const auto value = list->position();
                return BodyPosition{value.groupId, value.nodeId, value.column, value.offset};
            }
            return BodyPosition{};
        };
        actions.restorePosition = [this](BodyPosition value) {
            if (const auto list = window_->nodes) {
                list->restorePosition({value.groupId, value.nodeId, value.column, value.offset});
            }
        };
    }
    window_->shell.mount(section, page.title, std::move(page.body), std::move(actions),
                         page.hasNodeList);
    if (auto* list = window_->profileList.data(); list && profileId) {
        for (int row = 0; row < list->model()->rowCount(); ++row) {
            auto item = list->model()->index(row, 0);
            if (item.data(containers::GroupedList::ObjectIdRole).toULongLong() != profileId)
                continue;
            const auto target = item.siblingAtColumn(anchor.column());
            // 启用期间详情列暂时禁用。Qt 会忽略对禁用列的定位，退到同一文件名。
            list->setCurrentIndex(target.flags().testFlag(Qt::ItemIsEnabled) ? target : item);
            list->scrollTo(list->currentIndex());
            if (focused)
                list->setFocus();
            break;
        }
    }
    if (page.focusBody)
        window_->shell.focusBody();
}

void DesktopPages::presentNodes(HomeCatalog catalog, CatalogPageActions actions) {
    if (!window_->nodes) {
        auto body = std::make_unique<QWidget>();
        auto* layout = new QVBoxLayout(body.get());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* connection = new containers::ConnectionControls({}, body.get());
        auto* nodes = new containers::NodeList(
            {actions.select, actions.details, actions.search,
             [sort = actions.sort](containers::NodeOrder order) {
                 if (sort)
                     sort(order == containers::NodeOrder::Name      ? HomeOrder::Name
                          : order == containers::NodeOrder::Latency ? HomeOrder::Latency
                                                                    : HomeOrder::Source);
             },
             actions.filterFavorites, actions.expand, actions.locate, actions.testLatency,
             actions.refreshGroup, actions.refreshAll, actions.expandGroup, actions.editList,
             actions.markNodes, actions.renameSubscription},
            body.get());
        layout->addWidget(connection);
        layout->addWidget(nodes, 1);
        PageContent page{RootPage::Home, "nuclearboat", std::move(body),
                         std::move(actions.addNode)};
        page.hasNodeList = true;
        page.search = [nodes] { nodes->focusSearch(); };
        page.escape = [nodes, search = actions.search] {
            nodes->exitSearch();
            if (search) {
                search({});
            }
        };
        present(std::move(page));
        window_->connection = connection;
        window_->nodes = nodes;
    }
    if (catalog.listEditing && actions.editList) {
        window_->shell.setListEditing([edit = actions.editList] { edit(false); },
                                      [fold = actions.expand, expanded = catalog.expanded] {
                                          if (fold)
                                              fold(!expanded);
                                      },
                                      catalog.expanded);
    } else {
        window_->shell.setListEditing({});
    }
    window_->connection->setEnabled(!catalog.listEditing);
    window_->shell.setCanAdd(
        !catalog.listEditing &&
        (catalog.canWrite || (catalog.connected && (catalog.canAppendHttpOnline ||
                                                    catalog.canAppendSubscriptionOnline))));
    // 模态期间辅助技术也可能直接激活后台按钮，按钮和快捷键共用本次投影的授权。
    auto homeAction = [](std::function<void()> action) -> std::function<void()> {
        if (!action) {
            return {};
        }
        return [action = std::move(action)] {
            if (!QApplication::activeModalWidget()) {
                action();
            }
        };
    };
    auto toggle = homeAction(std::move(actions.toggleConnection));
    auto testAll = homeAction(std::move(actions.testAll));
    const bool canToggle = bool(toggle);
    const bool checked = catalog.connected || catalog.paused || catalog.waitingNetwork;
    window_->shell.setConnectionActions(toggle, testAll);
    // M06 启用开关同时依赖 present 的授权和 setActions 的回调。
    // 先给即将接收焦点的一侧授权，避免两项瞬间都禁用，Qt 将焦点移到下一行。
    if (canToggle) {
        window_->connection->present(catalog.target, checked, true);
    }
    window_->connection->setActions(
        {homeAction(std::move(actions.showConnection)), std::move(toggle),
         homeAction(std::move(actions.showRouting)), std::move(testAll),
         homeAction(std::move(actions.chooseMethod)), catalog.measurementPending, catalog.routeName,
         catalog.probeMethod, catalog.canCancelConnection, catalog.paused, catalog.waitingNetwork});
    if (!canToggle) {
        window_->connection->present(catalog.target, checked, false);
    }
    containers::NodeListView state;
    state.editing = catalog.listEditing;
    state.canEditList = catalog.canEditList;
    state.markedNodes = std::move(catalog.markedNodes);
    state.total = catalog.total;
    state.query = std::move(catalog.query);
    state.expanded = catalog.expanded;
    state.favoritesOnly = catalog.favoritesOnly;
    state.order = catalog.order == HomeOrder::Name      ? containers::NodeOrder::Name
                  : catalog.order == HomeOrder::Latency ? containers::NodeOrder::Latency
                                                        : containers::NodeOrder::Source;
    state.canSelect =
        catalog.canSelect && (catalog.canWrite || (catalog.connected && catalog.canSelectOnline));
    state.canMeasure = catalog.canMeasure;
    state.measurementPending = catalog.measurementPending;
    state.canRefreshGroup = catalog.canRefreshGroup;
    state.canRefreshAll = catalog.canRefreshAll;
    state.batchAction = std::move(catalog.batchAction);
    state.canRenameSubscription = catalog.canRenameSubscription;
    state.canLocate = catalog.canLocate;
    auto rows = [](std::vector<HomeNode>& nodes) {
        std::vector<containers::NodeRow> result;
        result.reserve(nodes.size());
        for (auto& node : nodes) {
            result.push_back({node.id, std::move(node.name), std::move(node.protocol),
                              node.favorite, node.selected, std::move(node.latency),
                              std::move(node.regionCode)});
        }
        return result;
    };
    state.rows = rows(catalog.nodes);
    for (auto& group : catalog.groups) {
        state.groups.push_back({group.id, std::move(group.name), rows(group.rows), group.total,
                                group.expanded, group.subscription, std::move(group.updatedAt),
                                std::move(group.refreshStatus), group.refreshPending,
                                group.retryRefresh, group.canReplaceSource,
                                group.canDeleteSubscription});
    }
    window_->nodes->present(std::move(state));
}

HomePosition DesktopPages::position() const {
    const auto value = window_->shell.position();
    return {value.groupId, value.nodeId, value.column, value.offset};
}

void DesktopPages::focusRouting() {
    if (window_->connection)
        window_->connection->focusRouting();
}

void DesktopPages::focusProbeMethod() {
    if (window_->connection)
        window_->connection->focusProbeMethod();
}

void DesktopPages::restorePosition(HomePosition value) {
    window_->shell.restorePosition({value.groupId, value.nodeId, value.column, value.offset});
}

QString DesktopPages::editorRemark() const {
    return window_->editor ? window_->editor->remark() : QString{};
}

void DesktopPages::setEditorRemark(const QString& remark) {
    if (window_->editor) {
        window_->editor->setRemark(remark);
    }
}

void DesktopPages::locateNode(std::uint64_t id) {
    if (window_->nodes) {
        window_->nodes->locate(id);
    }
}

void DesktopPages::editNode(NodeEditorStart start, std::function<void()> back,
                            std::function<void(NodeSubmission)> preview,
                            std::optional<LocalNodeEditor> existing) {
    const bool onlineHttp = start == NodeEditorStart::OnlineHttp;
    const bool onlineSubscription = start == NodeEditorStart::OnlineSubscription ||
                                    start == NodeEditorStart::OnlineSubscriptionAndHttp;
    if ((onlineHttp || onlineSubscription) && existing)
        return;
    auto editor = std::make_unique<FormFields>(start == NodeEditorStart::Manual || onlineHttp,
                                               std::function<void(bool)>{});
    auto* fields = editor.get();
    if (onlineHttp)
        fields->restrictToHttp();
    if (onlineSubscription)
        fields->restrictToSubscription(start == NodeEditorStart::OnlineSubscriptionAndHttp);
    if (existing) {
        const auto binding =
            std::ranges::find(passwordBindings, existing->passwordProtocol, &PasswordBinding::page);
        if (binding == passwordBindings.end() ||
            (existing->vless && (existing->passwordProtocol != PasswordPageProtocol::Http ||
                                 existing->passwordTcpFastOpen)))
            return;
        fields->setObjectName("editLocalNode");
        if (existing->vless)
            fields->populateVlessEditor(
                existing->host, existing->port, existing->node.name, existing->node.groupName,
                existing->node.latency, existing->node.favorite,
                containers::VlessFormOptions{existing->vless->tls, existing->vless->vision,
                                             existing->vless->multiplex,
                                             existing->vless->tcpFastOpen, existing->vless->xudp},
                existing->certificateName);
        else {
            fields->populatePasswordEditor(
                binding->form, existing->host, existing->port, existing->authenticated,
                existing->node.name, existing->node.groupName, existing->node.latency,
                existing->node.favorite, existing->certificateName, existing->passwordTcpFastOpen);
        }
    }
    fields->setTypeChanged([this, fields](bool accepted) {
        if (window_->editor == fields && fields->isEnabled()) {
            window_->shell.setCanSave(accepted && window_->canSaveNode);
        }
    });
    PageContent page{RootPage::Home,
                     existing ? uiText("编辑节点", "Edit node") : uiText("添加节点", "Add node"),
                     std::move(editor),
                     {},
                     std::move(back)};
    if (existing && !existing->vless) {
        // VLESS 自带字段滚动区。密码节点编辑页单独包一层，避免小窗口压缩事实行。
        auto scroll = std::make_unique<containers::NodeEditorScrollArea>();
        scroll->setObjectName("passwordFields");
        scroll->setWidget(page.body.release());
        fields->setAutoFillBackground(false);
        page.body = std::move(scroll);
    }
    page.showSave = true;
    const bool fillSample = start == NodeEditorStart::ScanSample && !existing;
    const bool canEdit = bool(preview);
    if (canEdit) {
        page.save = [fields, existing = std::move(existing), preview = std::move(preview)] {
            if (const auto input = fields->takeNode()) {
                const auto binding = std::ranges::find(passwordBindings, input->passwordProtocol,
                                                       &PasswordBinding::form);
                if (binding == passwordBindings.end())
                    return;
                NodeSubmission value{input->server,   input->port,     input->remark,
                                     input->username, input->password, input->favorite};
                value.passwordProtocol = binding->page;
                value.certificateName = input->certificateName;
                value.passwordTcpFastOpen = input->passwordTcpFastOpen;
                if (input->vless)
                    value.vless = VlessPageOptions{input->vless->tls, input->vless->vision,
                                                   input->vless->multiplex,
                                                   input->vless->tcpFastOpen, input->vless->xudp};
                value.favoriteOnly =
                    existing && existing->node.favorite != value.favorite &&
                    existing->host == value.server && existing->port == value.port &&
                    existing->node.name == value.remark && value.username.isEmpty() &&
                    value.password.isEmpty() && existing->vless == value.vless &&
                    existing->passwordProtocol == value.passwordProtocol &&
                    existing->certificateName == value.certificateName &&
                    existing->passwordTcpFastOpen == value.passwordTcpFastOpen;
                preview(std::move(value));
            }
        };
    }
    present(std::move(page));
    window_->editor = fields;
    setCanEdit(canEdit);
    fields->setFocus(Qt::OtherFocusReason);
    // 样例归本页所有，既有节点和跨页恢复不能触发自动填入。
    if (fillSample)
        fields->fillScanSample();
}

namespace {
SubscriptionSubmission subscriptionInput(containers::SubscriptionFields fields) {
    return {std::move(fields.name), std::move(fields.url), std::move(fields.userAgent),
            std::move(fields.filter), fields.limit};
}
} // namespace

void DesktopPages::setCanEdit(bool enabled, std::function<void()> importDemoList,
                              std::function<void()> cancelDemoList,
                              std::function<void(SubscriptionSubmission)> previewSubscription) {
    if (window_->editor) {
        window_->canSaveNode = enabled;
        window_->editor->setEnabled(enabled || bool(importDemoList) || bool(previewSubscription));
        window_->editor->setImportDemoList(std::move(importDemoList), std::move(cancelDemoList));
        std::function<void()> request;
        if (previewSubscription) {
            request = [this, fields = window_->editor, preview = std::move(previewSubscription)] {
                if (!fields || fields != window_->editor || window_->confirmation)
                    return;
                if (auto input = fields->takeSubscription())
                    preview(subscriptionInput(std::move(*input)));
            };
        }
        window_->editor->setSubscriptionPreview(std::move(request));
        window_->shell.setCanSave(enabled && window_->editor->acceptsNode());
    }
}

void DesktopPages::setFeedback(const QString& message) {
    window_->shell.setFeedback(message);
}

void DesktopPages::setProgress(const QString& message) {
    window_->shell.setFeedback(message, containers::DesktopShell::FeedbackTone::Progress);
}

void DesktopPages::previewNode(const QString& name, std::function<void(bool)> finish) {
    // 等待预览时保存已禁用，开窗时的焦点已不是触发项。结束回调可能切页或开始提交。
    std::function<bool()> restore;
    if (window_->editor) {
        restore = [this, editor = window_->editor] {
            return editor && editor == window_->editor && window_->shell.focusSave();
        };
    }
    const auto protocol = window_->editor ? window_->editor->protocolName() : QString{};
    window_->ask("httpPreview", uiText("确认添加节点", "Add this node?"),
                 name + "\n" + protocol + uiText(" · 本地节点", " · Local nodes"),
                 uiText("确认", "Confirm"), std::move(finish), {}, std::move(restore));
}

void DesktopPages::showDetails(const HomeNode& node, std::function<void()> favorite) {
    const auto option = [](std::optional<bool> value) -> QString {
        if (!value)
            return uiText("不可用", "Unavailable");
        return *value ? uiText("开启", "On") : uiText("关闭", "Off");
    };
    auto details = containers::FormDialog::detailRows(
        node.name,
        {{uiText("分组", "Group"), node.groupName.isEmpty()
                                       ? QString::fromUtf8(uiText("本地节点", "Local nodes"))
                                       : node.groupName},
         {uiText("协议", "Protocol"), node.protocol},
         {uiText("延迟", "Latency"),
          node.latency.isEmpty() ? QString::fromUtf8(uiText("未测", "Not tested")) : node.latency},
         {"UDP", option(node.udpForwarding)},
         {uiText("TCP 快速打开", "TCP Fast Open"), option(node.tcpFastOpen)}});
    std::function<void(bool)> finish;
    if (favorite) {
        finish = [favorite = std::move(favorite)](bool accepted) {
            if (accepted) {
                favorite();
            }
        };
    }
    window_->open("nodeDetails", uiText("节点详情", "Node details"), std::move(details),
                  node.favorite ? uiText("取消收藏", "Remove from favorites")
                                : uiText("收藏", "Favorite"),
                  std::move(finish));
}

void DesktopPages::showInterruptedConnection(const QString& name,
                                             const std::vector<HomeNode>& alternatives,
                                             std::function<void()> retry,
                                             std::function<void(std::uint64_t)> select) {
    if (window_->confirmation || !retry)
        return;
    const auto title = uiText("连接已中断", "Connection interrupted");
    auto body = std::make_unique<QWidget>();
    auto* layout = new QVBoxLayout(body.get());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    auto* current = new QLabel(body.get());
    current->setObjectName("interruptedNode");
    current->setTextFormat(Qt::PlainText);
    current->setWordWrap(true);
    current->setText(QString::fromUtf8(title) + " · " + name);
    current->setStyleSheet(QStringLiteral("color:%1;").arg(theme::text()));
    layout->addWidget(current);
    ActionGroup candidates{uiText("选择其他节点", "Choose another node"), {}};
    const QPointer<QWidget> owner(body.get());
    if (select) {
        for (const auto& node : alternatives) {
            if (!node.id || node.selected)
                continue;
            const auto facts =
                node.groupName.isEmpty() ? node.protocol : node.groupName + " · " + node.protocol;
            candidates.rows.push_back({node.name,
                                       ItemSymbol::None,
                                       [this, owner, select, id = node.id] {
                                           if (!owner || !window_->confirmation ||
                                               !window_->confirmation->isAncestorOf(owner))
                                               return;
                                           dismissConfirmation();
                                           select(id);
                                       },
                                       facts,
                                       {},
                                       {},
                                       facts,
                                       node.id});
        }
    }
    if (!candidates.rows.empty()) {
        const int rows = static_cast<int>(std::min<std::size_t>(4, candidates.rows.size()));
        auto* list = new containers::GroupedList({std::move(candidates)}, body.get());
        list->setObjectName("interruptionChoices");
        list->setAccessibleName(uiText("选择其他节点", "Choose another node"));
        list->setFixedHeight(24 + rows * 38);
        list->setCurrentIndex(list->model()->index(0, 0));
        layout->addWidget(list);
    }
    window_->open("interruptedConnection", title, std::move(body),
                  uiText("重试原节点", "Retry original node"),
                  [retry = std::move(retry)](bool accepted) {
                      if (accepted)
                          retry();
                  });
    if (window_->confirmation)
        window_->confirmation->focusCancel();
}

void DesktopPages::dismissInterruption() {
    if (window_->confirmation && window_->confirmation->objectName() == "interruptedConnection")
        dismissConfirmation();
}

bool DesktopPages::showConnectionDetails(const ConnectionDetails& details,
                                         std::function<void(std::uint64_t)> switchNode,
                                         std::function<void()> closed,
                                         std::function<void()> pause) {
    if (window_->confirmation) {
        return false;
    }
    const auto active = details.active.value_or(QString::fromUtf8(uiText("无", "None")));
    const auto text = uiText("所选节点　", "Selected node   ") + details.selected +
                      uiText("\n实际出口　", "\nActive node       ") + active +
                      uiText("\n路由　　　", "\nRouting             ") + details.route +
                      uiText("\n时长　　　", "\nDuration            ") + details.duration;
    std::function<void(bool)> finish;
    if (details.active && details.switchTarget && switchNode) {
        finish = [id = *details.switchTarget, select = std::move(switchNode)](bool accepted) {
            if (accepted) {
                select(id);
            }
        };
    }
    const auto switchLabel = details.returnToSelection
                                 ? uiText("切回所选节点", "Use selected node")
                                 : uiText("切回上一节点", "Use previous node");
    const auto action = finish ? QString::fromUtf8(switchLabel) : QString{};
    auto body = std::make_unique<QWidget>();
    auto* layout = new QVBoxLayout(body.get());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto* facts = new QLabel(body.get());
    auto* rates = new QLabel(body.get());
    for (auto* label : {facts, rates}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setStyleSheet(QStringLiteral("color:%1;").arg(theme::text()));
        layout->addWidget(label);
    }
    facts->setText(details.localHttpPort ? text + uiText("\n本机 HTTP　", "\nLocal HTTP       ") +
                                               QString("127.0.0.1:%1").arg(details.localHttpPort)
                                         : text);
    rates->setObjectName("connectionRates");
    rates->hide();
    window_->open("connectionDetails", uiText("当前连接", "Current connection"), std::move(body),
                  action, std::move(finish), std::move(closed), {}, action.isEmpty() && !pause);
    window_->connectionDetails = window_->confirmation;
    if (pause && window_->connectionDetails) {
        auto dialog = window_->connectionDetails;
        dialog->setSecondaryAction("pauseConnection", uiText("暂停 5 分钟", "Pause for 5 minutes"),
                                   [this, dialog, pause = std::move(pause)] {
                                       if (!dialog || dialog != window_->confirmation)
                                           return;
                                       dismissConfirmation();
                                       pause();
                                   });
        // 英文的暂停、取消和切回并列时，为三个动作保留完整文字。
        int width = 40;
        for (auto* button : dialog->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly))
            if (!button->text().isEmpty())
                width += button->sizeHint().width() + 10;
        if (width > dialog->width())
            dialog->setFixedWidth(width);
        dialog->focusCancel();
    }
    return true;
}

void DesktopPages::setConnectionRates(std::optional<ConnectionRates> rates) {
    auto* dialog = window_->connectionDetails.data();
    if (!dialog || dialog != window_->confirmation)
        return;
    auto* label = dialog->findChild<QLabel*>("connectionRates");
    const auto text =
        rates ? uiText("下载 ", "Download ") + rateText(rates->downloadBytesPerSecond) +
                    uiText(" · 上传 ", " · Upload ") + rateText(rates->uploadBytesPerSecond)
              : QString{};
    if (text == label->text())
        return;
    label->setText(text);
    label->setAccessibleName(text);
    label->setVisible(rates.has_value());

    // 滚动区缓存了只有四项事实时的高度，新读数换行时按正文的实际宽度重新量高。
    auto* scroll = dialog->findChild<QScrollArea*>();
    auto* body = scroll->widget();
    body->layout()->activate();
    const int height = body->heightForWidth(scroll->viewport()->width());
    const int room = dialog->maximumHeight() - (dialog->height() - scroll->height());
    const int minimum = qBound(0, height, qMax(0, room));
    if (minimum != scroll->minimumHeight()) {
        scroll->setMinimumHeight(minimum);
        dialog->adjustSize();
    }
}

void DesktopPages::revokeConnectionSwitch() {
    if (auto dialog = window_->connectionDetails) {
        dialog->revokeConfirmation();
    }
}

void DesktopPages::previewDemoList(int count, std::function<void(bool)> finish) {
    if (!count)
        return;
    if (count < 0) {
        window_->ask(
            "demoListError", uiText("导入节点", "Import nodes"),
            uiText("无法读取文件或清单格式无效", "Cannot read the file or the list is invalid."),
            {}, {});
        return;
    }
    const auto action = finish ? QString::fromUtf8(uiText("导入", "Import")) : QString{};
    window_->ask("demoListPreview", uiText("导入节点", "Import nodes"),
                 count == 1 && usesEnglish()
                     ? QStringLiteral("Demo list · 1 node")
                     : QString(uiText("演示清单 · %1 个节点", "Demo list · %1 nodes")).arg(count),
                 action, std::move(finish));
}

bool DesktopPages::showDemoListSummary(DemoListSummary counts, std::function<void(bool)> finish) {
    if (window_->confirmation)
        return false;
    const bool preview = bool(finish);
    const QString title = preview ? uiText("演示清单预览", "Demo list preview")
                                  : uiText("演示清单已导入", "Demo list imported");
    auto body = containers::FormDialog::detailRows(
        title, {{uiText("新增", "Added"), QString::number(counts.added)},
                {uiText("覆盖", "Overwritten"), QString::number(counts.overwritten)},
                {uiText("跳过", "Skipped"), QString::number(counts.skipped)},
                {uiText("改名（计入新增）", "Renamed (included in added)"),
                 QString::number(counts.renamed)}});
    window_->open(preview ? "demoListPreview" : "demoListResult", title, std::move(body),
                  preview ? uiText("导入", "Import") : "", std::move(finish), {}, {}, !preview);
    return true;
}

void DesktopPages::confirmExportNodeList(int count, std::function<void()> proceed) {
    if (!proceed || count < 1 || count > 500)
        return;
    const QString title = uiText("导出节点", "Export nodes");
    auto body = containers::FormDialog::detailRows(
        title,
        {{uiText("节点数", "Nodes"), QString::number(count)},
         {uiText("仅含", "Fields"), uiText("名称、协议和分组", "Name, protocol and group")}});
    window_->open("exportNodeList", title, std::move(body), uiText("导出", "Export"),
                  [proceed = std::move(proceed)](bool accepted) {
                      if (accepted)
                          proceed();
                  });
}

void DesktopPages::showExportedNodeList(int count, std::uint64_t bytes) {
    if (count < 1 || count > 500 || !bytes || bytes > 1024 * 1024)
        return;
    const QString title = uiText("节点已导出", "Nodes exported");
    auto body = containers::FormDialog::detailRows(
        title, {{uiText("节点数", "Nodes"), QString::number(count)},
                {uiText("字节数", "Bytes"), QString::number(bytes)}});
    window_->open("exportNodeListResult", title, std::move(body), {}, {}, {}, {}, true);
}

bool DesktopPages::testRules(std::function<void(QString)> predict, std::function<void(bool)> finish,
                             bool retesting) {
    if (window_->confirmation || !predict || !finish)
        return false;
    auto fields = std::make_unique<containers::RuleTestFields>();
    window_->ruleTest = fields.get();
    window_->open("ruleTest", uiText("测试规则", "Test rules"), std::move(fields),
                  uiText("测试", "Test"), std::move(finish), {}, {}, false,
                  [this, fields = window_->ruleTest, predict = std::move(predict)] {
                      auto dialog = window_->confirmation;
                      if (!fields || fields != window_->ruleTest || !dialog)
                          return;
                      if (auto input = fields->takeDestination()) {
                          dialog->setPreviewPending(uiText("测试中…", "Testing…"));
                          predict(std::move(*input));
                      } else {
                          dialog->setCanConfirm(true);
                      }
                  });
    if (retesting && window_->ruleTest && window_->confirmation) {
        window_->ruleTest->setEnabled(false);
        window_->confirmation->setPreviewPending(uiText("复测中…", "Retesting…"));
    }
    return true;
}

void DesktopPages::showPredictionError() {
    auto dialog = window_->confirmation;
    if (!dialog || dialog->objectName() != "ruleTest" || !window_->ruleTest)
        return;
    window_->ruleTest->setEnabled(true);
    window_->ruleTest->showError(uiText("预测失败，请重试", "Prediction failed. Try again."));
    dialog->setConfirmText(uiText("测试", "Test"));
    dialog->setCanConfirm(true);
}

void DesktopPages::showPrediction(const QString& summary, bool offerRetest) {
    auto dialog = window_->confirmation;
    if (!dialog || dialog->objectName() != "ruleTest" || !window_->ruleTest)
        return;
    auto label = std::make_unique<QLabel>();
    label->setObjectName("predictionResult");
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setText(summary);
    label->setAccessibleName(summary);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setStyleSheet(QStringLiteral("color:%1;font-size:14px;").arg(theme::text()));
    dialog->setObjectName("rulePrediction");
    const QString action =
        offerRetest ? QString::fromUtf8(uiText("改用配置并复测", "Use profile and retest"))
                    : QString{};
    dialog->showPreview(uiText("预测结果", "Prediction"), std::move(label), action);
}

bool DesktopPages::editProfile(std::function<void(QString, QString)> prepare,
                               std::function<void(bool)> finish, bool fromUrl) {
    if (window_->confirmation || !prepare || !finish)
        return false;
    using Source = containers::ProfileFields::Source;
    auto fields =
        std::make_unique<containers::ProfileFields>(fromUrl ? Source::Url : Source::Rules);
    window_->profile = fields.get();
    const auto title =
        fromUrl ? uiText("从网址导入", "Import from URL") : uiText("新建配置", "New profile");
    window_->open(fromUrl ? "profileUrlEditor" : "profileEditor", title, std::move(fields),
                  uiText("预览", "Preview"), std::move(finish), {}, {}, false,
                  [this, fromUrl, fields = window_->profile, prepare = std::move(prepare)] {
                      auto dialog = window_->confirmation;
                      if (!fields || !dialog || fields != window_->profile)
                          return;
                      if (auto input = fields->beginPreview()) {
                          if (fromUrl)
                              dialog->setPreviewPending(uiText("读取中…", "Reading…"));
                          prepare(fields->name(), std::move(*input));
                      } else {
                          dialog->setCanConfirm(true);
                      }
                  });
    return true;
}

void DesktopPages::showProfileError() {
    const auto dialog = window_->confirmation;
    if (!dialog || !window_->profile ||
        (dialog->objectName() != "profileEditor" && dialog->objectName() != "profileUrlEditor"))
        return;
    if (dialog->objectName() == "profileUrlEditor") {
        dialog->setConfirmText(uiText("预览", "Preview"));
        window_->profile->showError(
            uiText("无法导入配置，请检查名称和网址", "Check the profile name and URL."));
    } else {
        window_->profile->showError(
            uiText("请检查配置名称和规则", "Check the profile name and rules."));
    }
    dialog->setCanConfirm(true);
    dialog->adjustSize();
}

namespace {
std::unique_ptr<QWidget> profileSummary(const QString& name, std::uint32_t ruleCount,
                                        std::uint64_t bytes) {
    return containers::FormDialog::detailRows(
        name, {{uiText("规则数", "Rules"), QString::number(ruleCount)},
               {uiText("字节数", "Bytes"), QString::number(bytes)}});
}
} // namespace

void DesktopPages::showProfilePreview(const QString& name, std::uint32_t ruleCount,
                                      std::uint64_t bytes) {
    const auto dialog = window_->confirmation;
    if (!dialog || !window_->profile ||
        (dialog->objectName() != "profileEditor" && dialog->objectName() != "profileUrlEditor"))
        return;
    dialog->setObjectName("profilePreview");
    dialog->showPreview(uiText("配置预览", "Profile preview"),
                        profileSummary(name, ruleCount, bytes), uiText("保存", "Save"));
}

void DesktopPages::showProfileDetails(const QString& name, const QString& rules,
                                      std::function<void()> activate,
                                      std::function<void()> setDefault) {
    if (window_->confirmation)
        return;
    auto body = std::make_unique<QWidget>();
    auto* layout = new QVBoxLayout(body.get());
    layout->setContentsMargins(0, 0, 0, 0);
    auto* title = new QLabel(body.get());
    title->setObjectName("detailName");
    title->setTextFormat(Qt::PlainText);
    title->setText(name);
    title->setWordWrap(true);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title->setStyleSheet(
        QStringLiteral("color:%1;font-size:15px;font-weight:600;").arg(theme::text()));
    layout->addWidget(title);
    auto* text = new QPlainTextEdit(rules, body.get());
    text->setObjectName("profileRules");
    text->setAccessibleName(uiText("规则", "Rules"));
    text->setReadOnly(true);
    text->setTabChangesFocus(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setStyleSheet(
        QStringLiteral("QPlainTextEdit{background:%1;border:2px solid %2;"
                       "border-radius:6px;color:%3;padding:5px;font-family:Consolas;}"
                       "QPlainTextEdit:focus{border-color:%4;}")
            .arg(theme::canvas(), theme::border(), theme::text(), theme::accent()));
    text->setFixedHeight(146);
    layout->addWidget(text);
    body->setFocusProxy(text);
    const bool closeOnly = !activate && !setDefault;
    const auto primary = activate ? QString::fromUtf8(uiText("启用", "Activate")) : QString{};
    window_->open(
        "profileDetails", uiText("配置详情", "Profile details"), std::move(body), primary,
        [activate = std::move(activate)](bool confirmed) {
            if (confirmed && activate)
                activate();
        },
        {}, {}, closeOnly);
    if (setDefault && window_->confirmation)
        window_->confirmation->setSecondaryAction(
            "setDefaultProfile", uiText("设为默认", "Set as default"),
            [this, dialog = window_->confirmation, setDefault = std::move(setDefault)] {
                if (!dialog || dialog != window_->confirmation)
                    return;
                dismissConfirmation();
                setDefault();
            });
}

void DesktopPages::confirmRestoreProfile(const QString& name, std::function<void()> restore) {
    if (!restore || window_->confirmation)
        return;
    window_->open("restoreDefaultProfile", uiText("恢复默认配置", "Restore default profile"),
                  containers::FormDialog::detailRows(name, {}), uiText("恢复", "Restore"),
                  [restore = std::move(restore)](bool accepted) {
                      if (accepted)
                          restore();
                  });
}

void DesktopPages::setCanAddProfile(bool enabled) {
    window_->shell.setCanAdd(enabled);
}

void DesktopPages::showProfileFileError() {
    auto message = std::make_unique<QLabel>();
    message->setObjectName("profileFileErrorMessage");
    message->setTextFormat(Qt::PlainText);
    message->setText(uiText("无法导入配置文件", "Cannot import the profile file."));
    message->setStyleSheet(QStringLiteral("color:%1;").arg(theme::text()));
    window_->open("profileFileError", uiText("导入配置", "Import profile"), std::move(message), {},
                  {}, {}, {}, true);
}

bool DesktopPages::previewProfileFile(const QString& name, std::uint32_t ruleCount,
                                      std::uint64_t bytes, std::function<void(bool)> finish) {
    if (window_->confirmation || !finish)
        return false;
    window_->open("profilePreview", uiText("配置预览", "Profile preview"),
                  profileSummary(name, ruleCount, bytes), uiText("保存", "Save"),
                  std::move(finish));
    return true;
}

void DesktopPages::previewConfig(const QString& name, std::function<void(bool)> finish) {
    window_->ask("configPreview", uiText("导入配置", "Import profile"), name,
                 uiText("导入", "Import"), std::move(finish));
}

void DesktopPages::confirmClearLogs(LogCategory category, std::uint64_t scope,
                                    std::function<void(LogCategory, std::uint64_t)> clear) {
    if (window_->confirmation || !scope || !clear) {
        return;
    }
    const auto text = category == LogCategory::Proxy
                          ? uiText("清空代理日志？", "Clear all proxy logs?")
                          : uiText("清空 DNS 日志？", "Clear all DNS logs?");
    window_->ask("clearLogs", uiText("清空日志", "Clear logs"), text, uiText("清空", "Clear"),
                 [category, scope, clear = std::move(clear)](bool accepted) {
                     if (accepted) {
                         clear(category, scope);
                     }
                 });
    if (window_->confirmation)
        window_->confirmation->focusCancel();
}

void DesktopPages::confirmClear(int count, bool disconnectFirst, std::function<void()> clear) {
    if (window_->confirmation || !clear || count <= 0) {
        return;
    }
    QString question;
    if (disconnectFirst)
        question =
            count == 1 && usesEnglish()
                ? QStringLiteral("Disconnect first, then delete the node and all groups?")
                : QString(uiText("先断开连接，再删除全部 %1 个节点和所有分组？",
                                 "Disconnect first, then delete all %1 nodes and all groups?"))
                      .arg(count);
    else
        question = count == 1 && usesEnglish()
                       ? QStringLiteral("Delete the node and all groups?")
                       : QString(uiText("删除全部 %1 个节点和所有分组？",
                                        "Delete all %1 nodes and all groups?"))
                             .arg(count);
    window_->ask("clearNodes", uiText("删除所有节点", "Delete all nodes"), question,
                 disconnectFirst ? uiText("断开并删除", "Disconnect and delete")
                                 : uiText("删除", "Delete"),
                 [clear = std::move(clear)](bool accepted) {
                     if (accepted) {
                         clear();
                     }
                 });
    if (window_->confirmation)
        window_->confirmation->focusCancel();
}

void DesktopPages::dismissNodeClear() {
    if (window_->confirmation && window_->confirmation->objectName() == "clearNodes")
        dismissConfirmation();
}

void DesktopPages::dismissConfirmation() {
    if (auto dialog = window_->confirmation) {
        window_->confirmation.clear();
        dialog->revokeConfirmation();
        dialog->setPendingCancel({});
        dialog->setCanCancel(true);
        dialog->reject();
    }
}

void DesktopPages::openSubscription(std::function<void(bool)> finish) {
    if (window_->confirmation)
        return;
    auto form = std::make_unique<FormFields>(FormFields::QuickSubscription{});
    const auto fields = QPointer<FormFields>(form.get());
    const bool bound = bool(finish);
    window_->open("quickSubscription", uiText("添加订阅", "Add subscription"), std::move(form),
                  uiText("确认", "Confirm"), std::move(finish));
    // 本地校验不授予提交资格。未绑定时仅可输入和取消，当前窗口不会发起远程读取。
    if (bound && fields)
        fields->setSubscriptionValidityChanged([dialog = window_->confirmation](bool valid) {
            if (dialog)
                dialog->setCanConfirm(valid);
        });
}

bool DesktopPages::editSubscription(std::function<void(SubscriptionSubmission)> preview,
                                    std::function<void()> cancel,
                                    std::optional<QString> retryRemark, bool replacement) {
    if (window_->confirmation || !preview || !cancel)
        return false;
    auto form = std::make_unique<FormFields>(FormFields::QuickSubscription{replacement});
    const auto fields = QPointer<FormFields>(form.get());
    window_->quickSubscription = fields;
    window_->open(
        replacement ? "subscriptionReplacement" : "quickSubscription",
        replacement ? uiText("修改订阅地址", "Change subscription URL")
                    : uiText("添加订阅", "Add subscription"),
        std::move(form), uiText("预览", "Preview"),
        [cancel = std::move(cancel)](bool) { cancel(); }, {}, {}, false,
        [this, fields, replacement, preview = std::move(preview)] {
            const auto dialog = window_->confirmation;
            if (!fields || !dialog || fields != window_->quickSubscription)
                return;
            if (replacement) {
                if (auto url = fields->takeSubscriptionAddress()) {
                    fields->setEnabled(false);
                    dialog->setPreviewPending(uiText("读取中…", "Reading…"));
                    preview({{}, std::move(*url), {}, {}, 0});
                }
            } else if (auto input = fields->takeSubscription()) {
                fields->setEnabled(false);
                dialog->setPreviewPending(uiText("读取中…", "Reading…"));
                preview(subscriptionInput(std::move(*input)));
            } else {
                dialog->setCanConfirm(true);
            }
        });
    fields->setSubscriptionValidityChanged([dialog = window_->confirmation](bool valid) {
        if (dialog)
            dialog->setCanConfirm(valid);
    });
    if (retryRemark) {
        fields->setRemark(*retryRemark);
        fields->showSubscriptionError(true);
    }
    return true;
}

bool DesktopPages::readSubscription(std::function<void()> cancel) {
    if (!window_->editor || window_->confirmation || !cancel)
        return false;
    window_->ask("subscriptionReading", uiText("订阅预览", "Subscription preview"),
                 uiText("读取中…", "Reading…"), {},
                 [cancel = std::move(cancel)](bool) { cancel(); });
    return true;
}

void DesktopPages::showSubscriptionError() {
    const auto dialog = window_->confirmation;
    if (!dialog)
        return;
    if ((dialog->objectName() == "quickSubscription" ||
         dialog->objectName() == "subscriptionReplacement") &&
        window_->quickSubscription) {
        dialog->setConfirmText(uiText("预览", "Preview"));
        dialog->setCanConfirm(false);
        window_->quickSubscription->setEnabled(true);
        window_->quickSubscription->showSubscriptionError();
    } else if (dialog->objectName() == "subscriptionReading") {
        dismissConfirmation();
        if (window_->editor)
            window_->editor->showSubscriptionError();
    }
}

void DesktopPages::setSubscriptionCancellation(std::function<void()> request) {
    if (auto dialog = window_->confirmation;
        dialog && dialog->objectName() == "subscriptionPreview")
        dialog->setPendingCancel(std::move(request));
}

void DesktopPages::showSubscriptionPreview(const QString& name, std::uint32_t nodeCount,
                                           std::function<void()> save) {
    const auto dialog = window_->confirmation;
    if (!dialog || !save ||
        (dialog->objectName() != "quickSubscription" &&
         dialog->objectName() != "subscriptionReplacement" &&
         dialog->objectName() != "subscriptionReading"))
        return;
    const QString title = uiText("订阅预览", "Subscription preview");
    dialog->setObjectName("subscriptionPreview");
    auto summary = containers::FormDialog::detailRows(
        title,
        {{uiText("组名", "Group"), name}, {uiText("节点数", "Nodes"), QString::number(nodeCount)}});
    dialog->showPreview(title, std::move(summary), uiText("保存", "Save"),
                        [dialog, save = std::move(save)] {
                            if (!dialog)
                                return;
                            // 保存期间先禁用两项动作，受理后由上层单独授权取消请求。
                            dialog->setPreviewPending(uiText("保存中…", "Saving…"));
                            dialog->revokeConfirmation();
                            dialog->setCanCancel(false);
                            save();
                        });
}

void DesktopPages::renameSubscription(QString name, std::vector<QString> otherNames,
                                      std::function<void(QString)> save,
                                      std::function<void()> replace, std::function<void()> remove) {
    if (window_->confirmation || (!save && !replace && !remove))
        return;
    const bool canRename = bool(save);
    const bool details = bool(replace) || bool(remove);
    const bool renameEditor = canRename && !replace;
    auto body = std::make_unique<containers::SubscriptionNameFields>(std::move(name),
                                                                     std::move(otherNames));
    const auto fields = QPointer<containers::SubscriptionNameFields>(body.get());
    auto next = [this, fields](std::function<void()> action) -> std::function<void()> {
        if (!action)
            return {};
        return [this, fields, action = std::move(action)] {
            if (!window_->confirmation || !fields || !window_->confirmation->isAncestorOf(fields))
                return;
            dismissConfirmation();
            action();
        };
    };
    if (details)
        fields->setSourceActions(canRename, next(std::move(replace)), next(std::move(remove)));
    window_->open(
        renameEditor ? "renameSubscription" : "subscriptionDetails",
        details ? uiText("订阅详情", "Subscription details")
                : uiText("重命名订阅", "Rename subscription"),
        std::move(body), uiText("保存", "Save"),
        [fields, save = std::move(save)](bool accepted) {
            if (!accepted || !fields || !save)
                return;
            if (auto value = fields->name())
                save(std::move(*value));
        },
        {}, {}, !canRename);
    auto dialog = window_->confirmation;
    if (!fields || !dialog)
        return;
    // 原生窗口第一次排版时横滚动条可能仍占一行，导致纵滚动条反过来挤窄输入框。
    // 按已继承窗口字体的表单高度预留这段空间，避免两轴互相挤占视口。
    if (auto* scroll = dialog->findChild<QScrollArea*>()) {
        scroll->setMinimumHeight(fields->sizeHint().height() + 2 * scroll->frameWidth() +
                                 scroll->horizontalScrollBar()->sizeHint().height());
        dialog->adjustSize();
    }
    fields->setValidityChanged([dialog](bool valid) {
        if (dialog)
            dialog->setCanConfirm(valid);
    });
}

void DesktopPages::confirmDeleteSubscription(const QString& name, int count, bool disconnectFirst,
                                             std::function<void()> remove) {
    if (window_->confirmation || name.isEmpty() || count < 0 || !remove)
        return;
    const auto text =
        disconnectFirst
            ? uiText("先断开连接，再删除订阅“%1”及其中的 %2 个节点？",
                     count == 1
                         ? "Disconnect first, then delete subscription “%1” and its %2 node?"
                         : "Disconnect first, then delete subscription “%1” and its %2 nodes?")
            : uiText("删除订阅“%1”及其中的 %2 个节点？",
                     count == 1 ? "Delete subscription “%1” and its %2 node?"
                                : "Delete subscription “%1” and its %2 nodes?");
    window_->ask("deleteSubscriptionConfirmation", uiText("删除订阅", "Delete subscription"),
                 QString::fromUtf8(text).arg(name, QString::number(count)),
                 disconnectFirst ? uiText("断开并删除", "Disconnect and delete")
                                 : uiText("删除", "Delete"),
                 [remove = std::move(remove)](bool accepted) {
                     if (accepted)
                         remove();
                 });
    if (window_->confirmation)
        window_->confirmation->focusCancel();
}

void DesktopPages::dismissSubscriptionName() {
    if (window_->confirmation &&
        (window_->confirmation->objectName() == "renameSubscription" ||
         window_->confirmation->objectName() == "subscriptionDetails" ||
         window_->confirmation->objectName() == "deleteSubscriptionConfirmation"))
        dismissConfirmation();
}

QWidget* DesktopPages::window() const {
    return &window_->shell;
}

void DesktopPages::retranslate() {
    window_->shell.retranslate();
    // 常规目录投影复用整页。语言改变时下一次投影须重建工具菜单与无障碍名称。
    window_->nodes.clear();
    window_->connection.clear();
}

void DesktopPages::allowClose() {
    window_->shell.allowClose();
}

void DesktopPages::setCloseRetry(std::function<void()> retry) {
    window_->shell.setCloseRetry(std::move(retry));
}

void DesktopPages::setCloseFailure(bool failed) {
    window_->shell.setCloseFailure(failed);
}
} // namespace nuclearboat::ui::pages
