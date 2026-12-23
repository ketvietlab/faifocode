#include "terminal/TerminalView.h"

#include "terminal/TerminalSession.h"

#include <QApplication>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>

#include <algorithm>

namespace faifocode {

#if defined(Q_OS_MACOS)
namespace {

// Command+Up and Command+Down, which no menu of the host apps uses. The other mark shortcuts
// belong to FaifoTerm's menu, since FaifoCode has its own actions on those keys.
bool isMarkJump(const QKeyEvent& event) {
    return (event.key() == Qt::Key_Up || event.key() == Qt::Key_Down) &&
           (event.modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier;
}

} // namespace
#endif

bool TerminalView::event(QEvent* event) {
    if (event->type() == QEvent::ShortcutOverride) {
        const auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Escape && keyEvent->modifiers() == Qt::NoModifier) {
            event->accept();
            return true;
        }
#if defined(Q_OS_MACOS)
        if (keyEvent->matches(QKeySequence::Copy) || keyEvent->matches(QKeySequence::Paste) ||
            keyEvent->matches(QKeySequence::Find) || keyEvent->matches(QKeySequence::SelectAll) ||
            isMarkJump(*keyEvent)) {
            event->accept();
            return true;
        }
#endif
    }
    return QAbstractScrollArea::event(event);
}

bool TerminalView::focusNextPrevChild(const bool next) {
    // QWidget::event offers Tab to focus navigation before keyPressEvent; declining sends it
    // on to keyPressEvent, which writes it to the shell.
    const QWidget* focused = QApplication::focusWidget();
    if (searchBar_->isVisible() && focused != nullptr && searchBar_->isAncestorOf(focused))
        return QAbstractScrollArea::focusNextPrevChild(next);
    return false;
}

void TerminalView::keyPressEvent(QKeyEvent* event) {
#if defined(Q_OS_MACOS)
    if (event->matches(QKeySequence::Paste)) {
        pasteClipboard();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Find)) {
        openSearch();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        event->accept();
        return;
    }
    if (isMarkJump(*event)) {
        jumpToMark(TerminalMarkKind::Mark, event->key() == Qt::Key_Up);
        event->accept();
        return;
    }
#else
    const auto keyModifiers = event->modifiers();
    const bool terminalClipboardShortcut =
        (keyModifiers & (Qt::ControlModifier | Qt::ShiftModifier)) ==
        (Qt::ControlModifier | Qt::ShiftModifier);
    if (terminalClipboardShortcut && event->key() == Qt::Key_V) {
        pasteClipboard();
        event->accept();
        return;
    }
    if (terminalClipboardShortcut && event->key() == Qt::Key_C) {
        copySelection();
        event->accept();
        return;
    }
    if (terminalClipboardShortcut && event->key() == Qt::Key_F) {
        openSearch();
        event->accept();
        return;
    }
    if (terminalClipboardShortcut && event->key() == Qt::Key_A) {
        selectAll();
        event->accept();
        return;
    }
#endif
    if (!session_.isRunning()) {
        forgetTypedText();
        // An ignored key goes on to the parent, whose QWidget::event moves focus on Tab.
        if (event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab) {
            event->accept();
            return;
        }
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
#if defined(Q_OS_MACOS)
    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
#else
    if ((event->modifiers() & Qt::MetaModifier) != 0) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
#endif

    clearSelection();
    jumpedLine_.reset();
    VTermKey key = VTERM_KEY_NONE;
    switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        key = VTERM_KEY_ENTER;
        break;
    case Qt::Key_Backspace:
        key = VTERM_KEY_BACKSPACE;
        break;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        key = VTERM_KEY_TAB;
        break;
    case Qt::Key_Escape:
        key = VTERM_KEY_ESCAPE;
        break;
    case Qt::Key_Up:
        key = VTERM_KEY_UP;
        break;
    case Qt::Key_Down:
        key = VTERM_KEY_DOWN;
        break;
    case Qt::Key_Left:
        key = VTERM_KEY_LEFT;
        break;
    case Qt::Key_Right:
        key = VTERM_KEY_RIGHT;
        break;
    case Qt::Key_Insert:
        key = VTERM_KEY_INS;
        break;
    case Qt::Key_Delete:
        key = VTERM_KEY_DEL;
        break;
    case Qt::Key_Home:
        key = VTERM_KEY_HOME;
        break;
    case Qt::Key_End:
        key = VTERM_KEY_END;
        break;
    case Qt::Key_PageUp:
        key = VTERM_KEY_PAGEUP;
        break;
    case Qt::Key_PageDown:
        key = VTERM_KEY_PAGEDOWN;
        break;
    default:
        if (event->key() >= Qt::Key_F1 && event->key() <= Qt::Key_F35) {
            key = static_cast<VTermKey>(VTERM_KEY_FUNCTION(event->key() - Qt::Key_F1 + 1));
        }
        break;
    }

    if (key != VTERM_KEY_NONE) {
        if (key == VTERM_KEY_BACKSPACE && event->modifiers() == Qt::NoModifier &&
            !typedText_.isEmpty()) {
            // The shell erases one character, so the input method's view drops one too.
            typedText_.chop(typedText_.back().isLowSurrogate() && typedText_.size() > 1 ? 2 : 1);
        } else {
            forgetTypedText();
        }
        if (key == VTERM_KEY_ENTER && modifiersFor(event) == VTERM_MOD_NONE) {
            markPromptLine();
        }
        session_.sendKey(key, modifiersFor(event));
        event->accept();
        return;
    }

