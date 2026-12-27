#pragma once

#include "FaifoDialog.h"
#include "agent/AgentSessionManager.h"

namespace faifocode::team_dialogs {

// The list an open dialog started from can be older than what is set up on the machine, such as
// a Claude installed since the app started: it is read again, and the dialog takes each newer one.
template <typename Form>
void followModels(const faifo::Dialog* dialog, AgentSessionManager* agents) {
    QObject::connect(agents, &AgentSessionManager::modelsLoaded, dialog->findChild<Form*>(),
                     &Form::setModels);
    agents->loadModels();
}

} // namespace faifocode::team_dialogs
