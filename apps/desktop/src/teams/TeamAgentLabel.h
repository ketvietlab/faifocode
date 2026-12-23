#pragma once

#include <QString>

namespace faifo {
class Button;
} // namespace faifo

namespace faifocode {

// Shows an agent's label as wide as the button allows; the whole label stays in the tooltip, which
// also opens on keyboard focus while the label is cut. A faifo::Button is as wide as its text, so a
// long model name would push a form past its card.
// `mark` follows the label and is never cut.
void setTeamAgentLabel(faifo::Button* button, const QString& text, const QString& mark = {});

} // namespace faifocode
