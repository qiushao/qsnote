#pragma once

#include <QDateTime>
#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>
#include <QStringList>

class QPainter;

class MermaidGanttRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidGanttRenderer(const QString &source, Target target = Target::Export,
                                  qreal width = 1024, qreal readingScale = 1);
    [[nodiscard]] bool isValid() const { return !tasks_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    void paint(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    enum class TextPos { Inside, OutsideLeft, OutsideRight };

    struct Task {
        QString id;
        QString name;
        QString section;
        int sectionIndex = 0;
        int order = 0;
        bool active = false;
        bool done = false;
        bool crit = false;
        bool milestone = false;
        QDateTime start;
        QDateTime end;
        QRectF barRect;
        TextPos textPos = TextPos::Inside;
        qreal textX = 0;
        qreal textY = 0;
    };

    struct Tick {
        qreal x = 0;
        QString label;
    };

    struct Section {
        QString name;
        int count = 0;
    };

    Target target_ = Target::Export;
    bool todayMarkerOff_ = false;
    qreal readingScale_ = 1;
    qreal minMs_ = 0;
    qreal maxMs_ = 0;
    QString title_;
    QList<Section> sections_;
    QList<Task> tasks_;
    QList<Tick> ticks_;
    QSizeF size_;
};
