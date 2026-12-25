#ifndef QSNOTE_INPLACEPREVIEW_H
#define QSNOTE_INPLACEPREVIEW_H

#include <QCache>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>
#include <vtextedit/preview.h>
#include <vtextedit/previewmgr.h>

class MarkdownEditor;

class InplacePreview : public QObject {
    Q_OBJECT
public:
    explicit InplacePreview(MarkdownEditor *editor, bool webHighlighter = false);
    ~InplacePreview() override;
    void setRenderingActive(bool active, bool split);
    void refresh();
    void setPyplotContext(const QString &root, const QString &directory);
#ifdef QSNOTE_BUILD_PERF
    [[nodiscard]] qsizetype historyKiB() const { return cache_.totalCost(); }
    [[nodiscard]] qint64 activeBytes() const {
        qint64 total = 0;
        for (const auto &image : activeImages_) total += image.pixmap.width() * qint64(image.pixmap.height()) * 4;
        return total;
    }
#endif
    [[nodiscard]] bool isBusy() const {
        return runningGeneration_ >= 0 || renderTimer_.isActive() || publishTimer_.isActive() || resizeTimer_.isActive() || next_ < requests_.size();
    }

public slots:
    void rendered(int generation, int index, const QString &png, int width, int height, const QString &error);
    void renderedImage(int generation, int index, const QImage &img, const QSize &logicalSize, const QString &error);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    [[nodiscard]] int graphWidth() const;
    struct Request {
        QSharedPointer<const vte::Preview> preview;
        QString language;
        QString codeLanguage;
        QString text;
        QString key;
        int startBlock = -1;
        int endBlock = -1;
        bool display = false;
        QSharedPointer<vte::PreviewItem> item;
    };
    struct Image {
        QPixmap pixmap;
        QSize size;
    };
    struct AsyncCardResult {
        int generation = -1;
        int index = -1;
        QImage image;
        QSize logicalSize;
        QString error;
    };
    [[nodiscard]] Image codeCard(const Request &request) const;
    [[nodiscard]] Image metadataCard() const;
    [[nodiscard]] Image diagramCard(const Request &request) const;
    [[nodiscard]] Image mathCard(const Request &request) const;
    [[nodiscard]] Image articleCard(const Request &request) const;
    void invalidate();
    void update(const QVector<QSharedPointer<const vte::Preview>> &previews);
    void renderNext();
    void publish();
    void cacheImage(const QString &key, const Image &image);
    void attach(int index, const Image &image);

    QString notebookRoot_;
    QString directory_;
    std::function<void()> cancelRender_;
    QFutureWatcher<AsyncCardResult> asyncWatcher_;
    std::shared_ptr<std::atomic_bool> asyncCancel_;
    MarkdownEditor *editor_;
    QTimer renderTimer_;
    QTimer publishTimer_;
    QTimer resizeTimer_;
    QCache<QString, Image> cache_{16384};// Raster bytes in KiB, bounded to 16 MiB.
    QHash<QString, Image> activeImages_;// Current previews must survive history cache eviction.
    QJsonObject renderStyle_;
    QVector<Request> requests_;
    quint64 revision_ = 0;
    quint64 refreshId_ = 0;
    int generation_ = 0;
    int next_ = 0;
    int graphWidth_ = 0;
    bool highlightActive_ = false;
    bool cardsActive_ = false;
    int runningGeneration_ = -1;
    int runningIndex_ = -1;
};

#endif
