#ifndef QSNOTE_EDITORWORKSPACE_H
#define QSNOTE_EDITORWORKSPACE_H

#include "core/NotebookStore.h"
#include "core/SourceOutline.h"
#include <QHash>
#include <QList>
#include <QMap>
#include <QPixmap>
#include <QWidget>
#include <functional>

class EbookReader;
class MarkdownEditor;
class MarkdownPreview;
class QTabBar;
class QStackedWidget;
class QSplitter;
class QSpinBox;
class QTimer;
class QTextDocument;
class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QPushButton;
class QUrl;
class QLineEdit;
class QAbstractScrollArea;
class QMenu;
class QPlainTextEdit;
class QScrollArea;
template<typename T>
class QFutureWatcher;
namespace vte {
class VTextEdit;
}

class EditorWorkspace : public QWidget {
    Q_OBJECT
public:
    EditorWorkspace(NotebookStore &store, std::function<bool()> save, QWidget *parent = nullptr);
    QWidget *outlinePanel() const { return outlinePanel_; }
    MarkdownEditor *activeEditor() const { return markdownEditor_; }
    QString currentNoteId() const;
    QStringList openDocuments() const;
    void openNote(const QString &id, bool edit = false);
    void openExternalFile(const QString &path);
    void restoreSession(const QStringList &ids, const QString &currentId);
    void removeDocuments(const QSet<QString> &ids);
    void setSearchNotebook(const QString &id);
    void refresh(bool suspended);
    bool saveExternalFilesAndSync();
    bool resolveSaveConflicts();
    bool reloadSiteFiles(const QStringList &roots);
    void reloadSettings();
    void showStatus(const QString &text);
    void setFullScreenPreview(bool enabled);

signals:
    void currentDocumentChanged(bool refreshTree = true);
    void directoryLoaded();
    void saveRequested();
    void searchRequested();
    void notebookRequested(const QString &id);
    void locateRequested(const QString &id);
    void fullScreenPreviewChanged(bool enabled);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class ViewMode { Edit,
                          LivePreview,
                          Preview,
                          Split };
    struct Heading {
        QString title;
        int level = 0;
        int line = 0;
    };
    struct EditorSession {
        MarkdownEditor *editor = nullptr;
        QVector<Heading> headings;
        ViewMode mode = ViewMode::Preview;
        int verticalScroll = 0;
        int horizontalScroll = 0;
        int previewLine = 0;
    };
    void buildToolbar();
    Note *documentNote(const QString &id);
    bool prepareDocument(const QString &id);
    QString noteDirectory(const QString &id);
    void openLocalLink(const QUrl &url);
    void showTabMenu(const QPoint &position);
    bool hasUnsavedDocuments();
    void closeTab(int index);
    void createPreview();
    void markEdited(const QString &id);
    void trackEdits(const QString &id, QTextDocument *document);
    MarkdownEditor *ensureEditor(const QString &id);
    bool syncPreviewHeadings(const QString &id);
    void scheduleHeapTrim();
    void activateEditor(const QString &id);
    void deactivateEditor();
    void activatePlainText(const QString &id);
    void addGitMenu(QMenu *menu, const QString &id, QAbstractScrollArea *editor);
    void removeEditor(const QString &id);
    void setPreview(bool enabled);
    void ensureEditable();
    void setViewMode(ViewMode mode);
    void refreshOutline();
    void updateBookPosition();
    void applyOutlineFilter();
    void showSourceOutline(const SourceOutline::Result &result);
    // Highlights the outline entry owning @p line, and scrolls the body to an entry's line.
    void syncOutlineToLine(int line);
    void revealOutlineItem(QTreeWidgetItem *item);
    int currentSourceLine() const;
    void updateStatus();
    void showEncodingMenu();
    void showLineEndingMenu();
    bool encodeDocument(Note note, QByteArray &bytes, QString *error) const;
    void changeEncoding(const QByteArray &encoding, bool reload);
    void updateImage();
    NotebookStore &store_;
    std::function<bool()> save_;
    QHash<QString, Note> externalFiles_;
    QString searchNotebookId_;
    QSet<QString> deferredTabs_;
    bool restoringSession_ = false;
    bool suspended_ = false;
    bool syncingDocument_ = false;
    QWidget *outlinePanel_ = nullptr;
    QWidget *toolbar_ = nullptr;
    QPushButton *undo_ = nullptr;
    QPushButton *redo_ = nullptr;
    QList<QPushButton *> syntaxActions_;
    QTabBar *tabs_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    QStackedWidget *editors_ = nullptr;
    QHash<QString, EbookReader *> readers_;
    QHash<QString, EditorSession> editorSessions_;
    QHash<QString, QPlainTextEdit *> textEditors_;
    QHash<QString, QSet<QString>> collapsedOutlineItems_;
    QScrollArea *imageView_ = nullptr;
    QWidget *image_ = nullptr;
    QPixmap imagePixmap_;
    QString imageId_;
    qreal imageScale_ = 0;// Zero fits the viewport without enlarging small images.
    QString pyplotRoot(const QString &id) const;
    QString activeEditorId_;
    MarkdownEditor *markdownEditor_ = nullptr;
    vte::VTextEdit *editor_ = nullptr;
    MarkdownPreview *preview_ = nullptr;
    QSplitter *editorSplitter_ = nullptr;
    QTimer *previewTimer_ = nullptr;
    QTimer *outlineTimer_ = nullptr;
#if defined(__GLIBC__)
    QTimer *heapTrimTimer_ = nullptr;
#endif
    QFutureWatcher<SourceOutline::Result> *sourceOutlineWatcher_ = nullptr;
    QString sourceOutlineId_;
    QString sourceOutlinePath_;
    QString sourceOutlineContent_;
    ViewMode viewMode_ = ViewMode::Preview;
    ViewMode lastEditMode_ = ViewMode::Edit;
    bool fullScreenPreview_ = false;
    bool syncingPreviewScroll_ = false;
    bool syncingOutline_ = false;
    quint64 modeSwitchToken_ = 0;
    int outlineSyncLine_ = -1;
    QTreeWidget *outline_ = nullptr;
    QMap<int, QTreeWidgetItem *> outlineLines_;
    QLabel *outlineTitle_ = nullptr;
    QWidget *zoomControls_ = nullptr;
    QLabel *zoomPercent_ = nullptr;
    QSpinBox *pageNumber_ = nullptr;
    QLineEdit *outlineFilter_ = nullptr;
    QLabel *outlineHint_ = nullptr;
    QLabel *emptyIcon_ = nullptr;
    QLabel *status_ = nullptr;
    QPushButton *encoding_ = nullptr;
    QPushButton *lineEnding_ = nullptr;
    QPushButton *editMode_ = nullptr;
    QPushButton *livePreviewMode_ = nullptr;
    QPushButton *previewMode_ = nullptr;
    QPushButton *splitMode_ = nullptr;
};

#endif
