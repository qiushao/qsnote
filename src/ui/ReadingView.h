#pragma once

#include "core/ArticleParser.h"
#include "core/CodeSyntaxHighlighter.h"
#include "core/FunctionPlotRenderer.h"
#include "core/MarkmapRenderer.h"
#include "core/MathRenderer.h"
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextLayout>
#include <QTimer>
#include <QTimeLine>
#include <atomic>
#include <memory>
#include <optional>

class QSvgRenderer;
class GraphvizRenderer;
class PlantUmlRenderer;
class PyplotRenderer;

enum BlockProperty {
    ListNumber = QTextFormat::UserProperty,
    QuoteBorder,
    QuoteGroup,
    FigureImage,
    FigureSvgData,
    FigureRect,
    FigureLink,
    FigureTag,
    DiagramId,
    DiagramSize,
    DiagramLightBackdrop,
    DiagramPending,
    DiagramExternalKey,
    DiagramAvailableWidth,
    DiagramMaxWidth,
    DiagramBaseLineHeight,
    DiagramBaseline,
    RawCodeStart,
    TableRowIndex,
    TableColIndex,
    TableAnchor,
    CodeLanguage,
    CodeText,
    CodeLastLineOffset,
    CodeControl,
    CodeLine,
    SourceLine,
    SourceLineOffset,
    HeadingId,
    AnchorTarget,
    TaskChecked,
    MermaidSource,
    MathSource,
    RuleLine,
    AlertBgColor,
    AlertBorderColor,
    StepNumber,
    StepKey,
    StepContinuation,
    FrontMatterToggle,
    FrontMatterBody
};

class ReadingView : public QTextEdit {
    Q_OBJECT
public:
    struct Decoration {
        int start = 0;
        int end = 0;
        QColor underline;
        bool kbd = false;
        bool mark = false;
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
    struct GraphicResult {
        QByteArray png;
        QImage image;
        QString error;
        QSizeF displaySize;
        std::optional<InteractivePlot> interactivePlot;
        QByteArray svg;
    };
    struct AsyncDiagramJob {
        enum class Kind { LayerArch, SimplePlot, FunctionPlot, Flowchart, WaveDrom, Mermaid };
        Kind kind = Kind::LayerArch;
        QString diagramId;
        QString cacheKey;
        QString sourceKey;
        QString text;
        qreal width = 680.0;
        qreal available = 680.0;
        qreal maxDisplayWidth = 680.0;
        qreal lineHeight = 28.0;
        qreal baseline = 20.0;
        qreal dpr = 1.0;
    };
    struct AsyncDiagramOutput {
        int generation = 0;
        QString diagramId;
        QString cacheKey;
        QString sourceKey;
        QString mermaidSource;
        qreal available = 680.0;
        qreal maxDisplayWidth = 680.0;
        qreal lineHeight = 28.0;
        qreal baseline = 20.0;
        GraphicResult result;
    };
    struct TopBlock {
        QString fingerprint;
        int startLine = 0;
        int firstBlockNum = 0;
        int blockCount = 0;
        int headingBlockOffset = -1;
        qreal endMargin = 0;
        bool endHeading = false;
        bool endSingleBreak = false;
        int endList = -1;
        qreal endExtra = 0;
        bool hasTable = false;
        QList<Decoration> localDecorations;
    };
    QList<Decoration> decorations;
    explicit ReadingView(QWidget *parent = nullptr);
    ~ReadingView() override;
    [[nodiscard]] static bool canRender(const QString &source, const ParsedArticle &article, const QString &directory, const QString &notebookRoot);
    void setSource(const QString &source, const QString &directory, bool reset = true, int revision = 0, const QString &notebookRoot = {}, const ParsedArticle *parsed = nullptr);
    struct ReaderSettings {
        QString fontFamily;
        int fontSize;
        double lineHeight;
        int contentWidth;
        [[nodiscard]] QString css() const;
    };
    static ReaderSettings readerSettings(bool printing = false);
    bool preparePrint(const QString &source, const QString &directory, const QString &notebookRoot,
                      const ParsedArticle &article, const QString &anchorPrefix, int width, QString *error);
    void drawPrintPage(QPainter &painter, const QRectF &clip, const QList<QPair<QTextLine, QPointF>> &lines);
    void cancelGraphics();
    [[nodiscard]] bool isRendering() const { return rendering_; }
    [[nodiscard]] int diagramDrawCount() const { return diagramDrawCount_; }
    [[nodiscard]] QString diagramIdAt(const QPoint &pos, QPointF *relative = nullptr) const;
    [[nodiscard]] QByteArray diagramPng(const QString &id) const;

