#include "git/GitDiffView.h"
#include "editor/SyntaxDefinition.h"
#include "git/GitRevisionContent.h"
#include "preview/MarkdownModeController.h"

#include "editor/EditorWidget.h"
#include "ui/Theme.h"
#include "ui/theme/ColorScheme.h"

#include <ScintillaMessages.h>
#include <ScintillaStructures.h>

#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoSurfaceRecipes.h"
#include <QAbstractTableModel>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QMetaObject>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace faifocode {
namespace {

enum class DiffLineKind {
    Context,
    Addition,
    Deletion,
    Hunk,
    Meta,
};

struct DiffLine final {
    DiffLineKind kind{DiffLineKind::Context};
    int oldLine{0};
    int newLine{0};
    QString marker;
    QString text;
    QVector<QTextLayout::FormatRange> syntaxFormats;
};

constexpr int syntaxColorsRole = Qt::UserRole + 1;

// Past this many characters a row lays out and draws only the part of its text in view: a
// minified bundle can put hundreds of thousands of characters on one line.
constexpr qsizetype longLineCharacters = 2000;
// As in VS Code (editor.maxTokenizationLineLength), a longer row is not syntax coloured: it
// stays out of the lexer, which would otherwise take most of a second on a minified bundle.
constexpr qsizetype syntaxLineCharacters = 20000;
// The table property the code column's sideways scroll is kept in, for the delegate.
constexpr const char* codeOffsetProperty = "codeOffset";
// A tooltip shows at most this much of a row.
constexpr qsizetype tooltipCharacters = 1000;

// The number of UTF-8 bytes Scintilla holds for `unitCount` UTF-16 units starting with `unit`.
int utf8Bytes(const QChar unit, const int unitCount) {
    if (unitCount == 2)
        return 4;
    const char16_t value = unit.unicode();
    return value < 0x80 ? 1 : value < 0x800 ? 2 : 3;
}

// The columns a row's text takes when tabs stop every eight columns.
qsizetype textColumns(const QString& text) {
    qsizetype columns = 0;
    for (const QChar character : text)
        columns = character == QLatin1Char('\t') ? (columns / 8 + 1) * 8 : columns + 1;
    return columns;
}

constexpr unsigned int message(const Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}

QColor qtColor(const sptr_t value) {
    return QColor(static_cast<int>(value & 0xff), static_cast<int>((value >> 8) & 0xff),
                  static_cast<int>((value >> 16) & 0xff));
}

QString scopeText(const GitDiffMode mode) {
    switch (mode) {
    case GitDiffMode::Staged:
        return QStringLiteral("STAGED");
    case GitDiffMode::Unstaged:
        return QStringLiteral("WORKING TREE");
    case GitDiffMode::Combined:
        return QStringLiteral("ALL CHANGES");
    }
    return {};
}

QString scopeProperty(const GitDiffMode mode) {
    switch (mode) {
    case GitDiffMode::Staged:
        return QStringLiteral("staged");
    case GitDiffMode::Unstaged:
        return QStringLiteral("unstaged");
    case GitDiffMode::Combined:
        return QStringLiteral("combined");
    }
    return {};
}

} // namespace

