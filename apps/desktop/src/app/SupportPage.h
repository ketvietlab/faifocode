#pragma once

#include <QUrl>

class QWidget;

namespace faifocode {

// The page where people report a problem, including inappropriate AI-generated content. This is
// the only place its address is declared.
QUrl supportPageUrl();

// Opens the page in the system browser and sends nothing else: no conversation, no path and
// nothing about this computer is added to the address. When no browser opens it, a message over
// `parent` says so and shows the address.
void openSupportPage(QWidget* parent, const QUrl& page);

} // namespace faifocode
