#pragma once

class QScrollArea;
class QWidget;

namespace faifo {
class Banner;
class Dialog;
} // namespace faifo

namespace faifocode::team_dialogs {

// Sizes `scroll`, the body of an open `dialog`, to `form` once the form is laid out: exactly as
// tall as its content, up to what the window leaves; past that it scrolls. Call it after opening
// and whenever the content changes height.
void fitBody(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form);

// The kit's banner does not grow past its first guess of a height, which cuts its last line in a
// narrow dialog. This lets it have every line.
void showWhole(faifo::Banner* banner);

// Fits the body now and again whenever the form, the window or the zoom changes its size.
void keepFitted(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form);

} // namespace faifocode::team_dialogs
