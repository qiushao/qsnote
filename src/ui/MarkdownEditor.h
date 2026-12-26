#ifndef QSNOTE_MARKDOWNEDITOR_H
#define QSNOTE_MARKDOWNEDITOR_H

#include <QElapsedTimer>
#include <vtextedit/vmarkdowneditor.h>
#include <functional>

class QMenu;
class QTimer;
class InplacePreview;

class MarkdownEditor : public vte::VMarkdownEditor {
    Q_OBJECT
public:
    explicit MarkdownEditor(QWidget *parent = nullptr);
    void type(vte::TypeAction action, const QVariant &data = {});
    void showFindReplace();
    void showSettings();
    QWidget *createSettingsPage(QWidget *parent, std::function<void()> &apply);
    void reloadSettings();
    void setPyplotContext(const QString &root, const QString &directory);
    void setSplitMode(bool enabled);
    void setLivePreviewMode(bool enabled);
    void setViewModes(bool split, bool livePreview);
    void setRenderingActive(bool active);
    bool isLivePreviewMode() const { return livePreviewMode_; }
    [[nodiscard]] int topSourceLine() const;
    void scrollToSourceLine(int line);
    void anchorScrollToLine(int line);
    void clearScrollAnchor();
    [[nodiscard]] int scrollAnchorLine() const { return scrollAnchorLine_; }
    [[nodiscard]] bool hasScrollAnchor() const { return scrollAnchorLine_ >= 0; }
    [[nodiscard]] bool isRestoringScrollAnchor() const { return restoringScrollAnchor_; }
    void zoom(int delta) override;
    QMenu *createEditorMenu(QWidget *parent);

signals:
    void preparingMenu(QMenu *menu);
    void settingsChanged();
    void pyplotError(const QString &error);
    void imageDirectoryRequested(QString *directory);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    MarkdownEditor(const QSharedPointer<vte::MarkdownEditorConfig> &config, QWidget *parent);
    void scheduleScrollAnchor();
    void applyScrollAnchor();
    void insertImage(quint64 requestId = 0, const QString &selectedText = {});
    QString imageDirectory();
    void saveSetting(const QString &key, const QVariant &value);
    QSharedPointer<vte::MarkdownEditorConfig> config_;
    InplacePreview *inplacePreview_ = nullptr;
    QTimer *scrollAnchorTimer_ = nullptr;
    QElapsedTimer scrollAnchorElapsed_;
    int scrollAnchorLine_ = -1;
    bool scrollAnchorPending_ = false;
    bool restoringScrollAnchor_ = false;
    bool applyingSettings_ = false;
    bool splitMode_ = false;
    bool livePreviewMode_ = false;
};

#endif
