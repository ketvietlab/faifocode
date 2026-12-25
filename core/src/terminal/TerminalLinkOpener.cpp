#include "terminal/TerminalLinkOpener.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QProcess>
#include <QSet>
#include <QUrl>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TerminalLinkOpener", text); }

// Files that a double click runs, installs or follows somewhere else, although they need not be
// marked executable.
bool isLaunchedByType(const QString& path) {
    static const QSet<QString> types{
        // macOS
        QStringLiteral("action"),
        QStringLiteral("app"),
        QStringLiteral("applescript"),
        QStringLiteral("command"),
        QStringLiteral("dmg"),
        QStringLiteral("fileloc"),
        QStringLiteral("inetloc"),
        QStringLiteral("mobileconfig"),
        QStringLiteral("mpkg"),
        QStringLiteral("pkg"),
        QStringLiteral("scpt"),
        QStringLiteral("terminal"),
        QStringLiteral("tool"),
        QStringLiteral("webloc"),
        QStringLiteral("workflow"),
        // Linux
        QStringLiteral("appimage"),
        QStringLiteral("deb"),
        QStringLiteral("desktop"),
        QStringLiteral("flatpakref"),
        QStringLiteral("rpm"),
        QStringLiteral("run"),
        // Windows
        QStringLiteral("appinstaller"),
        QStringLiteral("application"),
        QStringLiteral("appref-ms"),
        QStringLiteral("appx"),
        QStringLiteral("bat"),
        QStringLiteral("chm"),
        QStringLiteral("cmd"),
        QStringLiteral("com"),
        QStringLiteral("cpl"),
        QStringLiteral("exe"),
        QStringLiteral("hta"),
        QStringLiteral("inf"),
        QStringLiteral("iso"),
        QStringLiteral("lnk"),
        QStringLiteral("msc"),
        QStringLiteral("msi"),
        QStringLiteral("msix"),
        QStringLiteral("msp"),
        QStringLiteral("pif"),
        QStringLiteral("ps1"),
        QStringLiteral("reg"),
        QStringLiteral("scf"),
        QStringLiteral("scr"),
        QStringLiteral("settingcontent-ms"),
        QStringLiteral("url"),
        QStringLiteral("vbe"),
        QStringLiteral("vbs"),
        QStringLiteral("vhd"),
        QStringLiteral("vhdx"),
        QStringLiteral("wsf"),
        QStringLiteral("wsh"),
        // Anywhere
        QStringLiteral("jar"),
        QStringLiteral("jnlp"),
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        // An installed interpreter registers itself for its scripts. Linux desktops open an editor.
        QStringLiteral("bash"),
        QStringLiteral("js"),
        QStringLiteral("jse"),
        QStringLiteral("php"),
        QStringLiteral("pl"),
        QStringLiteral("py"),
        QStringLiteral("pyc"),
        QStringLiteral("pyw"),
        QStringLiteral("pyz"),
        QStringLiteral("rb"),
        QStringLiteral("sh"),
        QStringLiteral("zsh"),
#endif
    };
    return types.contains(QFileInfo(path).suffix().toLower());
}

} // namespace

QString readableTarget(const TerminalLink& link) {
    const TerminalLinkTarget& target = link.decision.target;
    if (!link.decision.opens()) {
        QByteArray plain;
        for (char code = 0x20; code < 0x7f; ++code)
            plain.append(code);
        return QString::fromLatin1(QUrl::toPercentEncoding(link.target, plain));
    }
    if (target.kind != TerminalLinkTarget::Kind::File)
        return target.url.toString(QUrl::FullyEncoded);
    QString text = QDir::toNativeSeparators(target.path);
    if (target.line > 0)
        text += QStringLiteral(":%1").arg(target.line);
    if (target.line > 0 && target.column > 0)
        text += QStringLiteral(":%1").arg(target.column);
    return text;
}

QString refusalText(const TerminalLinkRefusal refusal) {
    switch (refusal) {
    case TerminalLinkRefusal::None:
        break;
    case TerminalLinkRefusal::Unreadable:
        return tr("This link does not open: its address is not valid or hides characters.");
    case TerminalLinkRefusal::Scheme:
        return tr("This link does not open: only web, mail and file links do.");
    case TerminalLinkRefusal::Unsafe:
        return tr("This link does not open: it carries a user name or an attachment.");
    case TerminalLinkRefusal::OtherComputer:
        return tr("This link does not open: the file is on another computer.");
    case TerminalLinkRefusal::NotAFile:
        return tr("This link does not open: there is no such file.");
    case TerminalLinkRefusal::LocalAddress:
        return tr("This link does not open: its address means the computer it opens on, which is "
                  "this one and not the machine this terminal runs on.");
    }
    return {};
}

TerminalFileOpening openingForTerminalFile(const QString& path) {
    if (!QFileInfo(path).isExecutable() && !isLaunchedByType(path))
        return TerminalFileOpening::DefaultApplication;
#ifdef Q_OS_MACOS
    if (QMimeDatabase().mimeTypeForFile(path).inherits(QStringLiteral("text/plain")))
        return TerminalFileOpening::TextEditor;
#endif
    return TerminalFileOpening::Refused;
}

QString openTerminalAddress(const QUrl& url) {
    return QDesktopServices::openUrl(url) ? QString() : tr("No application opened the link.");
}

QString openTerminalFile(const QString& path) {
    const QString name = QFileInfo(path).fileName();
    bool opened = false;
    switch (openingForTerminalFile(path)) {
    case TerminalFileOpening::DefaultApplication:
        opened = QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        break;
    case TerminalFileOpening::TextEditor:
        opened =
            QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-t"), path});
        break;
    case TerminalFileOpening::Refused:
        return tr("%1 was not opened: a link does not run programs.").arg(name);
    }
    return opened ? QString() : tr("No application opened %1.").arg(name);
}

} // namespace faifocode
