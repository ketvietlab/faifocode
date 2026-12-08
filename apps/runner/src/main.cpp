#include "Environment.h"
#include "commands/Commands.h"

#include <QCoreApplication>

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("faifocode-runner"));
    QStringList arguments = QCoreApplication::arguments();
    arguments.removeFirst();
    return faifocode::runner::app::runCli(arguments, faifocode::runner::app::systemEnvironment());
}
