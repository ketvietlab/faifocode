// The Help menu's way to report a problem or inappropriate AI-generated content.
#include "app/SupportPage.h"
#include "app/MainWindow.h"
#include "ui/Theme.h"

#include "FaifoDialog.h"
#include <QAction>
#include <QDesktopServices>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

class SupportPageTest final : public QObject {
    Q_OBJECT

  public slots:
    void receive(const QUrl& url) { opened_.append(url); }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        QStandardPaths::setTestModeEnabled(true);
    }
    void init() { opened_.clear(); }

    void theDeclaredAddressIsAPlainWebPage() {
        const QUrl page = faifocode::supportPageUrl();
        QVERIFY(page.isValid());
        QCOMPARE(page.scheme(), QStringLiteral("https"));
        QVERIFY(!page.host().isEmpty());
        QVERIFY(!page.hasQuery());
        QVERIFY(!page.hasFragment());
        QVERIFY(page.userInfo().isEmpty());
    }

    void opensThePageAndAddsNothingToIt() {
        const QUrl page(QStringLiteral("https://support.invalid/report"));
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "receive");
        faifocode::openSupportPage(nullptr, page);
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        QCOMPARE(opened_, QList<QUrl>{page});
    }

    void saysSoWhenNothingOpensThePage() {
        QWidget parent;
        parent.show();
        QString shown;
        // The notice waits for its OK button, so it is read and closed from inside that wait.
        QTimer::singleShot(100, &parent, [&parent, &shown] {
            auto* notice = parent.findChild<faifo::Dialog*>(QStringLiteral("messageDialog"));
            if (notice == nullptr)
                return;
            for (auto* label : notice->findChildren<QLabel*>())
                if (label->text().startsWith(QStringLiteral("The support page")))
                    shown = label->text();
            notice->accept();
        });
        // No browser can open an empty address, as when none is set up.
        faifocode::openSupportPage(&parent, QUrl());
        QCOMPARE(shown, QStringLiteral("The support page could not be opened."));
    }

    void theHelpMenuOffersItExceptOnMacOs() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        auto* report = window.findChild<QAction*>(QStringLiteral("reportProblemAction"));
#ifdef Q_OS_MACOS
        QVERIFY(report == nullptr);
#else
        QVERIFY(report != nullptr);
        QCOMPARE(report->text(), QStringLiteral("Report a Problem or Inappropriate AI Content"));
        QMenu* help = nullptr;
        for (auto* entry : window.menuBar()->actions())
            if (entry->text() == QStringLiteral("&Help"))
                help = entry->menu();
        QVERIFY(help != nullptr);
        QVERIFY(help->actions().contains(report));
        QVERIFY(report->isEnabled());
#endif
    }

  private:
    QTemporaryDir settings_;
    QList<QUrl> opened_;
};

QTEST_MAIN(SupportPageTest)
#include "SupportPageTest.moc"
