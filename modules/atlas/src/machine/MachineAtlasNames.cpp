#include "machine/MachineAtlasNames.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <algorithm>

namespace faifocode::machine_atlas {
namespace {

QString translated(const char* text) {
    return QCoreApplication::translate("faifocode::MachineAtlasNames", text);
}

bool windowsReads(const QString& part) {
    static const QSet<QString> devices{
        QStringLiteral("con"),  QStringLiteral("prn"),  QStringLiteral("aux"),
        QStringLiteral("nul"),  QStringLiteral("com1"), QStringLiteral("com2"),
        QStringLiteral("com3"), QStringLiteral("com4"), QStringLiteral("com5"),
        QStringLiteral("com6"), QStringLiteral("com7"), QStringLiteral("com8"),
        QStringLiteral("com9"), QStringLiteral("lpt1"), QStringLiteral("lpt2"),
        QStringLiteral("lpt3"), QStringLiteral("lpt4"), QStringLiteral("lpt5"),
        QStringLiteral("lpt6"), QStringLiteral("lpt7"), QStringLiteral("lpt8"),
        QStringLiteral("lpt9")};
    if (part.endsWith(u'.') || part.endsWith(u' ') ||
        devices.contains(part.section(u'.', 0, 0).trimmed().toLower()))
        return false;
    return std::none_of(part.cbegin(), part.cend(), [](const QChar character) {
        return character < u' ' || QStringView(u"<>:\"\\|?*").contains(character);
    });
}

struct Taken final {
    QString name;
    bool folder{false};
};

} // namespace

bool plainName(const QString& name) {
    const auto parts = name.split(u'/');
    return !name.contains(QChar(0)) &&
           std::none_of(parts.cbegin(), parts.cend(), [](const QString& part) {
               return part.isEmpty() || part.startsWith(u'.');
           });
}

QString foldedName(const QString& name) {
    // Folding can leave a sequence that is not in normal form.
    return name.normalized(QString::NormalizationForm_D)
        .toCaseFolded()
        .normalized(QString::NormalizationForm_D);
}

QString refusedNames(const QStringList& names, const bool windows) {
    QHash<QString, Taken> taken;
    const auto collision = [](const QString& first, const QString& second) {
        return translated("This Atlas has both %1 and %2, which this computer can take for one "
                          "name.")
            .arg(first, second);
    };
    for (const auto& name : names) {
        if (!plainName(name))
            return translated("The machine named a file this computer does not copy: %1")
                .arg(name.left(200));
        const auto parts = name.split(u'/');
        if (windows && !std::all_of(parts.cbegin(), parts.cend(), windowsReads))
            return translated("Windows cannot store the file %1 of this Atlas.").arg(name);
        for (qsizetype end = name.indexOf(u'/'); end >= 0; end = name.indexOf(u'/', end + 1)) {
            const QString folder = name.left(end);
            const auto key = foldedName(folder);
            const auto known = taken.constFind(key);
            if (known == taken.cend())
                taken.insert(key, {folder, true});
            else if (!known->folder || known->name != folder)
                return collision(known->name, name);
        }
        const auto key = foldedName(name);
        if (const auto known = taken.constFind(key); known != taken.cend())
            return collision(known->name, name);
        taken.insert(key, {name, false});
    }
    return {};
}

QString refusedNames(const QStringList& names) {
#if defined(Q_OS_WIN)
    return refusedNames(names, true);
#else
    return refusedNames(names, false);
#endif
}

} // namespace faifocode::machine_atlas