class GitDiffModel final : public QAbstractTableModel {
  public:
    explicit GitDiffModel(QObject* parent = nullptr) : QAbstractTableModel(parent) {}

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : lines_.size();
    }

    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : 4;
    }

    QVariant data(const QModelIndex& index, const int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= lines_.size()) {
            return {};
        }

        const auto& line = lines_.at(index.row());
        if (role == Qt::FontRole) {
            return codeFont_;
        }
        if (role == Qt::DisplayRole) {
            if (line.kind == DiffLineKind::Hunk || line.kind == DiffLineKind::Meta) {
                return index.column() == 0 ? line.text : QString();
            }
            switch (index.column()) {
            case 0:
                return line.oldLine > 0 ? QString::number(line.oldLine) : QString();
            case 1:
                return line.newLine > 0 ? QString::number(line.newLine) : QString();
            case 2:
                return line.marker;
            case 3:
                return line.text;
            default:
                return {};
            }
        }

        if (role == Qt::TextAlignmentRole) {
            if (index.column() < 2) {
                return QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
            }
            if (index.column() == 2) {
                return QVariant::fromValue(Qt::AlignCenter);
            }
        }

        if (role == Qt::ForegroundRole) {
            if (line.kind == DiffLineKind::Hunk || line.kind == DiffLineKind::Meta)
                return recipe_.hunkText;
            if (index.column() == 2 && line.kind == DiffLineKind::Addition)
                return recipe_.addSign;
            if (index.column() == 2 && line.kind == DiffLineKind::Deletion)
                return recipe_.removeSign;
            return index.column() < 3 ? recipe_.number : recipe_.text;
        }
        if (role == Qt::BackgroundRole) {
            if (line.kind == DiffLineKind::Addition)
                return recipe_.addBackground;
            if (line.kind == DiffLineKind::Deletion)
                return recipe_.removeBackground;
            if (line.kind == DiffLineKind::Hunk || line.kind == DiffLineKind::Meta)
                return recipe_.hunkBackground;
            return recipe_.background;
        }

        if (role == Qt::ToolTipRole && index.column() >= 2) {
            return line.text.size() > tooltipCharacters
                       ? line.text.left(tooltipCharacters) + QStringLiteral("…")
                       : line.text;
        }
        if (role == syntaxColorsRole && index.column() == 3) {
            QVariantList colors;
            for (const auto& range : line.syntaxFormats) {
                colors.append(range.format.foreground().color());
            }
            return colors;
        }
        return {};
    }

    void setDiff(const QString& diff) {
        beginResetModel();
        lines_.clear();
        additions_ = 0;
        deletions_ = 0;
        rawDiff_ = diff;

        QVector<DiffLine> parsedLines;
        static const QRegularExpression hunkExpression(
            QStringLiteral(R"(^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@)"));
        int oldLine = 0;
        int newLine = 0;
        bool inHunk = false;
        const QStringList sourceLines = diff.split(QLatin1Char('\n'));
        for (qsizetype index = 0; index < sourceLines.size(); ++index) {
            const QString& source = sourceLines.at(index);
            if (index == sourceLines.size() - 1 && source.isEmpty()) {
                continue;
            }

            const auto match = hunkExpression.match(source);
            if (source.startsWith(QStringLiteral("diff --"))) {
                inHunk = false;
                continue;
            }
            if (match.hasMatch()) {
                inHunk = true;
                oldLine = match.captured(1).toInt();
                newLine = match.captured(2).toInt();
                parsedLines.append({.kind = DiffLineKind::Hunk, .text = source});
            } else if (!inHunk) {
                // Only file metadata may be hidden. A hunk can add or remove lines
                // whose text begins with the same characters as a file header.
                if (!source.startsWith(QStringLiteral("index ")) &&
                    !source.startsWith(QStringLiteral("--- ")) &&
                    !source.startsWith(QStringLiteral("+++ "))) {
                    parsedLines.append({.kind = DiffLineKind::Meta, .text = source});
                }
            } else if (source.startsWith(QLatin1Char('+'))) {
                parsedLines.append({.kind = DiffLineKind::Addition,
                                    .newLine = newLine++,
                                    .marker = QStringLiteral("+"),
                                    .text = source.mid(1)});
                ++additions_;
            } else if (source.startsWith(QLatin1Char('-'))) {
                parsedLines.append({.kind = DiffLineKind::Deletion,
                                    .oldLine = oldLine++,
                                    .marker = QString::fromUtf8("−"),
                                    .text = source.mid(1)});
                ++deletions_;
            } else if (source.startsWith(QLatin1Char(' '))) {
                parsedLines.append({.kind = DiffLineKind::Context,
                                    .oldLine = oldLine++,
                                    .newLine = newLine++,
                                    .text = source.mid(1)});
            } else {
                parsedLines.append({.kind = DiffLineKind::Meta, .text = source});
            }
        }
        lines_ = hideUnchangedRows_ ? compactContext(parsedLines) : parsedLines;
        longestRow_ = -1;
        longestColumns_ = 0;
        for (qsizetype row = 0; row < lines_.size(); ++row) {
            const auto kind = lines_.at(row).kind;
            if (kind == DiffLineKind::Hunk || kind == DiffLineKind::Meta)
                continue;
            const qsizetype columns = textColumns(lines_.at(row).text);
            if (columns > longestColumns_) {
                longestColumns_ = columns;
                longestRow_ = static_cast<int>(row);
            }
        }
        endResetModel();
    }

    void setHideUnchangedRows(const bool hide) {
        hideUnchangedRows_ = hide;
        if (!rawDiff_.isEmpty()) {
            setDiff(rawDiff_);
        }
    }

    void applySyntax(const QString& filePath, EditorWidget& syntaxEngine,
                     const ThemePalette& palette, const ColorScheme* scheme = nullptr) {
        struct SourceLocation final {
            qsizetype byteOffset{-1};
            bool fromNewText{false};
        };

        QVector<SourceLocation> locations(lines_.size());
        QByteArray oldText;
        QByteArray newText;
        for (qsizetype row = 0; row < lines_.size(); ++row) {
            auto& line = lines_[row];
            line.syntaxFormats.clear();
            if (line.text.size() > syntaxLineCharacters)
                continue;
            const QByteArray content = line.text.toUtf8();
            if (line.kind == DiffLineKind::Context || line.kind == DiffLineKind::Deletion) {
                locations[row].byteOffset = oldText.size();
                oldText.append(content).append('\n');
            }
            if (line.kind == DiffLineKind::Context || line.kind == DiffLineKind::Addition) {
                locations[row] = {.byteOffset = newText.size(), .fromNewText = true};
                newText.append(content).append('\n');
            }
        }

        const auto applyDocument = [&](const QByteArray& source, const bool newTextSource) {
            syntaxEngine.setText(source);
            syntaxEngine.configureLexerForPath(filePath);
            if (scheme)
                syntaxEngine.applyColorScheme(*scheme);
            else
                syntaxEngine.applyTheme(palette);

            QByteArray styledBytes(source.size() * 2 + 2, '\0');
            Scintilla::TextRangeFull styledRange{
                .chrg = {.cpMin = 0, .cpMax = source.size()},
                .lpstrText = styledBytes.data(),
            };
            syntaxEngine.send(message(Scintilla::Message::GetStyledTextFull), 0,
                              reinterpret_cast<sptr_t>(&styledRange));
            QHash<int, QTextCharFormat> formatsByStyle;

            for (qsizetype row = 0; row < lines_.size(); ++row) {
                auto& line = lines_[row];
                const auto& location = locations.at(row);
                if (location.byteOffset < 0 || location.fromNewText != newTextSource ||
                    line.text.isEmpty()) {
                    continue;
                }

                int utf16Start = 0;
                qsizetype bytePosition = location.byteOffset;
                int runStyle = -1;
                while (utf16Start < line.text.size()) {
                    const QChar unit = line.text.at(utf16Start);
                    const int unitCount = unit.isHighSurrogate() &&
                                                  utf16Start + 1 < line.text.size() &&
                                                  line.text.at(utf16Start + 1).isLowSurrogate()
                                              ? 2
                                              : 1;
                    const int style =
                        static_cast<unsigned char>(styledBytes.at(bytePosition * 2 + 1));
                    if (style == runStyle) {
                        // Most characters continue the run before them: no format to compare.
                        line.syntaxFormats.last().length += unitCount;
                    } else {
                        auto cachedFormat = formatsByStyle.constFind(style);
                        if (cachedFormat == formatsByStyle.cend()) {
                            QTextCharFormat format;
                            format.setForeground(
                                qtColor(syntaxEngine.send(message(Scintilla::Message::StyleGetFore),
                                                          static_cast<uptr_t>(style))));
                            format.setFontWeight(
                                syntaxEngine.send(message(Scintilla::Message::StyleGetBold),
                                                  static_cast<uptr_t>(style))
                                    ? QFont::Bold
                                    : QFont::Normal);
                            format.setFontItalic(
                                syntaxEngine.send(message(Scintilla::Message::StyleGetItalic),
                                                  static_cast<uptr_t>(style)) != 0);
                            format.setFontUnderline(
                                syntaxEngine.send(message(Scintilla::Message::StyleGetUnderline),
                                                  static_cast<uptr_t>(style)) != 0);
                            cachedFormat = formatsByStyle.insert(style, format);
                        }
                        line.syntaxFormats.append({.start = utf16Start,
                                                   .length = unitCount,
                                                   .format = cachedFormat.value()});
                        runStyle = style;
                    }
                    utf16Start += unitCount;
                    bytePosition += utf8Bytes(unit, unitCount);
                }
            }
        };

        applyDocument(oldText, false);
        applyDocument(newText, true);
        if (!lines_.isEmpty()) {
            emit dataChanged(index(0, 3), index(lines_.size() - 1, 3),
                             {Qt::ForegroundRole, syntaxColorsRole});
        }
    }

    void applyTheme(const ThemePalette& palette, const ColorScheme* scheme = nullptr) {
        palette_ = palette;
        recipe_ = faifo::diffRecipe(palette.dark ? faifo::Theme::Dark : faifo::Theme::Light);
        // A supplied theme may override semantic text/panel roles (installable themes).
        recipe_.text = QColor(palette.textMain);
        recipe_.number = QColor(palette.textMuted);
        recipe_.background = QColor(palette.panelBackground);
        const auto opaque = [base = recipe_.background](const QColor& tint) {
            const qreal a = tint.alphaF();
            return QColor::fromRgbF(tint.redF() * a + base.redF() * (1 - a),
                                    tint.greenF() * a + base.greenF() * (1 - a),
                                    tint.blueF() * a + base.blueF() * (1 - a));
        };
        if (scheme) {
            const auto base = builtinColorScheme(
                scheme->extends == u"builtin-dark" ? SchemeKind::Dark : SchemeKind::Light);
            // Canonical diff colors describe backgrounds (including imported
            // alpha). Untouched built-ins retain the kit's original soft tints.
            if (scheme->diff.value(QStringLiteral("added")) !=
                base.diff.value(QStringLiteral("added")))
                recipe_.addBackground = scheme->diff.value(QStringLiteral("added"));
            if (scheme->diff.value(QStringLiteral("removed")) !=
                base.diff.value(QStringLiteral("removed")))
                recipe_.removeBackground = scheme->diff.value(QStringLiteral("removed"));
        }
        recipe_.addBackground = opaque(recipe_.addBackground);
        recipe_.removeBackground = opaque(recipe_.removeBackground);
        recipe_.hunkBackground = opaque(recipe_.hunkBackground);
        if (!lines_.isEmpty()) {
            emit dataChanged(index(0, 0), index(lines_.size() - 1, 3),
                             {Qt::ForegroundRole, Qt::BackgroundRole});
        }
    }

    void setCodeFont(const QFont& font) {
        codeFont_ = font;
        if (!lines_.isEmpty()) {
            emit dataChanged(index(0, 0), index(lines_.size() - 1, 3), {Qt::FontRole});
        }
    }

    [[nodiscard]] bool spansColumns(const int row) const {
        if (row < 0 || row >= lines_.size()) {
            return false;
        }
        const auto kind = lines_.at(row).kind;
        return kind == DiffLineKind::Hunk || kind == DiffLineKind::Meta;
    }

    [[nodiscard]] int additions() const noexcept { return additions_; }
    [[nodiscard]] int largestVisibleLineNumber() const noexcept {
        int largest = 1;
        for (const DiffLine& line : lines_)
            largest = std::max({largest, line.oldLine, line.newLine});
        return largest;
    }
    [[nodiscard]] int deletions() const noexcept { return deletions_; }
    // The row with the most text columns, or -1, and its columns with tabs expanded.
    [[nodiscard]] int longestRow() const noexcept { return longestRow_; }
    [[nodiscard]] qsizetype longestColumns() const noexcept { return longestColumns_; }
    [[nodiscard]] QFont codeFont() const { return codeFont_; }
    [[nodiscard]] QString rowText(const int row) const {
        return row >= 0 && row < lines_.size() ? lines_.at(row).text : QString();
    }

    [[nodiscard]] const QVector<QTextLayout::FormatRange>& syntaxFormats(const int row) const {
        static const QVector<QTextLayout::FormatRange> empty;
        return row >= 0 && row < lines_.size() ? lines_.at(row).syntaxFormats : empty;
    }

  private:
    [[nodiscard]] QVector<DiffLine> compactContext(const QVector<DiffLine>& source) const {
        QVector<DiffLine> compacted;
        compacted.reserve(source.size());
        constexpr int keepContext = 2;
        for (int index = 0; index < source.size();) {
            if (source.at(index).kind != DiffLineKind::Context) {
                compacted.append(source.at(index++));
                continue;
            }

            const int start = index;
            while (index < source.size() && source.at(index).kind == DiffLineKind::Context) {
                ++index;
            }
            const int count = index - start;
            if (count <= keepContext * 2 + 2) {
                for (int row = start; row < index; ++row) {
                    compacted.append(source.at(row));
                }
                continue;
            }
            for (int row = start; row < start + keepContext; ++row) {
                compacted.append(source.at(row));
            }
            compacted.append({.kind = DiffLineKind::Meta,
                              .text = QStringLiteral("... %1 unchanged lines hidden ...")
                                          .arg(count - keepContext * 2)});
            for (int row = index - keepContext; row < index; ++row) {
                compacted.append(source.at(row));
            }
        }
        return compacted;
    }

    QVector<DiffLine> lines_;
    QString rawDiff_;
    ThemePalette palette_;
    faifo::DiffRecipe recipe_{faifo::diffRecipe(faifo::Theme::Light)};
    QFont codeFont_;
    int additions_{0};
    int deletions_{0};
    int longestRow_{-1};
    qsizetype longestColumns_{0};
    bool hideUnchangedRows_{true};
};

