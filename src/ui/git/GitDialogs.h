#pragma once

#include "GitClient.h"
#include <QDialog>

class GitDiffView;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QTreeWidget;

class GitDiffDialog : public QDialog {
    Q_OBJECT
public:
    GitDiffDialog(QWidget *parent, const QString &root, const QString &path,
                  const QString &commit = {}, const QString &unsaved = {});
    static void openCommit(QWidget *parent, const QString &root, const QString &path, const QString &commit);

private:
    explicit GitDiffDialog(QWidget *parent);
    void loadCommitFile(const QString &root, const QString &path, const QString &commit);
    GitDiffView *view_;
    quint64 request_ = 0;
};

class GitHistoryDialog : public QDialog {
    Q_OBJECT
public:
    GitHistoryDialog(QWidget *parent, QString root, QString path, int firstLine = 0, int lastLine = 0);

private:
    void loadCommits();
    void loadNextPage();
    void applyFilter(int firstRow = 0);
    void onCommitSelected();
    void showStatusMessage(const QString &message);

    QString repoRoot_;
    QString relativePath_;
    bool selectionMode_;
    int selectionStart_;
    int selectionEnd_;
    quint64 historyRequestToken_ = 0;
    QString revision_;
    bool loadingPage_ = false;
    QList<GitHistoryEntry> entries_;
    QList<GitCommitFile> currentCommitFiles_;
    QLineEdit *filterEdit_ = nullptr;
    QTreeWidget *commitTree_ = nullptr;
    QLabel *commitDetails_ = nullptr;
    QLabel *filesHeader_ = nullptr;
    QListWidget *fileList_ = nullptr;
    GitDiffView *diffView_ = nullptr;
};

class GitCommitDialog : public QDialog {
    Q_OBJECT
public:
    GitCommitDialog(QWidget *parent, QString root, QStringList preselectPrefixes);

private:
    void reloadStatus();
    void loadSelectedDiff();
    void updateCommitState();
    void performCommit();
    [[nodiscard]] bool matchesPreselect(const QString &path) const;

    QString repoRoot_;
    QStringList preselectPrefixes_;
    QList<GitStatusEntry> entries_;
    quint64 diffToken_ = 0;
    bool busy_ = false;
    QListWidget *fileList_ = nullptr;
    GitDiffView *diffView_ = nullptr;
    QPlainTextEdit *messageEdit_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QPushButton *commitButton_ = nullptr;
    QPushButton *refreshButton_ = nullptr;
};
