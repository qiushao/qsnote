#pragma once

#include <QTextEdit>
#include <QTimer>

enum BlockProperty { ListNumber = QTextFormat::UserProperty, QuoteBorder, FigureImage, FigureRect, TableGrid, TableHeader, CodeLanguage, CodeHeight, CodeControl, CodeLine, SourceLine };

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
    void setSource(const QString &source, const QString &directory);

    void scrollToLine(int line, bool center);
    int syncLine(bool onlyIfUserScrolled);
    int positionForLine(int line) const;
    int lineForPosition(int position) const;

signals:
    void sourceLineChanged(int line);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    struct Point {
        int line;
        int position;
        qreal y;
    };
    QList<Point> points_;
    QTimer scrollTimer_;
    void reflow();
    int currentLine() const;
    QString source_;
    QString directory_;
    int layoutWidth_ = 0;
    bool layingOut_ = false;
};
