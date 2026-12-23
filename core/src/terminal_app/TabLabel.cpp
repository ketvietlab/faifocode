#include "terminal_app/TabLabel.h"

#include <QDir>

namespace faifocode {
namespace {

constexpr qsizetype longestTitle = 32;
constexpr qsizetype longestName = 24;
constexpr qsizetype shortestName = 8;

// Keeps both ends: branches of one project often share a prefix and differ in their last word.
QString shortened(const QString& name, const qsizetype limit) {
    if (name.size() <= limit)
        return name;
    qsizetype head = limit / 2;
    qsizetype tail = limit - 1 - head;
    if (name.at(head - 1).isHighSurrogate())
        --head;
    if (name.at(name.size() - tail).isLowSurrogate())
        --tail;
    return name.left(head) + QChar(0x2026) + name.right(tail);
}

QString branchName(const QString& branch, const QString& head) {
    if (!branch.isEmpty())
        return plainName(branch);
    // A detached HEAD has no branch, so its commit stands in.
    return head.startsWith(QLatin1Char('(')) ? QString() : head.left(7);
}

QString toolTipFor(const TabFacts& facts) {
    QStringList lines{plainName(
        facts.directory.isEmpty() ? facts.shellTitle : QDir::toNativeSeparators(facts.directory))};
    const GitLocation& location = facts.location;
    if (location.isRepository()) {
        const QString branch = branchName(location.branch, location.head);
        QString place = plainName(location.repository);
        if (!branch.isEmpty())
            place += QStringLiteral(" · ") + branch;
        lines << place;
        if (!location.worktree.isEmpty())
            lines << QStringLiteral("Linked worktree %1").arg(plainName(location.worktree));
        if (!location.statusKnown)
            lines << QStringLiteral("Git did not report the branch and changes");
        else if (location.dirty)
            lines << QStringLiteral("Uncommitted changes");
    }
    return literalToolTip(lines);
}

QString checkoutNameWithin(const QString& branch, const QString& head, const QString& worktree,
                           const qsizetype limit) {
    const QString name = shortened(branchName(branch, head), limit);
    if (worktree.isEmpty())
        return name;
    const QString folder = shortened(plainName(worktree), limit);
    return name.isEmpty() ? folder : QStringLiteral("%1 (%2)").arg(name, folder);
}

QString repositoryTitle(const GitLocation& location, const qsizetype limit) {
    const QString checkout =
        checkoutNameWithin(location.branch, location.head, location.worktree, limit);
    const QString repository = shortened(plainName(location.repository), limit);
    return checkout.isEmpty() ? repository : repository + QStringLiteral(" · ") + checkout;
}

} // namespace

QString plainName(const QString& name) {
    QString plain;
    plain.reserve(name.size());
    for (const QChar character : name)
        if (character.category() != QChar::Other_Control &&
            character.category() != QChar::Other_Format)
            plain.append(character);
    return plain;
}

QString menuEscaped(QString text) { return text.replace(QLatin1Char('&'), QStringLiteral("&&")); }

QString checkoutName(const QString& branch, const QString& head, const QString& worktree) {
    return checkoutNameWithin(branch, head, worktree, longestName);
}

TabLabel tabLabel(const TabFacts& facts, const std::function<bool(const QString&)>& fits) {
    TabLabel label;
    const GitLocation& location = facts.location;
    const auto tooWide = [&fits](const QString& text) { return fits && !fits(text); };
    QString text;
    if (!facts.customTitle.isEmpty()) {
        text = label.title = plainName(facts.customTitle).left(longestTitle);
    } else if (location.isRepository() && !facts.ended) {
        text = label.title = repositoryTitle(location, longestName);
        for (qsizetype limit = longestName - 1; limit >= shortestName && tooWide(text); --limit)
            text = repositoryTitle(location, limit);
        label.dirty = location.dirty;
    } else {
        text = label.title = plainName(facts.shellTitle).left(longestTitle);
    }
    // A long title, or wide letters.
    for (qsizetype limit = text.size() - 1; limit >= shortestName && tooWide(text); --limit)
        text = shortened(text, limit);
    label.text = menuEscaped(text);
    label.toolTip = toolTipFor(facts);
    label.accessibleName =
        label.dirty ? QStringLiteral("%1, uncommitted changes").arg(label.title) : label.title;
    return label;
}

QString literalToolTip(QStringList lines) {
    for (QString& line : lines)
        line = line.toHtmlEscaped();
    // Rich text on purpose: Qt would guess it from a folder named like a tag.
    return QStringLiteral("<p style='white-space:pre'>%1</p>")
        .arg(lines.join(QStringLiteral("<br>")));
}

} // namespace faifocode