    void applyReaderSettings();
    [[nodiscard]] QVariantMap findText();
    void selectMatch(int start, int end);
    [[nodiscard]] QVariantList headings() const;
    void jumpToHeading(int index);
    void jumpToAnchor(const QString &id);
    void setFolding(bool enabled);
    void expandAll(bool expanded);
    void scrollToLine(int line, bool center);
    int syncLine(bool onlyIfUserScrolled);
    [[nodiscard]] int positionForLine(int line) const;
    [[nodiscard]] int lineForPosition(int position) const;

signals:
    void rendered(int revision);
    void sourceLineChanged(int line);
    void taskToggled(int line, bool checked);
    void localLinkActivated(const QUrl &url);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    struct Point {
        int line = 0;
        int position = 0;
        qreal y = 0;
    };
    struct RenderStyleKey {
        int viewportWidth = 0;
        int widgetWidth = 0;
        bool dark = false;
        bool folding = false;
        QString fontFamily;
        int fontSize = 16;
        double lineHeight = 1.75;
        int contentWidth = 0;
        qreal dpr = 1.0;
        bool operator==(const RenderStyleKey &other) const {
            return viewportWidth == other.viewportWidth && widgetWidth == other.widgetWidth && dark == other.dark
                && folding == other.folding && fontFamily == other.fontFamily && fontSize == other.fontSize
                && qFuzzyCompare(lineHeight, other.lineHeight) && contentWidth == other.contentWidth
                && qFuzzyCompare(dpr, other.dpr);
        }
    };
    struct CachedImage {
        QString version;
        QImage image;
    };
    QList<Point> points_;
    QList<int> searchStarts_;
    QList<QTextBlock> headings_;
    QList<TopBlock> topBlocks_;
    QSet<QString> collapsed_;
    QHash<QString, GraphicResult> plantUml_;
    QHash<QString, GraphicResult> graphviz_;
    QList<GraphicResult> pyplotResults_;
    QHash<QString, GraphicResult> diagramCache_;
    QHash<QString, GraphicResult> lastDiagramBySource_;
    QHash<QString, QList<QList<CodeSyntaxHighlighter::Token>>> syntaxCache_;
    QHash<QString, MathRenderer::Result> inlineMathCache_;
    QFutureWatcher<AsyncDiagramOutput> asyncDiagramWatcher_;
    std::shared_ptr<std::atomic_bool> asyncCancel_;
    int asyncDiagramGen_ = 0;
    qreal maxBlockExtent_ = 200.0;
    QElapsedTimer lastResizeElapsed_;
    QHash<QString, CachedImage> localImageCache_;
    struct CachedMermaidDiagram;
    mutable QHash<QByteArray, std::shared_ptr<QSvgRenderer>> svgRenderers_;
    mutable QHash<QString, std::shared_ptr<CachedMermaidDiagram>> mermaidRenderers_;
    QHash<QString, QByteArray> diagrams_;
    QString matchedFlowId_;
    QImage matchedFlow_;
    int matchedFlowStart_ = 0;
    int matchedFlowEnd_ = 0;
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
    QString pressedMapLink_;
    QString dragPlotId_;
    QString hoverPlotId_;
    QPointF dragStartPos_;
    FunctionPlotRenderer::InteractiveState dragStartState_;
    [[nodiscard]] QString interactivePlotHit(const QPointF &viewportPos, QRectF *boxOut = nullptr) const;
    static bool mapPlotPoint(const InteractivePlot &plot, const QRectF &box, const QPointF &docPos, double &mx, double &my);
    void updateInteractivePlot(const QString &id);
    [[nodiscard]] RenderStyleKey currentStyleKey() const;
    [[nodiscard]] int sourceLineOf(const QTextBlock &block) const;
    bool tryIncrementalPatch(const ParsedArticle &article, const RenderStyleKey &style);
    void rebuildDecorations();
    void rebuildPoints();
    QStringList plantUmlPending_;
    QList<QPair<QString, QString>> graphvizPending_;
    QList<QPair<int, QString>> pyplotPending_;
    QSet<QString> pendingPlantUmlKeys_;
    QSet<QString> pendingGraphvizKeys_;
    QSet<int> pendingPyplotIndices_;
    QList<QPointer<PlantUmlRenderer>> plantUmlRenderers_;
    QList<QPointer<GraphvizRenderer>> graphvizRenderers_;
    QList<QPointer<PyplotRenderer>> pyplotRenderers_;
    std::optional<ParsedArticle> parsedArticle_;
    RenderStyleKey lastStyleKey_;
    bool folding_ = false;
    bool frontMatterExpanded_ = false;
    void reveal(int line);
    void startExternalGraphics();
    void patchDiagramBlock(const QTextBlock &block, const GraphicResult &result, qreal available, qreal maxDisplayWidth,
                           qreal lineHeight, qreal baseline, const QString &mermaidSource = {});
    void patchDiagramById(const QString &diagramId, const GraphicResult &result, qreal available, qreal maxDisplayWidth,
                          qreal lineHeight, qreal baseline, const QString &mermaidSource = {});
    void patchDiagramByExternalKey(const QString &externalKey, const GraphicResult &result);
    void finishRender();
    [[nodiscard]] QRectF taskRect(const QTextBlock &block) const;
    [[nodiscard]] QRectF toggleRect(const QTextBlock &block) const;
    QTimer scrollTimer_;
    QTimer copyTimer_;
    QTimer resizeTimer_;
    int copiedLine_ = -1;
    QString pressedLink_;
    void reflow();
    void paintDecorations(QPainter &painter, qreal visibleTop, qreal visibleBottom);
    QString printPrefix_;
    QString printError_;
    [[nodiscard]] int currentLine() const;
    QString source_;
    QString directory_;
    QString notebookRoot_;
    int anchoredLine_ = -1;
    bool centered_ = false;
    int layoutWidth_ = 0;
    bool layingOut_ = false;
    bool pendingReflow_ = false;
    int renderGeneration_ = 0;
    int renderRevision_ = 0;
    int diagramDrawCount_ = 0;
    bool pendingReset_ = false;
    bool rendering_ = false;
    bool pyplotHadError_ = false;
};
