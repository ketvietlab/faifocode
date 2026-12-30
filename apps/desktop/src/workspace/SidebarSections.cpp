#include "workspace/SidebarSections.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "SidebarRepository.h"
#include "ThisMachine.h"
#include "ui/ChromeGeometry.h"
#include "workspace/SidebarFilterText.h"
#include "workspace/SidebarMachineHeader.h"
#include "workspace/SidebarMachineSettings.h"
#include "workspace/SidebarRepositoryListDetail.h"
#include "workspace/SidebarStatusMarks.h"

#include <QAbstractButton>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QSettings>
#include <QVBoxLayout>

namespace faifocode {
namespace {

const auto kFoldedName = QStringLiteral("machineFolded");

int px(const qreal value) { return qRound(faifo::Appearance::instance().scaled(value)); }

QColor color(const QStringView token) {
    return faifo::Tokens::color(token, faifo::Appearance::instance().theme());
}

void styleNotice(QLabel* label) {
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, color(u"text-secondary"));
    label->setPalette(palette);
    QFont font = label->font();
    font.setPixelSize(px(12));
    label->setFont(font);
}

// Every other machine is added in Connections.
class ConnectRow final : public QAbstractButton {
  public:
    explicit ConnectRow(QWidget* parent) : QAbstractButton(parent) {
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        // A button keeps its size hint as its least width: this row gives way like the rest.
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    [[nodiscard]] QSize sizeHint() const override { return {px(180), px(34)}; }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(underMouse() ? color(u"surface-hover") : QColor(Qt::transparent));
        painter.drawRoundedRect(rect(), px(6), px(6));
        if (hasFocus()) {
            painter.setPen(QPen(color(u"focus-border"), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), px(6), px(6));
        }
        const int side = px(14);
        painter.drawPixmap(QPoint(px(6), (height() - side) / 2),
                           faifo::Icons::pixmap(faifo::Icons::codeForLucide(u"network"), side,
                                                devicePixelRatioF(), color(u"text-muted")));
        QFont font = this->font();
        font.setPixelSize(px(12));
        font.setWeight(QFont::Medium);
        painter.setFont(font);
        painter.setPen(color(underMouse() ? u"text-main" : u"text-secondary"));
        const QRect box = rect().adjusted(px(26), 0, -px(4), 0);
        painter.drawText(box, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(font).elidedText(text(), Qt::ElideRight, box.width()));
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            click();
            return;
        }
        QAbstractButton::keyPressEvent(event);
    }
};

// Rows of a machine that is away say nothing about what runs there now.
QVariantList atRest(const QVariantList& conversations) {
    QVariantList rows;
    for (const QVariant& value : conversations) {
        QVariantMap row = value.toMap();
        for (const char* key : {"status", "needsInput", "awaitingReply", "running", "liveJobs",
                                "started", "agentTurnNumber", "liveChildren"})
            row.remove(QLatin1String(key));
        row.insert(QStringLiteral("seen"), true);
        if (row.contains(QStringLiteral("agentChildren")))
            row.insert(QStringLiteral("agentChildren"),
                       atRest(row.value(QStringLiteral("agentChildren")).toList()));
        rows.append(row);
    }
    return rows;
}

int waitingIn(const QVector<SidebarRepository>& repositories) {
    SidebarStatusSummary summary;
    const auto add = [&summary](const QVariantMap& conversation) { summary.add(conversation); };
    for (const SidebarRepository& repository : repositories) {
        sidebar_list::forEachListed(repository.conversations, add);
        for (const SidebarTeam& team : repository.teams)
            sidebar_list::forEachListed(team.members, add);
    }
    return summary.waiting + summary.failed;
}

} // namespace

SidebarSections::SidebarSections(QWidget* parent)
    : QWidget(parent), layout_(new QVBoxLayout(this)), filterEmpty_(new QLabel(this)),
      connectRow_(new ConnectRow(this)) {
    chrome_geometry::margins(layout_, 0, 0, 0, 0);
    chrome_geometry::spacing(layout_, 0);
    filterEmpty_->setObjectName(QStringLiteral("productSectionsFilterEmpty"));
    filterEmpty_->setText(sidebar_filter::text(sidebar_filter::empty));
    filterEmpty_->setWordWrap(true);
    filterEmpty_->hide();
    layout_->addWidget(filterEmpty_);
    connectRow_->setObjectName(QStringLiteral("productConnectMachine"));
    connectRow_->setText(tr("Connect a machine"));
    layout_->addWidget(connectRow_);
    connect(connectRow_, &QAbstractButton::clicked, this, &SidebarSections::connectionsRequested);
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::zoomChanged, this, [this] { present(); });
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] { present(); });
    setSections(
        {{.id = sidebar_machine::kThisComputer, .name = faifocode::remote::thisMachineName()}});
}

