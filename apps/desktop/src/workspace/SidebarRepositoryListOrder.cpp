// T-58: moving a repository, with everything under it, by dragging its header or from its menu.
// Pinned repositories move among the pinned ones and the others among the others; Pin and Unpin
// are the way across. The order is this computer's (SidebarRepositoryPins, SidebarRepositoryOrder).
#include "FaifoAppearance.h"
#include "FaifoSidebarTree.h"
#include "FaifoTokens.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarRepositoryOrder.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QDrag>
#include <QDropEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>

#include <algorithm>

namespace faifocode {
namespace {

// Logical pixels at 100% zoom.
constexpr qreal kLineHeight = 2;
constexpr qreal kScrollMargin = 32;
constexpr int kScrollIntervalMs = 30;

int scaled(const qreal pixels) { return qRound(faifo::Appearance::instance().scaled(pixels)); }

// Where a dragged repository would land.
class DropLine final : public QWidget {
  public:
    explicit DropLine(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("productRepositoryDropLine"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
                [this] { update(); });
    }

  protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter(this).fillRect(
            rect(), faifo::Tokens::color(u"accent", faifo::Appearance::instance().theme()));
    }
};

} // namespace

QVector<qsizetype> SidebarRepositoryList::repositoryGroup(const QString& path) const {
    QVector<qsizetype> group;
    const auto source = std::find_if(
        repositories_.cbegin(), repositories_.cend(),
        [&path](const SidebarRepository& repository) { return repository.path == path; });
    if (source == repositories_.cend() || !source->pinnable)
        return group;
    const bool pinned = source->pinOrder >= 0;
    for (qsizetype index = 0; index < repositories_.size(); ++index)
        if (repositories_.at(index).pinnable && (repositories_.at(index).pinOrder >= 0) == pinned)
            group.append(index);
    return group;
}

qsizetype SidebarRepositoryList::placeInGroup(const QVector<qsizetype>& group,
                                              const QString& path) const {
    for (qsizetype place = 0; place < group.size(); ++place)
        if (repositories_.at(group.at(place)).path == path)
            return place;
    return -1;
}

bool SidebarRepositoryList::canDragRepository(const QString& path) const {
    return filterText_.trimmed().isEmpty() && repositoryGroup(path).size() > 1;
}

void SidebarRepositoryList::moveRepository(const QString& path, const qsizetype to) {
    const QVector<qsizetype> group = repositoryGroup(path);
    const qsizetype from = placeInGroup(group, path);
    // Back where it was: nothing to store, so an order by name stays by name.
    if (from < 0 || to < 0 || to >= group.size() || to == from)
        return;
    QStringList shown;
    for (const qsizetype index : group)
        shown.append(SidebarRepositoryPins::key(repositories_.at(index).path, machineId_));
    shown.move(from, to);
    if (repositories_.at(group.at(from)).pinOrder >= 0)
        pins_.arrange(shown);
    else
        sidebar_order::arrange(shown, machineId_);
    if (built_)
        setRepositories(repositories_);
}

void SidebarRepositoryList::addMoveActions(QMenu* menu, const QString& path) {
    const QVector<qsizetype> group = repositoryGroup(path);
    const qsizetype place = placeInGroup(group, path);
    const bool movable = canDragRepository(path);
    QAction* up = menu->addAction(tr("Move up"));
    up->setObjectName(QStringLiteral("productRepositoryMoveUpAction"));
    up->setEnabled(movable && place > 0);
    connect(up, &QAction::triggered, this,
            [this, path, place] { moveRepository(path, place - 1); });
    QAction* down = menu->addAction(tr("Move down"));
    down->setObjectName(QStringLiteral("productRepositoryMoveDownAction"));
    down->setEnabled(movable && place + 1 < group.size());
    connect(down, &QAction::triggered, this,
            [this, path, place] { moveRepository(path, place + 1); });
}

bool SidebarRepositoryList::handleHeaderDrag(QObject* watched, QEvent* event) {
    auto* header = qobject_cast<faifo::SidebarRepositoryHeader*>(watched);
    if (header == nullptr)
        return false;
    if (event->type() == QEvent::MouseButtonPress) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) {
            pressedHeader_ = header;
            pressPosition_ = mouse->globalPosition().toPoint();
        }
        return false;
    }
    if (event->type() != QEvent::MouseMove || pressedHeader_ != header)
        return false;
    const auto* mouse = static_cast<QMouseEvent*>(event);
    const QString path = header->property("repositoryPath").toString();
    if (!(mouse->buttons() & Qt::LeftButton) ||
        (mouse->globalPosition().toPoint() - pressPosition_).manhattanLength() <
            QApplication::startDragDistance() ||
        !canDragRepository(path))
        return false;
    pressedHeader_.clear();
    auto* data = new QMimeData;
    data->setData(kRepositoryMimeType, path.toUtf8());
    data->setData(kMachineMimeType, machineId_.toUtf8());
    // The list's, not the header's: an update while dragging may build the header anew.
    auto* drag = new QDrag(this);
    drag->setMimeData(data);
    drag->setPixmap(header->grab());
    // Released as a drag, the press folds nothing.
    header->setDown(false);
    drag->exec(Qt::MoveAction);
    // Escape and a release elsewhere end here without a drop.
    endRepositoryDrag();
    return true;
}

