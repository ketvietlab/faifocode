#include "teams/TeamEnterpriseNotice.h"

#include "FaifoBanner.h"
#include "teams/TeamDialogBody.h"

#include <QCoreApplication>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamEnterpriseNotice", text); }

} // namespace

QWidget* teamEnterpriseNotice(QWidget* parent) {
    auto* notice = new faifo::Banner(
        faifo::BannerTone::Warning, tr("Teams are for enterprise-scale work"),
        tr("Planning, several agents and reviews can use a lot of your time and tokens. For a "
           "small or quick task, use one conversation instead."),
        parent);
    team_dialogs::showWhole(notice);
    notice->setObjectName(QStringLiteral("teamEnterpriseNotice"));
    // The kit's banner has no name of its own: a screen reader would announce an empty group.
    notice->setAccessibleName(notice->title());
    notice->setAccessibleDescription(notice->message());
    return notice;
}

} // namespace faifocode
