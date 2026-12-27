#ifndef QSNOTE_MAINWINDOW_H
#define QSNOTE_MAINWINDOW_H

#include "core/NotebookStore.h"
#include <QMainWindow>
#include <QPointer>
#include <QHash>
#include <QFutureWatcher>
#include <QSet>
#include <QStringList>

class TodoWorkspace;
class EditorWorkspace;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QVariantAnimation;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTextBrowser;
class QTimer;
class QSystemTrayIcon;
class UpdateChecker;
class QTreeWidget;
class QTreeWidgetItem;
class QFileSystemWatcher;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    void maximizeWindow();
    void openFile(const QString &path);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    void createTodoWorkspace();
    void refreshNotebooks();
    void refreshTree();
    void selectTreeItem(const QString &id);
    void refreshDirectories();
    void watchDirectories();
    void refreshEditor(bool rebuildTree = true);
    void syncTreeSelection();
    void updatePanels();
    void setFullScreenPreview(bool enabled);
    void updateResizeHandles();
    void updateMaximizeButton();
    void createNotebook();
    void openNotebook();
    void closeNotebook();
    void createNote(const QString &parentId, bool folder, const QString &category = {});
    void showTreeMenu(const QPoint &position);
    void deleteSelectedTreeItems();
    void copyTreeItem(const QString &id);
    void pasteTreeFiles(const QString &id);
    void toggleMaximized();
    void showEvent(QShowEvent *event) override;
    void showSettings();
    void applyUiSettings();
    void setupTray();
    void checkForUpdates(QLabel *status = nullptr);
    void showSiteConfig();
    void showSitePreview();
    void exportNotebook();
    void publishSite(const Notebook &book);
    bool save(bool autoSave = false);
    void applyRemoval(const NotebookStore::RemovalResult &result);
    bool generateSite(const Notebook &book);

    QSystemTrayIcon *tray_ = nullptr;
    UpdateChecker *updateChecker_ = nullptr;
    bool quitting_ = false;
    NotebookStore store_;
    QString currentNotebookId_;
    QSplitter *splitter_ = nullptr;
    QWidget *header_ = nullptr;
    QHash<QWidget *, Qt::Edges> resizeHandles_;
    QWidget *left_ = nullptr;
    QWidget *right_ = nullptr;
    QComboBox *notebooks_ = nullptr;
    QComboBox *groupBy_ = nullptr;
    TodoWorkspace *todoWorkspace_ = nullptr;
    QLineEdit *search_ = nullptr;
    QTimer *searchTimer_ = nullptr;
    QFutureWatcher<QHash<QString, QString>> searchWatcher_;
    QHash<QString, QString> searchSnippets_;
    QTreeWidget *tree_ = nullptr;
    QFileSystemWatcher *fileWatcher_ = nullptr;
    QFileSystemWatcher *searchFileWatcher_ = nullptr;
    QSet<QString> changedDirectories_;
    QSet<QString> changedFiles_;
    QLabel *treeHint_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    EditorWorkspace *editorWorkspace_ = nullptr;
    QPushButton *toggleLeft_ = nullptr;
    QPushButton *toggleRight_ = nullptr;
    QPushButton *fullScreenOutline_ = nullptr;
    QPushButton *siteConfig_ = nullptr;
    QPushButton *sitePreview_ = nullptr;
    QPushButton *export_ = nullptr;
    QCheckBox *autoNumberChapters_ = nullptr;
    QPushButton *maximize_ = nullptr;
    QTimer *saveTimer_ = nullptr;
    bool leftRequested_ = true;
    bool rightRequested_ = true;
    bool storageReady_ = true;
    bool maximized_ = false;
    bool fullScreenPreview_ = false;
    bool fullScreenOutlineRequested_ = true;
    bool previousLeftVisible_ = true;
    bool previousRightVisible_ = true;
    Qt::WindowStates previousWindowState_;
    QRect previousGeometry_;
    QByteArray previousSplitterState_;
    QRect normalGeometry_;
#ifdef Q_OS_MACOS
    void beginFullScreenTransition();
    void endFullScreenTransition();
    bool macFullScreen_ = false;
    QLabel *fullScreenFrame_ = nullptr;
    QPointer<QWidget> fullScreenSurface_;
    bool fullScreenSurfaceHadFocus_ = false;
#else
    void finishWindowAnimation();
    QVariantAnimation *windowAnimation_ = nullptr;
#endif
};

#endif// QSNOTE_MAINWINDOW_H
