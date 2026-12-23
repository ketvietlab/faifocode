#pragma once

#include <QVector>
#include <QWidget>

class QLineEdit;
namespace faifo {
class CommandPalette;
}

namespace faifocode {

struct SpotlightEntry {
    QString id;
    QString title;
    QString subtitle;
    QString category;
    bool available{true};
    QString kind{QStringLiteral("file")};
    QString searchText{};
};

class SpotlightDialog final : public QWidget {
    Q_OBJECT
  public:
    explicit SpotlightDialog(QWidget* parent = nullptr);
    // What the field asks for, and what an empty list says. The default words are those of the
    // search over files and Atlases.
    void setTexts(const QString& placeholder, const QString& emptyTitle,
                  const QString& emptyMessage);
    [[nodiscard]] QString emptyTitle() const { return emptyTitle_; }
    void setEntries(const QVector<SpotlightEntry>& entries);
    void setQuery(const QString& query);
    [[nodiscard]] faifo::CommandPalette* commandPalette() const { return palette_; }
  signals:
    void entryActivated(const QString& id);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

  private:
    void filter();
    void reposition();
    QVector<SpotlightEntry> entries_;
    QLineEdit* query_;
    faifo::CommandPalette* palette_;
    QString emptyTitle_;
    QString emptyMessage_;
};

} // namespace faifocode
