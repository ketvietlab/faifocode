#include "Environment.h"
#include "cloud/OpenSslProvider.h"
#include "commands/Commands.h"

#include <QCoreApplication>

int main(int argc, char* argv[]) {
    faifocode::control_crypto::keepDefaultProviderLoaded();
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("faifocode-runner"));
    QStringList arguments = QCoreApplication::arguments();
    arguments.removeFirst();
    return faifocode::runner::app::runCli(arguments, faifocode::runner::app::systemEnvironment());
}
