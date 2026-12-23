#pragma once

#include <QTextEdit>

enum BlockProperty { ListNumber = QTextFormat::UserProperty, QuoteBorder, FigureImage, FigureRect, TableGrid, TableHeader, CodeLanguage, CodeHeight, CodeControl, CodeLine };

class ReadingView : public QTextEdit {
public:
    struct Decoration {
        int start;
        int end;
        QColor underline;
    };
    QList<Decoration> decorations;
    explicit ReadingView(QWidget *parent = nullptr);
    void setSource(const QString &source, const QString &directory);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void reflow();
    QString source_;
    QString directory_;
    int layoutWidth_ = 0;
    bool layingOut_ = false;
};
