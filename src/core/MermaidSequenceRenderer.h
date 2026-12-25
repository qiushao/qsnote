#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>

class QPainter;

class MermaidSequenceRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidSequenceRenderer(const QString &source, Target target = Target::Export, qreal scale = 1);
    [[nodiscard]] bool isValid() const { return !messages_.isEmpty() || !events_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    void paint(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    struct Participant {
        QString id;
        QString label;
        bool isActor = false;
        qreal centerX = 0;
        qreal boxWidth = 150;
    };
    struct Message {
        int from = 0;
        int to = 0;
        bool dashed = false;
        bool arrow = true;
        QString text;
    };

    enum class ArrowKind { SolidArrow, DashedArrow, SolidLine, DashedLine, SolidCross, DashedCross, SolidAsync, DashedAsync, BiSolid, BiDashed };
    enum class NotePlacement { LeftOf, RightOf, Over };

    struct SeqEvent {
        enum class Kind { Message, Note } kind = Kind::Message;
        int from = 0;
        int to = 0;
        ArrowKind arrow = ArrowKind::SolidArrow;
        NotePlacement notePos = NotePlacement::Over;
        QString text;
        qreal y = 0;
        qreal height = 0;
        QRectF noteRect;
    };

    struct Activation {
        int participant = 0;
        int depth = 0;
        qreal startY = 0;
        qreal endY = 0;
    };

    struct BlockDivider {
        QString label;
        qreal y = 0;
    };

    struct ControlBlock {
        QString kind;
        QString label;
        QColor tint;
        int depth = 0;
        int firstEvent = 0;
        int lastEvent = 0;
        qreal topY = 0;
        qreal bottomY = 0;
        qreal leftX = 0;
        qreal rightX = 0;
        QList<BlockDivider> dividers;
    };

    bool parseSimple(const QString &source, qreal readingScale);
    bool parseExtended(const QString &source);
    void paintSimple(QPainter &painter, int start, int end) const;
    void paintExtended(QPainter &painter, int start, int end) const;

    Target target_;
    bool extended_ = false;
    QString title_;
    int textHeight_ = 24;
    int actorHeight_ = 80;
    int bottomY_ = 0;
    qreal topOffset_ = 0;
    QList<Participant> participants_;
    QList<Message> messages_;
    QList<SeqEvent> events_;
    QList<Activation> activations_;
    QList<ControlBlock> blocks_;
    QSizeF size_;
};
