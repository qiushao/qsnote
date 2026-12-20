#pragma once

#include "core/TextSearch.h"
#include <QDialog>
#include <QTextCursor>
#include <functional>

class LargeTextEditor;
class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QTextEdit;
class QTabBar;

class FindReplaceDialog : public QDialog {
    Q_OBJECT
public:
    FindReplaceDialog(QWidget *preview, QTextCursor &cursor, std::function<void(int, int)> select);
    static void openFor(QPlainTextEdit *editor, bool replace = false);
    static void openFor(QTextEdit *editor, bool replace = false);
    void present(bool replace = false);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    FindReplaceDialog(QWidget *editor, QTextDocument *document, std::function<QTextCursor()> cursor, std::function<void(const QTextCursor &)> select);
    template<typename Editor> static void openEditor(Editor *editor, bool replace);
    TextSearch::Options options() const;
    bool collect();
    void find(bool backward);
    void replace(bool all);
    void showMatches();
    void selectMatch(int start, int end);
    static void remember(QComboBox *field);
    void saveHistory();
    void invalidate();

    [[nodiscard]] QPair<int, int> selection() const;
    LargeTextEditor *large_;
    int scopeStart_ = 0;
    int scopeEnd_ = 0;
    QWidget *editor_;
    QTextDocument *document_;
    std::function<QTextCursor()> cursor_;
    std::function<void(const QTextCursor &)> select_;
    QComboBox *query_;
    QComboBox *replacement_;
    QComboBox *mode_;
    QTabBar *tabs_;
    QCheckBox *case_;
    QCheckBox *whole_;
    QCheckBox *wrap_;
    QCheckBox *selectionOnly_;
    QCheckBox *dot_;
    QLabel *status_;
    QTextCursor scope_;
    QVector<TextSearch::Match> matches_;
    bool matchesValid_ = false;
    int lastStart_ = -1;
    int lastEnd_ = -1;
};