std::optional<qsizetype> SidebarRepositoryList::dropSlot(const QString& path,
                                                         const QPoint& position) const {
    if (!canDragRepository(path))
        return std::nullopt;
    const QVector<qsizetype> group = repositoryGroup(path);
    const bool pinned = repositories_.at(group.first()).pinOrder >= 0;
    for (qsizetype index = 0; index < groups_.size() && index < repositories_.size(); ++index) {
        const QRect area = groups_.at(index)->geometry();
        if (position.y() >= area.top() && position.y() <= area.bottom() &&
            repositories_.at(index).pinnable && (repositories_.at(index).pinOrder >= 0) != pinned)
            return std::nullopt;
    }
    qsizetype slot = 0;
    for (const qsizetype index : group)
        if (index < groups_.size() && position.y() >= groups_.at(index)->geometry().center().y())
            ++slot;
    return slot;
}

void SidebarRepositoryList::presentDropLine() {
    const auto slot = dropSlot(draggedPath_, mapFromGlobal(dragPosition_));
    if (!slot) {
        if (dropLine_ != nullptr)
            dropLine_->hide();
        return;
    }
    const QVector<qsizetype> group = repositoryGroup(draggedPath_);
    const int edge = *slot < group.size() ? groups_.at(group.at(*slot))->geometry().top()
                                          : groups_.at(group.last())->geometry().bottom() + 1;
    if (dropLine_ == nullptr)
        dropLine_ = new DropLine(this);
    const int height = std::max(1, scaled(kLineHeight));
    dropLine_->setGeometry(
        0, std::clamp(edge - height / 2, 0, std::max(0, this->height() - height)), width(), height);
    dropLine_->raise();
    dropLine_->show();
}

// Scrolls the sidebar while the drag is near the top or bottom of what it shows.
void SidebarRepositoryList::scrollForDrag() {
    QAbstractScrollArea* area = nullptr;
    for (QWidget* parent = parentWidget(); parent != nullptr && area == nullptr;
         parent = parent->parentWidget())
        area = qobject_cast<QAbstractScrollArea*>(parent);
    if (area == nullptr)
        return;
    const int y = area->viewport()->mapFromGlobal(dragPosition_).y();
    const int margin = scaled(kScrollMargin);
    // Faster the nearer the edge.
    int step = 0;
    if (y < margin)
        step = -((margin - y) / 3 + 1);
    else if (y > area->viewport()->height() - margin)
        step = (y - (area->viewport()->height() - margin)) / 3 + 1;
    if (step == 0)
        return;
    QScrollBar* bar = area->verticalScrollBar();
    bar->setValue(bar->value() + step);
    presentDropLine();
}

void SidebarRepositoryList::endRepositoryDrag() {
    draggedPath_.clear();
    if (dragScroll_ != nullptr)
        dragScroll_->stop();
    if (dropLine_ != nullptr)
        dropLine_->hide();
}

bool SidebarRepositoryList::event(QEvent* event) {
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::Drop: {
        auto* drop = static_cast<QDropEvent*>(event);
        if (!drop->mimeData()->hasFormat(kRepositoryMimeType))
            break;
        if (!fromThisMachine(drop->mimeData())) {
            drop->ignore();
            return true;
        }
        const QString path = QString::fromUtf8(drop->mimeData()->data(kRepositoryMimeType));
        const QPoint position = drop->position().toPoint();
        const auto slot = dropSlot(path, position);
        if (event->type() == QEvent::Drop) {
            endRepositoryDrag();
            if (!slot) {
                drop->ignore();
                return true;
            }
            drop->acceptProposedAction();
            const qsizetype from = placeInGroup(repositoryGroup(path), path);
            // A slot after its own place is one less once it has left that place.
            moveRepository(path, *slot > from ? *slot - 1 : *slot);
            return true;
        }
        draggedPath_ = path;
        dragPosition_ = mapToGlobal(position);
        presentDropLine();
        if (dragScroll_ == nullptr) {
            dragScroll_ = new QTimer(this);
            dragScroll_->setInterval(kScrollIntervalMs);
            connect(dragScroll_, &QTimer::timeout, this, &SidebarRepositoryList::scrollForDrag);
        }
        if (!dragScroll_->isActive())
            dragScroll_->start();
        // Entering is accepted also over the other group, so that moving on reaches this list.
        if (slot || event->type() == QEvent::DragEnter)
            drop->acceptProposedAction();
        else
            drop->ignore();
        return true;
    }
    case QEvent::DragLeave:
        endRepositoryDrag();
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

} // namespace faifocode