class DiffTextDelegate final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto* model = dynamic_cast<const GitDiffModel*>(index.model());
        if (model == nullptr) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        const QString text = index.data(Qt::DisplayRole).toString();
        const QFont codeFont = index.data(Qt::FontRole).value<QFont>();
        painter->save();
        painter->setRenderHint(QPainter::TextAntialiasing, true);
        painter->fillRect(option.rect, index.data(Qt::BackgroundRole).value<QColor>());
        if (option.state.testFlag(QStyle::State_Selected)) {
            QColor selectionOverlay = option.palette.highlight().color();
            selectionOverlay.setAlpha(28);
            painter->fillRect(option.rect, selectionOverlay);
        }

        const QRect textRect = option.rect.adjusted(6, 0, -6, 0);
        painter->setClipRect(textRect);
        const auto& syntaxFormats = model->syntaxFormats(index.row());
        if (index.column() == 3) {
            // A long row is cut to the characters in view, a margin either side.
            // The code scrolls sideways on its own; the line numbers stay in place.
            const int offset =
                option.widget ? option.widget->property(codeOffsetProperty).toInt() : 0;
            const int origin = textRect.left() - offset;
            QString visible = text;
            qsizetype first = 0;
            qreal x = origin;
            if (text.size() > longLineCharacters && !text.contains(QLatin1Char('\t'))) {
                const qreal advance = QFontMetricsF(codeFont).horizontalAdvance(QLatin1Char('M'));
                constexpr qsizetype margin = 16;
                first = std::clamp<qsizetype>(
                    static_cast<qsizetype>((textRect.left() - origin) / advance) - margin, 0,
                    text.size());
                const qsizetype last = std::clamp<qsizetype>(
                    static_cast<qsizetype>((textRect.right() - origin) / advance) + margin, first,
                    text.size());
                if (first > 0 && first < text.size() && text.at(first).isLowSurrogate())
                    --first;
                visible = text.mid(first, last - first);
                x = origin + first * advance;
            }
            QTextLayout layout(visible, codeFont);
            if (!syntaxFormats.isEmpty()) {
                QVector<QTextLayout::FormatRange> formats;
                const qsizetype end = first + visible.size();
                for (const auto& range : syntaxFormats) {
                    const qsizetype start = std::max<qsizetype>(range.start, first);
                    const qsizetype stop = std::min<qsizetype>(range.start + range.length, end);
                    if (start < stop)
                        formats.append({.start = static_cast<int>(start - first),
                                        .length = static_cast<int>(stop - start),
                                        .format = range.format});
                }
                layout.setFormats(formats);
            }
            QTextOption textOption;
            textOption.setWrapMode(QTextOption::NoWrap);
            layout.setTextOption(textOption);
            layout.beginLayout();
            QTextLine line = layout.createLine();
            line.setLineWidth(1.0e7);
            layout.endLayout();
            const qreal top = textRect.top() + (textRect.height() - line.height()) / 2.0;
            if (syntaxFormats.isEmpty())
                painter->setPen(index.data(Qt::ForegroundRole).value<QColor>());
            layout.draw(painter, QPointF(x, top));
        } else {
            painter->setFont(codeFont);
            painter->setPen(index.data(Qt::ForegroundRole).value<QColor>());
            const auto alignment = index.data(Qt::TextAlignmentRole).value<Qt::Alignment>();
            painter->drawText(
                textRect,
                (alignment == Qt::Alignment() ? Qt::AlignLeft | Qt::AlignVCenter : alignment) |
                    Qt::TextSingleLine,
                text);
        }
        painter->restore();
    }
};

