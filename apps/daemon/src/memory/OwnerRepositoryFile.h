#pragma once

#include <QJsonObject>
#include <QString>

#include <optional>

namespace faifocode::daemon::repository_facts {

class OwnerRepositoryFile {
  public:
    explicit OwnerRepositoryFile(QString path);
    [[nodiscard]] std::optional<QJsonObject> read() const;
    [[nodiscard]] bool write(const QJsonObject& document);

  private:
    QString path_;
    QJsonObject temporary_;
};

} // namespace faifocode::daemon::repository_facts
