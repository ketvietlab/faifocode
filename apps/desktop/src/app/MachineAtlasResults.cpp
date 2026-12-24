#include "app/MachineAtlasResults.h"

#include <QPointer>

namespace faifocode {

MachineAtlasResults::Result MachineAtlasResults::result(const QString& manifest,
                                                        const QString& root) {
    const QString key = root + u'\n' + manifest;
    auto& entry = entries_[key];
    const bool retry = entry.result.atlas.path.isEmpty() && entry.answered.isValid() &&
                       entry.answered.msecsTo(QDateTime::currentDateTime()) >= retryMs;
    if (!entry.asking && (entry.stale || retry)) {
        entry.asking = true;
        entry.stale = false;
        ask_(manifest, root,
             [self = QPointer<MachineAtlasResults>(this), key](const AtlasDescriptor& atlas,
                                                               const QString& error) {
                 if (!self)
                     return;
                 auto& answered = self->entries_[key];
                 answered.asking = false;
                 answered.answered = QDateTime::currentDateTime();
                 const bool differs =
                     answered.result.atlas != atlas || answered.result.error != error;
                 answered.result = {atlas, error};
                 // Also when a notice came while the machine was answering.
                 if (differs || answered.stale)
                     QMetaObject::invokeMethod(self, &MachineAtlasResults::changed,
                                               Qt::QueuedConnection);
             });
    }
    return entries_.value(key).result;
}

void MachineAtlasResults::invalidate() {
    if (entries_.isEmpty())
        return;
    for (auto& entry : entries_)
        entry.stale = true;
    emit changed();
}

} // namespace faifocode
