// M03 · ui/pages/data · DATA-01、DATA-04　日志按类别授权，统计按同一范围展示合计与分时图。
// 验证　tests/ui/pages/data/data.unit-tests.cpp
#include "data.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "grouped-list.hpp"
#include "single-choice-page.hpp"

#include <QDate>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <memory>
#include <utility>
#include <vector>

namespace nuclearboat::ui::pages {
namespace {
namespace chartStyle {
constexpr int height = 105;
constexpr int axisWidth = 76;
constexpr int axisHeight = 27;
constexpr int fontSize = 12;
constexpr int gridSteps = 4;
constexpr int minBar = 2;
constexpr int maxBar = 17;
constexpr int gapRadius = 4;
} // namespace chartStyle

QString trafficSize(quint64 bytes) {
    constexpr std::array units{"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    double value = double(bytes);
    std::size_t unit = 0;
    while (value >= 999.995 && unit + 1 < units.size()) {
        value /= 1000;
        ++unit;
    }
    auto text = QString::number(value, 'f', 2);
    while (text.endsWith('0'))
        text.chop(1);
    if (text.endsWith('.'))
        text.chop(1);
    return text + " " + units[unit];
}

QString trafficLabel(bool upload, quint64 bytes, bool exact) {
    const QString name = upload ? uiText("上传", "Upload") : uiText("下载", "Download");
    return name + " " + (exact ? QString::number(bytes) + " B" : trafficSize(bytes));
}

// 图和读屏项使用同一数组。无数据、零流量与采样缺口分别画灰线、双色基线和橙色标记。
class TrafficChart final : public QWidget {
public:
    TrafficChart(const TrafficSeries& series, QLabel* selection, QWidget* parent)
        : QWidget(parent), points_(series.points), selection_(selection) {
        setObjectName("trafficChart");
        setAccessibleName(uiText("分时流量", "Traffic by time"));
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(chartStyle::height);
        auto* layout = new QHBoxLayout(this);
        layout->setSpacing(0);
        layout->setContentsMargins(chartStyle::axisWidth, 15, 12, chartStyle::axisHeight);
        const auto first = QDate::fromString(series.firstDate, Qt::ISODate);
        for (int i = 0; i < int(points_.size()); ++i) {
            const auto& point = points_[i];
            const auto date = points_.size() == 24
                                  ? QStringLiteral("%1:00").arg(i, 2, 10, QLatin1Char('0'))
                                  : first.addDays(i).toString(Qt::ISODate);
            auto* slot = new QWidget(this);
            slot->setObjectName("trafficBucket" + QString::number(i));
            slot->setAccessibleName(describe(date, point, true));
            slot->setToolTip(slot->accessibleName());
            slot->installEventFilter(this);
            layout->addWidget(slot, 1);
            cells_.push_back(slot);
            dates_.push_back(date);
            maximum_ = std::max({maximum_, point.uploadBytes, point.downloadBytes});
            if (point.measured || point.gap)
                current_ = i;
        }
        select(current_);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Enter || event->type() == QEvent::MouseButtonPress) {
            const auto pos = std::find(cells_.begin(), cells_.end(), watched);
            if (pos != cells_.end())
                select(int(pos - cells_.begin()));
        }
        return QWidget::eventFilter(watched, event);
    }

    void keyPressEvent(QKeyEvent* event) override {
        switch (event->key()) {
        case Qt::Key_Home:
            return select(0);
        case Qt::Key_End:
            return select(int(points_.size()) - 1);
        case Qt::Key_Left:
            return select(std::max(0, current_ - 1));
        case Qt::Key_Right:
            return select(std::min(int(points_.size()) - 1, current_ + 1));
        default:
            QWidget::keyPressEvent(event);
        }
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto font = painter.font();
        font.setPixelSize(chartStyle::fontSize);
        painter.setFont(font);
        const QRect plot = layout()->contentsRect();
        constexpr int steps = chartStyle::gridSteps;
        for (int line = 0; line <= steps; ++line) {
            const int y = plot.bottom() - line * (plot.height() - 1) / steps;
            painter.setPen(QColor(theme::grid()));
            painter.drawLine(plot.left(), y, plot.right(), y);
            if (line && (!maximum_ || (line != steps && maximum_ < steps)))
                continue;
            painter.setPen(QColor(theme::axis()));
            painter.drawText(
                QRect(0, y - 10, plot.left() - 9, 20), Qt::AlignRight | Qt::AlignVCenter,
                trafficSize(maximum_ / steps * line + maximum_ % steps * line / steps));
        }
        for (int i = 0; i < int(points_.size()); ++i) {
            const auto& point = points_[i];
            const auto box = cells_[i]->geometry();
            const int x = box.center().x();
            if (current_ == i)
                painter.fillRect(box, QColor(115, 171, 255, hasFocus() ? 42 : 22));
            const int w = std::clamp((box.width() - 4) / 2, chartStyle::minBar, chartStyle::maxBar);
            if (point.measured) {
                const auto bar = [&](int left, quint64 bytes, const QColor& color) {
                    const double h =
                        bytes ? std::max(3., double(bytes) / double(maximum_) * (box.height() - 2))
                              : 2.;
                    painter.fillRect(QRectF(left, box.bottom() - h + 1, w, h), color);
                };
                bar(x - w - 1, point.uploadBytes, QColor(theme::upload()));
                bar(x + 1, point.downloadBytes, QColor(theme::download()));
            } else if (!point.gap) {
                painter.fillRect(x - 2, box.bottom() - 1, 5, 2, QColor(theme::missing()));
            }
            if (point.gap) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(theme::gap()));
                painter.drawEllipse(QPoint(x, box.top()), chartStyle::gapRadius,
                                    chartStyle::gapRadius);
            }
            if (points_.size() == 24 && i % 6 != 0)
                continue;
            painter.setPen(QColor(theme::axis()));
            painter.drawText(QRect(x - 26, plot.bottom() + 5, 52, 19), Qt::AlignCenter,
                             points_.size() == 24 ? dates_[i] : dates_[i].right(5));
        }
    }

private:
    static QString describe(QString date, const TrafficPoint& point, bool exact) {
        if (point.measured)
            date += " · " + trafficLabel(true, point.uploadBytes, exact) + " · " +
                    trafficLabel(false, point.downloadBytes, exact);
        else if (!point.gap)
            date += uiText(" · 无数据", " · No data");
        if (point.gap)
            date += uiText(" · 缺口", " · Gap");
        return date;
    }
    void select(int index) {
        if (index < 0 || index >= int(points_.size()))
            return;
        current_ = index;
        selection_->setText(describe(dates_[index], points_[index], false));
        setAccessibleDescription(cells_[index]->accessibleName());
        update();
    }
    std::vector<TrafficPoint> points_;
    std::vector<QWidget*> cells_;
    std::vector<QString> dates_;
    QLabel* selection_;
    quint64 maximum_{};
    int current_{};
};

