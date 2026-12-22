#include "terminal/ShellIntegration.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

// Explicit initialization pulls the scripts out of the static terminal library.
static void initializeShellIntegrationResources() { Q_INIT_RESOURCE(faifocode_shell_integration); }

namespace faifocode {
namespace {

constexpr auto shellIntegrationKey = "terminal/shellIntegration";

const QStringList& scriptNames() {
    static const QStringList names{
        QStringLiteral("bash/faifocode.bash"),
        QStringLiteral("fish/faifocode.fish"),
        QStringLiteral("zsh/.zshenv"),
        QStringLiteral("zsh/faifocode.zsh"),
    };
    return names;
}

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// The folder with the scripts in the user's cache; empty when it cannot be written. A shell reads
// files, not resources. The name comes from the content, so two versions of the app do not
// replace each other's scripts, and each start repairs what was changed or removed.
QString scriptFolder() {
    initializeShellIntegrationResources();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QList<QByteArray> contents;
    for (const QString& name : scriptNames()) {
        contents.append(readAll(QStringLiteral(":/shell-integration/") + name));
        if (contents.constLast().isEmpty())
            return {};
        hash.addData(contents.constLast());
    }
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cache.isEmpty())
        return {};
    const QString folder = cache + QStringLiteral("/shell-integration/") +
                           QString::fromLatin1(hash.result().toHex().left(16));
    constexpr auto ownerOnly =
        QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    for (qsizetype index = 0; index < scriptNames().size(); ++index) {
        const QString path = folder + QLatin1Char('/') + scriptNames().at(index);
        if (readAll(path) == contents.at(index))
            continue;
        const QString parent = QFileInfo(path).absolutePath();
        QSaveFile file(path);
        if (!QDir().mkpath(parent) || !QFile::setPermissions(folder, ownerOnly) ||
            !QFile::setPermissions(parent, ownerOnly) || !file.open(QIODevice::WriteOnly) ||
            file.write(contents.at(index)) != contents.at(index).size() || !file.commit())
            return {};
    }
    return folder;
}

QByteArray quotedForFish(QByteArray text) {
    text.replace('\\', "\\\\");
    text.replace('\'', "\\'");
    return '\'' + text + '\'';
}

} // namespace

bool shellIntegrationEnabled() {
    return QSettings().value(QLatin1String(shellIntegrationKey), true).toBool();
}

ShellStart shellStartFor(const QString& shellPath, const bool integrated) {
    const QByteArray name = QFileInfo(shellPath).fileName().toLocal8Bit();
    const ShellStart plain{{'-' + name, "-i"}, {}};
    if (!integrated || (name != "zsh" && name != "bash" && name != "fish"))
        return plain;
    const QString folder = scriptFolder();
    if (folder.isEmpty())
        return plain;

    const QByteArray scripts = QFile::encodeName(folder) + '/' + name;
    ShellStart start = plain;
    if (name == "zsh") {
        // zsh reads .zshenv from ZDOTDIR. Ours puts the user's ZDOTDIR back before anything else.
        if (qEnvironmentVariableIsSet("ZDOTDIR"))
            start.environment.emplace_back("FAIFOCODE_ZDOTDIR", qgetenv("ZDOTDIR"));
        start.environment.emplace_back("ZDOTDIR", scripts);
    } else if (name == "bash") {
        // A login bash takes no file of ours, so the script reads the login files itself.
        start.arguments = {name, "--init-file", scripts + "/faifocode.bash", "-i"};
    } else {
        // Runs after the user's configuration.
        start.arguments += {"-C", "source " + quotedForFish(scripts + "/faifocode.fish")};
    }
    return start;
}

} // namespace faifocode
