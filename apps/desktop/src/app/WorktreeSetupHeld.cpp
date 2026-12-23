#include "app/WorktreeSetupHeld.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"

#include <QCoreApplication>
#include <QStringList>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {
QString tr(const char* source) {
    return QCoreApplication::translate("WorktreeSetupDialog", source);
}
} // namespace

WorktreeSetupHeld::WorktreeSetupHeld(std::function<void(const QJsonValue&)> withdraw,
                                     QWidget* parent)
    : QWidget(parent), withdraw_(std::move(withdraw)) {
    auto* rows = new QVBoxLayout(this);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(8);
}

void WorktreeSetupHeld::showPlaces(const QJsonArray& places, const QString& machine) {
    if (places != places_) {
        places_ = places;
        // Later: a row goes away from its own button's click.
        while (auto* item = layout()->takeAt(0)) {
            item->widget()->hide();
            item->widget()->deleteLater();
            delete item;
        }
        for (const auto place : places)
            add(place, machine);
    }
    setVisible(!places.isEmpty());
}

void WorktreeSetupHeld::add(const QJsonValue& place, const QString& machine) {
    QStringList labels;
    for (const auto label : place.toArray())
        labels.append(label.toString());
    const bool here = labels.isEmpty();
    auto* row = new faifo::Banner(
        faifo::BannerTone::Info,
        here ? tr("You approved setup commands on %1").arg(machine)
             : tr("You approved setup commands on Runners with %1")
                   .arg(labels.join(QStringLiteral(", "))),
        here ? tr("A version of the file you approved runs without asking, a team’s new tasks "
                  "included. Withdrawing takes back every version. A running setup goes on.")
             : tr("A version of the file you approved can be sent there without asking. "
                  "Withdrawing takes back every version. A running setup goes on."),
        this);
    row->setObjectName("worktreeSetupHeld");
    auto* action = row->setAction(tr("Withdraw approval"));
    action->setObjectName("worktreeSetupHeldWithdraw");
    connect(action, &QAbstractButton::clicked, this, [this, place] { withdraw_(place); });
    layout()->addWidget(row);
    // A layout shows a widget added to a visible parent only later, a moment after the rows before
    // it are gone.
    row->show();
}

} // namespace faifocode
