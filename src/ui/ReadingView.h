#pragma once

#include <QSet>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>

enum BlockProperty { ListNumber = QTextFormat::UserProperty, QuoteBorder, FigureImage, FigureRect, TableGrid, TableHeader, CodeLanguage, CodeText, CodeHeight, CodeControl, CodeLine, SourceLine, HeadingId, TaskChecked };

class ReadingView : public QTextEdit {
    Q_OBJECT
public:
    struct Decoration {
        int start;
        int end;
        QColor underline;
    };
    QList<Decoration> decorations;
    explicit ReadingView(QWidget *parent = nullptr);
    void setSource(const QString &source, const QString &directory, bool reset = true);

    void applyReaderSettings();
    QVariantMap findText();
    void selectMatch(int start, int end);
    QVariantList headings() const;
    void jumpToHeading(int index);
    void jumpToAnchor(const QString &id);
    void setFolding(bool enabled);
    void expandAll(bool expanded);
    void scrollToLine(int line, bool center);
    int syncLine(bool onlyIfUserScrolled);
    int positionForLine(int line) const;
    int lineForPosition(int position) const;

signals:
    void sourceLineChanged(int line);
    void taskToggled(int line, bool checked);
    void localLinkActivated(const QUrl &url);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    struct Point {
        int line;
        int position;
        qreal y;
    };
    QList<Point> points_;
    QList<int> searchStarts_;
    QList<QTextBlock> headings_;
    QSet<QString> collapsed_;
    bool folding_ = false;
    void reveal(int line);
    QRectF taskRect(const QTextBlock &block) const;
    QRectF toggleRect(const QTextBlock &block) const;
    QTimer scrollTimer_;
    QTimer copyTimer_;
    int copiedLine_ = -1;
    QString pressedLink_;
    void reflow();
    int currentLine() const;
    QString source_;
    QString directory_;
    int anchoredLine_ = -1;
    bool centered_ = false;
    int layoutWidth_ = 0;
    bool layingOut_ = false;
};
