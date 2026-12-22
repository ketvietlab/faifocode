#include "terminal/TerminalView.h"

#include "terminal/TerminalSession.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTextField.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QTimer>

#include <algorithm>
#include <iterator>
#include <optional>

namespace faifocode {

void TerminalView::setUpSearch() {
    searchBar_->setProperty("kvRole", QStringLiteral("terminalSearch"));
    searchBar_->setObjectName(QStringLiteral("terminalSearchBar"));
    searchBar_->setAutoFillBackground(true);
    auto* searchLayout = new QHBoxLayout(searchBar_);
    searchLayout->setContentsMargins(6, 4, 4, 4);
    searchLayout->setSpacing(4);
    searchEdit_->setPlaceholderText(QStringLiteral("Find in terminal"));
    searchEdit_->setObjectName(QStringLiteral("terminalSearchEdit"));
    searchEdit_->setAccessibleName(QStringLiteral("Find in terminal"));
    searchEdit_->installEventFilter(this);
    searchStatus_->setMinimumWidth(48);
    searchStatus_->setObjectName(QStringLiteral("terminalSearchStatus"));
    searchStatus_->setAlignment(Qt::AlignCenter);
    const auto iconButton = [this](QStringView name, const QString& label) {
        auto* button = new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(name)),
                                             label, searchBar_);
        button->setControlSize(faifo::ControlSize::Small);
        return button;
    };
    auto* previousButton = iconButton(u"chevron-up", QStringLiteral("Previous match"));
    auto* nextButton = iconButton(u"chevron-down", QStringLiteral("Next match"));
    auto* closeButton = iconButton(u"x", QStringLiteral("Close search"));
    searchLayout->addWidget(searchEdit_, 1);
    searchLayout->addWidget(searchStatus_);
    searchLayout->addWidget(previousButton);
    searchLayout->addWidget(nextButton);
    searchLayout->addWidget(closeButton);
    searchBar_->hide();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { updateSearchGeometry(); });

    connect(searchEdit_, &QLineEdit::textChanged, this, [this] { searchTimer_->start(); });
    connect(searchEdit_, &QLineEdit::returnPressed, this, [this] { findNext(false); });
    connect(previousButton, &QAbstractButton::clicked, this, [this] { findNext(true); });
    connect(nextButton, &QAbstractButton::clicked, this, [this] { findNext(false); });
    connect(closeButton, &QAbstractButton::clicked, this, &TerminalView::closeSearch);

    searchTimer_->setSingleShot(true);
    searchTimer_->setInterval(80);
    connect(searchTimer_, &QTimer::timeout, this, &TerminalView::rebuildSearchMatches);
}

void TerminalView::openSearch() {
    searchBar_->show();
    searchBar_->raise();
    updateSearchGeometry();
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
    searchEdit_->selectAll();
    rebuildSearchMatches();
}

bool TerminalView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == searchEdit_ && event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            closeSearch();
            return true;
        }
        if ((keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) &&
            (keyEvent->modifiers() & Qt::ShiftModifier) != 0) {
            findNext(true);
            return true;
        }
    }
    return QAbstractScrollArea::eventFilter(watched, event);
}

void TerminalView::updateSearchGeometry() {
    if (!searchBar_->isVisible()) {
        return;
    }
    const auto px = [](int value) { return qRound(faifo::Appearance::instance().scaled(value)); };
    const int width = qMax(1, qMin(px(430), viewport()->width() - px(24)));
    searchBar_->adjustSize();
    searchBar_->resize(width, searchBar_->sizeHint().height());
    searchBar_->move(std::max(px(6), viewport()->width() - width - px(10)), px(8));
}

void TerminalView::rebuildSearchMatches() {
    std::optional<SearchMatch> previousMatch;
    if (currentSearchMatch_ >= 0 && currentSearchMatch_ < searchMatches_.size()) {
        previousMatch = searchMatches_.at(currentSearchMatch_);
    }
    searchMatches_.clear();
    currentSearchMatch_ = -1;
    const QString query = searchEdit_->text();
    if (query.isEmpty()) {
        searchStatus_->clear();
        viewport()->update();
        return;
    }

    for (int row = 0; row < session_.contentLineCount(); ++row) {
        QString line;
        QVector<int> columnsForCharacter;
        for (int column = 0; column < session_.columns(); ++column) {
            QString cellText = session_.textForCell(session_.cellAt(row, column));
            if (cellText.isEmpty()) {
                cellText = QStringLiteral(" ");
            }
            line.append(cellText);
            for (int character = 0; character < cellText.size(); ++character) {
                columnsForCharacter.append(column);
            }
        }
        qsizetype from = 0;
        while ((from = line.indexOf(query, from, Qt::CaseInsensitive)) >= 0) {
            const qsizetype end = from + query.size() - 1;
            if (from < columnsForCharacter.size() && end < columnsForCharacter.size()) {
                searchMatches_.append(
                    SearchMatch{row, columnsForCharacter.at(from), columnsForCharacter.at(end)});
            }
            from += std::max<qsizetype>(1, query.size());
        }
    }

    if (searchMatches_.isEmpty()) {
        searchStatus_->setText(QStringLiteral("No matches"));
    } else {
        int nextIndex = 0;
        if (previousMatch.has_value()) {
            for (int index = 0; index < searchMatches_.size(); ++index) {
                const SearchMatch& match = searchMatches_.at(index);
                if (match.row == previousMatch->row &&
                    match.firstColumn == previousMatch->firstColumn &&
                    match.lastColumn == previousMatch->lastColumn) {
                    nextIndex = index;
                    break;
                }
            }
        }
        activateSearchMatch(nextIndex);
    }
    viewport()->update();
}

void TerminalView::activateSearchMatch(const int index) {
    if (searchMatches_.isEmpty()) {
        currentSearchMatch_ = -1;
        return;
    }
    currentSearchMatch_ =
        (index % searchMatches_.size() + searchMatches_.size()) % searchMatches_.size();
    const SearchMatch& match = searchMatches_.at(currentSearchMatch_);
    if (!session_.alternateScreen()) {
        verticalScrollBar()->setValue(std::clamp(match.row, 0, verticalScrollBar()->maximum()));
    }
    searchStatus_->setText(
        QStringLiteral("%1 / %2").arg(currentSearchMatch_ + 1).arg(searchMatches_.size()));
    viewport()->update();
}

void TerminalView::findNext(const bool backwards) {
    if (searchMatches_.isEmpty()) {
        rebuildSearchMatches();
        return;
    }
    activateSearchMatch(currentSearchMatch_ + (backwards ? -1 : 1));
}

void TerminalView::closeSearch() {
    searchTimer_->stop();
    searchBar_->hide();
    searchMatches_.clear();
    currentSearchMatch_ = -1;
    setFocus(Qt::ShortcutFocusReason);
    viewport()->update();
}

int TerminalView::searchMatchAt(const int absoluteRow, const int column) const {
    auto match = std::lower_bound(
        searchMatches_.cbegin(), searchMatches_.cend(), absoluteRow,
        [](const SearchMatch& candidate, const int row) { return candidate.row < row; });
    for (; match != searchMatches_.cend() && match->row == absoluteRow; ++match) {
        if (column >= match->firstColumn && column <= match->lastColumn) {
            return static_cast<int>(std::distance(searchMatches_.cbegin(), match));
        }
    }
    return -1;
}

} // namespace faifocode
