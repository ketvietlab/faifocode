#pragma once

#include <QByteArray>
#include <QFile>
#include <QFontDatabase>
#include <QString>
#include <QStringList>

namespace faifocode {

// Registers copies of some Porto Faifo Mono faces as a family of their own, so that a test has a
// family without the others. `name` takes the place of "Mono" and must have four letters too,
// because the names are replaced inside the font file. Returns the family, empty on failure.
inline QString renamedMonoFamily(const QStringList& styles, const QByteArray& name) {
    const auto utf16 = [](const QByteArray& text) {
        QByteArray result;
        for (const char letter : text) {
            result.append('\0');
            result.append(letter);
        }
        return result;
    };
    QString family;
    for (const QString& style : styles) {
        QFile file(QStringLiteral(":/faifocode/fonts/TTF/PortoFaifoMono-%1.ttf").arg(style));
        if (name.size() != 4 || !file.open(QIODevice::ReadOnly)) {
            return {};
        }
        QByteArray data = file.readAll();
        for (const QByteArray& prefix : {QByteArray("Porto Faifo "), QByteArray("PortoFaifo")}) {
            data.replace(prefix + "Mono", prefix + name);
            data.replace(utf16(prefix + "Mono"), utf16(prefix + name));
        }
        const int id = QFontDatabase::addApplicationFontFromData(data);
        if (id < 0) {
            return {};
        }
        family = QFontDatabase::applicationFontFamilies(id).value(0);
    }
    return family;
}

} // namespace faifocode