    const VTermModifier terminalModifiers = modifiersFor(event);
    if ((terminalModifiers & VTERM_MOD_CTRL) != 0 && event->key() >= Qt::Key_A &&
        event->key() <= Qt::Key_Z) {
        const uint character =
            static_cast<uint>('a' + (event->key() - static_cast<int>(Qt::Key_A)));
        forgetTypedText();
        session_.sendCodepoint(
            character,
            static_cast<VTermModifier>(terminalModifiers & (VTERM_MOD_CTRL | VTERM_MOD_ALT)));
        event->accept();
        return;
    }

    const QList<uint> characters = event->text().toUcs4();
    if (!characters.isEmpty()) {
        const VTermModifier modifiers =
            static_cast<VTermModifier>(terminalModifiers & (VTERM_MOD_CTRL | VTERM_MOD_ALT));
        for (const uint character : characters) {
            session_.sendCodepoint(character, modifiers);
        }
        if (modifiers == VTERM_MOD_NONE) {
            typedText_ += event->text();
        } else {
            forgetTypedText();
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void TerminalView::forgetTypedText() {
    if (typedText_.isEmpty()) {
        return;
    }
    typedText_.clear();
    if (hasFocus()) {
        QGuiApplication::inputMethod()->update(Qt::ImQueryInput);
    }
}

void TerminalView::inputMethodEvent(QInputMethodEvent* event) {
    preeditText_ = event->preeditString();
    preeditCursor_ = preeditText_.size();
    for (const QInputMethodEvent::Attribute& attribute : event->attributes()) {
        if (attribute.type == QInputMethodEvent::Cursor) {
            preeditCursor_ = std::clamp(attribute.start, 0, static_cast<int>(preeditText_.size()));
            break;
        }
    }
    QString commit = event->commitString();
    if (event->replacementStart() != 0 || event->replacementLength() != 0) {
        const qsizetype from = typedText_.size() + event->replacementStart();
        const qsizetype length = event->replacementLength();
        if (from >= 0 && length >= 0 && from + length <= typedText_.size()) {
            // The shell only sees a byte stream, so rewriting the word means erasing back to the
            // start of the replaced range and typing the new text plus what followed it.
            const QString erased = typedText_.mid(from);
            for (qsizetype count = erased.toUcs4().size(); count > 0; --count) {
                session_.sendKey(VTERM_KEY_BACKSPACE, VTERM_MOD_NONE);
            }
            commit += typedText_.mid(from + length);
            typedText_.truncate(from);
        } else {
            // A range outside what this view sent cannot be rewritten; insert at the cursor.
            typedText_.clear();
        }
    }
    for (const uint character : commit.toUcs4()) {
        session_.sendCodepoint(character, VTERM_MOD_NONE);
    }
    typedText_ += commit;
    requestRender();
    event->accept();
}

QVariant TerminalView::inputMethodQuery(const Qt::InputMethodQuery query) const {
    const VTermPos cursor = session_.cursorPosition();
    if (query == Qt::ImCursorRectangle) {
        return QRect(leftPadding_ + cursor.col * cellWidth_, topPadding_ + cursor.row * cellHeight_,
                     cellWidth_, cellHeight_);
    }
    if (query == Qt::ImEnabled) {
        return true;
    }
    if (query == Qt::ImFont) {
        return font();
    }
    // The "document" an input method sees is the text typed since the shell's cursor last moved
    // for another reason, with the cursor at its end.
    if (query == Qt::ImCursorPosition || query == Qt::ImAnchorPosition ||
        query == Qt::ImAbsolutePosition) {
        return static_cast<int>(typedText_.size());
    }
    if (query == Qt::ImSurroundingText || query == Qt::ImTextBeforeCursor) {
        return typedText_;
    }
    if (query == Qt::ImTextAfterCursor || query == Qt::ImCurrentSelection) {
        return QString();
    }
    return QAbstractScrollArea::inputMethodQuery(query);
}

void TerminalView::focusInEvent(QFocusEvent* event) {
    QAbstractScrollArea::focusInEvent(event);
    cursorBlinkOn_ = true;
    updateCursorBlink();
    session_.setFocused(true);
    requestRender();
}

void TerminalView::focusOutEvent(QFocusEvent* event) {
    QAbstractScrollArea::focusOutEvent(event);
    typedText_.clear();
    updateCursorBlink();
    session_.setFocused(false);
    requestRender();
}

VTermModifier TerminalView::modifiersFor(QKeyEvent* event) const {
    return modifiersFor(event->modifiers());
}

VTermModifier TerminalView::modifiersFor(const Qt::KeyboardModifiers keyboardModifiers) const {
    int modifiers = VTERM_MOD_NONE;
    if ((keyboardModifiers & Qt::ShiftModifier) != 0) {
        modifiers |= VTERM_MOD_SHIFT;
    }
    if ((keyboardModifiers & Qt::AltModifier) != 0) {
        modifiers |= VTERM_MOD_ALT;
    }
#if defined(Q_OS_MACOS)
    if ((keyboardModifiers & Qt::MetaModifier) != 0) {
#else
    if ((keyboardModifiers & Qt::ControlModifier) != 0) {
#endif
        modifiers |= VTERM_MOD_CTRL;
    }
    return static_cast<VTermModifier>(modifiers);
}

} // namespace faifocode
