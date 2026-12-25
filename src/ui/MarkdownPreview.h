#ifndef QSNOTE_MARKDOWNPREVIEW_H
#define QSNOTE_MARKDOWNPREVIEW_H

#include <QPointer>
#include <QTextCursor>
#include <QUrl>
#include <QVariantList>
#include <QWidget>
#include <functional>

class FindReplaceDialog;
class QDialog;
class ReadingView;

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
    [[nodiscard]] bool matchesDocument(const QString &markdown, const QString &documentId) const {
        return markdown_ == markdown && documentId_ == documentId;
    }
    [[nodiscard]] int revision() const { return revision_; }
    [[nodiscard]] int renderedRevision() const { return renderedRevision_; }
    [[nodiscard]] QVariantList headings() const;

signals:
    void rendered(int revision);
    void sourceLineChanged(int line);
    void taskToggled(int line, bool checked);
    void localLinkActivated(const QUrl &url);

protected:
    void hideEvent(QHideEvent *event) override;

private:
    enum class Capture { None, Clipboard, File };
    void loadFindText();
    void showContextMenu(const QPoint &globalPos, const QString &diagramId);
    void saveDiagram(const QString &diagramId);
    void captureDiagram(const QString &diagramId, Capture mode, const QString &path = {});

    ReadingView *reader_ = nullptr;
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
};

#endif
