#pragma once

#include "workspace/AtlasIndex.h"

#include <QDateTime>
#include <QHash>
#include <QObject>

#include <functional>

namespace faifocode {

// The bundles that result cards of a machine's conversations name. A card draws at once, so it
// gets what is known and is told when the machine has answered.
class MachineAtlasResults final : public QObject {
    Q_OBJECT

  public:
    struct Result final {
        AtlasDescriptor atlas; // Its path is empty while there is none to show.
        QString error;
    };
    using Answer = std::function<void(const AtlasDescriptor& atlas, const QString& error)>;
    using Ask =
        std::function<void(const QString& manifest, const QString& root, const Answer& answer)>;

    explicit MachineAtlasResults(Ask ask, QObject* parent = nullptr)
        : QObject(parent), ask_(std::move(ask)) {}

    // An answer without a bundle counts this long; a card asks again when it is refreshed later.
    static constexpr int retryMs = 1'000;

    [[nodiscard]] Result result(const QString& manifest, const QString& root);
    // The machine's files may have changed: what is known stays shown until it is read again.
    void invalidate();

  signals:
    void changed();

  private:
    struct Entry final {
        Result result;
        QDateTime answered;
        bool asking{false};
        bool stale{true};
    };

    Ask ask_;
    QHash<QString, Entry> entries_;
};

} // namespace faifocode