SidebarSections::Entry* SidebarSections::entry(const QString& machineId) {
    for (Entry& candidate : entries_)
        if (candidate.section.id == machineId)
            return &candidate;
    return nullptr;
}

const SidebarSections::Entry* SidebarSections::entry(const QString& machineId) const {
    for (const Entry& candidate : entries_)
        if (candidate.section.id == machineId)
            return &candidate;
    return nullptr;
}

SidebarRepositoryList* SidebarSections::list(const QString& machineId) const {
    const Entry* found = entry(machineId);
    return found ? found->list : nullptr;
}

SidebarRepositoryList* SidebarSections::primaryList() const {
    return entries_.isEmpty() ? nullptr : entries_.first().list;
}

SidebarMachineHeader* SidebarSections::header(const QString& machineId) const {
    const Entry* found = entry(machineId);
    return found ? found->header : nullptr;
}

QVector<SidebarSection> SidebarSections::sections() const {
    QVector<SidebarSection> sections;
    for (const Entry& candidate : entries_)
        sections.append(candidate.section);
    return sections;
}

SidebarSections::Entry SidebarSections::createEntry(const SidebarSection& section) {
    Entry made;
    made.section = section;
    made.folded =
        QSettings().value(sidebar_machine::settingKey(section.id, kFoldedName), false).toBool();
    made.box = new QWidget(this);
    made.box->setObjectName(QStringLiteral("productMachineSection"));
    auto* box = new QVBoxLayout(made.box);
    chrome_geometry::margins(box, 0, 0, 0, 0);
    chrome_geometry::spacing(box, 0);
    made.header = new SidebarMachineHeader(made.box);
    made.header->setObjectName(QStringLiteral("productMachineHeader"));
    box->addWidget(made.header);
    made.empty = new QLabel(tr("No repositories yet. Add one with +."), made.box);
    made.empty->setObjectName(QStringLiteral("productMachineEmpty"));
    made.empty->setWordWrap(true);
    box->addWidget(made.empty);
    made.list = new SidebarRepositoryList(made.box, section.id);
    made.list->setObjectName(QStringLiteral("productRepositoryList"));
    box->addWidget(made.list);

    connect(made.header, &SidebarMachineHeader::toggled, this,
            [this](const QString& id, const bool expanded) {
                // Matches stay open while filtering, and the folds from before come back after.
                if (!filterText_.trimmed().isEmpty())
                    return;
                if (Entry* found = entry(id)) {
                    found->folded = !expanded;
                    QSettings().setValue(sidebar_machine::settingKey(id, kFoldedName),
                                         found->folded);
                    present();
                }
            });
    connect(made.header, &SidebarMachineHeader::addRepositoryRequested, this,
            &SidebarSections::addRepositoryRequested);
    connect(made.header, &SidebarMachineHeader::connectRequested, this,
            &SidebarSections::connectRequested);
    connect(made.header, &SidebarMachineHeader::updateRequested, this,
            &SidebarSections::updateRequested);
    connect(made.header, &SidebarMachineHeader::showWindowRequested, this,
            &SidebarSections::showWindowRequested);
    connect(made.header, &SidebarMachineHeader::connectionDetailsRequested, this,
            &SidebarSections::connectionDetailsRequested);
    connect(made.header, &SidebarMachineHeader::disconnectRequested, this,
            &SidebarSections::disconnectRequested);
    // Several selected rows are one machine's.
    connect(made.list, &SidebarRepositoryList::selectionStarted, this, [this](const QString& id) {
        for (const Entry& other : std::as_const(entries_))
            if (other.section.id != id)
                other.list->clearSelection();
    });
    connect(made.list, &SidebarRepositoryList::focusChainChanged, this,
            &SidebarSections::orderFocusChain);
    return made;
}

void SidebarSections::setSections(const QVector<SidebarSection>& sections) {
    QVector<Entry> next;
    QVector<SidebarRepositoryList*> added;
    for (const SidebarSection& section : sections) {
        if (Entry* found = entry(section.id)) {
            Entry kept = *found;
            found->box = nullptr;
            const bool away = kept.section.state != SidebarSection::State::Connected;
            kept.section = section;
            if (away != (section.state != SidebarSection::State::Connected))
                feed(kept);
            next.append(kept);
        } else {
            next.append(createEntry(section));
            added.append(next.last().list);
        }
    }
    for (const Entry& gone : std::as_const(entries_))
        if (gone.box) {
            layout_->removeWidget(gone.box);
            gone.box->hide();
            gone.box->deleteLater();
        }
    entries_ = next;
    for (const Entry& candidate : std::as_const(entries_)) {
        layout_->removeWidget(candidate.box);
        layout_->insertWidget(layout_->indexOf(filterEmpty_), candidate.box);
        candidate.box->show();
    }
    for (const Entry& candidate : std::as_const(entries_))
        if (!filterText_.isEmpty())
            candidate.list->setFilterText(filterText_);
    present();
    for (SidebarRepositoryList* list : std::as_const(added))
        emit listAdded(list);
}

