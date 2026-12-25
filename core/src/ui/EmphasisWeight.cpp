#include "ui/EmphasisWeight.h"

#include <QFontDatabase>
#include <QFontInfo>
#include <QStringList>

namespace faifocode {

int emphasisWeight(const QFont& font) {
    const QString family = QFontInfo(font).family();
    int chosen = QFont::Medium;
    for (const QString& style : QFontDatabase::styles(family)) {
        const int weight = QFontDatabase::weight(family, style);
        if (weight >= QFont::DemiBold &&
            (chosen < QFont::DemiBold || qAbs(weight - QFont::Bold) < qAbs(chosen - QFont::Bold)))
            chosen = weight;
    }
    return chosen;
}

} // namespace faifocode
