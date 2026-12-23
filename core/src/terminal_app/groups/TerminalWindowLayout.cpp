#include "terminal_app/groups/TerminalWindowLayout.h"

#include <QJsonArray>

#include <algorithm>
#include <array>
#include <utility>

namespace faifocode {
namespace {

constexpr int maximumCoordinate = 100'000;
constexpr int maximumNameLength = 128;
constexpr QSize standardSize(920, 580);

constexpr std::array<std::pair<const char*, TerminalTitlePart>, 5> titleParts{{
    {"program", TerminalTitlePart::ProgramTitle},
    {"folder", TerminalTitlePart::WorkingFolder},
    {"process", TerminalTitlePart::ActiveProcess},
    {"arguments", TerminalTitlePart::Arguments},
    {"size", TerminalTitlePart::Dimensions},
}};

constexpr std::array<std::pair<const char*, TerminalWindowLayout::State>, 3> states{{
    {"normal", TerminalWindowLayout::State::Normal},
    {"maximized", TerminalWindowLayout::State::Maximized},
    {"fullScreen", TerminalWindowLayout::State::FullScreen},
}};

QJsonObject rectToJson(const QRect& rect) {
    return {{QStringLiteral("x"), rect.x()},
            {QStringLiteral("y"), rect.y()},
            {QStringLiteral("width"), rect.width()},
            {QStringLiteral("height"), rect.height()}};
}

// An empty rectangle when it is not one a screen can have.
QRect rectFromJson(const QJsonObject& json) {
    const auto number = [&json](const QString& key) {
        return json.value(key).toInt(maximumCoordinate + 1);
    };
    const QRect rect(number(QStringLiteral("x")), number(QStringLiteral("y")),
                     number(QStringLiteral("width")), number(QStringLiteral("height")));
    const auto sensible = [](const int value) {
        return value >= -maximumCoordinate && value <= maximumCoordinate;
    };
    const bool usable = sensible(rect.x()) && sensible(rect.y()) && sensible(rect.width()) &&
                        sensible(rect.height()) && rect.isValid();
    return usable ? rect : QRect();
}

QJsonObject titleToJson(const TerminalTitleSettings& title) {
    QJsonArray shown;
    for (const auto& [name, part] : titleParts)
        if (title.parts.testFlag(part))
            shown.append(QString::fromLatin1(name));
    return {{QStringLiteral("custom"), title.customTitle}, {QStringLiteral("show"), shown}};
}

TerminalTitleSettings titleFromJson(const QJsonObject& json) {
    TerminalTitleSettings title;
    title.customTitle = terminalTitleText(json.value(QStringLiteral("custom")).toString());
    if (const QJsonValue shown = json.value(QStringLiteral("show")); shown.isArray()) {
        title.parts = {};
        for (const auto& [name, part] : titleParts)
            title.parts.setFlag(part, shown.toArray().contains(QString::fromLatin1(name)));
    }
    return title;
}

std::optional<TerminalTabLayout> tabFromJson(const QJsonObject& json) {
    auto panes = TerminalPaneTree::fromJson(json.value(QStringLiteral("panes")).toObject());
    if (!panes)
        return std::nullopt;
    for (const int pane : panes->panes()) {
        TerminalPaneSpec spec = panes->spec(pane);
        if (spec.directory.size() > TerminalArrangement::maximumPathLength ||
            spec.directory.contains(QChar::Null))
            spec.directory.clear();
        spec.profileId.truncate(maximumNameLength);
        panes->setSpec(pane, spec);
    }
    return TerminalTabLayout{*std::move(panes),
                             titleFromJson(json.value(QStringLiteral("title")).toObject())};
}

QJsonObject windowToJson(const TerminalWindowLayout& window) {
    QJsonArray tabs;
    for (const TerminalTabLayout& tab : window.tabs)
        tabs.append(QJsonObject{{QStringLiteral("panes"), tab.panes.toJson()},
                                {QStringLiteral("title"), titleToJson(tab.title)}});
    QJsonObject screen = rectToJson(window.screen.available);
    screen.insert(QStringLiteral("name"), window.screen.name);
    const auto* const state = std::find_if(states.begin(), states.end(), [&](const auto& item) {
        return item.second == window.state;
    });
    return {{QStringLiteral("geometry"), rectToJson(window.geometry)},
            {QStringLiteral("screen"), screen},
            {QStringLiteral("state"), QString::fromLatin1(state->first)},
            {QStringLiteral("title"), window.customTitle},
            {QStringLiteral("currentTab"), window.currentTab},
            {QStringLiteral("tabs"), tabs}};
}

// `room` is how many panes the windows after this one may still have.
TerminalWindowLayout windowFromJson(const QJsonObject& json, int& room) {
    TerminalWindowLayout window;
    window.geometry = rectFromJson(json.value(QStringLiteral("geometry")).toObject());
    const QJsonObject screen = json.value(QStringLiteral("screen")).toObject();
    window.screen = {screen.value(QStringLiteral("name")).toString().left(maximumNameLength),
                     rectFromJson(screen)};
    const QString state = json.value(QStringLiteral("state")).toString();
    for (const auto& [name, value] : states)
        if (state == QLatin1StringView(name))
            window.state = value;
    window.customTitle = terminalTitleText(json.value(QStringLiteral("title")).toString());
    const int current = json.value(QStringLiteral("currentTab")).toInt();
    const QJsonArray tabs = json.value(QStringLiteral("tabs")).toArray();
    for (qsizetype index = 0;
         index < tabs.size() && window.tabs.size() < TerminalArrangement::maximumTabs; ++index) {
        std::optional<TerminalTabLayout> tab = tabFromJson(tabs.at(index).toObject());
        if (!tab || tab->panes.panes().size() > room)
            continue;
        room -= static_cast<int>(tab->panes.panes().size());
        // The tabs left out before it do not count.
        if (index == current)
            window.currentTab = static_cast<int>(window.tabs.size());
        window.tabs.append(*std::move(tab));
    }
    return window;
}

} // namespace

int TerminalArrangement::tabCount() const {
    int count = 0;
    for (const TerminalWindowLayout& window : windows)
        count += static_cast<int>(window.tabs.size());
    return count;
}

int TerminalArrangement::paneCount() const {
    int count = 0;
    for (const TerminalWindowLayout& window : windows)
        for (const TerminalTabLayout& tab : window.tabs)
            count += static_cast<int>(tab.panes.panes().size());
    return count;
}

QString TerminalArrangement::summary() const {
    const auto counted = [](const qsizetype count, const QString& one) {
        return QStringLiteral("%1 %2%3").arg(count).arg(one, count == 1 ? QString()
                                                                        : QStringLiteral("s"));
    };
    return QStringLiteral("%1, %2").arg(counted(windows.size(), QStringLiteral("window")),
                                        counted(tabCount(), QStringLiteral("tab")));
}

bool TerminalArrangement::fitsLimits() const {
    return windows.size() <= maximumWindows && paneCount() <= maximumPanes &&
           std::all_of(windows.begin(), windows.end(), [](const TerminalWindowLayout& window) {
               return window.tabs.size() <= maximumTabs;
           });
}

void TerminalArrangement::changePanes(const std::function<void(TerminalPaneSpec&)>& change) {
    for (TerminalWindowLayout& window : windows) {
        for (TerminalTabLayout& tab : window.tabs) {
            for (const int pane : tab.panes.panes()) {
                TerminalPaneSpec spec = tab.panes.spec(pane);
                change(spec);
                tab.panes.setSpec(pane, spec);
            }
        }
    }
}

QJsonObject TerminalArrangement::toJson() const {
    QJsonArray items;
    for (const TerminalWindowLayout& window : windows)
        items.append(windowToJson(window));
    return {{QStringLiteral("front"), front}, {QStringLiteral("windows"), items}};
}

TerminalArrangement TerminalArrangement::fromJson(const QJsonObject& json) {
    TerminalArrangement arrangement;
    int room = maximumPanes;
    const int front = json.value(QStringLiteral("front")).toInt();
    const QJsonArray items = json.value(QStringLiteral("windows")).toArray();
    for (qsizetype index = 0; index < items.size() && arrangement.windows.size() < maximumWindows;
         ++index) {
        TerminalWindowLayout window = windowFromJson(items.at(index).toObject(), room);
        if (window.tabs.isEmpty())
            continue;
        if (index == front)
            arrangement.front = static_cast<int>(arrangement.windows.size());
        arrangement.windows.append(std::move(window));
    }
    return arrangement;
}

QRect placeTerminalWindow(const TerminalWindowLayout& window, const QList<TerminalScreen>& screens,
                          const QMargins& frame) {
    const QSize wanted = window.geometry.isValid() ? window.geometry.size() : standardSize;
    if (screens.isEmpty())
        return {window.geometry.topLeft(), wanted};
    // Two displays of one model share a name; the one that has not moved is then the right one.
    const TerminalScreen* screen = nullptr;
    for (const TerminalScreen& candidate : screens)
        if (candidate.name == window.screen.name &&
            (screen == nullptr || candidate.available == window.screen.available))
            screen = &candidate;
    if (screen == nullptr)
        screen = &screens.constFirst();

    const QRect room = screen->available.marginsRemoved(frame);
    const QSize size = wanted.boundedTo(room.size());
    QPoint place = room.center() - QPoint(size.width() / 2, size.height() / 2);
    if (window.geometry.isValid() && window.screen.available.isValid())
        place = window.geometry.topLeft() - window.screen.available.topLeft() +
                screen->available.topLeft();
    return {QPoint(std::clamp(place.x(), room.x(), room.x() + room.width() - size.width()),
                   std::clamp(place.y(), room.y(), room.y() + room.height() - size.height())),
            size};
}

} // namespace faifocode
