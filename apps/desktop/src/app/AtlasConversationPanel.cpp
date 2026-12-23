#include "app/AtlasConversationPanel.h"
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoTextField.h"
#include "FaifoTokens.h"

#include "atlas/ManagedAtlasViewers.h"
#include "ui/TypeScale.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace faifocode {
namespace {
// For names, paths and errors that a bundle or its machine wrote: never read as HTML.
QLabel* plainLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setText(text);
    return label;
}
} // namespace

AtlasConversationPanel::AtlasConversationPanel(AtlasIndex* index, QWidget* parent)
    : QWidget(parent), index_(index) {
    setObjectName(QStringLiteral("conversationAtlasPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);
    auto* heading = new QHBoxLayout;
    auto* title = new QLabel(tr("Atlases in this worktree"), this);
    title->setObjectName(QStringLiteral("conversationAtlasTitle"));
    heading->addWidget(title, 1);
    auto* create = new faifo::Button(tr("New Atlas"), faifo::ButtonVariant::Primary, this);
    create->setObjectName(QStringLiteral("conversationAtlasNew"));
    connect(create, &QAbstractButton::clicked, this, &AtlasConversationPanel::newRequested);
    heading->addWidget(create);
    layout->addLayout(heading);
    search_ = new faifo::TextField(this);
    search_->setObjectName(QStringLiteral("conversationAtlasSearch"));
    search_->setPlaceholderText(tr("Search Atlases"));
    search_->setAccessibleName(tr("Search Atlases"));
    layout->addWidget(search_);
    count_ = new QLabel(this);
    count_->setObjectName(QStringLiteral("conversationAtlasCount"));
    layout->addWidget(count_);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("conversationAtlasScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    rows_ = new QWidget(scroll);
    rowsLayout_ = new QVBoxLayout(rows_);
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(8);
    scroll->setWidget(rows_);
    layout->addWidget(scroll, 1);
    connect(search_, &QLineEdit::textChanged, this, &AtlasConversationPanel::render);
    connect(index_, &AtlasIndex::changed, this, &AtlasConversationPanel::render);
    connect(ManagedAtlasViewers::instance(), &ManagedAtlasViewers::changed, this, [this] {
        QMetaObject::invokeMethod(this, &AtlasConversationPanel::render, Qt::QueuedConnection);
    });
    applyPalette(palette());
    render();
}

void AtlasConversationPanel::applyPalette(const QPalette& colors) {
    const auto page = colors.color(QPalette::Window).name();
    const auto surface = colors.color(QPalette::Base).name();
    const auto text = colors.color(QPalette::WindowText).name();
    const auto muted = colors.color(QPalette::PlaceholderText).name();
    const auto border = colors.color(QPalette::Mid).name();
    const int zoomPercent = InterfaceZoomMetrics::current();
    setStyleSheet(TypeScale::apply(QStringLiteral(R"QSS(
QWidget#conversationAtlasPanel, QWidget#conversationAtlasScroll { background:%1; color:%3; }
QLabel#conversationAtlasTitle { font-weight:600; font-size:{{px:18}}px; }
QLabel#conversationAtlasCount, QLabel[atlasMeta="true"] { color:%4; }
QWidget[atlasRow="true"] { background:%2; border:1px solid %5; border-radius:7px; }

)QSS")
                                       .arg(page, surface, text, muted, border),
                                   zoomPercent));
}

void AtlasConversationPanel::render() {
    while (auto* item = rowsLayout_->takeAt(0)) {
        if (auto* widget = item->widget())
            delete widget;
        delete item;
    }
    const auto viewers = ManagedAtlasViewers::instance()->viewers();
    QSet<QString> listed;
    int localCount = 0;
    for (const auto& atlas : index_->atlases()) {
        listed.insert(atlas.atlasId());
        if (!atlas.title.contains(search_->text(), Qt::CaseInsensitive) &&
            !atlas.relativePath.contains(search_->text(), Qt::CaseInsensitive))
            continue;
        addAtlasRow(rowsLayout_, atlas, false);
        ++localCount;
    }
    count_->setText(
        tr("%1 Atlas%2").arg(localCount).arg(localCount == 1 ? QString{} : QStringLiteral("es")));
    const bool partial = index_->error().isEmpty() && index_->isPartial();
    if (partial) {
        auto* notAll = plainLabel(
            tr("Not all Atlases in this worktree on %1 are listed.").arg(index_->machineName()),
            rows_);
        notAll->setObjectName(QStringLiteral("conversationAtlasPartial"));
        notAll->setWordWrap(true);
        rowsLayout_->addWidget(notAll);
    }
    if (localCount == 0 && !(partial && search_->text().isEmpty())) {
        // A machine's list takes a moment, and may not be there at all.
        const QString text = !index_->error().isEmpty() ? index_->error()
                             : !index_->isLoaded()
                                 ? tr("Reading Atlases on %1...").arg(index_->machineName())
                             : search_->text().isEmpty()
                                 ? tr("No Atlases in this worktree. Ask your Agent to create one.")
                                 : tr("No Atlases match your search.");
        auto* empty = plainLabel(text, rows_);
        empty->setWordWrap(true);
        rowsLayout_->addWidget(empty);
    }
    bool headingAdded = false;
    for (const auto& viewer : viewers) {
        if (listed.contains(viewer.atlas.atlasId()) ||
            (!search_->text().isEmpty() &&
             !viewer.atlas.title.contains(search_->text(), Qt::CaseInsensitive)))
            continue;
        if (!headingAdded) {
            auto* heading = new QLabel(tr("Running in other worktrees"), rows_);
            heading->setObjectName(QStringLiteral("conversationAtlasElsewhere"));
            rowsLayout_->addWidget(heading);
            headingAdded = true;
        }
        addAtlasRow(rowsLayout_, viewer.atlas, true);
    }
    rowsLayout_->addStretch();
}

void AtlasConversationPanel::addAtlasRow(QVBoxLayout* layout, const AtlasDescriptor& atlas,
                                         const bool elsewhere) {
    auto* row = new QWidget(rows_);
    row->setProperty("atlasRow", true);
    row->setObjectName(QStringLiteral("conversationAtlasRow"));
    auto* body = new QVBoxLayout(row);
    body->setContentsMargins(12, 10, 12, 10);
    body->setSpacing(6);
    auto* title = plainLabel(atlas.title, row);
    title->setObjectName(QStringLiteral("conversationAtlasRowTitle"));
    title->setWordWrap(true);
    body->addWidget(title);
    auto* stats =
        new QLabel(tr("%1 flows · %2 screens").arg(atlas.flowCount).arg(atlas.screenCount), row);
    stats->setObjectName(QStringLiteral("conversationAtlasStats"));
    stats->setProperty("atlasMeta", true);
    body->addWidget(stats);
    const QString root = atlas.onMachine()
                             ? tr("%1 on %2").arg(atlas.workspaceRoot, atlas.machineName)
                             : atlas.workspaceRoot;
    auto* meta = plainLabel(elsewhere ? root : atlas.relativePath, row);
    meta->setProperty("atlasMeta", true);
    meta->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->addWidget(meta);
    auto* actions = new QHBoxLayout;
    const auto viewers = ManagedAtlasViewers::instance()->viewers();
    auto viewer = std::find_if(viewers.begin(), viewers.end(), [&atlas](const auto& item) {
        return item.atlas.atlasId() == atlas.atlasId();
    });
    const bool active = viewer != viewers.end();
    const bool ready = active && viewer->state == ManagedAtlasViewers::State::Running;
    const auto error = ManagedAtlasViewers::instance()->errorFor(atlas.atlasId());
    if (active) {
        auto* status = new faifo::Badge(
            ready                                                   ? tr("Running")
            : viewer->state == ManagedAtlasViewers::State::Starting ? tr("Starting…")
                                                                    : tr("Stopping…"),
            ready ? faifo::BadgeTone::Success : faifo::BadgeTone::Neutral, row);
        status->setProperty("atlasMeta", true);
        actions->addWidget(status);
    } else if (!error.isEmpty()) {
        auto* status = plainLabel(error, row);
        status->setProperty("atlasMeta", true);
        status->setWordWrap(true);
        body->addWidget(status);
        if (error.contains(QStringLiteral("0.6.1"))) {
            auto* install = new faifo::Button(tr("Install KetAtlas 0.6.1"),
                                              faifo::ButtonVariant::Secondary, row);
            install->setObjectName(QStringLiteral("conversationAtlasInstallCli"));
            connect(install, &QAbstractButton::clicked, this, [this, atlas] { installCli(atlas); });
            actions->addWidget(install);
        }
    }
    actions->addStretch();
    if (!elsewhere) {
        auto* edit = new faifo::Button(tr("Edit"), faifo::ButtonVariant::Primary, row);
        edit->setObjectName(QStringLiteral("conversationAtlasEdit"));
        edit->setAccessibleName(tr("Edit %1 in FaifoCode").arg(atlas.title));
        connect(edit, &QAbstractButton::clicked, this,
                [this, atlas] { emit editRequested(atlas); });
        actions->addWidget(edit);
        auto* open = new faifo::Button(ready ? tr("Focus browser") : tr("Open in browser"),
                                       faifo::ButtonVariant::Secondary, row);
        open->setObjectName(QStringLiteral("conversationAtlasOpen"));
        open->setEnabled(!active || ready);
        connect(open, &QAbstractButton::clicked, this,
                [this, atlas] { ManagedAtlasViewers::instance()->open(atlas, this); });
        actions->addWidget(open);
    }
    if (active) {
        auto* stop = new faifo::Button(tr("Stop"), faifo::ButtonVariant::GhostDanger, row);
        stop->setObjectName(QStringLiteral("conversationAtlasStop"));
        stop->setEnabled(viewer->state != ManagedAtlasViewers::State::Stopping);
        stop->setAccessibleName(tr("Stop viewer for %1").arg(atlas.title));
        connect(stop, &QAbstractButton::clicked, this,
                [atlas] { ManagedAtlasViewers::instance()->stop(atlas.atlasId()); });
        actions->addWidget(stop);
    }
    body->addLayout(actions);
    layout->addWidget(row);
}

void AtlasConversationPanel::installCli(const AtlasDescriptor& atlas) {
    if (installer_ && installer_->state() != QProcess::NotRunning)
        return;
    const auto npm = QStandardPaths::findExecutable(QStringLiteral("npm"));
    if (npm.isEmpty()) {
        QMessageBox::warning(this, tr("KetAtlas"),
                             tr("Install Node.js 22 or newer and npm, then try again."));
        return;
    }
    auto* process = new QProcess(this);
    installer_ = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PATH"), QFileInfo(npm).absolutePath() +
                                                   QDir::listSeparator() +
                                                   environment.value(QStringLiteral("PATH")));
    process->setProcessEnvironment(environment);
    connect(process, &QProcess::finished, this,
            [this, process, npm, atlas](int code, QProcess::ExitStatus status) {
                if (installer_ == process)
                    installer_ = nullptr;
                const auto output = QString::fromUtf8(process->readAll()).right(700);
                process->deleteLater();
                if (code != 0 || status != QProcess::NormalExit) {
                    QMessageBox::warning(this, tr("KetAtlas installation failed"), output);
                    return;
                }
                const auto cli = QFileInfo(npm).absoluteDir().filePath(QStringLiteral("ketatlas"));
                if (QFileInfo(cli).isExecutable())
                    QSettings().setValue(QStringLiteral("atlas/cliPath"), cli);
                ManagedAtlasViewers::instance()->open(atlas, this);
            });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            installer_ = nullptr;
            QMessageBox::warning(this, tr("KetAtlas installation failed"), process->errorString());
            process->deleteLater();
        }
    });
    process->start(
        npm, {QStringLiteral("install"), QStringLiteral("-g"), QStringLiteral("ketatlas@0.6.1")});
}

} // namespace faifocode
