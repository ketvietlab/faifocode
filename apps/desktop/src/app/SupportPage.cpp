#include "app/SupportPage.h"

#include "ui/MessageDialog.h"

#include <QCoreApplication>
#include <QDesktopServices>

namespace faifocode {

QUrl supportPageUrl() { return QUrl(QStringLiteral("https://faifo.app/support/")); }

void openSupportPage(QWidget* parent, const QUrl& page) {
    if (!page.isEmpty() && QDesktopServices::openUrl(page))
        return;
    QString text =
        QCoreApplication::translate("SupportPage", "The support page could not be opened.");
    if (!page.isEmpty())
        text += QStringLiteral("\n\n") +
                QCoreApplication::translate("SupportPage", "Open this address in a browser:\n%1")
                    .arg(page.toString());
    message_dialog::warning(parent, QCoreApplication::translate("SupportPage", "Report a problem"),
                            text);
}

} // namespace faifocode
