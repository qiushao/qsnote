#ifndef QSNOTE_MARKDOWNPREVIEW_H
#define QSNOTE_MARKDOWNPREVIEW_H

#include <QHash>
#include <QPointer>
#include <QTextCursor>
#include <QUrl>
#include <QWidget>
#include <functional>

class FindReplaceDialog;
class PlantUmlRenderer;
class PyplotRenderer;
class QDialog;
class QWebEngineView;

class PreviewBridge : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    void setPyplotContext(const QString &root, const QString &directory, int revision);
    void setPrecomputedGraphics(int revision, const QHash<QString, QPair<QByteArray, QString>> &plantUml,
                                const QList<QPair<QByteArray, QString>> &pyplot);
private:
    QString notebookRoot_;
    QString directory_;
    int revision_ = 0;
    QPointer<PyplotRenderer> pyplot_;
    QPointer<PlantUmlRenderer> plantUml_;
    int precomputedRevision_ = -1;
    QHash<QString, QPair<QByteArray, QString>> precomputedPlantUml_;
    QList<QPair<QByteArray, QString>> precomputedPyplot_;
public:
public slots:
    void ready() { emit readyReceived(); }
    void rendered(int revision) {
        if (revision == revision_) emit renderedReceived(revision);
    }
    void sourceLine(int revision, int line) { emit sourceLineReceived(revision, line); }
    void taskChanged(int revision, int line, bool checked) { emit taskChangedReceived(revision, line, checked); }
    static QString mermaidMindmap(const QString &source);
    void renderPyplot(const QString &source, int revision, int id);
    void renderPlantUml(const QString &source, int revision, int id);
    QVariantMap localImage(const QString &url, const QString &knownVersion);
    void openLocalLink(int revision, const QString &url) { emit localLinkRequested(revision, url); }
    void diagramPng(int requestId, const QString &data) { emit diagramPngReceived(requestId, data); }
    void syncLineResult(int requestId, int line) { emit syncLineReceived(requestId, line); }
signals:
    void readyReceived();
    void renderedReceived(int revision);
    void sourceLineReceived(int revision, int line);
    void taskChangedReceived(int revision, int line, bool checked);
    void documentChanged(const QString &markdown, int revision, bool resetScroll, const QString &baseUrl);
    void scrollRequested(int revision, int line, bool center);
    void syncLineRequested(int requestId, int revision, bool onlyIfUserScrolled);
    void syncLineReceived(int requestId, int line);
    void pyplotRendered(int revision, int id, const QString &data, const QString &error);
    void plantUmlRendered(int revision, int id, const QString &data, const QString &error);
    void localLinkRequested(int revision, const QString &url);
    void diagramPngReceived(int requestId, const QString &data);
};

class MarkdownPreview : public QWidget {
    Q_OBJECT
public:
    explicit MarkdownPreview(QWidget *parent = nullptr);
    void setMarkdown(const QString &markdown, const QString &documentId, const QString &directory = {}, const QString &notebookRoot = {});
    void invalidatePyplot();
    void cancelPyplot();
    void scrollToLine(int line, bool center = false);
    bool querySyncLine(bool onlyIfUserScrolled, const std::function<void(int)> &callback);
    void scrollToAnchor(const QString &anchor);
    void showFind();
    void showSettings();
    void showHeadingNavigation();
    void setHeadingFoldingEnabled(bool enabled);
    void applyReaderSettings();
    bool matchesDocument(const QString &markdown, const QString &documentId) const {
        return markdown_ == markdown && documentId_ == documentId;
    }
    [[nodiscard]] int revision() const { return revision_; }
    [[nodiscard]] int renderedRevision() const { return renderedRevision_; }
signals:
    void rendered(int revision);
    void sourceLineChanged(int line);
    void taskToggled(int line, bool checked);
    void localLinkActivated(const QUrl &url);

protected:
    void hideEvent(QHideEvent *event) override;

private:
    enum class Capture { None, Clipboard, File };
    [[nodiscard]] static bool useNativeReading();
    void createReader();
    void createWebView();
    void switchToWebView(bool preserveScroll);
    void switchToNative(bool preserveScroll);
    void loadFindText();
    void requestContextMenu(const QPoint &pos);
    void showContextMenu(const QPoint &globalPos, const QString &diagramId);
    void saveDiagram(const QString &diagramId);
    void captureDiagram(const QString &diagramId, Capture mode, const QString &path = {});
    class ReadingView *reader_ = nullptr;
    QWebEngineView *webView_ = nullptr;
    PreviewBridge *bridge_;
    FindReplaceDialog *findDialog_ = nullptr;
    QTextCursor findCursor_;
    bool pendingFind_ = false;
    QPointer<QDialog> headingDialog_;
    QString markdown_;
    QString documentId_;
    QString baseUrl_;
    QString notebookRoot_;
    QString directory_;
    QString pendingAnchor_;
    int revision_ = 0;
    int renderedRevision_ = -1;
    int pendingLine_ = -1;
    int lastLine_ = 0;
    bool pendingLineCentered_ = false;
    bool pyplotCancelled_ = false;
    bool loading_ = false;
    bool ready_ = false;
    Capture capture_ = Capture::None;
    QString capturePath_;
    int captureId_ = 0;
    QHash<int, std::function<void(int)>> syncLineCallbacks_;
    int syncLineRequestId_ = 0;
};

#endif
