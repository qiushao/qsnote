#pragma once

#include "core/FunctionPlotRenderer.h"
#include "core/MarkmapRenderer.h"
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QTimeLine>
#include <optional>

class GraphvizRenderer;
class PlantUmlRenderer;
class PyplotRenderer;

enum BlockProperty { ListNumber = QTextFormat::UserProperty, QuoteBorder, FigureImage, FigureRect, DiagramId, DiagramSize, RawCodeHeight, TableGrid, TableHeader, CodeLanguage, CodeText, CodeHeight, CodeControl, CodeLine, SourceLine, HeadingId, TaskChecked, MermaidSource };

class ReadingView : public QTextEdit {
    Q_OBJECT
public:
    struct Decoration {
        int start;
        int end;
        QColor underline;
    };
    struct GraphicResult {
        QByteArray png;
        QImage image;
        QString error;
        QSizeF displaySize;
    };
    struct InteractivePlot {
        QString source;
        qreal availableWidth = 660.0;
        QRectF plotArea;
        QSizeF naturalSize;
        bool xLog = false;
        bool yLog = false;
        bool xInvert = false;
        bool yInvert = false;
        FunctionPlotRenderer::InteractiveState state;
        QImage image;
    };
    QList<Decoration> decorations;
    explicit ReadingView(QWidget *parent = nullptr);
    ~ReadingView() override;
    void setSource(const QString &source, const QString &directory, bool reset = true, int revision = 0, const QString &notebookRoot = {});
    void cancelGraphics();
    [[nodiscard]] bool isRendering() const { return rendering_; }
    [[nodiscard]] QString diagramIdAt(const QPoint &pos, QPointF *relative = nullptr) const;
    [[nodiscard]] QByteArray diagramPng(const QString &id) const;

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
    void rendered(int revision);
    void pyplotFallbackRequested(int revision, const QHash<QString, QPair<QByteArray, QString>> &plantUml,
                                 const QList<QPair<QByteArray, QString>> &pyplot);
    void sourceLineChanged(int line);
    void taskToggled(int line, bool checked);
    void localLinkActivated(const QUrl &url);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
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
    QHash<QString, GraphicResult> plantUml_;
    QHash<QString, GraphicResult> graphviz_;
    QList<GraphicResult> pyplotResults_;
    QHash<QString, QByteArray> diagrams_;
    QString matchedFlowId_;
    QImage matchedFlow_;
    QHash<QString, InteractivePlot> interactivePlots_;
    struct InteractiveMap {
        QString source;
        MarkmapRenderer map;
        QSizeF size;
        int matchStart = 0;
        int matchEnd = 0;
    };
    QHash<QString, InteractiveMap> maps_;
    QTimeLine mapAnimation_{500};
    std::optional<MarkmapRenderer> previousMap_;
    QString animatingMapId_;
    int animatingToggle_ = -1;
    QString dragMapId_;
    int pressedToggle_ = -1;
    QString dragPlotId_;
    QString hoverPlotId_;
    QPointF dragStartPos_;
    FunctionPlotRenderer::InteractiveState dragStartState_;
    [[nodiscard]] QString interactivePlotHit(const QPointF &viewportPos, QRectF *boxOut = nullptr) const;
    static bool mapPlotPoint(const InteractivePlot &plot, const QRectF &box, const QPointF &docPos, double &mx, double &my);
    void updateInteractivePlot(const QString &id);
    QStringList plantUmlPending_;
    QList<QPair<QString, QString>> graphvizPending_;
    QStringList pyplotPending_;
    QPointer<PlantUmlRenderer> plantUmlRenderer_;
    QPointer<GraphvizRenderer> graphvizRenderer_;
    QPointer<PyplotRenderer> pyplotRenderer_;
    bool folding_ = false;
    void reveal(int line);
    void renderNextGraphic();
    void finishRender();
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
    QString notebookRoot_;
    int anchoredLine_ = -1;
    bool centered_ = false;
    int layoutWidth_ = 0;
    bool layingOut_ = false;
    int renderGeneration_ = 0;
    int renderRevision_ = 0;
    bool pendingReset_ = false;
    bool rendering_ = false;
    bool pyplotHadError_ = false;
};
