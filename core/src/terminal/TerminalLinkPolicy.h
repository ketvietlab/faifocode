#pragma once

#include <QString>
#include <QUrl>

namespace faifocode {

// Whether a link in terminal output may open, and what it then opens. Everything that opens a link
// asks here, when it shows the link and again when the user clicks.
//
// A target is program output: a file shown with cat, a remote host or a build log can print any.

struct TerminalLinkTarget final {
    enum class Kind { Web, Mail, File };

    Kind kind{Kind::Web};
    QUrl url;     // Web and Mail
    QString path; // File: absolute, without symbolic links
    int line{0};  // File: 0 when the link names none
    int column{0};
};

enum class TerminalLinkRefusal {
    None,
    Unreadable,    // Not a URL, or with characters that hide what it says.
    Scheme,        // Not http, https, mailto or file.
    Unsafe,        // Has a user name, which can pose as the host, or asks for an attachment.
    OtherComputer, // A file that is not, or may not be, on this one.
    NotAFile,      // No such file, or a folder or a device.
};

struct TerminalLinkDecision final {
    TerminalLinkRefusal refusal{TerminalLinkRefusal::None};
    TerminalLinkTarget target; // Only when it is not refused.

    [[nodiscard]] bool opens() const noexcept { return refusal == TerminalLinkRefusal::None; }
};

// `filesAreHere` is false when the output came from, or the shell is on, another computer: a file
// URL then names a file there. Only a local file URL touches the disk.
[[nodiscard]] TerminalLinkDecision decideTerminalUrl(const QString& url, bool filesAreHere);

// `directory` is TerminalSession::currentDirectory(), which a relative path starts from. It is
// empty while the shell is on another computer, and then no path opens. Checks the disk, except for
// network paths: on Windows only looking at one sends the user's credentials to its host.
[[nodiscard]] TerminalLinkDecision decideTerminalPath(const QString& path,
                                                      const QString& directory);

} // namespace faifocode
