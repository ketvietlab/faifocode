#pragma once

#include "terminal/PasteGuard.h"

#include <functional>

class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

enum class PasteChoice { Cancel, Paste, PasteAsOneLine };

// Asks what to do with a risky paste, over the window of `anchor`, and calls `answer` once. It
// does not block: the terminal keeps drawing while the question is open. The dialog deletes itself
// after the answer; deleting it earlier closes the question without one.
faifo::Dialog* askBeforePaste(QWidget* anchor, const QString& text, const PasteReview& review,
                              std::function<void(PasteChoice)> answer);

} // namespace faifocode
