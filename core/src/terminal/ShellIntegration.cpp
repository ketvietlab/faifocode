#include "terminal/ShellIntegration.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

// Explicit initialization pulls the scripts out of the static library.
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

QByteArray quotedForPosix(QByteArray text) {
    text.replace('\'', "'\\''");
    return '\'' + text + '\'';
}

bool hasScript(const QString& shell) {
    return shell == QLatin1String("zsh") || shell == QLatin1String("bash") ||
           shell == QLatin1String("fish");
}

// A bash started with our file reads the login files, or .bashrc when this variable is set.
const std::pair<QByteArray, QByteArray> bashWithoutLogin{"FAIFOCODE_BASHRC", "1"};

// Adds the script to a command that only starts a shell; leaves every other command as it is.
// The login shell runs the command after its own startup files, so what they set still applies.
void integrateCommand(ShellStart& start, const QString& loginShell, const QString& command) {
    static const QRegularExpression onlyAShell(QRegularExpression::anchoredPattern(QStringLiteral(
        R"(\s*((?:[\w.~+/-]*/)?(zsh|bash|fish))((?:\s+(?:-l|-i|-il|-li|--login))*)\s*)")));
    const QRegularExpressionMatch match = onlyAShell.match(command);
    const bool posix = loginShell == QLatin1String("zsh") || loginShell == QLatin1String("bash") ||
                       loginShell == QLatin1String("sh") || loginShell == QLatin1String("dash");
    if (!match.hasMatch() || (!posix && loginShell != QLatin1String("fish")))
        return;
    const QString folder = scriptFolder();
    if (folder.isEmpty())
        return;

    start.integrated = true;
    const auto quoted = posix ? quotedForPosix : quotedForFish;
    const QString shell = match.captured(2);
    const QByteArray scripts = QFile::encodeName(folder + QLatin1Char('/') + shell);
    const QByteArray program = match.captured(1).toUtf8();
    const QByteArray options = match.captured(3).toLatin1();
    QByteArray& line = start.arguments.last();
    if (shell == QLatin1String("zsh")) {
        // Only an exported ZDOTDIR would have reached this zsh.
        line = QByteArray("FAIFOCODE_ZDOTDIR=") +
               (posix ? "\"$(printenv ZDOTDIR)\"" : "(printenv ZDOTDIR)") +
               " ZDOTDIR=" + quoted(scripts) + ' ' + program + options;
    } else if (shell == QLatin1String("bash")) {
        line = program + " --init-file " + quoted(scripts + "/faifocode.bash") + " -i";
        if (!options.contains('l'))
            start.environment.push_back(bashWithoutLogin);
    } else {
        line = program + options + " -C " +
               quoted("source " + quotedForFish(scripts + "/faifocode.fish"));
    }
}

void integrateLoginShell(ShellStart& start, const QString& shell, QByteArray folderOfUser) {
    const QString folder = scriptFolder();
    if (folder.isEmpty())
        return;
    start.integrated = true;
    const QByteArray scripts = QFile::encodeName(folder + QLatin1Char('/') + shell);
    if (shell == QLatin1String("zsh")) {
        // zsh reads .zshenv from ZDOTDIR. Ours puts the user's ZDOTDIR back before anything else.
        for (const auto& [name, value] : start.environment)
            if (name == "ZDOTDIR")
                folderOfUser = value;
        start.environment.emplace_back("FAIFOCODE_ZDOTDIR", folderOfUser);
        start.environment.emplace_back("ZDOTDIR", scripts);
    } else if (shell == QLatin1String("bash")) {
        // A login bash takes no file of ours, so the script reads the login files itself.
        start.arguments = {"bash", "--init-file", scripts + "/faifocode.bash", "-i"};
    } else {
        // Runs after the user's configuration.
        start.arguments += {"-C", "source " + quotedForFish(scripts + "/faifocode.fish")};
    }
}

} // namespace

bool shellIntegrationEnabled() {
    return QSettings().value(QLatin1String(shellIntegrationKey), true).toBool();
}

ShellStart shellStartFor(const QString& shellPath, const TerminalLaunch& launch,
                         const bool integrated, const QByteArray& zdotdir) {
    const QString shell = QFileInfo(shellPath).fileName();
    ShellStart start{{'-' + QFile::encodeName(shell), "-i"}, {}, false};
    // The profile's text is not a file name, whose encoding on macOS would take accented letters
    // apart.
    for (const QString& entry : launch.environment) {
        const qsizetype separator = entry.indexOf(QLatin1Char('='));
        if (separator > 0)
            start.environment.emplace_back(entry.left(separator).toUtf8(),
                                           entry.mid(separator + 1).toUtf8());
    }
    if (!launch.command.isEmpty()) {
        start.arguments += {"-c", launch.command.toUtf8()};
        if (integrated)
            integrateCommand(start, shell, launch.command);
    } else if (integrated && hasScript(shell)) {
        integrateLoginShell(start, shell, zdotdir);
    }
    return start;
}

} // namespace faifocode
