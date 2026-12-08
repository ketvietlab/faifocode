#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <optional>

class QProcess;

namespace faifocode {

class MermaidRenderer final : public QObject {
    Q_OBJECT

  public:
    enum class State {
        Unavailable,
        Pending,
        Ready,
        Failed,
    };

    struct Result final {
        State state{State::Unavailable};
        QString cacheKey;
        QString filePath;
        QString error;
    };

    explicit MermaidRenderer(QObject* parent = nullptr);
    ~MermaidRenderer() override;

    void invalidateColors();
    [[nodiscard]] bool isAvailable() const noexcept;
    [[nodiscard]] const QString& executablePath() const noexcept;
    [[nodiscard]] Result request(const QString& source, bool darkTheme, bool raster = false);
    // Rewrites mermaid-cli's multi-row SVG labels into one <text> per row with pixel offsets.
    // Qt SVG ignores em-based `y`/`dy` and nested <tspan>, so the rows mermaid emits with
    // htmlLabels off would otherwise sit at the top of their shapes or disappear.
    [[nodiscard]] static QByteArray flattenLabelRows(const QByteArray& svg);
    // Everything mermaid-cli's SVG needs before Qt SVG draws it: `!important` dropped from
    // colours, stylesheets placed before shapes, 12px rectangle radii and flattened labels.
    [[nodiscard]] static QByteArray qtReadableSvg(const QByteArray& svg);

  signals:
    void diagramReady(const QString& cacheKey);
    void diagramFailed(const QString& cacheKey, const QString& error);

  private:
    struct Job final {
        QString cacheKey;
        QString source;
        QString outputPath;
        bool darkTheme{false};
        QByteArray configuration;
    };

    [[nodiscard]] static QString discoverExecutable();
    [[nodiscard]] static QString keyFor(const QString& source, bool darkTheme, bool raster,
                                        const QByteArray& fingerprint);
    [[nodiscard]] QString outputPathFor(const QString& cacheKey, bool raster) const;
    [[nodiscard]] static QString partialPathFor(const QString& outputPath);
    void startNext();
    void finishCurrent(bool succeeded, const QString& error = {});

    struct Configuration {
        QByteArray json;
        QByteArray fingerprint;
    };
    std::optional<Configuration> lightConfiguration_;
    std::optional<Configuration> darkConfiguration_;
    QString executablePath_;
    QString cacheDirectory_;
    QProcess* process_{nullptr};
    QList<Job> queue_;
    QSet<QString> queuedKeys_;
    QHash<QString, QString> failures_;
    std::optional<Job> currentJob_;
};

} // namespace faifocode
