#include "AgentWorkspaceViewTest.h"
#include "RetiredProviders.h"

#include "FaifoAppearance.h"
#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

void AgentWorkspaceViewTest::init() {
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
    faifo::Appearance::instance().setZoom(1.0);
}

int main(int argc, char** argv) {
    // Transcript QA must never read or overwrite the installed application's preferences.
    QTemporaryDir settings;
    if (!settings.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    // This suite's sample conversations run on Cursor, which is retired: offer it here.
    faifocode::retired_providers::list().clear();
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeQA"));
    QCoreApplication::setApplicationName(QStringLiteral("TranscriptCards"));
    AgentWorkspaceViewTest test;
    return QTest::qExec(&test, argc, argv);
}
