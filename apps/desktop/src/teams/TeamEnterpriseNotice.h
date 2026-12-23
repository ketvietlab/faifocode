#pragma once

// What a team costs, said at the top of New team before anything is filled in: a team is for
// work at enterprise scale, and one conversation does a small or quick task sooner and with
// fewer tokens. It informs only; the team can always be created.
class QWidget;

namespace faifo {
class Banner;
} // namespace faifo

namespace faifocode {

[[nodiscard]] faifo::Banner* teamEnterpriseNotice(QWidget* parent);

} // namespace faifocode
