#pragma once

#include <QString>

class QScrollArea;
class QWidget;

namespace faifo {
class Banner;
enum class BannerTone;
class Dialog;
} // namespace faifo

namespace faifocode::team_dialogs {

// Sizes `scroll`, the body of an open `dialog`, to `form` once the form is laid out: exactly as
// tall as its content, up to what the window leaves; past that it scrolls. Call it after opening
// and whenever the content changes height.
void fitBody(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form);

// A banner for a dialog's form. The kit's own does not grow past its first guess of a height, which
// cuts its last line in a narrow dialog, and a message given to its constructor loses its size and
// colour once the form is placed in the dialog.
faifo::Banner* banner(faifo::BannerTone tone, const QString& title, const QString& message,
                      QWidget* parent);

// Fits the body now and again whenever the form, the window or the zoom changes its size.
void keepFitted(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form);

} // namespace faifocode::team_dialogs
