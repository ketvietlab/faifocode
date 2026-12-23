#pragma once

#include <QString>

#include <functional>

namespace faifocode::remote {

// An attached text file as the provider reads it in the user's message: a line with its name, a
// line that says the contents are reference data, and the contents between an opening and a
// closing tag. Desktop and the daemon both send text files through this.
//
// The file and its name are not trusted. Both tags carry a random code, made for each call and
// absent from the name and the contents, so nothing in the file can write the closing tag. The
// contents are passed on unchanged. Line breaks, control characters and invisible format
// characters in the name become spaces, so the name stays on its one line.
//
// This marks where the file starts and ends. It cannot stop a model from acting on what it reads.
[[nodiscard]] QString quotedAttachment(const QString& name, const QString& contents);

// The same with the codes to try, in order, until one is absent from the name and the contents.
[[nodiscard]] QString quotedAttachment(const QString& name, const QString& contents,
                                       const std::function<QString()>& nextCode);

} // namespace faifocode::remote