QString retentionName(LogRetention choice) {
    switch (choice) {
    case LogRetention::Off:
        return uiText("关闭", "Off");
    case LogRetention::Hours24:
        return uiText("24 小时", "24 hours");
    case LogRetention::Days7:
        return uiText("7 天", "7 days");
    case LogRetention::Days30:
        return uiText("30 天", "30 days");
    }
    return {};
}
} // namespace

PageContent DataPage::build(DataActions actions, std::optional<DataEntry> restore) {
    using containers::ItemSymbol;
    using containers::RowIndicator;
    containers::ActionRow retention{uiText("自动删除", "Auto-delete"), ItemSymbol::History};
    if (actions.logRetention) {
        retention.value = retentionName(*actions.logRetention);
        retention.activate = std::move(actions.openLogRetention);
    }
    auto policy = [&](QString label, ItemSymbol icon, DemoConflictChoice choice) {
        containers::ActionRow row{std::move(label), icon};
        if (actions.demoConflict) {
            const bool on = actions.demoConflict == choice;
            row.indicator = on ? RowIndicator::SwitchOn : RowIndicator::SwitchOff;
            row.status = on ? uiText("开启", "On") : uiText("关闭", "Off");
            if (actions.toggleDemoConflict)
                row.activate = [toggle = actions.toggleDemoConflict, choice] { toggle(choice); };
        }
        return row;
    };
    auto list = std::make_unique<containers::GroupedList>(std::vector<containers::ActionGroup>{
        {uiText("日志", "Logs"),
         {std::move(retention),
          {uiText("代理", "Proxy"), ItemSymbol::Layers, actions.proxyLogs},
          {"DNS", ItemSymbol::Flag, actions.dnsLogs}}},
        {uiText("服务器节点", "Nodes"),
         {policy(uiText("覆盖协议", "Overwrite protocol"), ItemSymbol::Copy,
                 DemoConflictChoice::Overwrite),
          policy(uiText("自动重命名", "Rename automatically"), ItemSymbol::File,
                 DemoConflictChoice::Rename),
          {uiText("导入节点…", "Import nodes…"), ItemSymbol::Download, actions.importDemoList},
          {uiText("导出节点", "Export nodes"), ItemSymbol::Upload, actions.exportNodeList},
          {uiText("删除所有节点", "Delete all nodes"), ItemSymbol::Trash, actions.clearNodes}}},
        {uiText("统计", "Statistics"),
         {{uiText("统计", "Statistics"), ItemSymbol::Chart, actions.statistics}}},
        {uiText("局域网", "Local network"),
         {{actions.hasSampleReceiver || actions.receiveDemoList
               ? uiText("模拟接收清单", "Receive sample list")
               : uiText("设备传输", "Device transfer"),
           ItemSymbol::Monitor, actions.receiveDemoList}}}});
    list->setAccessibleName(uiText("数据", "Data"));
    list->setObjectName("dataActions");
    std::optional<int> focus;
    if (restore == DataEntry::LogRetention && actions.logRetention)
        focus = 0;
    else if (restore == DataEntry::ProxyLogs && actions.proxyLogs)
        focus = 1;
    else if (restore == DataEntry::DnsLogs && actions.dnsLogs)
        focus = 2;
    else if (restore == DataEntry::ExportNodes && actions.exportNodeList)
        focus = 6;
    else if (restore == DataEntry::ClearNodes && actions.clearNodes)
        focus = 7;
    else if (restore == DataEntry::Statistics && actions.statistics)
        focus = 8;
    else if (actions.demoConflict && actions.toggleDemoConflict) {
        if (restore == DataEntry::OverwriteProtocol)
            focus = 3;
        if (restore == DataEntry::RenameAutomatically)
            focus = 4;
    }
    if (focus)
        list->setCurrentIndex(list->model()->index(*focus, 0));
    PageContent page{RootPage::Data, uiText("数据", "Data"), std::move(list)};
    page.focusBody = focus.has_value();
    return page;
}

