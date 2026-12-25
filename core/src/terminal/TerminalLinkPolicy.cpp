#include "terminal/TerminalLinkPolicy.h"

#include "terminal/TerminalOsc.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSysInfo>
#include <QUrlQuery>

#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace faifocode {
namespace {

constexpr qsizetype maximumPathLength = 4096;

TerminalLinkDecision refuse(const TerminalLinkRefusal reason) { return {reason, {}}; }

// Control characters, and those that change the direction text is shown in.
bool hidesText(const QChar character) {
    const char16_t code = character.unicode();
    return character.category() == QChar::Other_Control || code == 0x061c || code == 0x200e ||
           code == 0x200f || (code >= 0x202a && code <= 0x202e) ||
           (code >= 0x2066 && code <= 0x2069) || code == 0x2028 || code == 0x2029;
}

// Whether a browser on this computer would take the host for this computer. QUrl has already
// rewritten the other spellings of a name or a number: 127.1, 0x7f000001, %6cocalhost.
bool isThisComputerAddress(const QString& urlHost) {
    QString host = urlHost.section(QLatin1Char('%'), 0, 0); // An IPv6 zone.
    while (host.endsWith(QLatin1Char('.')))
        host.chop(1);
    QUrl again; // 127.1. is read as a number only without its final dot.
    again.setHost(host);
    if (!again.host().isEmpty())
        host = again.host();
    if (host == QLatin1String("localhost") || host.endsWith(QLatin1String(".localhost")) ||
        host == QLatin1String("::1") || host == QLatin1String("::"))
        return true;
    // IPv4 inside IPv6: ::ffff:127.0.0.1 and ::127.0.0.1.
    static const QRegularExpression address(QStringLiteral(
        R"(\A(?:::(?:ffff:)?)?([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})\z)"));
    const auto match = address.match(host);
    if (!match.hasMatch())
        return false;
    const auto part = [&match](const int index) { return match.capturedView(index).toInt(); };
    return part(1) == 127 || (part(1) | part(2) | part(3) | part(4)) == 0;
}

bool isNetworkPath(const QString& path) {
    const auto slash = [&path](const qsizetype index) {
        return path.at(index) == QLatin1Char('/') || path.at(index) == QLatin1Char('\\');
    };
    return path.size() > 1 && slash(0) && slash(1);
}

// Windows drops full stops and spaces at the end of a name and then finds the file without them,
// so the name that ends a sentence would be another name for a file. This only reads the text.
bool isNameTheSystemKeeps(const QString& path) {
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(QDir::cleanPath(path));
    const auto* const name = reinterpret_cast<const wchar_t*>(native.utf16());
    QString kept(static_cast<qsizetype>(GetFullPathNameW(name, 0, nullptr, nullptr)), u'\0');
    kept.resize(GetFullPathNameW(name, static_cast<DWORD>(kept.size()),
                                 reinterpret_cast<wchar_t*>(kept.data()), nullptr));
    return kept == native;
#else
    Q_UNUSED(path)
    return true;
#endif
}

TerminalLinkDecision decideFileUrl(const QUrl& url, const TerminalLinkPlace& place) {
    static const QString localHostName = QSysInfo::machineHostName();
    if (!place.filesAreHere() || !isThisComputer(url.host(), localHostName))
        return refuse(TerminalLinkRefusal::OtherComputer);
    QString path = url.path(QUrl::FullyDecoded);
#ifdef Q_OS_WIN
    // file:///C:/folder
    if (path.size() > 2 && path.at(0) == QLatin1Char('/') && path.at(1).isLetter() &&
        path.at(2) == QLatin1Char(':'))
        path.remove(0, 1);
#endif
    TerminalLinkDecision decision = decideTerminalPath(path, {QDir::rootPath(), {}});
    // Programs that name a line put it in the fragment: #12, #L12 or #12:5.
    static const QRegularExpression lineAndColumn(
        QStringLiteral(R"(\AL?([0-9]{1,9})(?::([0-9]{1,9}))?\z)"));
    if (const auto match = lineAndColumn.match(url.fragment());
        match.hasMatch() && decision.opens()) {
        decision.target.line = match.captured(1).toInt();
        decision.target.column = match.captured(2).toInt();
    }
    return decision;
}

} // namespace

TerminalLinkDecision decideTerminalUrl(const QString& text, const TerminalLinkPlace& place) {
    if (std::any_of(text.cbegin(), text.cend(), hidesText))
        return refuse(TerminalLinkRefusal::Unreadable);
    const QUrl url(text, QUrl::TolerantMode);
    if (!url.isValid())
        return refuse(TerminalLinkRefusal::Unreadable);
    const QString scheme = url.scheme(); // QUrl makes it lower case.
    if (scheme == QLatin1String("file"))
        return decideFileUrl(url, place);
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        if (url.host().isEmpty())
            return refuse(TerminalLinkRefusal::Unreadable);
        // https://bank.example@evil.example goes to evil.example.
        if (!url.userInfo().isEmpty())
            return refuse(TerminalLinkRefusal::Unsafe);
        if (!place.machine.isEmpty() && isThisComputerAddress(url.host()))
            return refuse(TerminalLinkRefusal::LocalAddress);
        return {TerminalLinkRefusal::None, {TerminalLinkTarget::Kind::Web, url, {}, 0, 0}};
    }
    if (scheme == QLatin1String("mailto")) {
        for (const auto& [name, value] : QUrlQuery(url).queryItems(QUrl::FullyDecoded))
            if (name.startsWith(QLatin1String("attach"), Qt::CaseInsensitive))
                return refuse(TerminalLinkRefusal::Unsafe);
        return {TerminalLinkRefusal::None, {TerminalLinkTarget::Kind::Mail, url, {}, 0, 0}};
    }
    return refuse(TerminalLinkRefusal::Scheme);
}

TerminalLinkDecision decideTerminalPath(const QString& text, const TerminalLinkPlace& place) {
    if (!place.filesAreHere())
        return refuse(TerminalLinkRefusal::OtherComputer);
    if (text.isEmpty() || text.size() > maximumPathLength ||
        std::any_of(text.cbegin(), text.cend(), hidesText))
        return refuse(TerminalLinkRefusal::Unreadable);
    QString path = text;
    if (path.startsWith(QLatin1String("~/")))
        path = QDir::home().filePath(path.sliced(2));
    else if (!isNetworkPath(path))
        path = QDir(place.directory).filePath(path);
    // The directory comes from the output too (OSC 7).
    if (isNetworkPath(path))
        return refuse(TerminalLinkRefusal::OtherComputer);
    // An automounter connects to the host that a name below these gives.
    const QString cleaned = QDir::cleanPath(path);
    if (cleaned.startsWith(QLatin1String("/net/"), Qt::CaseInsensitive) ||
        cleaned.startsWith(QLatin1String("/Network/"), Qt::CaseInsensitive))
        return refuse(TerminalLinkRefusal::OtherComputer);
    if (!QDir::isAbsolutePath(path) || !isNameTheSystemKeeps(path) || !QFileInfo(path).isFile())
        return refuse(TerminalLinkRefusal::NotAFile);
    // What a symbolic link leads to is what opens, so that is what the user is shown.
    path = QFileInfo(path).canonicalFilePath();
    if (std::any_of(path.cbegin(), path.cend(), hidesText))
        return refuse(TerminalLinkRefusal::Unreadable);
    return {TerminalLinkRefusal::None, {TerminalLinkTarget::Kind::File, {}, path, 0, 0}};
}

} // namespace faifocode
