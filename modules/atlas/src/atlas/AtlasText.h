#pragma once

#include <QString>
#include <QTextDocument>

namespace faifocode {

// Titles, flow names and paths are whatever a bundle's author wrote, perhaps on another machine.
// Qt takes text that looks like HTML for HTML, and then reads the pictures it names from this disk.
// Labels are set to Qt::PlainText; this is for tooltips and placeholders, which cannot be.
inline QString literalText(const QString& text) {
    if (!Qt::mightBeRichText(text))
        return text;
    return QStringLiteral("<span>%1</span>")
        .arg(text.toHtmlEscaped().replace(u'\n', QStringLiteral("<br>")));
}

} // namespace faifocode
