#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QStringList>

class QPainter;

class MermaidFlowRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidFlowRenderer(const QString &source, Target target = Target::Export, qreal scale = 1);
    [[nodiscard]] bool isValid() const { return !labels_.isEmpty() || !graphNodes_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    void paint(QPainter &painter, const QRectF &box, int start = 0, int end = 0) const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    struct Span {
        QString text;
        bool bold = false;
        bool italic = false;
        bool underline = false;
    };
    using Line = QList<Span>;

    enum class NodeShape {
        Rect,
        Rounded,
        Stadium,
        Subroutine,
        Cylinder,
        Circle,
        Diamond,
        Hexagon,
        Parallelogram,
        StartCircle,
        EndCircle
    };

    enum class EdgeStyle { Solid, Dashed, Thick };

    struct GraphNode {
        QString id;
        QList<Line> lines;
        NodeShape shape = NodeShape::Rect;
        QRectF rect;
        QColor fill;
        QColor stroke;
        QColor textColor;
        qreal strokeWidth = 1.0;
        int subgraph = -1;
        int rank = 0;
        int order = 0;
    };

    struct GraphEdge {
        int from = 0;
        int to = 0;
        QString label;
        EdgeStyle style = EdgeStyle::Solid;
        bool arrowStart = false;
        bool arrowEnd = true;
        bool backEdge = false;
        QList<QPointF> points;
        QRectF labelBox;
    };

    struct Subgraph {
        QString id;
        QString title;
        int parent = -1;
        QList<int> nodeIndices;
        QRectF rect;
        QColor fill;
        QColor stroke;
    };

    bool parseSimple(const QString &source, qreal readingScale);
    bool parseGeneral(const QString &source);
    bool parseStateDiagram(const QString &source);
    void layoutGeneralGraph();
    void paintSimple(QPainter &painter, int start, int end) const;
    void paintGeneral(QPainter &painter, int start, int end) const;

    Target target_;
    bool fork_ = false;
    bool join_ = false;
    bool cycle_ = false;
    int diamondIndex_ = -1;
    QString direction_;
    QStringList edgeLabels_;
    QList<QRectF> edgeBoxes_;
    QList<QList<Line>> labels_;
    QList<QRectF> nodes_;

    // General Sugiyama layered graph state (used for complex flowcharts and stateDiagram-v2).
    bool general_ = false;
    bool stateDiagram_ = false;
    QList<GraphNode> graphNodes_;
    QList<GraphEdge> graphEdges_;
    QList<Subgraph> subgraphs_;
    QSizeF size_;
};
