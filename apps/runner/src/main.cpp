#include "Environment.h"
#include "commands/Commands.h"
#include "core/LegacyEnvironment.h"

#include <QCoreApplication>

int main(int argc, char* argv[]) {
    faifocode::importLegacyEnvironment();
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("ketplus-runner"));
    QStringList arguments = QCoreApplication::arguments();
    arguments.removeFirst();
    return faifocode::runner::app::runCli(arguments, faifocode::runner::app::systemEnvironment());
}