PageContent DataPage::logs(DataEntry entry, LogPageState state, const std::vector<LogRow>& rows,
                           LogPageActions actions) {
    using containers::ActionGroup;
    using containers::ItemSymbol;
    const bool dns = entry == DataEntry::DnsLogs;
    const QString title = dns ? uiText("DNS 日志", "DNS logs") : uiText("代理日志", "Proxy logs");
    std::vector<ActionGroup> groups(1);
    auto& items = groups.front().rows;
    if (state == LogPageState::Loading)
        items.push_back({uiText("读取中", "Loading"), ItemSymbol::None});
    else if (state == LogPageState::NotCollected)
        items.push_back({uiText("未采集", "Not collected"), ItemSymbol::None});
    else if (state == LogPageState::Failed) {
        items.push_back({uiText("读取失败", "Could not load logs"), ItemSymbol::None});
        if (actions.retry)
            items.push_back({uiText("重试", "Retry"), ItemSymbol::None, std::move(actions.retry)});
    } else if (rows.empty())
        items.push_back({uiText("暂无日志", "No logs"), ItemSymbol::None});
    else {
        for (const auto& row : rows) {
            containers::ActionRow item{row.result, ItemSymbol::None};
            item.detail = row.localTime;
            item.value = QString::number(row.durationMs) + QStringLiteral(" ms");
            item.status = item.detail + QStringLiteral(" · ") + item.value;
            // 只用于本页的键盘浏览，不传递实际事件 ID 或游标。
            item.objectId = items.size() + 1;
            items.push_back(std::move(item));
        }
    }
    ActionGroup navigation{};
    if (actions.previous)
        navigation.rows.push_back(
            {uiText("上一页", "Previous page"), ItemSymbol::None, std::move(actions.previous)});
    if (actions.next && state == LogPageState::Available && !rows.empty())
        navigation.rows.push_back(
            {uiText("下一页", "Next page"), ItemSymbol::None, std::move(actions.next)});
    if (actions.clear && state == LogPageState::Available && !rows.empty())
        navigation.rows.push_back(
            {uiText("清空日志", "Clear logs"), ItemSymbol::Trash, std::move(actions.clear)});
    if (!navigation.rows.empty())
        groups.push_back(std::move(navigation));
    auto list = std::make_unique<containers::GroupedList>(std::move(groups));
    list->setAccessibleName(title);
    list->setObjectName(dns ? "dnsLogs" : "proxyLogs");
    const bool focus = list->focusPolicy() != Qt::NoFocus;
    if (focus)
        list->setCurrentIndex(list->model()->index(rows.empty() ? 1 : 0, 0));
    PageContent page{RootPage::Data, title, std::move(list), {}, std::move(actions.back)};
    page.focusBody = focus;
    return page;
}

