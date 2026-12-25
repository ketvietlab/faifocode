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
    LocalAddress,  // Printed on another machine, for that machine itself; it would open here.
};

struct TerminalLinkDecision final {
    TerminalLinkRefusal refusal{TerminalLinkRefusal::None};
    TerminalLinkTarget target; // Only when it is not refused.

    [[nodiscard]] bool opens() const noexcept { return refusal == TerminalLinkRefusal::None; }
};

// Where the shell is, and so whose files its output names.
struct TerminalLinkPlace final {
    // TerminalSession::currentDirectory(), which a relative path starts from. Empty while a shell
    // of this computer is on another one, as with ssh.
    QString directory;
    // TerminalSession::machineName(): the other machine that the terminal belongs to. It can still
    // have a directory, which is a folder there.
    QString machine;

    [[nodiscard]] bool filesAreHere() const { return machine.isEmpty() && !directory.isEmpty(); }
};

// Without filesAreHere(), a file URL or a path names a file of the other computer, even when the
// same one exists here: it is refused before anything looks at this disk.
// With a machine, a web address that means the computer it opens on is refused too: localhost and
// names under it, loopback and unspecified addresses, however they are written.
[[nodiscard]] TerminalLinkDecision decideTerminalUrl(const QString& url,
                                                     const TerminalLinkPlace& place);

// Checks the disk, except for network paths: on Windows only looking at one sends the user's
// credentials to its host.
[[nodiscard]] TerminalLinkDecision decideTerminalPath(const QString& path,
                                                      const TerminalLinkPlace& place);

} // namespace faifocode
