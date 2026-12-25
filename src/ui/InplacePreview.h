#ifndef QSNOTE_INPLACEPREVIEW_H
#define QSNOTE_INPLACEPREVIEW_H

#include <QCache>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <functional>
#include <vtextedit/preview.h>
#include <vtextedit/previewmgr.h>

class MarkdownEditor;
class QWebEnginePage;

class InplacePreview : public QObject {
    Q_OBJECT
public:
    InplacePreview(MarkdownEditor *editor, bool webHighlighter);
    void setRenderingActive(bool active, bool split);
    void refresh();
    void setPyplotContext(const QString &root, const QString &directory);
#ifdef QSNOTE_BUILD_PERF
    qsizetype historyKiB() const { return cache_.totalCost(); }
    qint64 activeBytes() const {
        qint64 total = 0;
        for (const auto &image : activeImages_) total += image.pixmap.width() * qint64(image.pixmap.height()) * 4;
        return total;
    }
#endif
    [[nodiscard]] bool isBusy() const {
        return runningGeneration_ >= 0 || (page_ && !ready_) || renderTimer_.isActive() || publishTimer_.isActive() || next_ < requests_.size();
    }

public slots:
    void ready(const QVariantMap &styles);
    void highlighted(int index, quint64 timeStamp, const QString &html);
    void rendered(int generation, int index, const QString &png, int width, int height, const QString &error);

signals:
    void renderRequested(const QString &request);
    void stylesheetReady(const QString &css);
    void highlightRequested(int index, quint64 timeStamp, const QString &text);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    int graphWidth() const;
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
    Image codeCard(const Request &request) const;
    Image metadataCard() const;
    Image diagramCard(const Request &request) const;
    Image mathCard(const Request &request) const;
    Image articleCard(const Request &request) const;
    void invalidate();
    void update(const QVector<QSharedPointer<const vte::Preview>> &previews);
    void renderNext();
    void publish();
    void cacheImage(const QString &key, const Image &image);
    void attach(int index, const Image &image);
    void ensurePage();

    QString notebookRoot_;
    QString directory_;
    std::function<void()> cancelRender_;
    MarkdownEditor *editor_;
    const bool webHighlighter_;
    QWebEnginePage *page_ = nullptr;
    QTimer renderTimer_;
    QTimer publishTimer_;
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
    bool ready_ = false;
    bool mathStylesSent_ = false;
    bool runningLocal_ = false;
    int runningGeneration_ = -1;
    int runningIndex_ = -1;
};

#endif