GitDiffView::GitDiffView(QWidget* parent)
    : QWidget(parent), model_(new GitDiffModel(this)), table_(new QTableView(this)),
      syntaxEngine_(new EditorWidget(this)), fileLabel_(new QLabel(this)),
      pathLabel_(new QLabel(this)), scopeLabel_(new QLabel(this)), statsLabel_(new QLabel(this)),
      openButton_(new faifo::Button({}, faifo::ButtonVariant::Ghost, this)),
      contextButton_(new faifo::Button({}, faifo::ButtonVariant::Ghost, this)),
      codeScroll_(new QScrollBar(Qt::Horizontal, this)) {
    revisionContent_ = new GitRevisionContent(this);
    markdownModes_ = new MarkdownModeController(table_, [this] { return revisionText_; }, true);
    connect(markdownModes_, &MarkdownModeController::fileOpenRequested, this,
            &GitDiffView::openFileRequested);
    connect(revisionContent_, &GitRevisionContent::ready, this,
            [this](const QString& content, const QString& error) {
                revisionText_ = content;
                markdownModes_->setAvailable(error.isEmpty(), error);
            });
    setProperty("kvRole", QStringLiteral("gitDiff"));
    setAttribute(Qt::WA_StyledBackground, true);

    auto* titleLayout = new QHBoxLayout;
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(8);
    fileLabel_->setProperty("kvRole", QStringLiteral("diffFile"));
    scopeLabel_->setProperty("kvRole", QStringLiteral("diffScope"));
    statsLabel_->setProperty("kvRole", QStringLiteral("diffStats"));
    titleLayout->addWidget(fileLabel_);
    titleLayout->addWidget(scopeLabel_);
    titleLayout->addStretch();
    titleLayout->addWidget(statsLabel_);

    pathLabel_->setProperty("kvRole", QStringLiteral("diffPath"));
    pathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    openButton_->setText(QStringLiteral("Open File"));
    openButton_->setProperty("kvRole", QStringLiteral("diffAction"));
    openButton_->setToolTip(QStringLiteral("Open the working file"));

    contextButton_->setProperty("kvRole", QStringLiteral("diffAction"));
    contextButton_->setCheckable(true);
    contextButton_->setChecked(hideUnchangedRows_);
    contextButton_->setToolTip(QStringLiteral("Toggle unchanged context rows"));
    updateContextButton();

    auto* copyButton = new faifo::Button({}, faifo::ButtonVariant::Ghost, this);
    copyButton->setText(QStringLiteral("Copy Diff"));
    copyButton->setProperty("kvRole", QStringLiteral("diffAction"));

    auto* refreshButton = new faifo::Button({}, faifo::ButtonVariant::Ghost, this);
    refreshButton->setIcon(faifo::Icons::icon(faifo::Icons::codeForLucide(u"refresh-cw")));
    refreshButton->setProperty("kvRole", QStringLiteral("sidebarAction"));
    refreshButton->setToolTip(QStringLiteral("Refresh this diff"));
    refreshButton->setAccessibleName(QStringLiteral("Refresh this diff"));

    auto* headerTextLayout = new QVBoxLayout;
    headerTextLayout->setContentsMargins(0, 0, 0, 0);
    headerTextLayout->setSpacing(2);
    headerTextLayout->addLayout(titleLayout);
    headerTextLayout->addWidget(pathLabel_);

    auto* headerLayout = new QHBoxLayout;
    headerLayout->setContentsMargins(14, 9, 10, 9);
    headerLayout->setSpacing(7);
    headerLayout->addLayout(headerTextLayout, 1);
    headerLayout->addWidget(openButton_);
    headerLayout->addWidget(contextButton_);
    headerLayout->addWidget(copyButton);
    headerLayout->addWidget(refreshButton);

    auto* header = new QWidget(this);
    header->setProperty("kvRole", QStringLiteral("diffHeader"));
    header->setLayout(headerLayout);

    table_->setProperty("kvRole", QStringLiteral("diffTable"));
    table_->setModel(model_);
    table_->setItemDelegate(new DiffTextDelegate(table_));
    table_->setFrameShape(QFrame::NoFrame);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->setAlternatingRowColors(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->hide();
    table_->horizontalHeader()->setMinimumSectionSize(18);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    // The code column fills the view and its text scrolls sideways under codeScroll_, with no
    // limit on a row's width (a header section stops near a million pixels).
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table_->viewport()->installEventFilter(this);
    codeScroll_->setObjectName(QStringLiteral("diffCodeScroll"));
    connect(codeScroll_, &QScrollBar::valueChanged, this, [this](const int value) {
        table_->setProperty(codeOffsetProperty, value);
        table_->viewport()->update();
    });
    table_->setColumnWidth(2, 20);
    applyEditorSettings(EditorSettings::defaults());
    syntaxEngine_->hide();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(header);
    layout->addWidget(table_, 1);
    layout->addWidget(codeScroll_);

    connect(openButton_, &QAbstractButton::clicked, this,
            [this] { emit openFileRequested(filePath_); });
    connect(contextButton_, &QAbstractButton::toggled, this, [this](const bool checked) {
        hideUnchangedRows_ = checked;
        model_->setHideUnchangedRows(hideUnchangedRows_);
        model_->applySyntax(filePath_, *syntaxEngine_, palette_, scheme_.get());
        updateLineNumberColumns();
        updateContextButton();
        updateSpans();
    });
    connect(copyButton, &QAbstractButton::clicked, this,
            [this] { QApplication::clipboard()->setText(rawDiff_); });
    connect(refreshButton, &QAbstractButton::clicked, this,
            [this] { emit refreshRequested(filePath_, mode_); });
}

QString GitDiffView::filePath() const { return filePath_; }

GitDiffMode GitDiffView::mode() const noexcept { return mode_; }

void GitDiffView::setRemoteFile(const bool remote) { remoteFile_ = remote; }

void GitDiffView::setDiff(const QString& filePath, const GitDiffMode mode, const QString& diff,
                          const ThemePalette& palette) {
    const bool markdown =
        !remoteFile_ && QString::fromLatin1(syntaxDefinitionForPath(filePath).name) == "markdown";
    markdownModes_->configure(filePath, palette, markdown);
    if (markdown) {
        markdownModes_->setAvailable(false, "Loading Markdown…");
        revisionContent_->load(filePath, mode);
    }
    filePath_ = filePath;
    mode_ = mode;
    rawDiff_ = diff;
    palette_ = palette;
    openButton_->setEnabled(remoteFile_ || QFileInfo::exists(filePath_));
    model_->setHideUnchangedRows(hideUnchangedRows_);
    model_->setDiff(diff);
    model_->applyTheme(palette, scheme_.get());
    model_->applySyntax(filePath, *syntaxEngine_, palette, scheme_.get());
    updateLineNumberColumns();
    updateHeader();
    updateSpans();
    table_->scrollToTop();
    codeScroll_->setValue(0);
}

void GitDiffView::applyEditorSettings(const EditorSettings& settings) {
    const auto value = settings.normalized();
    const QFont codeFont = value.font();
    syntaxEngine_->setEditorSettings(value);
    model_->setCodeFont(codeFont);
    table_->setFont(codeFont);
    updateLineNumberColumns();
    table_->verticalHeader()->setMinimumSectionSize(value.lineHeightPixels);
    table_->verticalHeader()->setDefaultSectionSize(value.lineHeightPixels);
    table_->viewport()->update();
}

void GitDiffView::applyTheme(const ThemePalette& palette) {
    scheme_.reset();
    palette_ = palette;
    markdownModes_->configure(
        filePath_, palette,
        !remoteFile_ && QString::fromLatin1(syntaxDefinitionForPath(filePath_).name) == "markdown");
    model_->applyTheme(palette, scheme_.get());
    model_->applySyntax(filePath_, *syntaxEngine_, palette, scheme_.get());
}

void GitDiffView::applyColorScheme(const ColorScheme& scheme) {
    scheme_ = std::make_shared<const ColorScheme>(resolveColorScheme(scheme));
    palette_ = colorSchemePalette(*scheme_);
    markdownModes_->configure(
        filePath_, palette_,
        !remoteFile_ && QString::fromLatin1(syntaxDefinitionForPath(filePath_).name) == "markdown");
    markdownModes_->applyColorScheme(*scheme_);
    model_->applyTheme(palette_, scheme_.get());
    model_->applySyntax(filePath_, *syntaxEngine_, palette_, scheme_.get());
}

void GitDiffView::updateHeader() {
    const QFileInfo file(filePath_);
    fileLabel_->setText(file.fileName());
    pathLabel_->setText(filePath_);
    pathLabel_->setToolTip(filePath_);
    scopeLabel_->setText(scopeText(mode_));
    scopeLabel_->setProperty("diffMode", scopeProperty(mode_));
    scopeLabel_->style()->unpolish(scopeLabel_);
    scopeLabel_->style()->polish(scopeLabel_);
    statsLabel_->setText(
        QStringLiteral("+%1  −%2").arg(model_->additions()).arg(model_->deletions()));
}

void GitDiffView::updateContextButton() {
    contextButton_->setText(hideUnchangedRows_ ? QStringLiteral("Show Context")
                                               : QStringLiteral("Hide Context"));
}

void GitDiffView::updateLineNumberColumns() {
    const int digits = QString::number(model_->largestVisibleLineNumber()).size();
    const QFontMetrics metrics(table_->font());
    const int width = std::max(24, metrics.horizontalAdvance(QString(digits, u'9')) + 12);
    table_->setColumnWidth(0, width);
    table_->setColumnWidth(1, width);
    updateCodeColumnWidth();
}

bool GitDiffView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == table_->viewport() && event->type() == QEvent::Resize)
        QMetaObject::invokeMethod(this, &GitDiffView::updateCodeColumnWidth, Qt::QueuedConnection);
    if (watched == table_->viewport() && event->type() == QEvent::Wheel) {
        // A sideways swipe, or Shift with the wheel, moves the code; the rest scrolls the rows.
        auto* wheel = static_cast<QWheelEvent*>(event);
        QPoint delta = wheel->pixelDelta().isNull() ? wheel->angleDelta() / 4 : wheel->pixelDelta();
        if (wheel->modifiers().testFlag(Qt::ShiftModifier) && delta.x() == 0)
            delta = {delta.y(), 0};
        if (std::abs(delta.x()) > std::abs(delta.y())) {
            codeScroll_->setValue(codeScroll_->value() - delta.x());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void GitDiffView::updateCodeColumnWidth() {
    const int numbers = table_->columnWidth(0) + table_->columnWidth(1) + table_->columnWidth(2);
    const int fill = std::max(0, table_->viewport()->width() - numbers);
    // The font the rows draw with: a style sheet may set the table's own font.
    const QFontMetricsF metrics(model_->codeFont());
    // The longest row measured exactly when that is cheap; a very long one by its columns.
    const QString longest = model_->rowText(model_->longestRow());
    const qreal textWidth =
        longest.size() <= longLineCharacters && !longest.contains(QLatin1Char('\t'))
            ? metrics.horizontalAdvance(longest)
            : model_->longestColumns() * metrics.horizontalAdvance(QLatin1Char('M'));
    constexpr qreal padding = 24; // the delegate's inset either side, and room after the text
    const qreal wanted = std::min<qreal>(textWidth + padding, std::numeric_limits<int>::max() / 2);
    const int overflow = std::max(0, static_cast<int>(std::ceil(wanted)) - fill);
    codeScroll_->setRange(0, overflow);
    codeScroll_->setPageStep(std::max(1, fill));
    codeScroll_->setSingleStep(
        std::max(1, qRound(metrics.horizontalAdvance(QLatin1Char('M')) * 3)));
    codeScroll_->setVisible(overflow > 0);
}

void GitDiffView::updateSpans() {
    table_->clearSpans();
    for (int row = 0; row < model_->rowCount(); ++row) {
        if (model_->spansColumns(row)) {
            table_->setSpan(row, 0, 1, 4);
        }
    }
}

} // namespace faifocode