PageContent DataPage::logRetention(LogRetention current, std::function<void()> back,
                                   std::function<void(LogRetention)> choose) {
    return singleChoicePage(
        RootPage::Data, uiText("自动删除", "Auto-delete"), "logRetentionActions", current,
        {LogRetention::Off, LogRetention::Hours24, LogRetention::Days7, LogRetention::Days30},
        retentionName, std::move(back), std::move(choose));
}

PageContent DataPage::statistics(TrafficPeriod period, StatisticsState state,
                                 const TrafficSeries& series, StatisticsActions actions) {
    const bool today = period == TrafficPeriod::Today;
    const auto first = QDate::fromString(series.firstDate, Qt::ISODate);
    if (state == StatisticsState::Available &&
        (!first.isValid() || series.points.size() != (today ? 24u : 7u)))
        state = StatisticsState::Failed;
    auto body = std::make_unique<QWidget>();
    body->setObjectName("trafficStats");
    body->setAccessibleName(uiText("流量统计", "Traffic statistics"));
    body->setStyleSheet(
        QStringLiteral("#trafficStats QLabel{color:%1;}"
                       "#trafficStats QToolButton{background:%2;color:%3;border:1px solid %4;"
                       "border-radius:6px;padding:5px 14px;}"
                       "#trafficStats QToolButton:checked{background:%5;color:%6;}"
                       "#trafficStats QToolButton:hover{background:%7;}"
                       "#trafficStats QToolButton:focus{border-color:%8;}"
                       "#trafficStats #trafficUpload{color:%9;font-size:18px;font-weight:600;}"
                       "#trafficStats #trafficDownload{color:%10;font-size:18px;font-weight:600;}")
            .arg(theme::progress(), theme::tab(), theme::tabLabel(), theme::grid(),
                 theme::activeTab(), theme::tabText(), theme::tabHover(), theme::accent(),
                 theme::upload(), theme::download()));
    auto* layout = new QVBoxLayout(body.get());
    layout->setContentsMargins(6, 2, 6, 12);
    layout->setSpacing(12);
    auto* controls = new QHBoxLayout();
    controls->setSpacing(6);
    layout->addLayout(controls);
    for (auto target : {TrafficPeriod::Today, TrafficPeriod::Week}) {
        auto* option = new QToolButton(body.get());
        const bool daily = target == TrafficPeriod::Today;
        option->setObjectName(daily ? "trafficToday" : "trafficWeek");
        option->setText(daily ? uiText("今日", "Today") : uiText("近 7 天", "Last 7 days"));
        option->setAccessibleName(option->text());
        option->setCheckable(true);
        option->setAutoExclusive(true);
        option->setChecked(target == period);
        option->setFocusPolicy(Qt::StrongFocus);
        if (target == period) {
            body->setFocusProxy(option);
            body->setFocusPolicy(Qt::StrongFocus);
        }
        option->setEnabled(bool(actions.choose));
        QObject::connect(option, &QToolButton::clicked, option,
                         [choose = actions.choose, target, period, state] {
                             if (choose && (target != period || state == StatisticsState::Failed))
                                 choose(target);
                         });
        controls->addWidget(option);
    }
    controls->addStretch();
    auto* status = new QLabel(body.get());
    status->setObjectName("trafficStatus");
    if (state == StatisticsState::Available) {
        auto* zone = new QLabel(QStringLiteral("UTC%1%2")
                                    .arg(series.utcOffsetHours >= 0 ? "+" : "")
                                    .arg(series.utcOffsetHours),
                                body.get());
        zone->setObjectName("trafficZone");
        controls->addWidget(zone);
        auto* periodRow = new QHBoxLayout;
        auto* dates =
            new QLabel(today ? series.firstDate
                             : series.firstDate + " – " + first.addDays(6).toString(Qt::ISODate),
                       body.get());
        dates->setObjectName("trafficDates");
        periodRow->addWidget(dates);
        periodRow->addStretch();
        periodRow->addWidget(status);
        layout->addLayout(periodRow);
        const bool measured = std::ranges::any_of(series.points, &TrafficPoint::measured);
        const bool gap = std::ranges::any_of(series.points, &TrafficPoint::gap);
        if (gap) {
            status->setText(uiText("缺口", "Gap"));
            status->setStyleSheet(QStringLiteral("color:%1;").arg(theme::gap()));
        } else if (!measured)
            status->setText(uiText("暂无数据", "No data"));
        else
            status->hide();
        auto* totals = new QHBoxLayout;
        for (bool upload : {true, false}) {
            const auto bytes = upload ? series.uploadBytes : series.downloadBytes;
            auto* total = new QLabel(body.get());
            total->setObjectName(upload ? "trafficUpload" : "trafficDownload");
            const QString title = upload ? uiText("上传", "Upload") : uiText("下载", "Download");
            total->setText(measured ? trafficLabel(upload, bytes, false) : title + " —");
            total->setAccessibleName(measured ? trafficLabel(upload, bytes, true) : total->text());
            totals->addWidget(total, 1);
        }
        layout->addLayout(totals);
        auto* selection = new QLabel(body.get());
        selection->setObjectName("trafficSelection");
        selection->setWordWrap(true);
        layout->addWidget(new TrafficChart(series, selection, body.get()), 1);
        layout->addWidget(selection);
    } else {
        status->setAlignment(Qt::AlignCenter);
        status->setText(state == StatisticsState::Loading ? uiText("读取中", "Loading")
                        : state == StatisticsState::NotCollected
                            ? uiText("未采集", "Not collected")
                            : uiText("读取失败", "Could not load statistics"));
        layout->addWidget(status, 1);
    }
    PageContent page{
        RootPage::Data, uiText("统计", "Statistics"), std::move(body), {}, std::move(actions.back)};
    page.focusBody = true;
    return page;
}

PageContent DataPage::statistics(std::function<void()> back) {
    using containers::ItemSymbol;
    auto list = std::make_unique<containers::GroupedList>(std::vector<containers::ActionGroup>{
        {uiText("流量统计", "Traffic statistics"),
         {{uiText("今日", "Today"), ItemSymbol::Chart},
          {uiText("近 7 天", "Last 7 days"), ItemSymbol::Chart}}}});
    list->setAccessibleName(uiText("流量统计", "Traffic statistics"));
    return {RootPage::Data, uiText("统计", "Statistics"), std::move(list), {}, std::move(back)};
}
} // namespace nuclearboat::ui::pages