void SidebarSections::feed(Entry& target) {
    if (target.section.state == SidebarSection::State::Connected) {
        target.list->setRepositories(target.repositories);
        return;
    }
    QVector<SidebarRepository> rows = target.repositories;
    for (SidebarRepository& repository : rows) {
        repository.conversations = atRest(repository.conversations);
        for (SidebarTeam& team : repository.teams) {
            team.members = atRest(team.members);
            team.activity.clear();
            team.openDecisions = 0;
        }
    }
    target.list->setRepositories(rows);
}

void SidebarSections::setRepositories(const QString& machineId,
                                      const QVector<SidebarRepository>& repositories) {
    Entry* found = entry(machineId);
    if (found == nullptr)
        return;
    found->repositories = repositories;
    found->listed = true;
    feed(*found);
    present();
}

void SidebarSections::changeMachineId(const QString& from, const QString& to) {
    Entry* found = entry(from);
    if (found == nullptr || from == to || entry(to) != nullptr)
        return;
    sidebar_machine::moveSettings(from, to);
    found->section.id = to;
    found->list->setMachineId(to);
    present();
}

void SidebarSections::removeMachine(const QString& machineId) {
    if (machineId == sidebar_machine::kThisComputer)
        return;
    QVector<SidebarSection> rest = sections();
    rest.removeIf([&machineId](const SidebarSection& section) { return section.id == machineId; });
    setSections(rest);
    sidebar_machine::removeSettings(machineId);
}

QString SidebarSections::machineName(const QString& machineId) const {
    const Entry* found = entry(machineId);
    return found == nullptr ? machineId : found->section.name;
}

void SidebarSections::setFilterText(const QString& text) {
    filterText_ = text;
    for (const Entry& candidate : std::as_const(entries_))
        candidate.list->setFilterText(text);
    present();
}

void SidebarSections::applyZoom(const int zoomPercent) {
    zoomPercent_ = zoomPercent;
    chrome_geometry::apply(this, zoomPercent);
    for (const Entry& candidate : std::as_const(entries_))
        candidate.list->applyZoom(zoomPercent);
    present();
}

void SidebarSections::present() {
    const bool sole = entries_.size() == 1;
    const bool filtering = !filterText_.trimmed().isEmpty();
    bool any = false;
    for (qsizetype index = 0; index < entries_.size(); ++index) {
        Entry& target = entries_[index];
        // A match is shown also where its machine is folded; the fold comes back afterwards.
        const bool expanded = sole || !target.folded || filtering;
        const bool matches = !filtering || sole || target.list->hasFilterMatches();
        any = any || matches;
        target.list->setEmptyNoticeShown(sole);
        target.box->setVisible(matches);
        target.header->setVisible(true);
        target.header->present(target.section, expanded, sole, index > 0);
        target.header->setWaiting(waitingIn(target.repositories));
        target.list->setVisible(expanded);
        // It points at +, so + has to work, and the machine's list has to be known.
        target.empty->setVisible(!sole && !filtering && expanded && target.listed &&
                                 target.repositories.isEmpty() &&
                                 target.section.state == SidebarSection::State::Connected &&
                                 target.section.canAddRepository);
        styleNotice(target.empty);
        target.empty->setContentsMargins(px(26), 0, px(12), px(10));
    }
    styleNotice(filterEmpty_);
    filterEmpty_->setMargin(px(8));
    filterEmpty_->setVisible(filtering && !any);
    connectRow_->setFixedHeight(px(34));
    // Only where this computer is the one machine listed.
    connectRow_->setVisible(!filtering && sole);
    connectRow_->update();
    orderFocusChain();
}

void SidebarSections::orderFocusChain() {
    QList<QWidget*> stops;
    for (const Entry& candidate : std::as_const(entries_)) {
        for (QWidget* part : candidate.header->tabStops())
            stops.append(part);
        stops += candidate.list->tabStops();
    }
    stops.append(connectRow_);
    for (qsizetype index = 1; index < stops.size(); ++index)
        QWidget::setTabOrder(stops.at(index - 1), stops.at(index));
}

} // namespace faifocode
