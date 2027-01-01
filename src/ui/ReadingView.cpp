#include "ReadingView.h"
#include "core/ArticleParser.h"
#include "core/CodeSyntaxHighlighter.h"
#include "core/DiagramRuntime.h"
#include "core/FlowchartRenderer.h"
#include "core/GraphvizRenderer.h"
#include "core/LayerArchRenderer.h"
#include "core/MermaidFlowRenderer.h"
#include "core/MermaidSequenceRenderer.h"
#include "core/MermaidClassRenderer.h"
#include "core/MermaidGanttRenderer.h"
#include "core/MermaidPieRenderer.h"
#include "core/MermaidXYChartRenderer.h"
#include "core/MathRenderer.h"
#include "core/PlantUmlRenderer.h"
#include "core/PlotRenderer.h"
#include "core/PyplotRenderer.h"
#include "core/WaveDromRenderer.h"
#include "Theme.h"
#include "UiStyle.h"
#include <QAbstractButton>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDesktopServices>
#include <QEventLoop>
#include <QFileInfo>
#include <QImageReader>
#include <QCryptographicHash>
#include <QShortcut>
#include <QSvgRenderer>
#include <QCoreApplication>
#include <QDir>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSettings>
#include <QThreadPool>
#include <QtConcurrentMap>
#include <QtConcurrentRun>
#include <QTextBlock>
#include <QTextFrame>
#include <QTextTable>
#include <QTextTableCell>
#include <type_traits>
#include <variant>
#include <QTextObjectInterface>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <gumbo.h>

enum InlineMathProperty {
    InlineMathImage = QTextFormat::UserProperty + 100,
    InlineMathSvgData,
    InlineMathSize,
    InlineMathDescent,
    InlineMathTex,
    InlineImageSize
};
constexpr int inlineMathObjectType = QTextFormat::UserObject + 1;

class InlineMathObject : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    explicit InlineMathObject(QObject *parent = nullptr) : QObject(parent) {}

    QSizeF intrinsicSize(QTextDocument *, int, const QTextFormat &format) override {
        return format.property(InlineMathSize).toSizeF();
    }

    void drawObject(QPainter *painter, const QRectF &rect, QTextDocument *, int, const QTextFormat &format) override {
        const qreal descent = format.doubleProperty(InlineMathDescent);
        const QSizeF size = format.property(InlineMathSize).toSizeF();
        const QRectF target(rect.left(), rect.bottom() - size.height() + descent, size.width(), size.height());
        const auto svgData = format.property(InlineMathSvgData).toByteArray();
        if (!svgData.isEmpty()) {
            QSvgRenderer renderer(svgData);
            if (!renderer.isValid()) return;
            painter->save();
            painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
            renderer.render(painter, target);
            painter->restore();
            return;
        }
        const auto image = format.property(InlineMathImage).value<QImage>();
        if (image.isNull()) return;
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter->drawImage(target, image);
        painter->restore();
    }
};

namespace {
bool isSvgFilePath(const QString &path) {
    return path.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)
        || path.endsWith(QLatin1String(".svgz"), Qt::CaseInsensitive);
}

QSizeF svgNaturalSize(const QByteArray &bytes) {
    QSvgRenderer renderer(bytes);
    if (!renderer.isValid()) return {};
    const QSize def = renderer.defaultSize();
    if (def.width() > 0 && def.height() > 0) return {static_cast<qreal>(def.width()), static_cast<qreal>(def.height())};
    const QSizeF vb = renderer.viewBoxF().size();
    if (vb.width() > 0 && vb.height() > 0) return vb;
    return {};
}
qreal headingScale(int level) {
    switch (level) {
    case 1:
    case 2: return 1.5;
    case 3: return 1.17;
    case 4: return 1.0;
    case 5: return 0.83;
    default: return 0.67;
    }
}

qreal taskBoxSize(const QFont &font) {
    const qreal fmHeight = QFontMetricsF(font).height();
    return qBound(15.0, qMin(qBound(16.0, fmHeight * 0.88, 26.0), fmHeight - 2.0), 24.0);
}

QString localImageVersion(const QString &filePath) {
    const QFileInfo info(filePath);
    if (!info.isFile() || !info.isReadable()) return {};
    return QStringLiteral("%1:%2:%3").arg(info.size())
        .arg(info.lastModified().toMSecsSinceEpoch())
        .arg(info.metadataChangeTime().toMSecsSinceEpoch());
}

QList<int> computeLineStarts(const QString &source) {
    QList<int> starts{0};
    for (int i = 0; i < source.size(); ++i) {
        if (source.at(i) == '\n') starts.append(i + 1);
    }
    return starts;
}

int lineOfOffset(const QList<int> &starts, int offset) {
    return static_cast<int>(std::upper_bound(starts.cbegin(), starts.cend(), offset) - starts.cbegin()) - 1;
}

QPair<QColor, QColor> readingAlertColors(const QString &kind, bool dark) {
    if (kind == "alert-note") return {QColor(dark ? "#1b2e44" : "#ddf4ff"), QColor("#0969da")};
    if (kind == "alert-tip") return {QColor(dark ? "#183226" : "#dafbe1"), QColor("#1a7f37")};
    if (kind == "alert-important") return {QColor(dark ? "#2b2042" : "#fbefff"), QColor("#8250df")};
    if (kind == "alert-warning") return {QColor(dark ? "#362c16" : "#fff8c5"), QColor("#9a6700")};
    if (kind == "alert-caution") return {QColor(dark ? "#3a1f24" : "#ffebe9"), QColor("#cf222e")};
    return {QColor(dark ? "#25364e" : "#eef4ff"), QColor("#3b6fd4")};
}

QString stripHtmlToPlainText(const QString &rawHtml) {
    const QByteArray wrapped = QByteArray("<div>") + rawHtml.toUtf8() + QByteArray("</div>");
    GumboOutput *output = gumbo_parse_with_options(&kGumboDefaultOptions, wrapped.constData(), static_cast<size_t>(wrapped.size()));
    if (!output || !output->root) {
        if (output) gumbo_destroy_output(&kGumboDefaultOptions, output);
        return {};
    }
    QString out;
    QList<const GumboNode *> stack{output->root};
    while (!stack.isEmpty()) {
        const GumboNode *n = stack.takeLast();
        if (!n) continue;
        if (n->type == GUMBO_NODE_TEXT || n->type == GUMBO_NODE_WHITESPACE || n->type == GUMBO_NODE_CDATA) {
            if (n->v.text.text) out += QString::fromUtf8(n->v.text.text);
            continue;
        }
        if (n->type != GUMBO_NODE_ELEMENT && n->type != GUMBO_NODE_DOCUMENT) continue;
        if (n->type == GUMBO_NODE_ELEMENT) {
            const GumboTag tag = n->v.element.tag;
            if (tag == GUMBO_TAG_SCRIPT || tag == GUMBO_TAG_STYLE || tag == GUMBO_TAG_IFRAME) continue;
            if (tag == GUMBO_TAG_BR) {
                out += QChar::LineSeparator;
                continue;
            }
        }
        const GumboVector &kids = (n->type == GUMBO_NODE_DOCUMENT) ? n->v.document.children : n->v.element.children;
        for (unsigned int i = kids.length; i > 0; --i) {
            stack.append(static_cast<const GumboNode *>(kids.data[i - 1]));
        }
    }
    gumbo_destroy_output(&kGumboDefaultOptions, output);
    return out;
}
} // namespace

// Keep padding out of the selected text. Letter spacing adds space after the grapheme.
static void padAfter(QTextCursor cursor) {
    if (!cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor)) return;
    QTextCharFormat padding;
    padding.setFontLetterSpacingType(QFont::AbsoluteSpacing);
    padding.setFontLetterSpacing(4);
    cursor.mergeCharFormat(padding);
}

class ImageViewer : public QAbstractButton {
public:
    ImageViewer(QWidget *parent, QImage image, const QSizeF &size, QByteArray svgData = {}, bool lightBackdrop = false)
        : QAbstractButton(parent), image_(std::move(image)), svgData_(std::move(svgData)), size_(size), lightBackdrop_(lightBackdrop) {
        setGeometry(parent->rect());
        setAttribute(Qt::WA_DeleteOnClose);
        setCursor(Qt::PointingHandCursor);
        connect(this, &QAbstractButton::clicked, this, &QWidget::close);
        auto *escape = new QShortcut(Qt::Key_Escape, this);
        escape->setContext(Qt::WidgetShortcut);
        connect(escape, &QShortcut::activated, this, &QWidget::close);
        show();
        setFocus();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(0, 0, 0, 187));
        const qreal fitScale = qMin(width() * .95 / qMax(1.0, size_.width()), height() * .9 / qMax(1.0, size_.height()));
        const auto scale = svgData_.isEmpty() ? qMin(1., fitScale) : qMin(fitScale, qMax(1., qMin(4., fitScale)));
        QRectF box(QPointF(), size_ * scale);
        box.moveCenter(QPointF(width() / 2., height() / 2. - 3.5));
        const QColor backdrop = (Theme::isDark() && !lightBackdrop_) ? Theme::color("window") : QColor(lightBackdrop_ && Theme::isDark() ? "#f8fafc" : "#ffffff");
        painter.fillRect(box.adjusted(-10, -10, 10, 17), backdrop);
        if (!svgData_.isEmpty()) {
            QSvgRenderer renderer(svgData_);
            if (renderer.isValid()) {
                painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
                renderer.render(&painter, box);
                return;
            }
        }
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(box, image_);
    }

private:
    QImage image_;
    QByteArray svgData_;
    QSizeF size_;
    bool lightBackdrop_ = false;
};

static QRectF copyRect(const QRectF &rect, const QFont &font, const QString &text, bool toolbar) {
    const auto width = QFontMetricsF(font).horizontalAdvance(text) + (toolbar ? 18 : font.pixelSize() * 1.1 + 2);
    return {rect.right() - width - (toolbar ? 8 : 10), rect.y() + (toolbar ? 10 : .75 * font.pixelSize()),
            width, toolbar ? 21 : font.pixelSize() * 1.8 + 2};
}

static void paintCodePanel(QPainter &painter, const QRectF &rect, qreal header, const QString &language, const QFont &font, bool copied, bool printing) {
    const bool dark = Theme::isDark();
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    QPainterPath path;
    path.addRoundedRect(rect, 8, 8);
    painter.save();
    painter.setClipPath(path, Qt::IntersectClip);
    painter.fillRect(rect, QColor(dark ? "#21262d" : "#f8fafc"));
    painter.fillRect(QRectF(rect.topLeft(), QSizeF(rect.width(), header)), QColor(dark ? "#1b2028" : "#eff3f8"));
    painter.setPen(QPen(QColor(dark ? "#30363d" : "#e2e8f0"), 1.0));
    painter.drawLine(QPointF(rect.left(), rect.top() + header), QPointF(rect.right(), rect.top() + header));
    const int size = font.pixelSize();
    int x = 14;
    painter.setPen(Qt::NoPen);
    for (const auto *color : {"#fc625d", "#fdbc40", "#35cd4b"}) {
        painter.setBrush(QColor(color));
        painter.drawEllipse(QRectF(rect.x() + x, rect.y() + (header - 11.0) / 2.0, 11, 11));
        x += 19;
    }
    if (!language.isEmpty()) {
        auto label = font;
        label.setFamily("Liberation Mono");
        label.setPixelSize(qMax(11, qRound(size * .72)));
        label.setBold(true);
        label.setLetterSpacing(QFont::AbsoluteSpacing, label.pixelSize() * .06);
        painter.setFont(label);
        painter.setPen(QColor(dark ? "#8b949e" : "#64748b"));
        painter.drawText(QRectF(rect.x(), rect.y(), rect.width(), header), Qt::AlignCenter, language.toUpper());
    }
    if (!printing) {
        // Render only the single active copy button matching click hit-testing (no double-drawn overlap).
        const bool toolbar = !language.isEmpty();
        const auto copy = toolbar ? (copied ? QStringLiteral("Copied!") : QStringLiteral("Copy"))
                                  : (copied ? QCoreApplication::translate("Web", "已复制") : QCoreApplication::translate("Web", "复制"));
        auto btnFont = font;
        if (toolbar) {
            btnFont.setFamily("Arial");
            btnFont.setPixelSize(12);
        } else {
            btnFont.setPixelSize(qRound(size * .75));
        }
        painter.setFont(btnFont);
        const auto button = copyRect(rect, btnFont, copy, toolbar);
        painter.setPen(QPen(QColor(copied ? (dark ? "#3fb950" : "#16a34a") : (dark ? "#3b434f" : "#cbd5e1")), 1.0));
        painter.setBrush(QColor(dark ? "#262c36" : "#ffffff"));
        painter.drawRoundedRect(button.adjusted(.5, .5, -.5, -.5), 5, 5);
        painter.setPen(QColor(copied ? (dark ? "#3fb950" : "#15803d") : (dark ? "#c9d1d9" : "#475569")));
        painter.drawText(button, Qt::AlignCenter, copy);
    }
    painter.restore();

    // Subtle crisp outer border.
    painter.setPen(QPen(QColor(dark ? "#30363d" : "#dde3ec"), 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);
    painter.restore();
}

ReadingView::ReadingView(QWidget *parent) : QTextEdit(parent) {
    setObjectName("readingView");
    setFrameShape(QFrame::NoFrame);
    setReadOnly(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setLineWrapMode(QTextEdit::FixedPixelWidth);
    document()->documentLayout()->registerHandler(inlineMathObjectType, new InlineMathObject(this));
    folding_ = QSettings().value("reader/headingFolding", false).toBool();
    mapAnimation_.setEasingCurve(QEasingCurve::InOutCubic);
    mapAnimation_.setUpdateInterval(16);
    connect(&mapAnimation_, &QTimeLine::valueChanged, viewport(), qOverload<>(&QWidget::update));
    connect(&mapAnimation_, &QTimeLine::finished, this, [this] { previousMap_.reset(); });
    copyTimer_.setSingleShot(true);
    connect(&copyTimer_, &QTimer::timeout, this, [this] {
        copiedLine_ = -1;
        viewport()->update();
    });
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(32);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
        if (layingOut_ || rendering_ || source_.isEmpty()) return;
        if (QApplication::mouseButtons() != Qt::NoButton && lastResizeElapsed_.isValid() && lastResizeElapsed_.elapsed() < 220) {
            resizeTimer_.start(120);
            return;
        }
        if (!isVisible()) {
            pendingReflow_ = true;
            return;
        }
        pendingReflow_ = false;
        QScopedValueRollback guard(layingOut_, true);
        if (viewport()->width() != layoutWidth_) reflow();
        if (anchoredLine_ >= 0) scrollToLine(anchoredLine_, centered_);
    });
    connect(&asyncDiagramWatcher_, &QFutureWatcher<AsyncDiagramOutput>::resultReadyAt, this, [this](int index) {
        const auto out = asyncDiagramWatcher_.resultAt(index);
        if (out.generation != asyncDiagramGen_ || source_.isEmpty()) return;
        ++diagramDrawCount_;
        diagramCache_.insert(out.cacheKey, out.result);
        if (!out.sourceKey.isEmpty() && out.result.error.isEmpty() && !out.result.image.isNull()) {
            lastDiagramBySource_.insert(out.sourceKey, out.result);
        }
        if (!isVisible()) {
            pendingReflow_ = true;
            return;
        }
        if (resizeTimer_.isActive()) return;
        if (!out.result.error.isEmpty() || out.result.image.isNull()) {
            reflow();
            return;
        }
        if (!out.diagramId.isEmpty()) {
            patchDiagramById(out.diagramId, out.result, out.available, out.maxDisplayWidth,
                             out.lineHeight, out.baseline, out.mermaidSource);
        }
    });
    scrollTimer_.setSingleShot(true);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (layingOut_) return;
        anchoredLine_ = -1;
        scrollTimer_.start(80);
    });
    connect(&scrollTimer_, &QTimer::timeout, this, [this] { emit sourceLineChanged(currentLine()); });
    verticalScrollBar()->setStyleSheet("QScrollBar:vertical { width: 8px; }");
}

ReadingView::~ReadingView() {
    asyncDiagramWatcher_.disconnect(this);
    if (asyncCancel_) asyncCancel_->store(true, std::memory_order_relaxed);
    if (asyncDiagramWatcher_.isRunning()) asyncDiagramWatcher_.waitForFinished();
    cancelGraphics();
}

void ReadingView::cancelGraphics() {
    ++renderGeneration_;
    ++asyncDiagramGen_;
    if (asyncCancel_) asyncCancel_->store(true, std::memory_order_relaxed);
    asyncDiagramWatcher_.setFuture({});
    rendering_ = false;
    plantUmlPending_.clear();
    graphvizPending_.clear();
    pyplotPending_.clear();
    pendingPlantUmlKeys_.clear();
    pendingGraphvizKeys_.clear();
    pendingPyplotIndices_.clear();
    for (const auto &ptr : std::as_const(plantUmlRenderers_)) {
        if (!ptr) continue;
        auto *renderer = ptr.data();
        renderer->disconnect(this);
        renderer->cancel();
        // kill() is asynchronous. Retire the renderer after QProcess has reaped the child.
        if (renderer->isRunning()) {
            renderer->setParent(nullptr);
            connect(renderer, &PlantUmlRenderer::finished, renderer, &QObject::deleteLater);
        } else {
            renderer->deleteLater();
        }
    }
    plantUmlRenderers_.clear();
    for (const auto &ptr : std::as_const(graphvizRenderers_)) {
        if (!ptr) continue;
        auto *renderer = ptr.data();
        renderer->disconnect(this);
        renderer->cancel();
        if (renderer->isRunning()) {
            renderer->setParent(nullptr);
            connect(renderer, &GraphvizRenderer::finished, renderer, &QObject::deleteLater);
        } else {
            renderer->deleteLater();
        }
    }
    graphvizRenderers_.clear();
    for (const auto &ptr : std::as_const(pyplotRenderers_)) {
        if (!ptr) continue;
        auto *renderer = ptr.data();
        renderer->disconnect(this);
        renderer->cancel();
        renderer->deleteLater();
    }
    pyplotRenderers_.clear();
}

bool ReadingView::canRender(const QString &, const ParsedArticle &, const QString &, const QString &) {
    return true;
}

struct ReadingView::CachedMermaidDiagram {
    std::variant<std::monostate, MermaidFlowRenderer, MermaidSequenceRenderer, MermaidClassRenderer,
                 MermaidGanttRenderer, MermaidPieRenderer, MermaidXYChartRenderer> renderer;

    [[nodiscard]] bool isValid() const { return !std::holds_alternative<std::monostate>(renderer); }
    void paint(QPainter &painter, const QRectF &box, int start, int end) const {
        std::visit([&](const auto &r) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(r)>, std::monostate>) {
                r.paint(painter, box, start, end);
            }
        }, renderer);
    }
};

void ReadingView::setSource(const QString &source, const QString &directory, bool reset, int revision, const QString &notebookRoot, const ParsedArticle *parsed) {
    cancelGraphics();
    anchoredLine_ = -1;
    copiedLine_ = -1;
    pressedLink_.clear();
    matchedFlowId_.clear();
    matchedFlow_ = {};
    matchedFlowStart_ = 0;
    matchedFlowEnd_ = 0;
    mapAnimation_.stop();
    previousMap_.reset();
    dragMapId_.clear();
    dragPlotId_.clear();
    hoverPlotId_.clear();
    if (reset) {
        collapsed_.clear();
        interactivePlots_.clear();
        topBlocks_.clear();
        diagramCache_.clear();
        lastDiagramBySource_.clear();
        syntaxCache_.clear();
        inlineMathCache_.clear();
        localImageCache_.clear();
        svgRenderers_.clear();
        mermaidRenderers_.clear();
        searchStarts_.clear();
        frontMatterExpanded_ = false;
    }
    source_ = source;
    directory_ = directory;
    notebookRoot_ = notebookRoot;
    renderRevision_ = revision;
    pendingReset_ = reset;
    const auto previousPlantUml = reset ? QHash<QString, GraphicResult>{} : plantUml_;
    plantUml_.clear();
    const auto previousGraphviz = reset ? QHash<QString, GraphicResult>{} : graphviz_;
    graphviz_.clear();
    pyplotResults_.clear();
    pyplotHadError_ = false;
    scrollTimer_.stop();
    resizeTimer_.stop();
    pendingReflow_ = false;
    // Footnotes are appended outside the incrementally patched body.
    if (parsedArticle_ && !parsedArticle_->footnotes.isEmpty()) topBlocks_.clear();
    parsedArticle_ = parsed ? *parsed : parseArticleMarkdown(source_);
    const auto &article = *parsedArticle_;
    QSet<QString> queuedGraphviz;
    const auto previousMaps = std::move(maps_);
    maps_.clear();
    int diagramIndex = 0;
    for (const auto &node : article.nodes) {
        if (node.type == CMARK_NODE_CODE_BLOCK) ++diagramIndex;
        if (node.isMarkmap()) {
            MarkmapRenderer map(node.text);
            if (map.isValid()) {
                const auto id = QStringLiteral("diagram-%1").arg(diagramIndex);
                const auto previous = previousMaps.constFind(id);
                if (!reset && previous != previousMaps.cend() && previous->source == node.text)
                    maps_.insert(id, previous.value());
                else
                    maps_.insert(id, {node.text, std::move(map), {}});
            }
        }
        if (node.isPlantUml()) {
            if (!plantUml_.contains(node.text)) {
                if (const auto prev = previousPlantUml.constFind(node.text); prev != previousPlantUml.cend()) {
                    plantUml_.insert(node.text, prev.value());
                } else if (const auto cachedSvg = PlantUmlRenderer::cachedSvg(node.text); !cachedSvg.isEmpty()) {
                    const auto raster = PlantUmlRenderer::rasterizeSvg(cachedSvg, 2.0, 1.0, false);
                    if (!raster.image.isNull()) {
                        plantUml_.insert(node.text, {raster.png, raster.image, {}, raster.displaySize, {}, cachedSvg});
                    }
                }
            }
            if (!plantUml_.contains(node.text) && !pendingPlantUmlKeys_.contains(node.text)) {
                pendingPlantUmlKeys_.insert(node.text);
                plantUmlPending_.append(node.text);
            }
        } else if (node.isGraphviz()) {
            const auto key = GraphvizRenderer::engineForLanguage(node.language) + '\n' + node.text;
            if (!graphviz_.contains(key)) {
                if (const auto cached = previousGraphviz.constFind(key); cached != previousGraphviz.cend()) {
                    graphviz_.insert(key, cached.value());
                } else if (const auto cachedSvg = GraphvizRenderer::cachedSvg(node.text, node.language); !cachedSvg.isEmpty()) {
                    const auto raster = GraphvizRenderer::rasterizeSvg(cachedSvg, 2.0, 1.0, false);
                    if (!raster.image.isNull()) {
                        graphviz_.insert(key, {raster.png, raster.image, {}, raster.displaySize, {}, GraphvizRenderer::normalizeSvg(cachedSvg)});
                    }
                }
            }
            if (!graphviz_.contains(key) && !queuedGraphviz.contains(key)) {
                queuedGraphviz.insert(key);
                pendingGraphvizKeys_.insert(key);
                graphvizPending_.append({node.language, node.text});
            }
        } else if (node.isPyplot()) {
            const int pyIdx = static_cast<int>(pyplotResults_.size());
            if (PyplotEnvironment::executionError(notebookRoot_, directory_).isEmpty()) {
                if (const auto cachedPng = PyplotRenderer::cachedPng(node.text, notebookRoot_, directory_); !cachedPng.isEmpty()) {
                    const QImage img = QImage::fromData(cachedPng, "PNG");
                    if (!img.isNull()) {
                        pyplotResults_.append({cachedPng, img, {}, QSizeF(img.size())});
                        continue;
                    }
                }
                pyplotResults_.append(GraphicResult{});
                pendingPyplotIndices_.insert(pyIdx);
                pyplotPending_.append({pyIdx, node.text});
            } else {
                pyplotResults_.append({{}, {}, QStringLiteral("DISABLED"), {}});
            }
        }
    }
    finishRender();
    QTimer::singleShot(0, this, [this, generation = renderGeneration_, revision] {
        if (generation == renderGeneration_) emit rendered(revision);
    });
    startExternalGraphics();
}

void ReadingView::patchDiagramBlock(const QTextBlock &block, const GraphicResult &result, qreal available, qreal maxDisplayWidth,
                                    qreal lineHeight, qreal baseline, const QString &mermaidSource) {
    QScopedValueRollback guard(layingOut_, true);
    int scroll = verticalScrollBar()->value();
    const qreal oldTop = document()->documentLayout()->blockBoundingRect(block).top();
    const qreal oldHeight = block.blockFormat().lineHeight();
    const auto &image = result.image;
    const QSizeF natural = result.displaySize.isValid() ? result.displaySize : QSizeF(image.size());
    const qreal ratio = natural.width() / qMax(1.0, natural.height());
    const qreal width = qMin(natural.width(), maxDisplayWidth);
    const qreal height = width / ratio;
    const qreal offset = qMax(0.0, baseline - height);
    const qreal newLineHeight = offset + height + lineHeight - baseline;
    auto updated = block.blockFormat();
    const auto id = updated.stringProperty(DiagramId);
    updated.clearProperty(DiagramPending);
    updated.setProperty(DiagramSize, natural);
    updated.setProperty(FigureImage, image);
    if (!result.svg.isEmpty()) updated.setProperty(FigureSvgData, result.svg);
    if (!mermaidSource.isEmpty()) updated.setProperty(MermaidSource, mermaidSource);
    updated.setProperty(FigureRect, QRectF(qMax(0.0, (available - width) / 2.0), offset, width, height));
    updated.setLineHeight(newLineHeight, QTextBlockFormat::FixedHeight);
    QTextCursor editCursor(document());
    editCursor.setPosition(block.position());
    editCursor.setBlockFormat(updated);
    if (!id.isEmpty()) {
        if (!result.png.isEmpty()) diagrams_.insert(id, result.png);
        else diagrams_.remove(id);
        if (result.interactivePlot) {
            interactivePlots_.insert(id, *result.interactivePlot);
            viewport()->setMouseTracking(true);
        }
    }
    if (oldTop < scroll) scroll += qRound(newLineHeight - oldHeight);
    rebuildPoints();
    verticalScrollBar()->setValue(qMax(0, scroll));
    if (anchoredLine_ >= 0) scrollToLine(anchoredLine_, centered_);
    viewport()->update();
}

void ReadingView::patchDiagramById(const QString &diagramId, const GraphicResult &result, qreal available, qreal maxDisplayWidth,
                                   qreal lineHeight, qreal baseline, const QString &mermaidSource) {
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().stringProperty(DiagramId) == diagramId) {
            patchDiagramBlock(block, result, available, maxDisplayWidth, lineHeight, baseline, mermaidSource);
            return;
        }
    }
}

void ReadingView::patchDiagramByExternalKey(const QString &externalKey, const GraphicResult &result) {
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        const auto style = block.blockFormat();
        if (style.stringProperty(DiagramExternalKey) != externalKey) continue;
        const qreal available = style.doubleProperty(DiagramAvailableWidth);
        const qreal maxW = style.doubleProperty(DiagramMaxWidth);
        const qreal lineH = style.doubleProperty(DiagramBaseLineHeight);
        const qreal baseline = style.doubleProperty(DiagramBaseline);
        patchDiagramBlock(block, result, available > 0 ? available : layoutWidth_,
                          maxW > 0 ? maxW : layoutWidth_, lineH > 0 ? lineH : 28.0, baseline > 0 ? baseline : 20.0);
    }
}

void ReadingView::startExternalGraphics() {
    const int generation = renderGeneration_;
    const auto plantUmls = std::move(plantUmlPending_);
    plantUmlPending_.clear();
    for (const auto &source : plantUmls) {
        auto *renderer = new PlantUmlRenderer(this);
        plantUmlRenderers_.append(renderer);
        connect(renderer, &PlantUmlRenderer::finished, this, [this, renderer, generation, source](const QByteArray &svg, const QString &error) {
            plantUmlRenderers_.removeOne(renderer);
            renderer->deleteLater();
            if (generation != renderGeneration_) return;
            pendingPlantUmlKeys_.remove(source);
            GraphicResult result{{}, {}, error, {}};
            if (result.error.isEmpty()) {
                const auto raster = PlantUmlRenderer::rasterizeSvg(svg, 2.0, 1.0, false);
                if (raster.image.isNull()) {
                    result.error = QCoreApplication::translate("Web", "PlantUML 图片无效。");
                } else {
                    result.png = raster.png;
                    result.image = raster.image;
                    result.displaySize = raster.displaySize;
                    result.svg = svg;
                }
            }
            plantUml_.insert(source, result);
            if (!isVisible()) {
                pendingReflow_ = true;
                return;
            }
            if (result.error.isEmpty() && !result.image.isNull()) {
                patchDiagramByExternalKey(QStringLiteral("puml:") + source, result);
            } else {
                reflow();
            }
        });
        renderer->render(source);
    }
    const auto graphvizItems = std::move(graphvizPending_);
    graphvizPending_.clear();
    for (const auto &[language, source] : graphvizItems) {
        const auto key = GraphvizRenderer::engineForLanguage(language) + '\n' + source;
        auto *renderer = new GraphvizRenderer(this);
        graphvizRenderers_.append(renderer);
        connect(renderer, &GraphvizRenderer::finished, this, [this, renderer, generation, key](const QByteArray &svg, const QString &error) {
            graphvizRenderers_.removeOne(renderer);
            renderer->deleteLater();
            if (generation != renderGeneration_) return;
            pendingGraphvizKeys_.remove(key);
            GraphicResult result{{}, {}, error, {}};
            if (result.error.isEmpty()) {
                const auto raster = GraphvizRenderer::rasterizeSvg(svg, 2.0, 1.0, false);
                if (raster.image.isNull()) {
                    result.error = QCoreApplication::translate("GraphvizRenderer", "未生成有效 SVG 图像。");
                } else {
                    result.png = raster.png;
                    result.image = raster.image;
                    result.displaySize = raster.displaySize;
                    result.svg = GraphvizRenderer::normalizeSvg(svg);
                }
            }
            graphviz_.insert(key, result);
            if (!isVisible()) {
                pendingReflow_ = true;
                return;
            }
            if (result.error.isEmpty() && !result.image.isNull()) {
                patchDiagramByExternalKey(QStringLiteral("gv:") + key, result);
            } else {
                reflow();
            }
        });
        renderer->render(source, language);
    }
    const auto pyplotItems = std::move(pyplotPending_);
    pyplotPending_.clear();
    for (const auto &[pyIdx, source] : pyplotItems) {
        auto *renderer = new PyplotRenderer(this);
        pyplotRenderers_.append(renderer);
        connect(renderer, &PyplotRenderer::finished, this, [this, renderer, generation, pyIdx](const QByteArray &png, const QString &error) {
            pyplotRenderers_.removeOne(renderer);
            renderer->deleteLater();
            if (generation != renderGeneration_) return;
            pendingPyplotIndices_.remove(pyIdx);
            GraphicResult result{png, {}, error, {}};
            if (result.error.isEmpty()) {
                result.image = QImage::fromData(png, "PNG");
                if (result.image.isNull()) result.error = QCoreApplication::translate("Web", "PlantUML 图片无效。");
                else result.displaySize = QSizeF(result.image.size());
            }
            if (!result.error.isEmpty()) pyplotHadError_ = true;
            if (pyIdx >= 0 && pyIdx < pyplotResults_.size()) pyplotResults_[pyIdx] = result;
            if (!isVisible()) {
                pendingReflow_ = true;
                return;
            }
            if (result.error.isEmpty() && !result.image.isNull()) {
                patchDiagramByExternalKey(QStringLiteral("py:%1").arg(pyIdx), result);
            } else {
                reflow();
            }
        });
        QTimer::singleShot(0, renderer, [this, renderer, generation, source, root = notebookRoot_, dir = directory_] {
            if (generation != renderGeneration_ || !pyplotRenderers_.contains(renderer)) return;
            renderer->render(source, root, dir, true);
        });
    }
}

QString ReadingView::ReaderSettings::css() const {
    auto family = fontFamily;
    family.replace('\\', "\\\\").replace('"', "\\\"").replace('<', "\\3c ").replace('&', "\\26 ");
    return QStringLiteral(R"(font: %1px/%2 "%3", "Noto Color Emoji", sans-serif; max-width: %4;)")
        .arg(QString::number(fontSize), QString::number(lineHeight), family,
             contentWidth > 0 ? QString::number(contentWidth) + "px" : QStringLiteral("none"));
}

ReadingView::ReaderSettings ReadingView::readerSettings(bool printing) {
    QSettings settings;
    settings.beginGroup("reader");
    auto family = settings.value("fontFamily").toString();
    // Qt 6.4 maps common Chinese characters to radicals when embedding CFF fonts.
    if (printing && family.isEmpty() && QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
        && QFontDatabase::hasFamily("WenQuanYi Micro Hei")) family = "WenQuanYi Micro Hei";
    return {family.isEmpty() ? defaultUiFontFamily() : family,
            settings.value("fontSize", 16).toInt(),
            settings.value("lineHeight", 1.75).toDouble(),
            settings.value("contentWidth", 0).toInt()};
}

ReadingView::RenderStyleKey ReadingView::currentStyleKey() const {
    const auto settings = readerSettings();
    return {viewport()->width(), width(), Theme::isDark(), folding_, settings.fontFamily,
            settings.fontSize, settings.lineHeight, settings.contentWidth, devicePixelRatioF()};
}

int ReadingView::sourceLineOf(const QTextBlock &block) const {
    const auto style = block.blockFormat();
    if (!topBlocks_.isEmpty() && style.hasProperty(SourceLineOffset)) {
        const int num = block.blockNumber();
        const auto it = std::upper_bound(topBlocks_.cbegin(), topBlocks_.cend(), num,
                                         [](int value, const TopBlock &tb) { return value < tb.firstBlockNum; });
        if (it != topBlocks_.cbegin()) return (it - 1)->startLine + style.intProperty(SourceLineOffset);
    }
    return style.intProperty(SourceLine);
}

void ReadingView::finishRender() {
    if (pendingReset_) {
        moveCursor(QTextCursor::Start);
        verticalScrollBar()->setValue(0);
    }
    const auto style = currentStyleKey();
    if (!pendingReset_ && parsedArticle_ && tryIncrementalPatch(*parsedArticle_, style)) return;
    reflow();
}

QString ReadingView::diagramIdAt(const QPoint &pos, QPointF *relative) const {
    const QPointF point = pos + QPointF(0, verticalScrollBar()->value());
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) continue;
        const auto style = block.blockFormat();
        if (!style.hasProperty(DiagramId)) continue;
        const auto rect = document()->documentLayout()->blockBoundingRect(block);
        const QRectF area(rect.topLeft(), QSizeF(rect.width(), qMax(rect.height(), style.lineHeight())));
        if (area.contains(point)) {
            if (relative) *relative = point - rect.topLeft() - style.property(FigureRect).toRectF().topLeft();
            return style.stringProperty(DiagramId);
        }
    }
    return {};
}

QByteArray ReadingView::diagramPng(const QString &id) const {
    const auto it = maps_.constFind(id);
    if (it == maps_.cend()) {
        auto existing = diagrams_.value(id);
        if (!existing.isEmpty()) return existing;
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            if (style.stringProperty(DiagramId) != id || !style.hasProperty(FigureImage)) continue;
            const auto image = style.property(FigureImage).value<QImage>();
            if (image.isNull()) break;
            QBuffer buffer;
            image.save(&buffer, "PNG");
            return buffer.data();
        }
        return {};
    }
    QImage image(qCeil(it->size.width()) * 2, qCeil(it->size.height()) * 2, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.scale(2, 2);
    it->map.paintView(painter, QRectF(QPointF(), it->size));
    painter.end();
    QBuffer buffer;
    image.save(&buffer, "PNG");
    return buffer.data();
}

void ReadingView::applyReaderSettings() {
    if (points_.isEmpty() || rendering_) {
        viewport()->update();
        return;
    }
    const int line = currentLine();
    reflow();
    scrollToLine(line, false);
}

void ReadingView::contextMenuEvent(QContextMenuEvent *event) {
    emit customContextMenuRequested(event->pos());
    event->accept();
}

void ReadingView::resizeEvent(QResizeEvent *event) {
    const bool resize = !layingOut_ && !rendering_ && !source_.isEmpty();
    QScopedValueRollback guard(layingOut_, true);
    QTextEdit::resizeEvent(event);
    if (auto *viewer = viewport()->findChild<QAbstractButton *>()) viewer->setGeometry(viewport()->rect());
    if (!resize) return;
    if (viewport()->width() != layoutWidth_) {
        lastResizeElapsed_.restart();
        if (!isVisible()) {
            pendingReflow_ = true;
        } else {
            resizeTimer_.start(QApplication::mouseButtons() != Qt::NoButton ? 120 : 32);
        }
        return;
    }
    if (anchoredLine_ >= 0 && !resizeTimer_.isActive()) scrollToLine(anchoredLine_, centered_);
}

void ReadingView::showEvent(QShowEvent *event) {
    QTextEdit::showEvent(event);
    if (pendingReflow_ && !layingOut_ && !rendering_ && !source_.isEmpty() && viewport()->width() != layoutWidth_) {
        pendingReflow_ = false;
        resizeTimer_.stop();
        QScopedValueRollback guard(layingOut_, true);
        reflow();
        if (anchoredLine_ >= 0) scrollToLine(anchoredLine_, centered_);
    }
}

static qreal codePanelBottom(const QTextBlock &block, const QTextBlockFormat &style) {
    // A source line can span several visual lines, including on the last row.
    const auto *doc = block.document();
    const auto last = doc->findBlockByNumber(block.blockNumber() + style.intProperty(CodeLastLineOffset));
    const auto rect = doc->documentLayout()->blockBoundingRect(last);
    return rect.top() + last.layout()->lineCount() * last.blockFormat().lineHeight() + 16;
}

bool ReadingView::preparePrint(const QString &source, const QString &directory, const QString &notebookRoot,
                               const ParsedArticle &article, const QString &anchorPrefix, int width, QString *error) {
    printPrefix_ = anchorPrefix;
    folding_ = false;
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    resize(width, height());
    viewport()->resize(size());
    setSource(source, directory, true, 0, notebookRoot, &article);

    // Built-in diagrams render synchronously for print. External processes finish
    // asynchronously and defer layout while this view is hidden.
    QEventLoop loop;
    const auto finished = [&] {
        if (plantUmlRenderers_.isEmpty() && graphvizRenderers_.isEmpty() && pyplotRenderers_.isEmpty()) loop.quit();
    };
    for (const auto &renderer : std::as_const(plantUmlRenderers_)) connect(renderer, &PlantUmlRenderer::finished, &loop, finished);
    for (const auto &renderer : std::as_const(graphvizRenderers_)) connect(renderer, &GraphvizRenderer::finished, &loop, finished);
    for (const auto &renderer : std::as_const(pyplotRenderers_)) connect(renderer, &PyplotRenderer::finished, &loop, finished);
    if (!plantUmlRenderers_.isEmpty() || !graphvizRenderers_.isEmpty() || !pyplotRenderers_.isEmpty())
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (pendingReflow_) reflow();
    *error = printError_ == "DISABLED" ? PyplotEnvironment::executionError(notebookRoot, directory) : printError_;
    return error->isEmpty();
}

void ReadingView::drawPrintPage(QPainter &painter, const QRectF &clip, const QList<QPair<QTextLine, QPointF>> &lines) {
    painter.save();
    painter.setClipRect(clip);
    paintDecorations(painter, clip.top(), clip.bottom());
    // Drawing a clipped QTextDocument also embeds text from adjacent pages.
    painter.setPen(palette().text().color());
    for (const auto &[line, origin] : lines) line.draw(&painter, origin);
    painter.restore();
}

void ReadingView::paintEvent(QPaintEvent *event) {
    QPainter painter(viewport());
    painter.fillRect(event->rect(), Theme::color("window"));
    painter.translate(0, -verticalScrollBar()->value());
    const auto top = verticalScrollBar()->value();
    paintDecorations(painter, top - 40, top + viewport()->height() + 40);
    painter.end();
    QTextEdit::paintEvent(event);
}

void ReadingView::paintDecorations(QPainter &painter, qreal visibleTop, qreal visibleBottom) {
    painter.setFont(document()->defaultFont());
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor code(Theme::isDark() ? "#2b313a" : "#f1f5f9");
    const QColor codeBorder(Theme::isDark() ? "#3f4854" : "#e2e8f0");
    const QColor markBg(Theme::isDark() ? QColor(180, 130, 10, 120) : QColor(254, 240, 138, 200));
    const QColor kbdBg(Theme::isDark() ? "#2d333b" : "#f6f8fa");
    const QColor kbdBorder(Theme::isDark() ? "#545d68" : "#d0d7de");
    const qreal scale = devicePixelRatioF();
    auto snap = [scale](qreal value) { return qRound(value * scale) / scale; };
    for (auto [start, end, underline, isKbd, isMark] : decorations) {
        const auto block = document()->findBlock(start);
        if (!block.isVisible()) continue;
        const auto blockRect = document()->documentLayout()->blockBoundingRect(block);
        if (blockRect.top() > visibleBottom) continue;
        const auto blkStyle = block.blockFormat();
        const auto blkHeight = blkStyle.hasProperty(TableRowIndex)
            ? blockRect.height()
            : (block.layout() ? block.layout()->lineCount() * blkStyle.lineHeight() : blockRect.height());
        if (qMax(blockRect.bottom(), blockRect.top() + blkHeight) < visibleTop) continue;
        const auto origin = blockRect.topLeft();
        start -= block.position();
        end -= block.position();
        auto *layout = block.layout();
        if (end <= start || !layout || layout->lineCount() == 0) continue;
        const int last = layout->lineForTextPosition(end - 1).lineNumber();
        for (int i = layout->lineForTextPosition(start).lineNumber(); i <= last; ++i) {
            const auto line = layout->lineAt(i);
            const int from = qMax(start, line.textStart());
            int to = qMin(end, line.textStart() + line.textLength());
            while (to > from && block.text().at(to - 1).isSpace()) --to;
            if (to <= from) continue;
            if (underline.isValid()) {
                const auto left = line.cursorToX(from);
                const auto baseline = line.y() + line.ascent();
                painter.fillRect(QRectF(origin + QPointF(left, qRound(baseline) + 1), QSizeF(line.cursorToX(to) - left, 1)), underline);
                continue;
            }
            const auto runs = line.glyphRuns(from, to - from);
            if (runs.isEmpty()) continue;
            const auto face = runs.first().rawFont();
            if (isMark) {
                const auto left = line.cursorToX(from) - (start == from ? 2.0 : 0.0);
                const auto right = line.cursorToX(to) + (end == to ? 2.0 : 0.0);
                const auto top = line.y() + line.ascent() - face.ascent() - 1.0;
                const QRectF rect(QPointF(snap(origin.x() + left), snap(origin.y() + top)),
                                  QPointF(snap(origin.x() + right), snap(origin.y() + top + face.ascent() + face.descent() + 2.0)));
                QPainterPath path;
                path.addRoundedRect(rect, 3.5, 3.5);
                painter.fillPath(path, markBg);
                continue;
            }
            const qreal hPad = isKbd ? 5.0 : 4.0;
            const auto left = line.cursorToX(from) - (start == from ? hPad : 0);
            const auto right = line.cursorToX(to) + (isKbd && end == to ? 1.0 : 0.0);
            const auto top = line.y() + line.ascent() - face.ascent() - 2;
            const QRectF rect(QPointF(snap(origin.x() + left), snap(origin.y() + top)),
                              QPointF(snap(origin.x() + right), snap(origin.y() + top + face.ascent() + face.descent() + 4)));
            if (isKbd) {
                painter.save();
                painter.setBrush(kbdBg);
                painter.setPen(QPen(kbdBorder, 1.0));
                painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
                painter.setPen(QPen(kbdBorder.darker(Theme::isDark() ? 130 : 115), 1.0));
                painter.drawLine(QPointF(rect.left() + 3, rect.bottom() - 0.5), QPointF(rect.right() - 3, rect.bottom() - 0.5));
                painter.restore();
                continue;
            }
            // Round only the outer ends of a wrapped inline code box with a subtle crisp hairline border.
            QPainterPath path;
            path.addRoundedRect(rect.adjusted(from == start ? 0.5 : -4.0, 0.5, to == end ? -0.5 : 4.0, -0.5), 4.0, 4.0);
            painter.save();
            painter.setClipRect(rect, Qt::IntersectClip);
            painter.setBrush(code);
            painter.setPen(QPen(codeBorder, 0.9));
            painter.drawPath(path);
            painter.restore();
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QColor border(Theme::isDark() ? "#485463" : "#e3e5e8");
    const qreal searchTop = visibleTop - maxBlockExtent_;
    QTextBlock startBlock = document()->begin();
    const int totalBlocks = document()->blockCount();
    if (totalBlocks > 64 && searchTop > 0.0 && collapsed_.isEmpty()) {
        int lo = 0;
        int hi = totalBlocks - 1;
        while (lo < hi) {
            const int mid = lo + (hi - lo) / 2;
            const auto blk = document()->findBlockByNumber(mid);
            if (document()->documentLayout()->blockBoundingRect(blk).top() < searchTop) lo = mid + 1;
            else hi = mid;
        }
        startBlock = document()->findBlockByNumber(qMax(0, lo - 1));
    }
    int lastPaintedQuoteGroup = -1;
    QSet<const QTextTable *> paintedTables;
    for (auto block = startBlock; block.isValid(); block = block.next()) {
        if (!block.isVisible()) continue;
        const auto style = block.blockFormat();
        const auto rect = document()->documentLayout()->blockBoundingRect(block);
        if (rect.top() >= visibleBottom) break;
        const auto height = style.hasProperty(TableRowIndex) ? rect.height() : block.layout()->lineCount() * style.lineHeight();
        qreal extentBottom = qMax(rect.bottom(), rect.top() + height);
        if (style.hasProperty(CodeLastLineOffset)) extentBottom = codePanelBottom(block, style);
        if (style.hasProperty(FigureRect)) extentBottom = qMax(extentBottom, rect.top() + style.property(FigureRect).toRectF().bottom());
        if (extentBottom < visibleTop) continue;
        if (style.hasProperty(CodeText)) {
            paintCodePanel(painter, QRectF(rect.topLeft(), QSizeF(rect.width(), extentBottom - rect.top())),
                           style.lineHeight(), !printPrefix_.isEmpty() && rect.top() < visibleTop ? QString() : style.stringProperty(CodeLanguage), document()->defaultFont(),
                           copiedLine_ == sourceLineOf(block), !printPrefix_.isEmpty());
        }
        if (style.hasProperty(RuleLine)) {
            painter.fillRect(QRectF(rect.x(), rect.top() + height / 2.0, rect.width(), 1), border);
        }
        if (style.hasProperty(RawCodeStart)) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(Theme::isDark() ? "#282c34" : "#fafafa"));
            painter.drawRoundedRect(QRectF(rect.x() + style.leftMargin() - 16, rect.y() - 16,
                                           rect.width() + 32, extentBottom - rect.top() + 16), 6, 6);
            painter.restore();
        }
        if (style.hasProperty(TableRowIndex)) {
            if (auto *table = QTextCursor(block).currentTable(); table && !paintedTables.contains(table)) {
                paintedTables.insert(table);
                const int rows = table->rows();
                const int cols = table->columns();
                if (rows > 0 && cols > 0) {
                    QList<qreal> rowTops(rows, 1e12);
                    QList<qreal> rowBottoms(rows, -1e12);
                    QList<qreal> colLefts(cols, 1e12);
                    QList<qreal> colRights(cols, -1e12);
                    for (int r = 0; r < rows; ++r) {
                        for (int c = 0; c < cols; ++c) {
                            const auto cell = table->cellAt(r, c);
                            const auto cellFmt = cell.format().toTableCellFormat();
                            const auto cRect = document()->documentLayout()->blockBoundingRect(cell.firstCursorPosition().block());
                            rowTops[r] = qMin(rowTops[r], cRect.top() - cellFmt.topPadding());
                            rowBottoms[r] = qMax(rowBottoms[r], cRect.bottom() + cellFmt.bottomPadding());
                            colLefts[c] = qMin(colLefts[c], cRect.left() - cellFmt.leftPadding());
                            colRights[c] = qMax(colRights[c], cRect.right() + cellFmt.rightPadding());
                        }
                    }
                    const QRectF tableRect(QPointF(colLefts.first(), rowTops.first()),
                                           QPointF(colRights.last(), rowBottoms.last()));
                    if (tableRect.width() > 0.0 && tableRect.height() > 0.0
                        && tableRect.bottom() >= visibleTop && tableRect.top() <= visibleBottom) {
                        const bool dark = Theme::isDark();
                        const QColor rule(dark ? "#36404d" : "#dce2ea");
                        const QColor headerBg(dark ? "#222933" : "#f1f5f9");
                        const QColor zebraBg(dark ? "#1b212a" : "#f8fafc");
                        QList<qreal> rowEdges(rows + 1, tableRect.top());
                        rowEdges[0] = tableRect.top();
                        for (int r = 1; r < rows; ++r) {
                            rowEdges[r] = (rowBottoms[r - 1] + rowTops[r]) / 2.0;
                        }
                        rowEdges[rows] = tableRect.bottom();

                        painter.save();
                        painter.setRenderHint(QPainter::Antialiasing);
                        QPainterPath tablePath;
                        tablePath.addRoundedRect(tableRect, 6.0, 6.0);
                        painter.save();
                        painter.setClipPath(tablePath, Qt::IntersectClip);
                        painter.fillRect(tableRect, QColor(dark ? "#161b22" : "#ffffff"));
                        for (int r = 0; r < rows; ++r) {
                            const qreal ry = rowEdges[r];
                            const qreal rh = rowEdges[r + 1] - ry;
                            if (r == 0) {
                                painter.fillRect(QRectF(tableRect.left(), ry, tableRect.width(), rh), headerBg);
                            } else if (r % 2 == 0) {
                                painter.fillRect(QRectF(tableRect.left(), ry, tableRect.width(), rh), zebraBg);
                            }
                            if (r > 0) {
                                painter.setPen(QPen(r == 1 ? rule.darker(dark ? 85 : 108) : rule, r == 1 ? 1.2 : 0.9));
                                painter.drawLine(QPointF(tableRect.left(), ry), QPointF(tableRect.right(), ry));
                            }
                        }
                        painter.setPen(QPen(rule, 0.9));
                        for (int c = 1; c < cols; ++c) {
                            const qreal gx = (colRights[c - 1] + colLefts[c]) / 2.0;
                            painter.drawLine(QPointF(gx, tableRect.top()), QPointF(gx, tableRect.bottom()));
                        }
                        painter.restore();
                        painter.setPen(QPen(rule, 1.0));
                        painter.setBrush(Qt::NoBrush);
                        painter.drawPath(tablePath);
                        painter.restore();
                    }
                }
            }
        }
        const auto paintDiagramBackdrop = [&](const QRectF &box) {
            if (!Theme::isDark() || !style.boolProperty(DiagramLightBackdrop)) return;
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(QColor("#f8fafc"));
            painter.setPen(QPen(QColor("#30363d"), 1.0));
            painter.drawRoundedRect(box.adjusted(-0.5, -0.5, 0.5, 0.5), 8.0, 8.0);
            painter.restore();
        };
        const auto map = maps_.constFind(style.stringProperty(DiagramId));
        if (map != maps_.cend()) {
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            paintDiagramBackdrop(box);
            if (previousMap_ && map.key() == animatingMapId_) {
                map->map.transitionFrom(*previousMap_, animatingToggle_, mapAnimation_.currentValue()).paintView(painter, box);
            } else {
                map->map.paintView(painter, box, map->matchStart, map->matchEnd);
            }
        } else if (style.boolProperty(DiagramPending)) {
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            painter.save();
            painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
            painter.setBrush(Theme::color("panelAlt"));
            painter.setPen(QPen(Theme::color("border"), 1.0, Qt::DashLine));
            painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
            QFont labelFont = document()->defaultFont();
            labelFont.setPixelSize(qMax(12, qRound(labelFont.pixelSize() * 0.85)));
            painter.setFont(labelFont);
            painter.setPen(Theme::color("textDim"));
            painter.drawText(box, Qt::AlignCenter, QCoreApplication::translate("ReadingView", "正在渲染图表…"));
            painter.restore();
        } else if (style.hasProperty(FigureSvgData)) {
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            paintDiagramBackdrop(box);
            const auto svgData = style.property(FigureSvgData).toByteArray();
            if (!svgData.isEmpty()) {
                const QByteArray key = QCryptographicHash::hash(svgData, QCryptographicHash::Sha1);
                auto renderer = svgRenderers_.value(key);
                if (!renderer) {
                    renderer = std::make_shared<QSvgRenderer>(svgData);
                    if (renderer->isValid()) svgRenderers_.insert(key, renderer);
                    else renderer.reset();
                }
                if (renderer) {
                    painter.save();
                    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
                    renderer->render(&painter, box);
                    painter.restore();
                }
            }
        } else if (style.hasProperty(FigureImage)) {
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            paintDiagramBackdrop(box);
            const auto diagId = style.stringProperty(DiagramId);
            bool paintedVector = false;
            if (style.hasProperty(MermaidSource)) {
                const auto mermaidSrc = style.stringProperty(MermaidSource);
                const auto trimmedSrc = mermaidSrc.trimmed();
                const bool isGantt = trimmedSrc.startsWith(QLatin1String("gantt"));
                const bool isXY = trimmedSrc.startsWith(QLatin1String("xychart"));
                const qreal diagramW = isGantt
                    ? style.property(DiagramSize).toSizeF().width()
                    : (isXY ? qRound((qCeil(width() * scale) - qFloor((width() - viewport()->width()) * scale)) / scale) : 0.0);
                const auto key = QStringLiteral("%1\x1f%2\x1f%3")
                    .arg(qRound(scale * 100))
                    .arg(qRound(diagramW))
                    .arg(mermaidSrc);
                auto it = mermaidRenderers_.constFind(key);
                if (it == mermaidRenderers_.cend()) {
                    auto cached = std::make_shared<CachedMermaidDiagram>();
                    if (MermaidFlowRenderer flow(mermaidSrc, MermaidFlowRenderer::Target::Reading, scale); flow.isValid()) {
                        cached->renderer = std::move(flow);
                    } else if (MermaidSequenceRenderer seq(mermaidSrc, MermaidSequenceRenderer::Target::Reading, scale); seq.isValid()) {
                        cached->renderer = std::move(seq);
                    } else if (MermaidClassRenderer cls(mermaidSrc, MermaidClassRenderer::Target::Reading, scale); cls.isValid()) {
                        cached->renderer = std::move(cls);
                    } else if (MermaidGanttRenderer gantt(mermaidSrc, MermaidGanttRenderer::Target::Reading,
                                                          static_cast<int>(diagramW), scale); gantt.isValid()) {
                        cached->renderer = std::move(gantt);
                    } else if (MermaidPieRenderer pie(mermaidSrc, MermaidPieRenderer::Target::Reading, scale); pie.isValid()) {
                        cached->renderer = std::move(pie);
                    } else if (MermaidXYChartRenderer xy(mermaidSrc, MermaidXYChartRenderer::Target::Reading,
                                                         diagramW, scale); xy.isValid()) {
                        cached->renderer = std::move(xy);
                    }
                    it = mermaidRenderers_.insert(key, cached->isValid() ? std::move(cached) : std::shared_ptr<CachedMermaidDiagram>());
                }
                if (const auto &diagram = it.value()) {
                    const int mStart = (diagId == matchedFlowId_) ? matchedFlowStart_ : 0;
                    const int mEnd = (diagId == matchedFlowId_) ? matchedFlowEnd_ : 0;
                    diagram->paint(painter, box, mStart, mEnd);
                    paintedVector = true;
                }
            }
            if (!paintedVector) {
                const auto interactiveIt = interactivePlots_.constFind(diagId);
                auto image = interactiveIt != interactivePlots_.cend()
                    ? interactiveIt->image : style.property(FigureImage).value<QImage>();
                if (!matchedFlow_.isNull() && diagId == matchedFlowId_) image = matchedFlow_;
                const bool scaled = !qFuzzyCompare(box.width() * scale, static_cast<qreal>(image.width()))
                    || !qFuzzyCompare(box.height() * scale, static_cast<qreal>(image.height()));
                if (scaled) painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter.drawImage(box, image);
                if (scaled) painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
            }
            if (style.hasProperty(FigureTag)) {
                const QString tag = style.stringProperty(FigureTag);
                if (!tag.isEmpty()) {
                    painter.save();
                    painter.setFont(document()->defaultFont());
                    painter.setPen(Theme::color("text"));
                    const QFontMetricsF tfm(painter.font());
                    const qreal tx = rect.right() - tfm.horizontalAdvance(tag);
                    const qreal ty = box.center().y() + (tfm.ascent() - tfm.descent()) / 2.0;
                    painter.drawText(QPointF(tx, ty), tag);
                    painter.restore();
                }
            }
        }
        if (style.hasProperty(FrontMatterBody)) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            const QRectF fmRect(rect.x(), rect.y() - 6, rect.width(), height + 12);
            painter.setPen(QPen(border, 1.0));
            painter.setBrush(QColor(Theme::isDark() ? "#242c36" : "#f6f8fa"));
            painter.drawRoundedRect(fmRect, 6, 6);
            painter.restore();
        }
        if (style.hasProperty(AlertBgColor)) {
            const auto bgColor = style.property(AlertBgColor).value<QColor>();
            const auto bdColor = style.property(AlertBorderColor).value<QColor>();
            const bool prevSame = block.previous().isValid() && block.previous().blockFormat().hasProperty(AlertBgColor)
                && block.previous().blockFormat().property(AlertBgColor).value<QColor>() == bgColor
                && block.previous().blockFormat().property(AlertBorderColor).value<QColor>() == bdColor
                && qAbs(rect.top() - document()->documentLayout()->blockBoundingRect(block.previous()).bottom()) < 16.0;
            if (!prevSame) {
                qreal groupBottom = rect.top() + height;
                for (auto nextBlk = block.next(); nextBlk.isValid(); nextBlk = nextBlk.next()) {
                    const auto nf = nextBlk.blockFormat();
                    if (!nf.hasProperty(AlertBgColor) || nf.property(AlertBgColor).value<QColor>() != bgColor
                        || nf.property(AlertBorderColor).value<QColor>() != bdColor) break;
                    const auto nRect = document()->documentLayout()->blockBoundingRect(nextBlk);
                    if (nRect.top() - groupBottom >= 16.0) break;
                    groupBottom = nRect.top() + nextBlk.layout()->lineCount() * nf.lineHeight();
                }
                const QRectF alertRect(rect.x(), rect.top() - 10, rect.width(), (groupBottom - rect.top()) + 20);
                painter.save();
                painter.setRenderHint(QPainter::Antialiasing);
                QPainterPath cardPath;
                cardPath.addRoundedRect(alertRect, 8, 8);
                painter.fillPath(cardPath, bgColor);
                painter.save();
                painter.setClipPath(cardPath, Qt::IntersectClip);
                painter.fillRect(QRectF(alertRect.left(), alertRect.top(), 4, alertRect.height()), bdColor);
                painter.restore();
                QColor outline = bdColor;
                outline.setAlpha(Theme::isDark() ? 70 : 48);
                painter.setPen(QPen(outline, 1.0));
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(cardPath);
                painter.restore();
            }
        }
        if (style.hasProperty(StepNumber) || style.hasProperty(StepContinuation)) {
            const qreal cx = rect.x() + 14.0;
            const bool isStepStart = style.hasProperty(StepNumber);
            const bool isKey = style.boolProperty(StepKey);
            const auto nextBlk = block.next();
            const bool hasNextStep = nextBlk.isValid()
                && (nextBlk.blockFormat().hasProperty(StepNumber) || nextBlk.blockFormat().hasProperty(StepContinuation));
            const auto prevBlk = block.previous();
            const bool hasPrevStep = prevBlk.isValid()
                && (prevBlk.blockFormat().hasProperty(StepNumber) || prevBlk.blockFormat().hasProperty(StepContinuation));
            const QColor lineColor(Theme::isDark() ? "#485463" : "#d0d7de");
            const QColor accent(Theme::isDark() ? "#58a6ff" : "#2563eb");
            const qreal lineTopY = isStepStart ? rect.top() + 14.0 : rect.top() - style.topMargin();
            const qreal lineBotY = hasNextStep ? document()->documentLayout()->blockBoundingRect(nextBlk).top() + 14.0 : rect.top() + height;
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            if (hasPrevStep && isStepStart) {
                painter.fillRect(QRectF(cx - 1.0, rect.top() - style.topMargin(), 2.0, style.topMargin() + 14.0), lineColor);
            }
            if (hasNextStep || !isStepStart) {
                painter.fillRect(QRectF(cx - 1.0, lineTopY, 2.0, qMax(0.0, lineBotY - lineTopY)), lineColor);
            }
            if (isStepStart) {
                const QRectF badge(cx - 13.0, rect.top() + 1.0, 26.0, 26.0);
                painter.setBrush(isKey ? accent : QColor(Theme::isDark() ? "#1f2a38" : "#eff6ff"));
                painter.setPen(QPen(accent, 1.5));
                painter.drawEllipse(badge);
                QFont badgeFont = document()->defaultFont();
                badgeFont.setPixelSize(12);
                badgeFont.setBold(true);
                painter.setFont(badgeFont);
                painter.setPen(isKey ? QColor(Qt::white) : accent);
                const QString num = QString::number(style.intProperty(StepNumber)).rightJustified(2, QLatin1Char('0'));
                painter.drawText(badge, Qt::AlignCenter, num);
            }
            painter.restore();
        }
        if (style.hasProperty(QuoteGroup)) {
            const int qGroup = style.intProperty(QuoteGroup);
            if (qGroup != lastPaintedQuoteGroup) {
                lastPaintedQuoteGroup = qGroup;
                auto firstBlk = block;
                while (firstBlk.previous().isValid()
                       && firstBlk.previous().blockFormat().hasProperty(QuoteGroup)
                       && firstBlk.previous().blockFormat().intProperty(QuoteGroup) == qGroup) {
                    firstBlk = firstBlk.previous();
                }
                auto lastBlk = block;
                while (lastBlk.next().isValid()
                       && lastBlk.next().blockFormat().hasProperty(QuoteGroup)
                       && lastBlk.next().blockFormat().intProperty(QuoteGroup) == qGroup) {
                    lastBlk = lastBlk.next();
                }
                const auto firstRect = document()->documentLayout()->blockBoundingRect(firstBlk);
                const auto lastRect = document()->documentLayout()->blockBoundingRect(lastBlk);
                const qreal lastH = lastBlk.layout() ? lastBlk.layout()->lineCount() * lastBlk.blockFormat().lineHeight() : lastRect.height();
                const qreal groupTop = firstRect.top() - 8.0;
                const qreal groupBottom = lastRect.top() + lastH + 8.0;
                const bool dark = Theme::isDark();
                const QRectF quoteRect(firstRect.x(), groupTop, firstRect.width(), groupBottom - groupTop);
                painter.save();
                painter.setRenderHint(QPainter::Antialiasing);
                QPainterPath qPath;
                qPath.addRoundedRect(quoteRect, 6.0, 6.0);
                painter.fillPath(qPath, QColor(dark ? "#1d242e" : "#f8fafc"));
                painter.save();
                painter.setClipPath(qPath, Qt::IntersectClip);
                painter.fillRect(QRectF(quoteRect.left(), quoteRect.top(), 4.0, quoteRect.height()),
                                 QColor(dark ? "#526073" : "#94a3b8"));
                painter.restore();
                // Draw nested blockquote containers & left accent bars (level >= 2).
                int maxDepth = 1;
                for (auto b = firstBlk; b.isValid(); b = b.next()) {
                    maxDepth = qMax(maxDepth, b.blockFormat().intProperty(QuoteBorder));
                    if (b == lastBlk) break;
                }
                for (int level = 2; level <= maxDepth; ++level) {
                    auto b = firstBlk;
                    while (b.isValid()) {
                        while (b.isValid() && b.blockFormat().intProperty(QuoteBorder) < level) {
                            if (b == lastBlk) { b = QTextBlock(); break; }
                            b = b.next();
                        }
                        if (!b.isValid()) break;
                        auto spanStart = b;
                        auto spanEnd = b;
                        while (spanEnd != lastBlk && spanEnd.next().isValid()
                               && spanEnd.next().blockFormat().intProperty(QuoteBorder) >= level) {
                            spanEnd = spanEnd.next();
                        }
                        const auto sRect = document()->documentLayout()->blockBoundingRect(spanStart);
                        const auto eRect = document()->documentLayout()->blockBoundingRect(spanEnd);
                        const qreal eH = spanEnd.layout() ? spanEnd.layout()->lineCount() * spanEnd.blockFormat().lineHeight() : eRect.height();
                        const qreal nestedLeft = firstRect.x() + (level - 1) * 20.0;
                        const QRectF nestedRect(nestedLeft, sRect.top() - 4.0,
                                                firstRect.width() - (level - 1) * 20.0 - 8.0,
                                                (eRect.top() + eH - sRect.top()) + 8.0);
                        QPainterPath nPath;
                        nPath.addRoundedRect(nestedRect, 5.0, 5.0);
                        painter.fillPath(nPath, QColor(dark ? "#242d39" : "#f1f5f9"));
                        painter.save();
                        painter.setClipPath(nPath, Qt::IntersectClip);
                        painter.fillRect(QRectF(nestedRect.left(), nestedRect.top(), 3.0, nestedRect.height()),
                                         QColor(dark ? "#64748b" : "#94a3b8"));
                        painter.restore();
                        if (spanEnd == lastBlk) break;
                        b = spanEnd.next();
                    }
                }
                painter.restore();
            }
        }
        if (style.hasProperty(TaskChecked)) {
            const auto box = taskRect(block);
            const qreal side = box.width();
            const bool checked = style.boolProperty(TaskChecked);
            const qreal radius = qMax(3.5, side * 0.22);
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, true);
            if (checked) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::color("accent"));
                painter.drawRoundedRect(box, radius, radius);
                painter.setPen(QPen(Qt::white, qMax(2.0, side * 0.13), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawPolyline(QPolygonF{
                    {box.left() + side * 0.24, box.top() + side * 0.52},
                    {box.left() + side * 0.44, box.top() + side * 0.72},
                    {box.left() + side * 0.77, box.top() + side * 0.30},
                });
            } else {
                painter.setPen(QPen(Theme::color("textSecondary"), 1.5));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(box.adjusted(0.75, 0.75, -0.75, -0.75), radius, radius);
            }
            painter.restore();
        } else if (style.hasProperty(ListNumber)) {
            const int number = style.intProperty(ListNumber);
            const auto line = block.layout()->lineAt(0);
            const QPointF baseline(rect.x() + style.leftMargin(), rect.y() + line.y() + line.ascent());
            const auto color = Theme::color("text");
            const QColor markerColor(Theme::isDark() ? "#8b98a9" : "#64748b");
            painter.setPen(color);
            if (number >= 0) {
                const auto label = QString::number(number) + ". ";
                painter.drawText(baseline - QPointF(QFontMetricsF(document()->defaultFont()).horizontalAdvance(label), 0), label);
            } else {
                painter.setRenderHint(QPainter::Antialiasing);
                const auto radius = document()->defaultFont().pixelSize() * 2.8 / 16.0;
                const QPointF center = baseline - QPointF(3 * radius + 7 / scale, 2 * radius);
                if (number == -1) {
                    painter.setBrush(markerColor);
                    painter.setPen(Qt::NoPen);
                    painter.drawEllipse(center, radius, radius);
                } else if (number == -2) {
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(markerColor, 1.2));
                    painter.drawEllipse(center, radius, radius);
                } else {
                    painter.setBrush(markerColor);
                    painter.setPen(Qt::NoPen);
                    painter.drawRoundedRect(QRectF(center.x() - radius * 0.85, center.y() - radius * 0.85, radius * 1.7, radius * 1.7), 1.2, 1.2);
                }
                painter.setRenderHint(QPainter::Antialiasing, false);
            }
        }
        const int hLevel = style.headingLevel();
        if (hLevel <= 0) continue;
        if (folding_) {
            const auto center = toggleRect(block).center();
            const bool closed = collapsed_.contains(style.stringProperty(HeadingId));
            painter.save();
            painter.translate(center);
            if (closed) painter.rotate(-90);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(QColor(Theme::isDark() ? "#8b98a9" : "#64748b"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolyline(QPolygonF{{-3.8, -1.8}, {0.0, 2.2}, {3.8, -1.8}});
            painter.restore();
        }
        if (hLevel <= 2) {
            const auto bottom = rect.top() + height;
            painter.fillRect(QRectF(rect.x(), bottom + .25 * document()->defaultFont().pixelSize() * 1.5, rect.width(), 1), border);
        }
    }
}

constexpr qreal kTableCellPadX = 24.0;
constexpr qreal kTableCellPadY = 6.0;

static void collapseEmptyAnchorBlock(QTextCursor &cursor) {
    QTextBlockFormat emptyFmt;
    emptyFmt.setTopMargin(0);
    emptyFmt.setBottomMargin(0);
    emptyFmt.setLineHeight(0.01, QTextBlockFormat::FixedHeight);
    QTextCharFormat tinyChar;
    tinyChar.setProperty(QTextFormat::FontPixelSize, 1);
    cursor.setBlockFormat(emptyFmt);
    cursor.setBlockCharFormat(tinyChar);
}

static void layoutTable(QTextTable *table, qreal available) {
    if (!table || table->rows() <= 0 || table->columns() <= 0) return;
    const int rows = table->rows();
    const int cols = table->columns();
    const qreal cellPadX = qMin(kTableCellPadX, qMax(8.0, (available / cols) * 0.35));
    const qreal sidePad = cellPadX / 2.0;

    struct CellMedia {
        QTextFragment fragment;
        bool isImage = false;
        QSizeF natural;
    };
    QList<qreal> preferred(cols, 0.0);
    QList<QList<QList<CellMedia>>> media(rows, QList<QList<CellMedia>>(cols));

    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const auto cell = table->cellAt(r, c);
            const auto block = cell.firstCursorPosition().block();
            qreal maxLineW = 0.0;
            qreal lineW = 0.0;
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto fragment = it.fragment();
                const auto fmt = fragment.charFormat();
                if (fmt.hasProperty(InlineImageSize)) {
                    const auto size = fmt.property(InlineImageSize).toSizeF();
                    media[r][c].append({fragment, true, size});
                    lineW += size.width() * fragment.length();
                } else if (fmt.objectType() == inlineMathObjectType) {
                    const auto size = fmt.property(InlineMathSize).toSizeF();
                    media[r][c].append({fragment, false, size});
                    lineW += size.width() * fragment.length();
                } else {
                    const QFontMetricsF metrics(fmt.font());
                    const auto parts = fragment.text().split(QChar::LineSeparator);
                    for (int p = 0; p < parts.size(); ++p) {
                        if (p > 0) {
                            maxLineW = qMax(maxLineW, lineW);
                            lineW = 0.0;
                        }
                        lineW += metrics.horizontalAdvance(parts.at(p));
                    }
                }
            }
            maxLineW = qMax(maxLineW, lineW);
            if (maxLineW > 0.0) maxLineW += 2.0;
            preferred[c] = qMax(preferred[c], maxLineW);
        }
    }

    const qreal budget = qMax(1.0, available - cellPadX * cols);
    QList<qreal> colContentW(cols, 0.0);
    qreal totalPref = 0.0;
    for (const qreal p : preferred) totalPref += p;

    if (totalPref <= budget) {
        const qreal minEmpty = qMin(24.0, budget / cols);
        qreal sum = 0.0;
        for (int c = 0; c < cols; ++c) {
            colContentW[c] = preferred[c] > 0.0 ? preferred[c] : minEmpty;
            sum += colContentW[c];
        }
        if (sum > budget && sum > 0.0) {
            const qreal scale = budget / sum;
            for (int c = 0; c < cols; ++c) colContentW[c] *= scale;
        }
    } else {
        // Keep short columns from wrapping needlessly, then divide remaining width
        // across overflowing columns weighted by sqrt(preferred) so medium columns stay readable.
        QList<bool> locked(cols, false);
        qreal remaining = budget;
        int unlocked = cols;
        bool progress = true;
        while (progress && unlocked > 0) {
            progress = false;
            const qreal fair = remaining / unlocked;
            for (int c = 0; c < cols; ++c) {
                if (!locked[c] && preferred[c] <= fair) {
                    colContentW[c] = preferred[c];
                    locked[c] = true;
                    remaining = qMax(0.0, remaining - colContentW[c]);
                    --unlocked;
                    progress = true;
                }
            }
        }
        while (unlocked > 0) {
            qreal weightSum = 0.0;
            for (int c = 0; c < cols; ++c) {
                if (!locked[c]) weightSum += std::sqrt(qMax(1.0, preferred[c]));
            }
            bool capped = false;
            for (int c = 0; c < cols; ++c) {
                if (locked[c]) continue;
                const qreal share = weightSum > 0.0
                    ? remaining * (std::sqrt(qMax(1.0, preferred[c])) / weightSum)
                    : remaining / unlocked;
                if (share >= preferred[c]) {
                    colContentW[c] = preferred[c];
                    locked[c] = true;
                    remaining = qMax(0.0, remaining - colContentW[c]);
                    --unlocked;
                    capped = true;
                }
            }
            if (!capped) {
                for (int c = 0; c < cols; ++c) {
                    if (locked[c]) continue;
                    colContentW[c] = weightSum > 0.0
                        ? remaining * (std::sqrt(qMax(1.0, preferred[c])) / weightSum)
                        : remaining / unlocked;
                }
                break;
            }
        }
    }

    QList<QTextLength> constraints;
    constraints.reserve(cols);
    qreal totalTableW = 0.0;
    for (int c = 0; c < cols; ++c) {
        const qreal totalColW = qMax(cellPadX + 1.0, colContentW[c] + cellPadX);
        constraints.append(QTextLength(QTextLength::FixedLength, totalColW));
        totalTableW += totalColW;
    }

    QTextTableFormat tableFmt = table->format();
    tableFmt.setWidth(QTextLength(QTextLength::FixedLength, totalTableW));
    tableFmt.setColumnWidthConstraints(constraints);
    table->setFormat(tableFmt);

    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            auto cell = table->cellAt(r, c);
            auto cellFmt = cell.format().toTableCellFormat();
            cellFmt.setLeftPadding(sidePad);
            cellFmt.setRightPadding(sidePad);
            cellFmt.setTopPadding(kTableCellPadY);
            cellFmt.setBottomPadding(kTableCellPadY);
            cellFmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
            cell.setFormat(cellFmt);

            const auto block = cell.firstCursorPosition().block();
            for (const auto &item : media[r][c]) {
                if (item.natural.width() <= 0.0 || item.natural.height() <= 0.0) continue;
                const qreal maxW = qMax(1.0, colContentW[c]);
                if (!item.isImage && item.natural.width() <= maxW) continue;
                const qreal scale = qMin(1.0, maxW / item.natural.width());
                auto fmt = item.fragment.charFormat();
                const auto scaled = item.natural * scale;
                fmt.setProperty(InlineMathSize, scaled);
                if (item.isImage) {
                    fmt.setVerticalAlignment(QTextCharFormat::AlignMiddle);
                    fmt.setProperty(InlineMathDescent, -QFontMetricsF(fmt.font()).xHeight() / 2.0);
                } else {
                    fmt.setProperty(InlineMathDescent, fmt.doubleProperty(InlineMathDescent) * scale);
                }
                QTextCursor cur(block);
                cur.setPosition(item.fragment.position());
                cur.setPosition(item.fragment.position() + item.fragment.length(), QTextCursor::KeepAnchor);
                cur.setCharFormat(fmt);
            }
        }
    }
}

static void insertCode(QTextCursor &cursor, const ArticleNode &node, int size, qreal scale, int topStartLine, bool printing,
                       QHash<QString, QList<QList<CodeSyntaxHighlighter::Token>>> &syntaxCache) {
    const auto header = 2.4 * size;
    // At 16 px Chromium combines the monospace pre and Liberation Mono baselines.
    const auto lineHeight = 1.6 * size + 2 / scale;
    auto code = node.text;
    if (code.endsWith('\n')) code.chop(1);
    const auto codeLines = code.split('\n');
    auto block = cursor.blockFormat();
    block.setLineHeight(header, QTextBlockFormat::FixedHeight);
    block.setProperty(CodeLanguage, node.language);
    block.setProperty(CodeText, node.text);
    block.setProperty(CodeLastLineOffset, static_cast<int>(codeLines.size()));
    block.setProperty(CodeControl, true);
    cursor.setBlockFormat(block);
    // The Web selection contains both controls, even when Prism covers the first button.
    QTextCharFormat control;
    control.setForeground(Qt::transparent);
    if (!printing) cursor.insertText(QCoreApplication::translate("Web", "复制"), control);
    const bool dark = Theme::isDark();
    QTextCharFormat format;
    format.setFontFamilies({"Liberation Mono", "Noto Sans CJK SC", "monospace"});
    format.setForeground(QColor(dark ? "#abb2bf" : "#383a42"));
    QTextBlockFormat line;
    line.setProperty(CodeLine, true);
    line.setTopMargin(16);
    line.setLeftMargin(16);
    line.setRightMargin(16);
    line.setLineHeight(lineHeight, QTextBlockFormat::FixedHeight);
    QList<QList<CodeSyntaxHighlighter::Token>> lineTokens;
    if (!CodeSyntaxHighlighter::isPlainLanguage(node.language)) {
        const QString synKey = QStringLiteral("%1\x1f%2\x1f%3")
            .arg(node.language, dark ? QStringLiteral("d") : QStringLiteral("l"), code);
        const auto cachedSyn = syntaxCache.constFind(synKey);
        if (cachedSyn != syntaxCache.cend()) {
            lineTokens = cachedSyn.value();
        } else {
            lineTokens = CodeSyntaxHighlighter::highlightLines(code, node.language, dark);
            syntaxCache.insert(synKey, lineTokens);
        }
    }
    int sourceLine = block.intProperty(SourceLine);
    for (int row = 0; row < codeLines.size(); ++row) {
        const auto &text = codeLines.at(row);
        ++sourceLine;
        line.setProperty(SourceLine, sourceLine);
        line.setProperty(SourceLineOffset, sourceLine - topStartLine);
        cursor.insertBlock(line, format);
        if (row >= lineTokens.size() || lineTokens.at(row).isEmpty()) {
            cursor.insertText(text, format);
        } else {
            int pos = 0;
            for (const auto &tok : lineTokens.at(row)) {
                const int start = qBound(pos, tok.start, static_cast<int>(text.size()));
                const int end = qBound(start, tok.start + tok.length, static_cast<int>(text.size()));
                if (start > pos) cursor.insertText(text.mid(pos, start - pos), format);
                if (end > start) {
                    auto tokFmt = format;
                    tokFmt.setForeground(tok.color);
                    if (tok.bold) tokFmt.setFontWeight(QFont::Bold);
                    if (tok.italic) tokFmt.setFontItalic(true);
                    cursor.insertText(text.mid(start, end - start), tokFmt);
                }
                pos = end;
            }
            if (pos < text.size()) cursor.insertText(text.mid(pos), format);
        }
        line.setTopMargin(0);
    }
    if (!node.language.isEmpty()) {
        QTextBlockFormat footer;
        footer.setProperty(CodeControl, true);
        footer.setLineHeight(16, QTextBlockFormat::FixedHeight);
        cursor.insertBlock(footer, control);
        if (!printing) cursor.insertText("Copy", control);
    }
}

struct ArticleRenderState {
    ReadingView &view;
    const QString &source;
    const ParsedArticle &article;
    const QList<int> &lineStarts;
    const QDir &directory;
    int viewportWidth = 0;
    int padding = 20;
    int maxWidth = 0;
    QFont font;
    qreal spacing = 1.75;
    bool folding = false;
    bool frontMatterExpanded = false;
    const QHash<QString, ReadingView::GraphicResult> &plantUml;
    const QHash<QString, ReadingView::GraphicResult> &graphviz;
    const QList<ReadingView::GraphicResult> &pyplot;
    const QSet<QString> &pendingPlantUmlKeys;
    const QSet<QString> &pendingGraphvizKeys;
    const QSet<int> &pendingPyplotIndices;
    QHash<QString, ReadingView::GraphicResult> &diagramCache;
    QHash<QString, ReadingView::GraphicResult> &lastDiagramBySource;
    QHash<QString, QList<QList<CodeSyntaxHighlighter::Token>>> &syntaxCache;
    QHash<QString, MathRenderer::Result> &inlineMathCache;
    QList<ReadingView::AsyncDiagramJob> *asyncJobs = nullptr;
    QHash<QString, QPair<QString, QImage>> &imageCache;
    QHash<QString, QByteArray> &diagrams;
    const QHash<QString, ReadingView::InteractivePlot> &prevInteractive;
    QHash<QString, ReadingView::InteractivePlot> &interactivePlots;
    int &diagramDrawCount;
    QTextFrameFormat frame;
    qreal previousMargin = 0;
    bool previousHeading = false;
    bool singleBreak = false;
    bool firstBlock = true;
    bool reuseCurrentBlock = false;
    int previousList = -1;
    QString printPrefix;
    QString printError;
};

static QString topBlockFingerprint(const QString &source, const ParsedArticle &article, int nodeStart, int nodeEnd,
                                   const QDir &directory, int diagramStart, int pyplotStart,
                                   const QHash<QString, ReadingView::GraphicResult> &plantUml,
                                   const QHash<QString, ReadingView::GraphicResult> &graphviz,
                                   const QList<ReadingView::GraphicResult> &pyplot) {
    const auto &top = article.nodes.at(nodeStart);
    QString key;
    if (top.start >= 0 && top.end >= top.start && top.end <= source.size()) {
        key = source.mid(top.start, top.end - top.start);
    } else {
        key = QString::number(top.type) + '\x1f' + top.text;
    }
    if (article.contents.contains(nodeStart)) {
        for (int index : article.headings) {
            const auto &heading = article.nodes.at(index);
            key += QStringLiteral("\x1fT:%1:%2:%3").arg(heading.level).arg(heading.id, heading.text);
        }
    }
    int diagIdx = diagramStart;
    int pyIdx = pyplotStart;
    for (int i = nodeStart; i < nodeEnd; ++i) {
        const auto &node = article.nodes.at(i);
        if (node.type == CMARK_NODE_HEADING) {
            key += QStringLiteral("\x1fH:%1:%2").arg(node.level).arg(node.id);
        } else if (node.type == CMARK_NODE_LINK) {
            key += QStringLiteral("\x1fL:") + node.url;
        } else if (node.type == CMARK_NODE_IMAGE) {
            if (node.url.startsWith("data:image/")) continue;
            const auto path = directory.filePath(QUrl::fromPercentEncoding(node.url.toUtf8()));
            key += QStringLiteral("\x1fI:%1=%2").arg(node.url, localImageVersion(path));
        } else if (node.type == CMARK_NODE_CODE_BLOCK) {
            ++diagIdx;
            key += QStringLiteral("\x1f" "D:%1:%2").arg(diagIdx).arg(node.language);
            if (node.isPlantUml()) {
                const auto entry = plantUml.value(node.text);
                key += QStringLiteral(":%1x%2:%3:%4").arg(entry.image.width()).arg(entry.image.height()).arg(entry.svg.size()).arg(entry.error);
            } else if (node.isGraphviz()) {
                const auto gKey = GraphvizRenderer::engineForLanguage(node.language) + '\n' + node.text;
                const auto entry = graphviz.value(gKey);
                key += QStringLiteral(":%1x%2:%3:%4").arg(entry.image.width()).arg(entry.image.height()).arg(entry.svg.size()).arg(entry.error);
            } else if (node.isPyplot()) {
                const auto entry = pyplot.value(pyIdx++);
                key += QStringLiteral(":%1x%2:%3").arg(entry.image.width()).arg(entry.image.height()).arg(entry.error);
            }
        }
    }
    return key;
}

static ReadingView::TopBlock renderTopSubtree(ArticleRenderState &state, QTextCursor &cursor, int nodeStart, int nodeEnd,
                                              int diagramStart, int pyplotStart, const QString &fingerprint, bool footnote = false) {
    static const QRegularExpression pictograph(R"((?=\p{Extended_Pictographic})\X)");
    const auto &article = state.article;
    const int topStartLine = lineOfOffset(state.lineStarts, article.nodes.at(nodeStart).start);
    const bool wasFirst = state.firstBlock;
    const bool reused = state.reuseCurrentBlock;
    const int startDocBlock = (wasFirst || reused) ? cursor.blockNumber() : cursor.blockNumber() + 1;

    ReadingView::TopBlock info;
    info.fingerprint = fingerprint;
    info.startLine = topStartLine;
    info.firstBlockNum = startDocBlock;

    const int subCount = nodeEnd - nodeStart;
    QList<QTextCharFormat> formats(subCount);
    QList<int> parents(subCount, -1);
    struct RenderedTable {
        QTextTable *table = nullptr;
        qreal available = 0.0;
    };
    QList<RenderedTable> tables;
    QTextTable *activeTable = nullptr;
    int activeTableRow = -1;
    int activeTableCol = -1;
    int activeTableRowLine = topStartLine;
    int activeTableEndIdx = -1;
    QList<Qt::Alignment> activeTableAligns;
    auto finishActiveTable = [&] {
        if (!activeTable) return;
        cursor = activeTable->lastCursorPosition();
        cursor.movePosition(QTextCursor::NextBlock);
        state.reuseCurrentBlock = true;
        activeTable = nullptr;
        activeTableRow = -1;
        activeTableCol = -1;
        activeTableEndIdx = -1;
        activeTableAligns.clear();
    };
    int diagramIndex = diagramStart;
    int pyplotIndex = pyplotStart;
    int baseCharPos = footnote ? cursor.block().position() : -1;
    auto recordFirstPos = [&] {
        if (baseCharPos < 0) baseCharPos = cursor.block().position();
    };

    struct HtmlTagEntry {
        QString tag;
        QTextCharFormat saved;
        int kbdStart = -1;
    };
    QList<HtmlTagEntry> htmlStack;
    QTextCharFormat activeHtmlFormat;
    bool hasActiveHtml = false;
    auto rebuildActiveHtml = [&] {
        hasActiveHtml = !htmlStack.isEmpty();
        activeHtmlFormat = QTextCharFormat();
        for (const auto &entry : htmlStack) {
            activeHtmlFormat.merge(entry.saved);
        }
    };
    bool stripNextAlertMarker = false;
    bool stripNextStepStar = false;
    bool accentNextStepTitle = false;

    for (int i = nodeStart; i < nodeEnd; ++i) {
        const auto &node = article.nodes.at(i);
        if (footnote && i == nodeStart) continue;
        if (footnote && node.type == CMARK_NODE_PARAGRAPH) {
            if (cursor.positionInBlock()) cursor.insertText(QString(QChar::LineSeparator), QTextCharFormat());
            continue;
        }
        auto format = formats.at(i - nodeStart);
        if (hasActiveHtml && node.type >= CMARK_NODE_FIRST_INLINE) format.merge(activeHtmlFormat);
        bool skipChildren = false;
        switch (node.type) {
        case CMARK_NODE_DOCUMENT:
        case CMARK_NODE_BLOCK_QUOTE:
        case CMARK_NODE_LIST:
        case CMARK_NODE_ITEM:
            break;
        case CMARK_NODE_HTML_BLOCK:
            if (node.text.trimmed() != "<!-- more -->") {
                const QString plain = stripHtmlToPlainText(node.text).trimmed();
                if (!plain.isEmpty()) {
                    const int line = lineOfOffset(state.lineStarts, node.start);
                    QTextBlockFormat block;
                    block.setProperty(SourceLine, line);
                    block.setProperty(SourceLineOffset, line - topStartLine);
                    block.setLineHeight(state.font.pixelSize() * state.spacing, QTextBlockFormat::FixedHeight);
                    if (state.firstBlock) {
                        state.firstBlock = false;
                        state.frame.setTopMargin(16);
                        state.view.document()->rootFrame()->setFrameFormat(state.frame);
                        cursor.setBlockFormat(block);
                    } else if (state.reuseCurrentBlock) {
                        state.reuseCurrentBlock = false;
                        block.setTopMargin(state.font.pixelSize());
                        cursor.setBlockFormat(block);
                        cursor.setBlockCharFormat(format);
                    } else {
                        block.setTopMargin(state.font.pixelSize());
                        cursor.insertBlock(block, format);
                    }
                    recordFirstPos();
                    cursor.insertText(plain, format);
                    state.previousMargin = state.font.pixelSize();
                    state.singleBreak = true;
                }
            }
            break;
        case CMARK_NODE_FRONTMATTER: {
            if (article.metadata.trimmed().isEmpty()) break;
            const int line = lineOfOffset(state.lineStarts, node.start);
            QTextBlockFormat toggleBlock;
            toggleBlock.setProperty(SourceLine, line);
            toggleBlock.setProperty(SourceLineOffset, line - topStartLine);
            toggleBlock.setProperty(FrontMatterToggle, true);
            toggleBlock.setLineHeight(state.font.pixelSize() * state.spacing, QTextBlockFormat::FixedHeight);
            QTextCharFormat toggleFmt;
            toggleFmt.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#333333"));
            if (state.firstBlock) {
                state.firstBlock = false;
                state.frame.setTopMargin(16);
                state.view.document()->rootFrame()->setFrameFormat(state.frame);
                cursor.setBlockFormat(toggleBlock);
            } else if (state.reuseCurrentBlock) {
                state.reuseCurrentBlock = false;
                cursor.setBlockFormat(toggleBlock);
                cursor.setBlockCharFormat(toggleFmt);
            } else {
                cursor.insertBlock(toggleBlock, toggleFmt);
            }
            recordFirstPos();
            const QString prefix = state.frontMatterExpanded ? QStringLiteral("▾ ") : QStringLiteral("▸ ");
            cursor.insertText(prefix + QCoreApplication::translate("Web", "文档元数据"), toggleFmt);
            if (state.frontMatterExpanded) {
                QTextBlockFormat bodyFmt;
                bodyFmt.setProperty(FrontMatterBody, true);
                bodyFmt.setLeftMargin(14);
                bodyFmt.setRightMargin(14);
                bodyFmt.setTopMargin(10);
                bodyFmt.setLineHeight(state.font.pixelSize() * 1.5, QTextBlockFormat::FixedHeight);
                QTextCharFormat mono;
                mono.setFontFamilies({"Liberation Mono", "Noto Sans CJK SC", "monospace"});
                mono.setProperty(QTextFormat::FontPixelSize, qMax(12, state.font.pixelSize() - 2));
                mono.setForeground(QColor(Theme::isDark() ? "#c9d1d9" : "#24292f"));
                cursor.insertBlock(bodyFmt, mono);
                cursor.insertText(article.metadata.trimmed(), mono);
            }
            state.previousMargin = state.font.pixelSize();
            state.singleBreak = true;
            break;
        }
        case CMARK_NODE_FOOTNOTE_DEFINITION:
            while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
            break;
        case CMARK_NODE_LINK:
            format.setAnchor(true);
            format.setAnchorHref(node.url);
            format.setForeground(QColor(Theme::isDark() ? "#8cb4ff" : "#3567c7"));
            break;
        case CMARK_NODE_TABLE_ROW: {
            const int parentIdx = parents[i - nodeStart];
            if (!activeTable || parentIdx < 0) break;
            const auto &table = article.nodes.at(parentIdx);
            if (table.children.size() > 1 && table.children.at(1) == i) {
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
                skipChildren = true;
                break;
            }
            ++activeTableRow;
            activeTableCol = -1;
            activeTableRowLine = lineOfOffset(state.lineStarts, node.start);
            if (activeTableRow == 0) {
                format.setFontWeight(QFont::Bold);
                if (Theme::isDark()) format.setForeground(QColor("#e6edf3"));
            }
            break;
        }
        case CMARK_NODE_TABLE_CELL: {
            const int parentIdx = parents[i - nodeStart];
            if (!activeTable || parentIdx < 0 || activeTableRow < 0 || activeTableRow >= activeTable->rows()) {
                skipChildren = true;
                break;
            }
            ++activeTableCol;
            if (activeTableCol >= activeTable->columns()) {
                const auto &cells = article.nodes.at(parentIdx).children;
                i = cells.last();
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
                skipChildren = true;
                break;
            }
            const auto cell = activeTable->cellAt(activeTableRow, activeTableCol);
            cursor = cell.firstCursorPosition();
            QTextBlockFormat cellBlock;
            cellBlock.setProperty(SourceLine, activeTableRowLine);
            cellBlock.setProperty(SourceLineOffset, activeTableRowLine - topStartLine);
            cellBlock.setProperty(TableRowIndex, activeTableRow);
            cellBlock.setProperty(TableColIndex, activeTableCol);
            cellBlock.setLineHeight(state.font.pixelSize() * state.spacing, QTextBlockFormat::MinimumHeight);
            const Qt::Alignment colAlign = activeTableCol < activeTableAligns.size()
                ? activeTableAligns.at(activeTableCol)
                : Qt::AlignLeft;
            cellBlock.setAlignment(activeTableRow == 0 && colAlign == Qt::Alignment() ? Qt::AlignHCenter
                                   : (colAlign == Qt::Alignment() ? Qt::AlignLeft : colAlign));
            cursor.setBlockFormat(cellBlock);
            cursor.setBlockCharFormat(format);
            recordFirstPos();
            break;
        }
        case CMARK_NODE_THEMATIC_BREAK: {
            const int line = lineOfOffset(state.lineStarts, node.start);
            QTextBlockFormat block;
            block.setProperty(SourceLine, line);
            block.setProperty(SourceLineOffset, line - topStartLine);
            block.setProperty(RuleLine, true);
            block.setLineHeight(state.font.pixelSize() * state.spacing, QTextBlockFormat::FixedHeight);
            const qreal gap = qMax(state.previousMargin, static_cast<qreal>(state.font.pixelSize()));
            if (state.firstBlock) {
                state.firstBlock = false;
                state.frame.setTopMargin(16 + gap);
                state.view.document()->rootFrame()->setFrameFormat(state.frame);
                cursor.setBlockFormat(block);
            } else if (state.reuseCurrentBlock) {
                state.reuseCurrentBlock = false;
                block.setTopMargin(state.previousHeading ? (gap + .25 * state.font.pixelSize() * 1.5 + 1) : gap);
                cursor.setBlockFormat(block);
                cursor.setBlockCharFormat(format);
            } else {
                if (state.previousHeading) block.setTopMargin(gap + .25 * state.font.pixelSize() * 1.5 + 1);
                else block.setTopMargin(gap);
                cursor.insertBlock(block, format);
            }
            recordFirstPos();
            state.previousMargin = state.font.pixelSize();
            state.previousHeading = false;
            state.singleBreak = true;
            state.previousList = -1;
            break;
        }
        case CMARK_NODE_FORMULA_BLOCK:
        case CMARK_NODE_CODE_BLOCK:
        case CMARK_NODE_TABLE:
        case CMARK_NODE_HEADING:
        case CMARK_NODE_PARAGRAPH: {
            htmlStack.clear();
            rebuildActiveHtml();
            stripNextAlertMarker = false;
            stripNextStepStar = false;
            accentNextStepTitle = false;
            const bool heading = node.type == CMARK_NODE_HEADING;
            const qreal size = state.font.pixelSize() * (heading ? headingScale(node.level) : 1.);
            const int blockLine = lineOfOffset(state.lineStarts, node.start);
            QTextBlockFormat block;
            block.setProperty(SourceLine, blockLine);
            block.setProperty(SourceLineOffset, blockLine - topStartLine);
            int list = -1;
            int listItemIdx = -1;
            int depth = 0;
            int quoteDepth = 0;
            int quoteRoot = -1;
            bool inStepsContainer = false;
            for (int j = parents[i - nodeStart]; j >= 0; j = parents[j - nodeStart]) {
                const auto &ancestor = article.nodes.at(j);
                if (ancestor.type == CMARK_NODE_BLOCK_QUOTE) {
                    ++quoteDepth;
                    quoteRoot = j;
                }
                if (ancestor.type == CMARK_NODE_ITEM) {
                    list = parents[j - nodeStart];
                    listItemIdx = j;
                    const auto &items = article.nodes.at(list);
                    if (!depth) {
                        for (const auto &cont : article.containers) {
                            if (cont.kind == "steps" && cont.blocks.contains(list)) {
                                inStepsContainer = true;
                                break;
                            }
                        }
                    }
                    if (!depth && inStepsContainer) {
                        const int index = static_cast<int>(items.children.indexOf(j));
                        if (ancestor.children.first() == i) {
                            const bool isKey = article.keySteps.contains(j);
                            block.setProperty(StepNumber, index + 1);
                            block.setProperty(StepKey, isKey);
                            if (isKey) {
                                stripNextStepStar = true;
                                accentNextStepTitle = true;
                            }
                        } else {
                            block.setProperty(StepContinuation, true);
                        }
                    } else if (!depth && ancestor.children.first() == i) {
                        if (ancestor.checked.has_value()) {
                            block.setProperty(TaskChecked, *ancestor.checked);
                        } else {
                            const int index = static_cast<int>(items.children.indexOf(j));
                            block.setProperty(ListNumber, items.listStart < 0 ? -1 : items.listStart + index);
                        }
                    }
                    ++depth;
                }
            }
            if (quoteDepth > 0 && quoteRoot >= 0) {
                block.setProperty(QuoteBorder, quoteDepth);
                block.setProperty(QuoteGroup, article.nodes.at(quoteRoot).start);
                block.setLeftMargin(block.leftMargin() + quoteDepth * 20.0);
                block.setRightMargin(16.0);
                format.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#64748b"));
            }
            if (inStepsContainer) {
                block.setLeftMargin(42.0 + qMax(0, depth - 1) * 28.0);
            } else {
                if (depth && block.intProperty(ListNumber) < 0) block.setProperty(ListNumber, -depth);
                block.setLeftMargin(block.leftMargin() + depth * 40);
            }
            Q_UNUSED(listItemIdx);
            const ArticleContainer *alertCont = nullptr;
            if (node.type == CMARK_NODE_PARAGRAPH) {
                for (const auto &cont : article.containers) {
                    if (cont.kind.startsWith("alert-") && cont.blocks.contains(i)) {
                        alertCont = &cont;
                        const auto [bg, bd] = readingAlertColors(cont.kind, Theme::isDark());
                        block.setProperty(AlertBgColor, bg);
                        block.setProperty(AlertBorderColor, bd);
                        block.clearProperty(QuoteBorder);
                        block.clearProperty(QuoteGroup);
                        block.setLeftMargin(18.0);
                        block.setRightMargin(16.0);
                        format.clearForeground();
                        break;
                    }
                }
            }
            const bool plantUmlBlock = node.isPlantUml();
            const bool graphvizBlock = node.isGraphviz();
            const bool layerArchBlock = node.isLayerArch();
            const bool simplePlotBlock = node.isSimplePlot();
            const bool functionPlotBlock = node.isFunctionPlot();
            const bool flowchartBlock = node.isFlowchart();
            const bool waveDromBlock = node.isWaveDrom();
            const bool mermaidBlock = node.isMermaid();
            const bool pyplotBlock = node.isPyplot();
            const bool mathJaxBlock = node.isMathJax();
            const bool formulaBlock = node.type == CMARK_NODE_FORMULA_BLOCK;
            const bool displayMathPara = (node.type == CMARK_NODE_PARAGRAPH && node.children.size() == 1
                                          && article.nodes.at(node.children.first()).math == ArticleNode::MathKind::Display);
            const bool displayMathBlock = mathJaxBlock || formulaBlock || displayMathPara;
            if (node.type == CMARK_NODE_CODE_BLOCK) ++diagramIndex;
            const qreal baseLeft = block.leftMargin();
            const qreal baseRight = block.rightMargin();
            const qreal available = qMax(1., state.viewportWidth - 2 * state.padding - baseLeft - baseRight);
            auto svgWidth = [&] {
                // WebEngine lays out the SVG against the device-pixel viewport.
                const qreal dpr = state.view.devicePixelRatioF();
                const qreal deviceWidth = qCeil(state.view.width() * dpr) - qFloor((state.view.width() - state.viewportWidth) * dpr);
                return available + (state.maxWidth > 0 ? 0 : deviceWidth / dpr - state.viewportWidth);
            };
            auto syncCacheKey = [&](qreal widthKey) {
                return QStringLiteral("%1\x1f%2\x1f%3\x1f%4\x1f%5")
                    .arg(node.language, Theme::isDark() ? QStringLiteral("d") : QStringLiteral("l"),
                         QString::number(qRound(widthKey)),
                         QString::number(state.view.devicePixelRatioF(), 'f', 2), node.text);
            };
            auto sourceOnlyKey = [&] {
                return QStringLiteral("%1\x1f%2\x1f%3")
                    .arg(node.language, Theme::isDark() ? QStringLiteral("d") : QStringLiteral("l"), node.text);
            };
            auto diagIdStr = QStringLiteral("diagram-%1").arg(diagramIndex);
            const auto blockLineH = state.font.pixelSize() * state.spacing;
            const QFontMetricsF blockMetrics(state.font);
            const auto blockScale = state.view.devicePixelRatioF();
            const auto blockBaseline = qFloor((blockLineH * blockScale + qRound(blockMetrics.ascent() * blockScale)
                                               - qCeil(blockMetrics.descent() * blockScale)) / 2) / blockScale;
            ReadingView::GraphicResult diagramEntry;
            bool diagramPending = false;
            QString diagramExternalKey;
            if (plantUmlBlock) {
                if (state.pendingPlantUmlKeys.contains(node.text)) {
                    diagramPending = true;
                    diagramExternalKey = QStringLiteral("puml:") + node.text;
                } else {
                    diagramEntry = state.plantUml.value(node.text);
                    if (!diagramEntry.displaySize.isValid() && !diagramEntry.image.isNull())
                        diagramEntry.displaySize = QSizeF(diagramEntry.image.size());
                }
            } else if (graphvizBlock) {
                const auto key = GraphvizRenderer::engineForLanguage(node.language) + '\n' + node.text;
                if (state.pendingGraphvizKeys.contains(key)) {
                    diagramPending = true;
                    diagramExternalKey = QStringLiteral("gv:") + key;
                } else {
                    diagramEntry = state.graphviz.value(key);
                }
            } else if (layerArchBlock) {
                const auto key = syncCacheKey(available);
                const auto srcKey = sourceOnlyKey();
                const auto cached = state.diagramCache.constFind(key);
                if (cached != state.diagramCache.cend()) {
                    diagramEntry = cached.value();
                } else if (state.asyncJobs) {
                    if (state.lastDiagramBySource.contains(srcKey)) {
                        diagramEntry = state.lastDiagramBySource.value(srcKey);
                    } else {
                        diagramPending = true;
                    }
                    state.asyncJobs->append({ReadingView::AsyncDiagramJob::Kind::LayerArch, diagIdStr, key, srcKey, node.text,
                                             available, available, available, blockLineH, blockBaseline, 1.0});
                } else {
                    ++state.diagramDrawCount;
                    const auto arch = LayerArchRenderer::render(node.text, available, 2.0, 1.0, false);
                    diagramEntry = {arch.png, arch.image, arch.error, arch.naturalSize};
                    state.diagramCache.insert(key, diagramEntry);
                    if (arch.error.isEmpty() && !arch.image.isNull()) state.lastDiagramBySource.insert(srcKey, diagramEntry);
                }
            } else if (simplePlotBlock) {
                const auto key = syncCacheKey(available);
                const auto srcKey = sourceOnlyKey();
                const auto cached = state.diagramCache.constFind(key);
                if (cached != state.diagramCache.cend()) {
                    diagramEntry = cached.value();
                } else if (state.asyncJobs) {
                    if (state.lastDiagramBySource.contains(srcKey)) {
                        diagramEntry = state.lastDiagramBySource.value(srcKey);
                    } else {
                        diagramPending = true;
                    }
                    state.asyncJobs->append({ReadingView::AsyncDiagramJob::Kind::SimplePlot, diagIdStr, key, srcKey, node.text,
                                             available, available, available, blockLineH, blockBaseline, 1.0});
                } else {
                    ++state.diagramDrawCount;
                    const auto plot = PlotRenderer::renderSimplePlot(node.text, available, 2.0, 1.0, false);
                    diagramEntry = {plot.png, plot.image, plot.error, plot.naturalSize};
                    state.diagramCache.insert(key, diagramEntry);
                    if (plot.error.isEmpty() && !plot.image.isNull()) state.lastDiagramBySource.insert(srcKey, diagramEntry);
                }
            } else if (functionPlotBlock) {
                const auto prevIt = state.prevInteractive.constFind(diagIdStr);
                const FunctionPlotRenderer::InteractiveState *prevState =
                    (prevIt != state.prevInteractive.cend() && prevIt->source == node.text) ? &prevIt->state : nullptr;
                const auto key = syncCacheKey(available);
                const auto srcKey = sourceOnlyKey();
                const auto cached = !prevState ? state.diagramCache.constFind(key) : state.diagramCache.cend();
                if (cached != state.diagramCache.cend() && !prevState) {
                    diagramEntry = cached.value();
                    if (diagramEntry.interactivePlot) {
                        state.interactivePlots.insert(diagIdStr, *diagramEntry.interactivePlot);
                    }
                } else if (!prevState && state.asyncJobs) {
                    if (state.lastDiagramBySource.contains(srcKey)) {
                        diagramEntry = state.lastDiagramBySource.value(srcKey);
                        if (diagramEntry.interactivePlot) {
                            state.interactivePlots.insert(diagIdStr, *diagramEntry.interactivePlot);
                        }
                    } else {
                        diagramPending = true;
                    }
                    state.asyncJobs->append({ReadingView::AsyncDiagramJob::Kind::FunctionPlot, diagIdStr, key, srcKey, node.text,
                                             available, available, available, blockLineH, blockBaseline, 1.0});
                } else {
                    ++state.diagramDrawCount;
                    const auto plot = FunctionPlotRenderer::render(node.text, available, true, 2.0, 1.0, prevState, false);
                    diagramEntry = {plot.png, plot.image, plot.error, plot.naturalSize, {}};
                    if (plot.error.isEmpty() && !plot.image.isNull() && plot.interactive) {
                        ReadingView::InteractivePlot ip{node.text, available, plot.plotArea, plot.naturalSize,
                                                        plot.xLog, plot.yLog, plot.xInvert, plot.yInvert, plot.state, plot.image};
                        state.interactivePlots.insert(diagIdStr, ip);
                        diagramEntry.interactivePlot = std::move(ip);
                    }
                    if (!prevState) {
                        state.diagramCache.insert(key, diagramEntry);
                        if (plot.error.isEmpty() && !plot.image.isNull()) state.lastDiagramBySource.insert(srcKey, diagramEntry);
                    }
                }
            } else if (flowchartBlock) {
                const auto key = syncCacheKey(0);
                const auto cached = state.diagramCache.constFind(key);
                if (cached != state.diagramCache.cend()) {
                    diagramEntry = cached.value();
                } else if (state.asyncJobs) {
                    diagramPending = true;
                    state.asyncJobs->append({ReadingView::AsyncDiagramJob::Kind::Flowchart, diagIdStr, key, {}, node.text,
                                             available, available, available, blockLineH, blockBaseline, 1.0});
                } else {
                    ++state.diagramDrawCount;
                    const auto flow = FlowchartRenderer::render(node.text, 2.0, 1.0, false);
                    diagramEntry = {flow.png, flow.image, flow.error, flow.naturalSize};
                    state.diagramCache.insert(key, diagramEntry);
                }
            } else if (waveDromBlock) {
                const auto key = syncCacheKey(0);
                const auto cached = state.diagramCache.constFind(key);
                if (cached != state.diagramCache.cend()) {
                    diagramEntry = cached.value();
                } else if (state.asyncJobs) {
                    diagramPending = true;
                    state.asyncJobs->append({ReadingView::AsyncDiagramJob::Kind::WaveDrom, diagIdStr, key, {}, node.text,
                                             available, available, available, blockLineH, blockBaseline, 1.0});
                } else {
                    ++state.diagramDrawCount;
                    const auto wave = WaveDromRenderer::render(node.text, 2.0, 1.0, false);
                    diagramEntry = {wave.png, wave.image, wave.error, wave.naturalSize};
                    state.diagramCache.insert(key, diagramEntry);
                }
            } else if (mermaidBlock) {
                const qreal dpr = state.view.devicePixelRatioF();
                const qreal bodyWidth = qRound((qCeil(state.view.width() * dpr) - qFloor((state.view.width() - state.viewportWidth) * dpr)) / dpr);
                const bool isGantt = node.text.trimmed().startsWith("gantt");
                const bool isXY = node.text.trimmed().startsWith("xychart");
                const bool widthDependent = isGantt || isXY;
                const auto key = syncCacheKey(widthDependent ? bodyWidth : 0);
                const auto srcKey = sourceOnlyKey();
                const auto cached = state.diagramCache.constFind(key);
                if (cached != state.diagramCache.cend()) {
                    diagramEntry = cached.value();
                } else if (state.asyncJobs) {
                    if (widthDependent && state.lastDiagramBySource.contains(srcKey)) {
                        diagramEntry = state.lastDiagramBySource.value(srcKey);
                    } else {
                        diagramPending = true;
                    }
                    state.asyncJobs->append({ReadingView::AsyncDiagramJob::Kind::Mermaid, diagIdStr, key,
                                             widthDependent ? srcKey : QString(), node.text, bodyWidth, available,
                                             svgWidth(), blockLineH, blockBaseline, dpr});
                } else {
                    ++state.diagramDrawCount;
                    QImage image;
                    QSizeF natural;
                    if (const MermaidFlowRenderer flow(node.text, MermaidFlowRenderer::Target::Reading, dpr); flow.isValid()) {
                        image = flow.snapshot();
                        natural = flow.viewSize();
                    } else if (const MermaidSequenceRenderer seq(node.text, MermaidSequenceRenderer::Target::Reading, dpr); seq.isValid()) {
                        image = seq.snapshot();
                        natural = seq.viewSize();
                    } else if (const MermaidClassRenderer cls(node.text, MermaidClassRenderer::Target::Reading, dpr); cls.isValid()) {
                        image = cls.snapshot();
                        natural = cls.viewSize();
                    } else if (const MermaidGanttRenderer gantt(node.text, MermaidGanttRenderer::Target::Reading,
                                                                static_cast<int>(bodyWidth), dpr); gantt.isValid()) {
                        image = gantt.snapshot();
                        natural = gantt.viewSize();
                    } else if (const MermaidPieRenderer pie(node.text, MermaidPieRenderer::Target::Reading, dpr); pie.isValid()) {
                        image = pie.snapshot();
                        natural = pie.viewSize();
                    } else if (const MermaidXYChartRenderer xy(node.text, MermaidXYChartRenderer::Target::Reading, bodyWidth, dpr); xy.isValid()) {
                        image = xy.snapshot();
                        natural = xy.viewSize();
                    }
                    if (!image.isNull()) {
                        diagramEntry = {{}, image, {}, natural};
                        state.diagramCache.insert(key, diagramEntry);
                        if (widthDependent) state.lastDiagramBySource.insert(srcKey, diagramEntry);
                    } else {
                        diagramEntry = {{}, {}, QCoreApplication::translate("ReadingView", "暂不支持此 Mermaid 语法或图表存在语法错误。"), {}};
                    }
                }
                if (!diagramPending && diagramEntry.error.isEmpty()) block.setProperty(MermaidSource, node.text);
            } else if (pyplotBlock) {
                const int curPyIdx = pyplotIndex++;
                if (state.pendingPyplotIndices.contains(curPyIdx)) {
                    diagramPending = true;
                    diagramExternalKey = QStringLiteral("py:%1").arg(curPyIdx);
                } else {
                    diagramEntry = state.pyplot.value(curPyIdx);
                    if (!diagramEntry.displaySize.isValid() && !diagramEntry.image.isNull())
                        diagramEntry.displaySize = QSizeF(diagramEntry.image.size());
                }
            } else if (displayMathBlock) {
                const QString tex = mathJaxBlock ? MathRenderer::stripDelimiters(node.text)
                                                 : (formulaBlock ? node.text : article.nodes.at(node.children.first()).text);
                const qreal mathPx = state.font.pixelSize() * 1.15;
                const auto key = QStringLiteral("math-d\x1f%1\x1f%2\x1f%3\x1f%4")
                    .arg(Theme::isDark() ? QStringLiteral("d") : QStringLiteral("l"),
                         QString::number(qRound(mathPx)),
                         QString::number(state.view.devicePixelRatioF(), 'f', 2), tex);
                const auto cached = state.diagramCache.constFind(key);
                if (cached != state.diagramCache.cend()) {
                    diagramEntry = cached.value();
                } else {
                    const auto res = MathRenderer::render(tex, true, mathPx, Theme::color("text"),
                                                          state.view.devicePixelRatioF() * 2.0, false);
                    diagramEntry = {res.png, res.image, res.error, res.logicalSize};
                    state.diagramCache.insert(key, diagramEntry);
                }
                block.setProperty(MathSource, tex);
            }
            const bool pyplotDisabled = pyplotBlock && !diagramPending && diagramEntry.error == QLatin1String("DISABLED");
            const bool markmapValid = node.isMarkmap() && MarkmapRenderer(node.text).isValid();
            const bool diagramSuccess = !diagramPending
                && (plantUmlBlock || graphvizBlock || layerArchBlock || simplePlotBlock || functionPlotBlock || flowchartBlock || waveDromBlock || mermaidBlock || (pyplotBlock && !pyplotDisabled) || displayMathBlock)
                && diagramEntry.error.isEmpty() && !diagramEntry.image.isNull();
            const bool rawError = !diagramPending
                && (plantUmlBlock || graphvizBlock || layerArchBlock || simplePlotBlock || functionPlotBlock || flowchartBlock || waveDromBlock || mermaidBlock || (node.isMarkmap() && !markmapValid) || (pyplotBlock && !pyplotDisabled))
                && !diagramSuccess;
            if (node.isMarkmap() && !markmapValid && diagramEntry.error.isEmpty()) {
                diagramEntry.error = QCoreApplication::translate("ReadingView", "暂不支持此 Markmap 语法。");
            }
            if (!state.printPrefix.isEmpty() && state.printError.isEmpty() && !diagramEntry.error.isEmpty()) {
                state.printError = pyplotDisabled ? diagramEntry.error : node.language + " " + diagramEntry.error;
            }
            const bool mathError = displayMathBlock && !diagramSuccess;
            const bool graphic = diagramSuccess || diagramPending || markmapValid;
            const auto gap = list >= 0 && list == state.previousList ? 0 : qMax(state.previousMargin, graphic ? 16. : size * (heading ? 1.2 : 1.));
            block.setLineHeight(size * (heading ? 1.35 : state.spacing), QTextBlockFormat::FixedHeight);
            if (heading) {
                block.setHeadingLevel(node.level);
                block.setProperty(HeadingId, node.id);
                if (state.folding) block.setLineHeight(size * 1.4, QTextBlockFormat::FixedHeight);
                format.setProperty(QTextFormat::FontPixelSize, size);
                format.setFontWeight(QFont::Bold);
            }
            if (node.type == CMARK_NODE_TABLE) {
                const int numRows = static_cast<int>(node.children.size()) - 1;
                const int numCols = node.children.size() >= 2
                    ? static_cast<int>(article.nodes.at(node.children.at(1)).children.size())
                    : 0;
                if (numRows <= 0 || numCols <= 0) {
                    while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
                    skipChildren = true;
                    break;
                }
                info.hasTable = true;
                qreal tableTopMargin = 0.0;
                if (state.firstBlock) {
                    state.firstBlock = false;
                    state.frame.setTopMargin(16);
                    state.view.document()->rootFrame()->setFrameFormat(state.frame);
                    collapseEmptyAnchorBlock(cursor);
                    recordFirstPos();
                    tableTopMargin = gap;
                } else if (state.reuseCurrentBlock) {
                    state.reuseCurrentBlock = false;
                    collapseEmptyAnchorBlock(cursor);
                    recordFirstPos();
                    tableTopMargin = qMax(0.0, gap - state.previousMargin);
                } else {
                    tableTopMargin = state.previousHeading ? (gap + .25 * state.font.pixelSize() * 1.5 + 1) : gap;
                }
                QTextTableFormat tableFmt;
                tableFmt.setAlignment(Qt::AlignLeft);
                tableFmt.setBorder(0);
                tableFmt.setCellSpacing(0);
                tableFmt.setCellPadding(0);
                tableFmt.setTopMargin(tableTopMargin);
                tableFmt.setBottomMargin(size);
                tableFmt.setLeftMargin(baseLeft);
                tableFmt.setRightMargin(baseRight);
                auto *qtTable = cursor.insertTable(numRows, numCols, tableFmt);
                tables.append({qtTable, available});
                activeTable = qtTable;
                activeTableRow = -1;
                activeTableCol = -1;
                int lastIdx = i;
                while (!article.nodes.at(lastIdx).children.isEmpty()) lastIdx = article.nodes.at(lastIdx).children.last();
                activeTableEndIdx = lastIdx;
                activeTableAligns.clear();
                activeTableAligns.reserve(numCols);
                const auto &markers = article.nodes.at(node.children.at(1)).children;
                for (const int markerIdx : markers) {
                    const auto marker = article.nodes.at(markerIdx).text.trimmed();
                    const bool left = marker.startsWith(':');
                    const bool right = marker.endsWith(':');
                    if (left && right) activeTableAligns.append(Qt::AlignHCenter);
                    else if (right) activeTableAligns.append(Qt::AlignRight);
                    else if (left) activeTableAligns.append(Qt::AlignLeft);
                    else activeTableAligns.append(Qt::Alignment());
                }
                state.previousMargin = size + 1.0;
                state.previousHeading = false;
                state.singleBreak = true;
                state.previousList = list;
                break;
            }
            const qreal prePadding = rawError ? 16. : 0.;
            if (state.firstBlock) {
                state.firstBlock = false;
                state.frame.setTopMargin(16 + gap + prePadding);
                state.view.document()->rootFrame()->setFrameFormat(state.frame);
                cursor.setBlockFormat(block);
            } else if (state.reuseCurrentBlock) {
                state.reuseCurrentBlock = false;
                block.setTopMargin(qMax(0.0, gap - state.previousMargin) + prePadding);
                cursor.setBlockFormat(block);
                cursor.setBlockCharFormat(format);
            } else {
                if (state.previousHeading) {
                    block.setTopMargin(gap + .25 * state.font.pixelSize() * 1.5 + 1 + prePadding);
                } else if (state.previousList >= 0 || state.singleBreak) {
                    block.setTopMargin(gap + prePadding);
                } else {
                    // Paragraphs contribute a blank line to WebEngine plain-text selections.
                    QTextBlockFormat separator;
                    separator.setLineHeight(gap, QTextBlockFormat::FixedHeight);
                    const auto prevFmt = cursor.blockFormat();
                    if (block.hasProperty(QuoteGroup) && prevFmt.hasProperty(QuoteGroup)
                        && prevFmt.intProperty(QuoteGroup) == block.intProperty(QuoteGroup)) {
                        separator.setProperty(QuoteGroup, block.intProperty(QuoteGroup));
                        separator.setProperty(QuoteBorder, qMin(prevFmt.intProperty(QuoteBorder), block.intProperty(QuoteBorder)));
                    }
                    if (block.hasProperty(AlertBgColor) && prevFmt.hasProperty(AlertBgColor)
                        && prevFmt.property(AlertBgColor) == block.property(AlertBgColor)
                        && prevFmt.property(AlertBorderColor) == block.property(AlertBorderColor)) {
                        separator.setProperty(AlertBgColor, block.property(AlertBgColor));
                        separator.setProperty(AlertBorderColor, block.property(AlertBorderColor));
                    }
                    cursor.insertBlock(separator);
                    recordFirstPos();
                    if (prePadding > 0) block.setTopMargin(prePadding);
                }
                cursor.insertBlock(block, format);
            }
            recordFirstPos();
            if (heading && info.headingBlockOffset < 0) info.headingBlockOffset = cursor.blockNumber() - startDocBlock;
            state.previousMargin = graphic ? 16. : size * (heading ? .6 : 1.);
            state.previousHeading = heading && node.level <= 2;
            state.singleBreak = false;
            if (markmapValid) {
                block.setProperty(DiagramId, QStringLiteral("diagram-%1").arg(diagramIndex));
                block.setProperty(DiagramLightBackdrop, true);
                block.setProperty(FigureRect, QRectF(baseLeft, 0, svgWidth(), 320));
                block.setLineHeight(320, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                state.singleBreak = true;
            } else if (diagramPending) {
                const qreal phW = qMin(available, 360.0);
                const qreal phH = 120.0;
                block.setProperty(DiagramId, diagIdStr);
                block.setProperty(DiagramPending, true);
                if (!diagramExternalKey.isEmpty()) block.setProperty(DiagramExternalKey, diagramExternalKey);
                block.setProperty(DiagramAvailableWidth, available);
                block.setProperty(DiagramMaxWidth, mermaidBlock ? svgWidth() : available);
                block.setProperty(DiagramBaseLineHeight, blockLineH);
                block.setProperty(DiagramBaseline, blockBaseline);
                if (plantUmlBlock || graphvizBlock || simplePlotBlock || flowchartBlock || waveDromBlock || mermaidBlock) {
                    block.setProperty(DiagramLightBackdrop, true);
                }
                block.setProperty(FigureRect, QRectF(qMax(0., (available - phW) / 2.), 0., phW, phH));
                block.setLineHeight(phH + blockLineH - blockBaseline, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                state.singleBreak = true;
            } else if (diagramSuccess) {
                const auto &image = diagramEntry.image;
                const QSizeF natural = diagramEntry.displaySize.isValid() ? diagramEntry.displaySize : QSizeF(image.size());
                const qreal ratio = natural.width() / natural.height();
                const qreal width = qMin(natural.width(), mermaidBlock ? svgWidth() : available);
                const qreal height = width / ratio;
                const auto lineHeight = state.font.pixelSize() * state.spacing;
                const QFontMetricsF metrics(state.font);
                const auto scale = state.view.devicePixelRatioF();
                const auto baseline = qFloor((lineHeight * scale + qRound(metrics.ascent() * scale)
                                              - qCeil(metrics.descent() * scale)) / 2) / scale;
                const auto offset = qMax(0., baseline - height);
                const auto id = QStringLiteral("diagram-%1").arg(diagramIndex);
                state.diagrams.insert(id, diagramEntry.png);
                block.setProperty(DiagramId, id);
                block.setProperty(DiagramSize, natural);
                if (plantUmlBlock || graphvizBlock || simplePlotBlock || flowchartBlock || waveDromBlock || mermaidBlock) {
                    block.setProperty(DiagramLightBackdrop, true);
                }
                block.setProperty(FigureImage, image);
                if (!diagramEntry.svg.isEmpty()) block.setProperty(FigureSvgData, diagramEntry.svg);
                if (displayMathBlock && !node.mathTag.isEmpty()) block.setProperty(FigureTag, node.mathTag);
                block.setProperty(FigureRect, QRectF(qMax(0., (available - width) / 2.), offset, width, height));
                block.setLineHeight(offset + height + lineHeight - baseline, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                state.singleBreak = true;
            } else if (rawError) {
                const auto codeLineHeight = 1.6 * state.font.pixelSize() + 2 / state.view.devicePixelRatioF();
                auto code = node.text;
                if (code.endsWith('\n')) code.chop(1);
                const auto lines = code.split('\n');
                QTextCharFormat codeFormat = format;
                codeFormat.setFontFamilies({"Liberation Mono", "Noto Sans CJK SC", "monospace"});
                codeFormat.setForeground(QColor(Theme::isDark() ? "#abb2bf" : "#383a42"));
                block.setProperty(CodeLine, true);
                block.setProperty(RawCodeStart, true);
                block.setProperty(CodeLastLineOffset, static_cast<int>(lines.size()) - 1);
                block.setLeftMargin(baseLeft + 16);
                block.setRightMargin(baseRight + 16);
                block.setLineHeight(codeLineHeight, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                cursor.setBlockCharFormat(codeFormat);
                cursor.insertText(lines.first(), codeFormat);
                QTextBlockFormat cont;
                cont.setProperty(CodeLine, true);
                cont.setLeftMargin(baseLeft + 16);
                cont.setRightMargin(baseRight + 16);
                cont.setLineHeight(codeLineHeight, QTextBlockFormat::FixedHeight);
                int sourceLine = block.intProperty(SourceLine);
                for (int j = 1; j < lines.size(); ++j) {
                    ++sourceLine;
                    cont.setProperty(SourceLine, sourceLine);
                    cont.setProperty(SourceLineOffset, sourceLine - topStartLine);
                    cursor.insertBlock(cont, codeFormat);
                    cursor.insertText(lines.at(j), codeFormat);
                }
                auto message = QCoreApplication::translate("Web", "图表渲染失败：") + diagramEntry.error;
                message.replace("\r\n", "\n");
                QTextCharFormat errorFormat = format;
                errorFormat.setForeground(QColor("#b42318"));
                QTextBlockFormat errorBlock;
                errorBlock.setLeftMargin(baseLeft);
                errorBlock.setRightMargin(baseRight);
                errorBlock.setLineHeight(state.font.pixelSize() * state.spacing, QTextBlockFormat::FixedHeight);
                errorBlock.setTopMargin(16 + state.font.pixelSize());
                for (const auto &errLine : message.split('\n')) {
                    cursor.insertBlock(errorBlock, errorFormat);
                    cursor.insertText(errLine, errorFormat);
                    errorBlock.setTopMargin(0);
                }
                state.previousMargin = state.font.pixelSize();
                state.singleBreak = false;
            } else if (mathError) {
                QTextCharFormat errorFormat = format;
                errorFormat.setForeground(QColor("#b42318"));
                cursor.insertText(block.stringProperty(MathSource), errorFormat);
                state.singleBreak = false;
            } else if (node.type == CMARK_NODE_CODE_BLOCK) {
                ArticleNode codeNode = node;
                if (pyplotDisabled) codeNode.language = QStringLiteral("python");
                insertCode(cursor, codeNode, state.font.pixelSize(), state.view.devicePixelRatioF(), topStartLine, !state.printPrefix.isEmpty(), state.syntaxCache);
                state.singleBreak = true;
                if (codeNode.language.isEmpty()) state.previousMargin += 16;
            } else if (node.type == CMARK_NODE_PARAGRAPH && article.contents.contains(i)) {
                // Render [[toc]] as numbered, underlined clickable heading links.
                int minLevel = 6;
                for (int hIdx : article.headings) minLevel = qMin(minLevel, article.nodes.at(hIdx).level);
                QList<int> levelCounts(7, 0);
                int prevLvl = minLevel;
                for (int h = 0; h < article.headings.size(); ++h) {
                    const auto &hd = article.nodes.at(article.headings.at(h));
                    const int rel = qBound(0, hd.level - minLevel, 5);
                    if (hd.level < prevLvl) {
                        for (int lv = rel + 1; lv < levelCounts.size(); ++lv) levelCounts[lv] = 0;
                    }
                    prevLvl = hd.level;
                    const int ord = ++levelCounts[rel];
                    QTextBlockFormat tocFmt = block;
                    tocFmt.setTopMargin(h == 0 ? block.topMargin() : 2.0);
                    tocFmt.setLeftMargin(baseLeft + rel * 24.0 + 36.0);
                    tocFmt.setProperty(ListNumber, ord);
                    QTextCharFormat linkFmt = format;
                    linkFmt.setAnchor(true);
                    linkFmt.setAnchorHref("#" + hd.id);
                    linkFmt.setForeground(QColor(Theme::isDark() ? "#8cb4ff" : "#3567c7"));
                    if (h > 0) cursor.insertBlock(tocFmt, linkFmt);
                    else cursor.setBlockFormat(tocFmt);
                    recordFirstPos();
                    const int linkStart = cursor.position() - baseCharPos;
                    cursor.insertText(hd.text, linkFmt);
                    info.localDecorations.append({linkStart, cursor.position() - baseCharPos, linkFmt.foreground().color(), false});
                }
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
            } else if (alertCont) {
                if (alertCont->blocks.first() == i) {
                    block.setTopMargin(qMax(block.topMargin(), 30.0));
                    cursor.setBlockFormat(block);
                    if (!alertCont->title.isEmpty()) {
                        QTextCharFormat titleFmt = format;
                        titleFmt.setFontWeight(QFont::Bold);
                        titleFmt.setForeground(block.property(AlertBorderColor).value<QColor>());
                        cursor.insertText(alertCont->title, titleFmt);
                        cursor.insertText(QString(QChar::LineSeparator), format);
                        stripNextAlertMarker = true;
                    }
                } else {
                    block.setTopMargin(6.0);
                    cursor.setBlockFormat(block);
                }
                state.previousMargin = 22.0;
                state.singleBreak = true;
            } else if (inStepsContainer) {
                if (block.hasProperty(StepNumber) && block.intProperty(StepNumber) > 1) {
                    block.setTopMargin(qMax(block.topMargin(), 14.0));
                    cursor.setBlockFormat(block);
                }
                state.singleBreak = true;
            }
            state.previousList = list;
            break;
        }
        case CMARK_NODE_IMAGE: {
            const auto &imageInfo = article.images.value(i);
            const bool embedded = node.url.startsWith("data:image/") && node.url.contains(";base64,");
            const auto path = embedded ? QString() : state.directory.filePath(QUrl::fromPercentEncoding(node.url.toUtf8()));
            QByteArray svgBytes;
            QImage image;
            QSizeF natural;
            if (isSvgFilePath(path)) {
                QFile file(path);
                if (file.open(QIODevice::ReadOnly)) {
                    svgBytes = file.readAll();
                    natural = svgNaturalSize(svgBytes);
                    if (!natural.isValid()) svgBytes.clear();
                }
            }
            if (embedded) {
                image = QImage::fromData(QByteArray::fromBase64(node.url.mid(node.url.indexOf(',') + 1).toLatin1()));
            } else if (svgBytes.isEmpty()) {
                const auto version = localImageVersion(path);
                const auto cached = state.imageCache.constFind(path);
                if (cached != state.imageCache.cend() && cached->first == version) {
                    image = cached->second;
                } else {
                    image = QImage(path);
                    if (!image.isNull()) state.imageCache.insert(path, {version, image});
                }
            }
            if (svgBytes.isEmpty()) {
                if (image.isNull()) {
                    if (node.children.isEmpty()) cursor.insertText(imageInfo.label.isEmpty() ? QFileInfo(path).fileName() : imageInfo.label, format);
                    break;
                }
                natural = QSizeF(image.size());
            }
            if (!imageInfo.figure || footnote) {
                const qreal maxH = state.font.pixelSize() * 1.4;
                const qreal ratio = natural.height() > 0 ? natural.width() / natural.height() : 1.0;
                const qreal h = qMin(natural.height(), maxH);
                const qreal w = h * ratio;
                QTextCharFormat objFmt = format;
                objFmt.setObjectType(inlineMathObjectType);
                if (!svgBytes.isEmpty()) objFmt.setProperty(InlineMathSvgData, svgBytes);
                else objFmt.setProperty(InlineMathImage, image);
                objFmt.setProperty(InlineMathSize, QSizeF(w, h));
                objFmt.setProperty(InlineMathDescent, 2.0);
                objFmt.setProperty(InlineMathTex, imageInfo.label);
                if (activeTable) {
                    const auto width = imageInfo.width.toDouble();
                    const auto height = imageInfo.height.toDouble();
                    const auto preferred = width > 0 ? width : (height > 0 ? height * ratio : natural.width());
                    objFmt.setProperty(InlineImageSize, QSizeF(preferred, height > 0 ? height : preferred / ratio));
                }
                cursor.insertText(QString(QChar::ObjectReplacementCharacter), objFmt);
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
                break;
            }
            auto block = cursor.blockFormat();
            const qreal available = qMax(1., state.viewportWidth - 2 * state.padding - block.leftMargin() - block.rightMargin());
            const qreal ratio = natural.width() / qMax(1.0, natural.height());
            qreal width = imageInfo.width.toDouble();
            if (imageInfo.width.endsWith('%')) width = imageInfo.width.chopped(1).toDouble() * available / 100;
            if (imageInfo.width.isEmpty()) width = imageInfo.height.isEmpty() ? natural.width() : imageInfo.height.toDouble() * ratio;
            width = qMin(width, available);
            const auto height = imageInfo.height.isEmpty() ? width / ratio : imageInfo.height.toDouble();
            // The Web selection includes the caption and a line break, without an object replacement character.
            if (!svgBytes.isEmpty()) block.setProperty(FigureSvgData, svgBytes);
            else block.setProperty(FigureImage, image);
            if (format.isAnchor() && !format.anchorHref().isEmpty()) {
                block.setProperty(FigureLink, format.anchorHref());
            }
            const auto lineHeight = state.font.pixelSize() * state.spacing;
            const QFontMetricsF metrics(state.font);
            // Inline images sit on the baseline. Reserve the descent in device pixels.
            const auto scale = state.view.devicePixelRatioF();
            const auto baseline = qFloor((lineHeight * scale + qRound(metrics.ascent() * scale)
                                          - qCeil(metrics.descent() * scale)) / 2) / scale;
            const auto offset = qMax(0., baseline - height);
            const bool hasCaption = !imageInfo.label.isEmpty() && !format.isAnchor();
            const qreal left = block.leftMargin() + (hasCaption ? (available - width) / 2 : 0.);
            block.setProperty(FigureRect, QRectF(left, offset, width, height));
            block.setLineHeight(offset + height + lineHeight - baseline, QTextBlockFormat::FixedHeight);
            cursor.setBlockFormat(block);
            if (hasCaption) {
                QTextBlockFormat caption;
                caption.setLeftMargin(block.leftMargin());
                caption.setRightMargin(block.rightMargin());
                caption.setLineHeight(state.font.pixelSize() * state.spacing, QTextBlockFormat::FixedHeight);
                caption.setAlignment(Qt::AlignHCenter);
                format.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#656d76"));
                cursor.insertBlock(caption, format);
                if (node.children.isEmpty()) cursor.insertText(imageInfo.label, format);
            } else if (format.isAnchor()) {
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
            }
            state.singleBreak = true;
            break;
        }
        case CMARK_NODE_HTML_INLINE: {
            const QString rawTag = node.text.trimmed();
            if (rawTag.startsWith("<!--")) break;
            static const QRegularExpression brRe(R"(^<br\s*/?>$)", QRegularExpression::CaseInsensitiveOption);
            if (brRe.match(rawTag).hasMatch()) {
                cursor.insertText(QString(QChar::LineSeparator), format);
                break;
            }
            static const QRegularExpression closeTagRe(R"(^</([a-zA-Z]+)\s*>$)");
            if (const auto cm = closeTagRe.match(rawTag); cm.hasMatch()) {
                const QString name = cm.captured(1).toLower();
                for (int k = static_cast<int>(htmlStack.size()) - 1; k >= 0; --k) {
                    if (htmlStack[k].tag == name) {
                        if (name == "kbd" && htmlStack[k].kbdStart >= 0 && baseCharPos >= 0) {
                            const int endPos = cursor.position() - baseCharPos;
                            if (endPos > htmlStack[k].kbdStart) {
                                info.localDecorations.append({htmlStack[k].kbdStart, endPos, {}, true});
                            }
                            padAfter(cursor);
                        }
                        htmlStack.removeAt(k);
                        rebuildActiveHtml();
                        break;
                    }
                }
                break;
            }
            static const QRegularExpression openTagRe(R"(^<([a-zA-Z]+)(\s[^>]*)?>$)");
            if (const auto om = openTagRe.match(rawTag); om.hasMatch()) {
                const QString name = om.captured(1).toLower();
                const QString attrs = om.captured(2);
                QTextCharFormat fmt;
                int kbdStart = -1;
                bool recognized = true;
                if (name == "kbd") {
                    padAfter(cursor);
                    fmt.setFontFamilies({"Liberation Mono", "monospace"});
                    fmt.setProperty(QTextFormat::FontPixelSize, qMax(11, qRound(state.font.pixelSize() * 0.85)));
                    fmt.setForeground(QColor(Theme::isDark() ? "#e6edf3" : "#24292f"));
                    if (baseCharPos >= 0) kbdStart = cursor.position() - baseCharPos;
                } else if (name == "font") {
                    static const QRegularExpression colorRe(R"re(\bcolor\s*=\s*(?:"([^"]+)"|'([^']+)'|([^\s>]+)))re", QRegularExpression::CaseInsensitiveOption);
                    if (const auto colM = colorRe.match(attrs); colM.hasMatch()) {
                        const QString val = !colM.captured(1).isEmpty() ? colM.captured(1)
                            : (!colM.captured(2).isEmpty() ? colM.captured(2) : colM.captured(3));
                        const QColor c(val.trimmed());
                        if (c.isValid()) fmt.setForeground(c);
                    }
                } else if (name == "b" || name == "strong") {
                    fmt.setFontWeight(QFont::Bold);
                } else if (name == "i" || name == "em") {
                    fmt.setFontItalic(true);
                } else if (name == "u") {
                    fmt.setFontUnderline(true);
                } else if (name == "s" || name == "del") {
                    fmt.setFontStrikeOut(true);
                } else if (name == "sup") {
                    fmt.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
                } else if (name == "sub") {
                    fmt.setVerticalAlignment(QTextCharFormat::AlignSubScript);
                } else if (name == "mark") {
                    fmt.setProperty(QTextFormat::UserProperty + 50, true);
                } else {
                    recognized = false;
                }
                if (recognized) {
                    htmlStack.append({name, fmt, kbdStart});
                    rebuildActiveHtml();
                    break;
                }
            }
            const QString plain = stripHtmlToPlainText(node.text);
            if (!plain.isEmpty()) cursor.insertText(plain, format);
            break;
        }
        case CMARK_NODE_FOOTNOTE_REFERENCE:
        case CMARK_NODE_INLINE_FOOTNOTE:
            if (!node.url.isEmpty()) {
                const QString num = node.url.mid(3);
                auto blkFmt = cursor.blockFormat();
                auto targets = blkFmt.property(AnchorTarget).toStringList();
                targets.append(node.id);
                blkFmt.setProperty(AnchorTarget, targets);
                cursor.setBlockFormat(blkFmt);
                auto fnFmt = format;
                fnFmt.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
                fnFmt.setAnchor(true);
                fnFmt.setAnchorHref("#" + state.printPrefix + node.url.mid(1));
                fnFmt.setForeground(QColor(Theme::isDark() ? "#8cb4ff" : "#3567c7"));
                cursor.insertText("[" + num + "]", fnFmt);
            }
            if (node.type == CMARK_NODE_INLINE_FOOTNOTE) {
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
            }
            break;
        case CMARK_NODE_STRONG:
            format.setFontWeight(QFont::Bold);
            if (accentNextStepTitle) {
                format.setForeground(QColor(Theme::isDark() ? "#58a6ff" : "#2563eb"));
                accentNextStepTitle = false;
            }
            break;
        case CMARK_NODE_EMPH: format.setFontItalic(true); break;
        case CMARK_NODE_STRIKETHROUGH: format.setFontStrikeOut(true); break;
        case CMARK_NODE_MARK:
            format.setProperty(QTextFormat::UserProperty + 50, true);
            break;
        case CMARK_NODE_FORMULA_INLINE:
        case CMARK_NODE_CUSTOM_INLINE:
            if (node.math != ArticleNode::MathKind::None) {
                if (cursor.blockFormat().hasProperty(MathSource)) break;
                const bool display = node.math == ArticleNode::MathKind::Display;
                const qreal fontPx = format.hasProperty(QTextFormat::FontPixelSize)
                    ? format.doubleProperty(QTextFormat::FontPixelSize) : static_cast<qreal>(state.font.pixelSize());
                const QColor fg = format.foreground().style() != Qt::NoBrush ? format.foreground().color() : Theme::color("text");
                const QString mKey = QStringLiteral("%1\x1f%2\x1f%3\x1f%4\x1f%5")
                    .arg(display ? QStringLiteral("1") : QStringLiteral("0"),
                         QString::number(qRound(fontPx * 10.0)),
                         QString::number(fg.rgba(), 16),
                         QString::number(state.view.devicePixelRatioF(), 'f', 2), node.text);
                MathRenderer::Result res;
                const auto cachedMath = state.inlineMathCache.constFind(mKey);
                if (cachedMath != state.inlineMathCache.cend()) {
                    res = cachedMath.value();
                } else {
                    res = MathRenderer::render(node.text, display, fontPx, fg, state.view.devicePixelRatioF() * 2.0, false);
                    state.inlineMathCache.insert(mKey, res);
                }
                if (res.isValid()) {
                    QTextCharFormat objFmt = format;
                    objFmt.setObjectType(inlineMathObjectType);
                    objFmt.setProperty(InlineMathImage, res.image);
                    objFmt.setProperty(InlineMathSize, res.logicalSize);
                    objFmt.setProperty(InlineMathDescent, res.descent);
                    objFmt.setProperty(InlineMathTex, node.text);
                    cursor.insertText(QString(QChar::ObjectReplacementCharacter), objFmt);
                } else {
                    if (!state.printPrefix.isEmpty() && state.printError.isEmpty()) state.printError = res.error;
                    auto errFmt = format;
                    errFmt.setForeground(QColor("#b42318"));
                    cursor.insertText(node.text, errFmt);
                }
            } else {
                if (node.script == ArticleNode::Script::Subscript) format.setVerticalAlignment(QTextCharFormat::AlignSubScript);
                else if (node.script == ArticleNode::Script::Superscript) format.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
                if (node.children.isEmpty() && !node.text.isEmpty()) cursor.insertText(node.text, format);
            }
            break;
        case CMARK_NODE_SOFTBREAK:
            if (stripNextAlertMarker) {
                stripNextAlertMarker = false;
                break;
            }
            cursor.insertText(QStringLiteral(" "), format);
            break;
        case CMARK_NODE_LINEBREAK:
            cursor.insertText(QString(QChar::LineSeparator), format);
            break;
        case CMARK_NODE_CODE:
            padAfter(cursor);
            format.setFontFamilies({"Liberation Mono", "monospace"});
            format.setForeground(QColor(Theme::isDark() ? "#f472b6" : "#be123c"));
            if (baseCharPos >= 0) {
                info.localDecorations.append({cursor.position() - baseCharPos,
                                              cursor.position() - baseCharPos + static_cast<int>(node.text.size()), {}, false});
            }
            cursor.insertText(node.text, format);
            padAfter(cursor);
            break;
        case CMARK_NODE_TEXT: {
            QString textChunk = node.text;
            if (stripNextAlertMarker) {
                static const QRegularExpression alertTagRe(R"(^\[!(?:NOTE|TIP|IMPORTANT|WARNING|CAUTION)\][ \t]*)", QRegularExpression::CaseInsensitiveOption);
                if (const auto m = alertTagRe.match(textChunk); m.hasMatch()) {
                    textChunk.remove(0, m.capturedLength());
                    if (textChunk.isEmpty()) break;
                    stripNextAlertMarker = false;
                }
            }
            if (stripNextStepStar && textChunk.startsWith(u'★')) {
                textChunk.remove(0, 1);
                stripNextStepStar = false;
                if (textChunk.isEmpty()) break;
            }
            if (format.boolProperty(QTextFormat::UserProperty + 50) && baseCharPos >= 0 && !textChunk.isEmpty()) {
                info.localDecorations.append({cursor.position() - baseCharPos,
                                              cursor.position() - baseCharPos + static_cast<int>(textChunk.size()),
                                              {}, false, true});
            }
            if (format.isAnchor() && baseCharPos >= 0) {
                info.localDecorations.append({cursor.position() - baseCharPos,
                                              cursor.position() - baseCharPos + static_cast<int>(textChunk.size()),
                                              format.foreground().color(), false});
            }
            auto matches = pictograph.globalMatch(textChunk);
            qsizetype start = 0;
            while (matches.hasNext()) {
                const auto match = matches.next();
                cursor.insertText(textChunk.mid(start, match.capturedStart() - start), format);
                auto emoji = format;
                auto bitmap = state.font;
                const auto size = format.hasProperty(QTextFormat::FontPixelSize)
                        ? format.doubleProperty(QTextFormat::FontPixelSize) : state.font.pixelSize();
                bitmap.setPixelSize(qRound(size * 1.25));
                emoji.setProperty(QTextFormat::FontPixelSize, bitmap.pixelSize());
                emoji.setFontLetterSpacingType(QFont::AbsoluteSpacing);
                emoji.setFontLetterSpacing(bitmap.pixelSize() - QFontMetricsF(bitmap).horizontalAdvance(match.captured()));
                cursor.insertText(match.captured(), emoji);
                start = match.capturedEnd();
            }
            cursor.insertText(textChunk.mid(start), format);
            break;
        }
        default:
            break;
        }
        if (!skipChildren) {
            for (int child : node.children) {
                if (child >= nodeStart && child < nodeEnd) {
                    parents[child - nodeStart] = i;
                    formats[child - nodeStart] = format;
                }
            }
        }
        if (activeTable && i >= activeTableEndIdx) finishActiveTable();
    }
    finishActiveTable();
    for (const auto &entry : tables) layoutTable(entry.table, entry.available);
    if (baseCharPos < 0) info.blockCount = 0;
    else info.blockCount = state.reuseCurrentBlock ? (cursor.blockNumber() - startDocBlock) : (cursor.blockNumber() - startDocBlock + 1);
    info.endMargin = state.previousMargin;
    info.endHeading = state.previousHeading;
    info.endSingleBreak = state.singleBreak;
    info.endList = state.previousList;
    return info;
}

// CSS centers the extra line spacing separately for each font on a shared baseline.
static qreal positionLines(const QTextBlock &block, bool folding) {
    auto *layout = block.layout();
    const auto height = block.blockFormat().lineHeight();
    if (block.blockFormat().boolProperty(CodeLine)) {
        // Inline fallback glyphs share the primary monospace baseline.
        const QFontMetricsF metrics(block.charFormat().font());
        auto line = layout->lineAt(0);
        line.setPosition({line.x(), (height + metrics.ascent() - metrics.descent()) / 2 - line.ascent()});
        return 0;
    }
    const bool isTable = block.blockFormat().hasProperty(TableRowIndex);
    const bool hasInlineMath = block.text().contains(QChar::ObjectReplacementCharacter);
    qreal tableCapHeight = 0;
    if (isTable) {
        QFont rowFont = block.document()->defaultFont();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto frag = it.fragment();
            if (!frag.isValid() || frag.charFormat().objectType() == inlineMathObjectType) continue;
            if (frag.charFormat().hasProperty(QTextFormat::FontPixelSize)) {
                rowFont.setPixelSize(frag.charFormat().intProperty(QTextFormat::FontPixelSize));
                break;
            }
        }
        const QFontMetricsF metrics(rowFont);
        tableCapHeight = metrics.capHeight() > 0 ? metrics.capHeight() : (metrics.ascent() - metrics.descent());
    }
    qreal y = 0;
    for (int i = 0; i < layout->lineCount(); ++i) {
        auto line = layout->lineAt(i);
        const qreal lineH = isTable ? qMax(height, line.height()) : height;
        qreal above = 0;
        qreal below = 0;
        if (isTable) {
            // Optically center table text using cap height so fonts with extra
            // top ascent headroom (e.g. CJK UI fonts) sit balanced in the cell.
            above = (lineH + tableCapHeight) / 2.0;
            below = lineH - above;
        } else {
            const auto runs = line.glyphRuns();
            for (const auto &run : runs) {
                // Chromium uses the surrounding text metrics for fallback emoji.
                if (runs.size() > 1 && run.rawFont().familyName() == "Noto Color Emoji") continue;
                const auto font = run.rawFont();
                const auto leading = (height - font.ascent() - font.descent()) / 2;
                above = qMax(above, font.ascent() + leading);
                below = qMax(below, font.descent() + leading);
            }
        }
        if (hasInlineMath) {
            const int lineStart = line.textStart();
            const int lineEnd = lineStart + line.textLength();
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto frag = it.fragment();
                if (!frag.isValid() || frag.charFormat().objectType() != inlineMathObjectType) continue;
                const int localPos = frag.position() - block.position();
                if (localPos < lineStart || localPos >= lineEnd) continue;
                const auto sz = frag.charFormat().property(InlineMathSize).toSizeF();
                const qreal desc = frag.charFormat().doubleProperty(InlineMathDescent);
                if (frag.charFormat().hasProperty(InlineImageSize) && isTable) {
                    above = lineH / 2.0 - desc;
                    below = lineH - above;
                    break;
                }
                if (isTable) {
                    const qreal mathAbove = sz.height() - desc + 2.0;
                    const qreal mathBelow = desc + 2.0;
                    if (above < mathAbove) above = qMin(lineH - mathBelow, mathAbove);
                    if (lineH - above < mathBelow) above = qMax(0.0, lineH - mathBelow);
                    below = lineH - above;
                } else {
                    above = qMax(above, sz.height() - desc + 2.0);
                    below = qMax(below, desc + 2.0);
                }
            }
        }
        // The fold button extends the heading below its text baseline.
        const auto extra = folding && block.blockFormat().headingLevel() ? height * .05 / 1.4 : 0.;
        line.setPosition({line.x(), y + above - line.ascent() - extra / 2});
        y += above + below;
    }
    return isTable ? 0.0 : (y - layout->lineCount() * height);
}

void ReadingView::rebuildDecorations() {
    decorations.clear();
    for (const auto &tb : std::as_const(topBlocks_)) {
        if (tb.localDecorations.isEmpty() || tb.blockCount <= 0) continue;
        const auto firstBlock = document()->findBlockByNumber(tb.firstBlockNum);
        if (!firstBlock.isValid()) continue;
        const int base = firstBlock.position();
        for (const auto &dec : tb.localDecorations) {
            decorations.append({base + dec.start, base + dec.end, dec.underline, dec.kbd, dec.mark});
        }
    }
}

void ReadingView::rebuildPoints() {
    // Both axes use the same block boundaries. Blank source lines interpolate
    // between neighbours, and line zero includes the document's top padding.
    points_ = {{0, 0, 0}};
    maxBlockExtent_ = 200.0;
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) continue;
        const auto style = block.blockFormat();
        qreal ext = style.hasProperty(TableRowIndex)
            ? document()->documentLayout()->blockBoundingRect(block).height()
            : (block.layout() ? block.layout()->lineCount() * style.lineHeight() : 0.0);
        if (style.hasProperty(CodeLastLineOffset)) {
            ext = codePanelBottom(block, style) - document()->documentLayout()->blockBoundingRect(block).top();
        }
        if (style.hasProperty(FigureRect)) ext = qMax(ext, style.property(FigureRect).toRectF().bottom());
        if (style.hasProperty(AlertBgColor)) ext = qMax(ext, 600.0);
        if (ext > maxBlockExtent_) maxBlockExtent_ = ext;

        const int line = sourceLineOf(block);
        if (line <= points_.last().line) continue;
        const auto top = document()->documentLayout()->blockBoundingRect(block).top() - (style.hasProperty(RawCodeStart) ? 16 : 0);
        points_.append({line, block.position(), top});
    }
    points_.append({static_cast<int>(source_.count('\n')) + 1, document()->characterCount() - 1, document()->size().height()});
}

bool ReadingView::tryIncrementalPatch(const ParsedArticle &article, const RenderStyleKey &style) {
    if (topBlocks_.isEmpty() || !collapsed_.isEmpty() || !(style == lastStyleKey_)) return false;
    if (article.nodes.isEmpty() || article.nodes.constFirst().children.isEmpty()) return false;

    if (!article.footnotes.isEmpty()) return false;
    const auto &roots = article.nodes.constFirst().children;
    const int oldN = static_cast<int>(topBlocks_.size());
    const int newN = static_cast<int>(roots.size());
    const QDir dir(directory_);
    const auto lineStarts = computeLineStarts(source_);

    QList<int> diagStarts(newN, 0);
    QList<int> pyStarts(newN, 0);
    QList<QString> newFingerprints(newN);
    QList<int> newStartLines(newN, 0);
    int diagRunning = 0;
    int pyRunning = 0;
    for (int k = 0; k < newN; ++k) {
        const int nodeStart = roots.at(k);
        const int nodeEnd = (k + 1 < newN) ? roots.at(k + 1) : static_cast<int>(article.nodes.size());
        diagStarts[k] = diagRunning;
        pyStarts[k] = pyRunning;
        newStartLines[k] = lineOfOffset(lineStarts, article.nodes.at(nodeStart).start);
        newFingerprints[k] = topBlockFingerprint(source_, article, nodeStart, nodeEnd, dir,
                                                 diagRunning, pyRunning, plantUml_, graphviz_, pyplotResults_);
        for (int i = nodeStart; i < nodeEnd; ++i) {
            if (article.nodes.at(i).type == CMARK_NODE_CODE_BLOCK) ++diagRunning;
            if (article.nodes.at(i).isPyplot()) ++pyRunning;
        }
    }

    int prefix = 0;
    while (prefix < oldN && prefix < newN && topBlocks_.at(prefix).fingerprint == newFingerprints.at(prefix)) ++prefix;
    int suffix = 0;
    while (suffix < oldN - prefix && suffix < newN - prefix
           && topBlocks_.at(oldN - 1 - suffix).fingerprint == newFingerprints.at(newN - 1 - suffix)) ++suffix;

    int oldEnd = oldN - suffix;
    int newEnd = newN - suffix;
    if (prefix == oldN && newN > oldN) --prefix;
    if (oldEnd - prefix > oldN / 2 || newEnd - prefix > newN / 2) return false;

    QScopedValueRollback guard(layingOut_, true);
    if (oldEnd == prefix && newEnd == prefix) {
        for (int k = 0; k < newN; ++k) topBlocks_[k].startLine = newStartLines.at(k);
        rebuildPoints();
        return true;
    }

    // Include one trailing context block when present so top-margin spacing stays exact.
    if (oldEnd < oldN) {
        ++oldEnd;
        ++newEnd;
    }

    // Fall back to full reflow when the patched range or its boundaries touch a QTextTable.
    for (int k = qMax(0, prefix - 1); k < qMin(oldN, oldEnd + 1); ++k) {
        if (topBlocks_.at(k).hasTable) return false;
    }
    for (int k = prefix; k < newEnd; ++k) {
        const int nodeStart = roots.at(k);
        const int nodeEnd = (k + 1 < newN) ? roots.at(k + 1) : static_cast<int>(article.nodes.size());
        for (int i = nodeStart; i < nodeEnd; ++i) {
            if (article.nodes.at(i).type == CMARK_NODE_TABLE) return false;
        }
    }

    const int scroll = verticalScrollBar()->value();
    const int anchor = textCursor().anchor();
    const int position = textCursor().position();
    const qreal scale = devicePixelRatioF();

    QFont font;
    font.setFamilies({style.fontFamily, "Noto Color Emoji"});
    font.setPixelSize(style.fontSize);
    int padding = width() <= 500 ? 16 : 20;
    if (style.contentWidth > 0) padding = qMax(padding, (style.viewportWidth - style.contentWidth) / 2);

    const TopBlock initial;
    const auto &prevTop = prefix ? topBlocks_.at(prefix - 1) : initial;
    const int oldFirstDocBlock = topBlocks_.at(prefix).firstBlockNum;
    const int oldLastDocBlockExcl = (oldEnd < oldN) ? topBlocks_.at(oldEnd).firstBlockNum : document()->blockCount();
    const qreal oldTailExtra = topBlocks_.at(oldEnd - 1).endExtra;

    QHash<QString, QPair<QString, QImage>> imageCache;
    for (auto it = localImageCache_.cbegin(); it != localImageCache_.cend(); ++it) {
        imageCache.insert(it.key(), {it.value().version, it.value().image});
    }
    const auto prevInteractive = interactivePlots_;

    ArticleRenderState state{*this, source_, article, lineStarts, dir, style.viewportWidth, padding, style.contentWidth,
                             font, style.lineHeight, folding_, frontMatterExpanded_, plantUml_, graphviz_, pyplotResults_,
                             pendingPlantUmlKeys_, pendingGraphvizKeys_, pendingPyplotIndices_,
                             diagramCache_, lastDiagramBySource_, syntaxCache_, inlineMathCache_, nullptr, imageCache, diagrams_, prevInteractive, interactivePlots_, diagramDrawCount_,
                             document()->rootFrame()->frameFormat(), prevTop.endMargin, prevTop.endHeading, prevTop.endSingleBreak, prefix == 0, false, prevTop.endList};

    QList<TopBlock> replacement;
    replacement.reserve(newEnd - prefix);

    // At the start of the document reuse the first block, just as full reflow does.
    const auto firstChanged = document()->findBlockByNumber(oldFirstDocBlock);
    if (!firstChanged.isValid() || (prefix > 0 && firstChanged.position() == 0)) return false;
    QTextCursor editCursor(document());
    editCursor.beginEditBlock();
    const int posStart = prefix ? firstChanged.position() - 1 : 0;
    if (oldLastDocBlockExcl > oldFirstDocBlock) {
        const auto lastRemoved = document()->findBlockByNumber(oldLastDocBlockExcl - 1);
        const int posEnd = lastRemoved.position() + lastRemoved.length() - 1;
        editCursor.setPosition(posStart);
        editCursor.setPosition(posEnd, QTextCursor::KeepAnchor);
        editCursor.removeSelectedText();
    } else {
        editCursor.setPosition(posStart);
    }

    for (int k = prefix; k < newEnd; ++k) {
        const int nodeStart = roots.at(k);
        const int nodeEnd = (k + 1 < newN) ? roots.at(k + 1) : static_cast<int>(article.nodes.size());
        replacement.append(renderTopSubtree(state, editCursor, nodeStart, nodeEnd,
                                            diagStarts.at(k), pyStarts.at(k), newFingerprints.at(k)));
    }
    editCursor.endEditBlock();

    for (auto it = imageCache.cbegin(); it != imageCache.cend(); ++it) {
        localImageCache_.insert(it.key(), {it.value().first, it.value().second});
    }

    const int newLastDocBlockExcl = replacement.isEmpty()
        ? oldFirstDocBlock
        : (replacement.constLast().firstBlockNum + replacement.constLast().blockCount);
    const int deltaDocBlocks = newLastDocBlockExcl - oldLastDocBlockExcl;

    if (!replacement.isEmpty() && prevTop.endExtra > 0) {
        auto firstInserted = document()->findBlockByNumber(oldFirstDocBlock);
        if (firstInserted.isValid()) {
            auto fmt = firstInserted.blockFormat();
            fmt.setTopMargin(fmt.topMargin() + prevTop.endExtra);
            QTextCursor(firstInserted).setBlockFormat(fmt);
        }
    }

    if (newLastDocBlockExcl > oldFirstDocBlock) {
        const auto lastInserted = document()->findBlockByNumber(newLastDocBlockExcl - 1);
        if (lastInserted.isValid()) document()->documentLayout()->blockBoundingRect(lastInserted);
        bool marginsUpdated = false;
        QTextCursor marginCursor(document());
        marginCursor.beginEditBlock();
        for (int b = oldFirstDocBlock; b < newLastDocBlockExcl; ++b) {
            const auto block = document()->findBlockByNumber(b);
            if (!block.isValid() || !block.isVisible() || block.text().isEmpty()) continue;
            const auto extra = qRound(positionLines(block, folding_) * scale) / scale;
            if (b + 1 < newLastDocBlockExcl) {
                if (extra > 0 && block.next().isValid()) {
                    auto nextFmt = block.next().blockFormat();
                    nextFmt.setTopMargin(nextFmt.topMargin() + extra);
                    marginCursor.setPosition(block.next().position());
                    marginCursor.setBlockFormat(nextFmt);
                    marginsUpdated = true;
                }
            }
        }
        marginCursor.endEditBlock();
        // Re-apply line positions after margin edits: QTextDocumentLayout can relayout
        // both the modified block and its immediate follower when endEditBlock() runs.
        if (marginsUpdated) {
            const auto lastPatched = document()->findBlockByNumber(qMin(newLastDocBlockExcl, document()->blockCount() - 1));
            if (lastPatched.isValid()) document()->documentLayout()->blockBoundingRect(lastPatched);
            for (int b = oldFirstDocBlock; b <= qMin(newLastDocBlockExcl, document()->blockCount() - 1); ++b) {
                const auto block = document()->findBlockByNumber(b);
                if (block.isValid() && block.isVisible() && !block.text().isEmpty()) {
                    positionLines(block, folding_);
                }
            }
        }
        // Record endExtra for each replaced TopBlock and reconcile boundary into untouched suffix.
        for (auto &tb : replacement) {
            if (tb.blockCount <= 0) continue;
            const auto lastBlk = document()->findBlockByNumber(tb.firstBlockNum + tb.blockCount - 1);
            if (lastBlk.isValid() && lastBlk.isVisible() && !lastBlk.text().isEmpty()) {
                tb.endExtra = qRound(positionLines(lastBlk, folding_) * scale) / scale;
            }
        }
        const qreal newTailExtra = replacement.constLast().endExtra;
        if (newLastDocBlockExcl < document()->blockCount() && qAbs(newTailExtra - oldTailExtra) > 1e-6) {
            const auto afterBlock = document()->findBlockByNumber(newLastDocBlockExcl);
            if (afterBlock.isValid()) {
                auto fmt = afterBlock.blockFormat();
                fmt.setTopMargin(qMax(0.0, fmt.topMargin() + (newTailExtra - oldTailExtra)));
                QTextCursor(afterBlock).setBlockFormat(fmt);
                const auto follower = afterBlock.next().isValid() ? afterBlock.next() : afterBlock;
                document()->documentLayout()->blockBoundingRect(follower);
                for (auto blk = afterBlock; blk.isValid() && blk.blockNumber() <= follower.blockNumber(); blk = blk.next()) {
                    if (blk.isVisible() && !blk.text().isEmpty()) positionLines(blk, folding_);
                }
            }
        }
    }

    // Splice topBlocks_ and update block numbers / start lines on the untouched suffix.
    QList<TopBlock> updated;
    updated.reserve(newN);
    for (int k = 0; k < prefix; ++k) updated.append(topBlocks_.at(k));
    for (const auto &tb : replacement) updated.append(tb);
    for (int k = oldEnd; k < oldN; ++k) {
        auto tb = topBlocks_.at(k);
        tb.firstBlockNum += deltaDocBlocks;
        tb.startLine = newStartLines.at(newEnd + (k - oldEnd));
        updated.append(tb);
    }
    topBlocks_ = std::move(updated);

    headings_.clear();
    headings_.reserve(newN / 2);
    for (const auto &tb : std::as_const(topBlocks_)) {
        if (tb.headingBlockOffset >= 0) {
            headings_.append(document()->findBlockByNumber(tb.firstBlockNum + tb.headingBlockOffset));
        }
    }

    rebuildDecorations();
    for (const auto &span : std::as_const(decorations)) {
        if (span.underline.isValid() || span.mark) continue;
        const auto block = document()->findBlock(span.start);
        if (!block.isVisible() || block.blockNumber() < oldFirstDocBlock || block.blockNumber() >= newLastDocBlockExcl) continue;
        const int start = span.start - block.position();
        auto line = block.layout()->lineForTextPosition(start);
        if (line.textStart() == start) line.setPosition(line.position() + QPointF(4, 0));
    }

    if (viewport()->width() != layoutWidth_) {
        // Scrollbar visibility changed; perform full reflow once to align margins.
        topBlocks_.clear();
        return false;
    }

    rebuildPoints();
    auto cursor = textCursor();
    const int end = document()->characterCount() - 1;
    cursor.setPosition(qMin(anchor, end));
    cursor.setPosition(qMin(position, end), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    verticalScrollBar()->setValue(scroll);
    viewport()->setMouseTracking(!interactivePlots_.isEmpty() || !maps_.isEmpty());
    return true;
}

void ReadingView::reflow() {
    resizeTimer_.stop();
    pendingReflow_ = false;
    QScopedValueRollback guard(layingOut_, true);
    const int scroll = verticalScrollBar()->value();
    const int anchor = textCursor().anchor();
    const int position = textCursor().position();
    const auto scale = devicePixelRatioF();
    if (!parsedArticle_) parsedArticle_ = parseArticleMarkdown(source_);
    const auto &article = *parsedArticle_;
    const auto lineStarts = computeLineStarts(source_);
    const QDir dir(directory_);
    QHash<QString, QPair<QString, QImage>> imageCache;
    for (auto it = localImageCache_.cbegin(); it != localImageCache_.cend(); ++it) {
        imageCache.insert(it.key(), {it.value().version, it.value().image});
    }
    const auto settings = readerSettings(!printPrefix_.isEmpty());
    QFont font;
    font.setFamilies({settings.fontFamily, "Noto Color Emoji"});
    font.setPixelSize(settings.fontSize);
    const auto spacing = settings.lineHeight;
    const int maxWidth = settings.contentWidth;
    const int sbWidth = qMax(8, verticalScrollBar()->sizeHint().width());
    const qreal estimatedHeight = static_cast<qreal>(lineStarts.size()) * font.pixelSize() * spacing;
    const bool anticipateScrollbar = (viewport()->width() == width()) && (estimatedHeight > viewport()->height() * 1.1);

    QList<AsyncDiagramJob> asyncJobs;
    // A vertical scrollbar can change the available width after the first layout.
    for (int pass = 0; pass < 2; ++pass) {
        layoutWidth_ = (pass == 0 && anticipateScrollbar) ? qMax(1, viewport()->width() - sbWidth) : viewport()->width();
        setLineWrapColumnOrWidth(layoutWidth_);
        asyncJobs.clear();
        const auto prevInteractive = interactivePlots_;
        interactivePlots_.clear();
        clear();
        decorations.clear();
        diagrams_.clear();
        topBlocks_.clear();

        auto pal = palette();
        pal.setColor(QPalette::Base, Theme::color("window"));
        pal.setColor(QPalette::Text, Theme::color("text"));
        setPalette(pal);

        document()->setDefaultFont(font);
        QTextOption textOpt = document()->defaultTextOption();
        textOpt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document()->setDefaultTextOption(textOpt);
        int padding = width() <= 500 ? 16 : 20;
        if (maxWidth > 0) padding = qMax(padding, (layoutWidth_ - maxWidth) / 2);
        document()->setDocumentMargin(0);
        auto cursor = textCursor();
        cursor.beginEditBlock();
        QTextFrameFormat frame;
        frame.setLeftMargin(padding);
        frame.setRightMargin(padding);
        frame.setBottomMargin(font.pixelSize() + (width() <= 500 ? 16 : 60));

        ArticleRenderState state{*this, source_, article, lineStarts, dir, layoutWidth_, padding, maxWidth,
                                 font, spacing, folding_, frontMatterExpanded_, plantUml_, graphviz_, pyplotResults_,
                                 pendingPlantUmlKeys_, pendingGraphvizKeys_, pendingPyplotIndices_,
                                 diagramCache_, lastDiagramBySource_, syntaxCache_, inlineMathCache_, printPrefix_.isEmpty() ? &asyncJobs : nullptr, imageCache, diagrams_, prevInteractive, interactivePlots_, diagramDrawCount_,
                                 frame, 0, false, false, true, false, -1, printPrefix_};

        QList<Decoration> footnoteDecorations;
        if (!article.nodes.isEmpty()) {
            const auto &roots = article.nodes.constFirst().children;
            const int n = static_cast<int>(roots.size());
            topBlocks_.reserve(n);
            int diagRunning = 0;
            int pyRunning = 0;
            for (int k = 0; k < n; ++k) {
                const int nodeStart = roots.at(k);
                const int nodeEnd = (k + 1 < n) ? roots.at(k + 1) : static_cast<int>(article.nodes.size());
                const auto fp = topBlockFingerprint(source_, article, nodeStart, nodeEnd, dir,
                                                    diagRunning, pyRunning, plantUml_, graphviz_, pyplotResults_);
                topBlocks_.append(renderTopSubtree(state, cursor, nodeStart, nodeEnd, diagRunning, pyRunning, fp));
                for (int i = nodeStart; i < nodeEnd; ++i) {
                    if (article.nodes.at(i).type == CMARK_NODE_CODE_BLOCK) ++diagRunning;
                    if (article.nodes.at(i).isPyplot()) ++pyRunning;
                }
            }
            if (!article.footnotes.isEmpty()) {
                // Render horizontal separator + numbered footnotes section with clickable backlinks.
                QTextBlockFormat sepBlock;
                sepBlock.setProperty(RuleLine, true);
                sepBlock.setTopMargin(24.0);
                sepBlock.setLineHeight(font.pixelSize() * spacing, QTextBlockFormat::FixedHeight);
                if (state.reuseCurrentBlock) {
                    state.reuseCurrentBlock = false;
                    cursor.setBlockFormat(sepBlock);
                    cursor.setBlockCharFormat(QTextCharFormat());
                } else {
                    cursor.insertBlock(sepBlock, QTextCharFormat());
                }

                for (int f = 0; f < article.footnotes.size(); ++f) {
                    const int targetIdx = article.footnotes.at(f);
                    const int num = f + 1;
                    QTextBlockFormat fnBlock;
                    fnBlock.setProperty(ListNumber, num);
                    fnBlock.setProperty(AnchorTarget, QStringList{QStringLiteral("fn%1").arg(num)});
                    fnBlock.setLeftMargin(32.0);
                    fnBlock.setTopMargin(f == 0 ? 8.0 : 4.0);
                    fnBlock.setLineHeight(font.pixelSize() * spacing, QTextBlockFormat::FixedHeight);
                    QTextCharFormat baseFmt;
                    cursor.insertBlock(fnBlock, baseFmt);

                    int last = targetIdx;
                    while (!article.nodes.at(last).children.isEmpty()) last = article.nodes.at(last).children.last();
                    const int base = cursor.position();
                    const auto note = renderTopSubtree(state, cursor, targetIdx, last + 1, diagRunning, pyRunning, {}, true);
                    for (const auto &dec : note.localDecorations) {
                        footnoteDecorations.append({base + dec.start, base + dec.end, dec.underline, dec.kbd, dec.mark});
                    }
                    QTextCharFormat backFmt;
                    backFmt.setAnchor(true);
                    backFmt.setAnchorHref("#" + printPrefix_ + QStringLiteral("fnref%1").arg(num));
                    backFmt.setForeground(QColor(Theme::isDark() ? "#8cb4ff" : "#3567c7"));
                    cursor.insertText(QStringLiteral(" "), baseFmt);
                    cursor.insertText(QStringLiteral("\u21A9\uFE0E"), backFmt);
                }
            }
            if (state.reuseCurrentBlock) {
                state.reuseCurrentBlock = false;
                collapseEmptyAnchorBlock(cursor);
            }
        }

        printError_ = state.printError;
        headings_.clear();
        int hiddenLevel = 0;
        QSet<QTextTable *> hiddenTables;
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            const int level = style.headingLevel();
            if (level) {
                headings_.append(block);
                if (hiddenLevel && level <= hiddenLevel) {
                    hiddenLevel = 0;
                    auto next = style;
                    const qreal hScale = headingScale(level);
                    next.setTopMargin(document()->defaultFont().pixelSize() * hScale * (level <= 2 ? 1.45 : 1.2) + (level <= 2 ? 1 : 0));
                    QTextCursor(block).setBlockFormat(next);
                }
            }
            if (hiddenLevel) {
                block.setVisible(false);
                if (style.hasProperty(TableRowIndex)) {
                    if (auto *tbl = QTextCursor(block).currentTable()) hiddenTables.insert(tbl);
                }
            } else if (level && collapsed_.contains(style.stringProperty(HeadingId))) {
                hiddenLevel = level;
            }
        }
        for (auto *tbl : std::as_const(hiddenTables)) {
            auto tf = tbl->format();
            tf.setTopMargin(0);
            tf.setBottomMargin(0);
            tf.setCellPadding(0);
            tbl->setFormat(tf);
            for (int r = 0; r < tbl->rows(); ++r) {
                for (int c = 0; c < tbl->columns(); ++c) {
                    auto cell = tbl->cellAt(r, c);
                    auto cf = cell.format().toTableCellFormat();
                    cf.setTopPadding(0);
                    cf.setBottomPadding(0);
                    cell.setFormat(cf);
                }
            }
        }
        if (!collapsed_.isEmpty()) document()->markContentsDirty(0, document()->characterCount());
        cursor.endEditBlock();
        document()->documentLayout()->documentSize();
        bool marginsUpdated = false;
        QTextCursor marginCursor(document());
        marginCursor.beginEditBlock();
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            if (!block.isVisible() || block.text().isEmpty()) continue;
            const auto extra = qRound(positionLines(block, folding_) * scale) / scale;
            if (extra > 0 && block.next().isValid()) {
                auto next = block.next().blockFormat();
                next.setTopMargin(next.topMargin() + extra);
                marginCursor.setPosition(block.next().position());
                marginCursor.setBlockFormat(next);
                marginsUpdated = true;
            }
        }
        marginCursor.endEditBlock();
        if (marginsUpdated) {
            document()->documentLayout()->documentSize();
            for (auto block = document()->begin(); block.isValid(); block = block.next()) {
                if (!block.isVisible() || block.text().isEmpty()) continue;
                positionLines(block, folding_);
            }
        }
        for (auto &tb : topBlocks_) {
            if (tb.blockCount <= 0) continue;
            const auto lastBlk = document()->findBlockByNumber(tb.firstBlockNum + tb.blockCount - 1);
            if (lastBlk.isValid() && lastBlk.isVisible() && !lastBlk.text().isEmpty()) {
                tb.endExtra = qRound(positionLines(lastBlk, folding_) * scale) / scale;
            }
        }
        rebuildDecorations();
        decorations.append(footnoteDecorations);
        if (viewport()->width() == layoutWidth_) break;
    }
    for (auto it = imageCache.cbegin(); it != imageCache.cend(); ++it) {
        localImageCache_.insert(it.key(), {it.value().first, it.value().second});
    }
    lastStyleKey_ = currentStyleKey();
    for (auto block = document()->begin(); !maps_.isEmpty() && block.isValid(); block = block.next()) {
        const auto style = block.blockFormat();
        auto map = maps_.find(style.stringProperty(DiagramId));
        if (map == maps_.end()) continue;
        auto size = style.property(FigureRect).toRectF().size();
        if (map->size.isEmpty()) {
            // The web view fits once, before removing the source pre below the SVG.
            const qreal preHeight = 32 + static_cast<qreal>(map->source.count('\n')) * document()->defaultFont().pixelSize() * 1.6;
            if (layoutWidth_ == width() && document()->size().height() + preHeight > viewport()->height())
                size.rwidth() -= qFloor(verticalScrollBar()->sizeHint().width() * scale) / scale;
            map->map.fit(size);
        }
        map->size = style.property(FigureRect).toRectF().size();
    }
    // Padding on the preceding space is discarded when a code span starts a line.
    for (const auto &span : std::as_const(decorations)) {
        if (span.underline.isValid() || span.mark) continue;
        const auto block = document()->findBlock(span.start);
        if (!block.isVisible()) continue;
        const int start = span.start - block.position();
        auto line = block.layout()->lineForTextPosition(start);
        if (line.textStart() == start
            && (!block.blockFormat().hasProperty(TableRowIndex)
                || (block.blockFormat().alignment() == Qt::AlignLeft && line.naturalTextWidth() + 4.0 <= line.width()))) {
            line.setPosition(line.position() + QPointF(4, 0));
        }
    }
    rebuildPoints();
    auto cursor = textCursor();
    const int end = document()->characterCount() - 1;
    cursor.setPosition(qMin(anchor, end));
    cursor.setPosition(qMin(position, end), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    verticalScrollBar()->setValue(scroll);
    viewport()->setMouseTracking(!interactivePlots_.isEmpty() || !maps_.isEmpty());
    if (!asyncJobs.isEmpty()) {
        ++asyncDiagramGen_;
        if (asyncCancel_) asyncCancel_->store(true, std::memory_order_relaxed);
        auto cancel = std::make_shared<std::atomic_bool>(false);
        asyncCancel_ = cancel;
        const int gen = asyncDiagramGen_;
        auto renderOne = [gen, cancel](const ReadingView::AsyncDiagramJob &job) -> ReadingView::AsyncDiagramOutput {
            if (cancel->load(std::memory_order_relaxed)) return {0, {}, {}, {}, {}, 0, 0, 0, 0, {}};
            ReadingView::GraphicResult res;
            QString mermaidSource;
            switch (job.kind) {
            case ReadingView::AsyncDiagramJob::Kind::LayerArch: {
                const auto arch = LayerArchRenderer::render(job.text, job.width, 2.0, 1.0, false);
                res = {arch.png, arch.image, arch.error, arch.naturalSize};
                break;
            }
            case ReadingView::AsyncDiagramJob::Kind::SimplePlot: {
                const auto plot = PlotRenderer::renderSimplePlot(job.text, job.width, 2.0, 1.0, false);
                res = {plot.png, plot.image, plot.error, plot.naturalSize};
                break;
            }
            case ReadingView::AsyncDiagramJob::Kind::FunctionPlot: {
                const auto plot = FunctionPlotRenderer::render(job.text, job.width, true, 2.0, 1.0, nullptr, false);
                res = {plot.png, plot.image, plot.error, plot.naturalSize, {}};
                if (plot.error.isEmpty() && !plot.image.isNull() && plot.interactive) {
                    res.interactivePlot = ReadingView::InteractivePlot{
                        job.text, job.width, plot.plotArea, plot.naturalSize,
                        plot.xLog, plot.yLog, plot.xInvert, plot.yInvert, plot.state, plot.image};
                }
                break;
            }
            case ReadingView::AsyncDiagramJob::Kind::Flowchart: {
                const auto flow = FlowchartRenderer::render(job.text, 2.0, 1.0, false);
                res = {flow.png, flow.image, flow.error, flow.naturalSize};
                break;
            }
            case ReadingView::AsyncDiagramJob::Kind::WaveDrom: {
                const auto wave = WaveDromRenderer::render(job.text, 2.0, 1.0, false);
                res = {wave.png, wave.image, wave.error, wave.naturalSize};
                break;
            }
            case ReadingView::AsyncDiagramJob::Kind::Mermaid: {
                QImage image;
                QSizeF natural;
                if (const MermaidFlowRenderer flow(job.text, MermaidFlowRenderer::Target::Reading, job.dpr); flow.isValid()) {
                    image = flow.snapshot();
                    natural = flow.viewSize();
                } else if (const MermaidSequenceRenderer seq(job.text, MermaidSequenceRenderer::Target::Reading, job.dpr); seq.isValid()) {
                    image = seq.snapshot();
                    natural = seq.viewSize();
                } else if (const MermaidClassRenderer cls(job.text, MermaidClassRenderer::Target::Reading, job.dpr); cls.isValid()) {
                    image = cls.snapshot();
                    natural = cls.viewSize();
                } else if (const MermaidGanttRenderer gantt(job.text, MermaidGanttRenderer::Target::Reading,
                                                            static_cast<int>(job.width), job.dpr); gantt.isValid()) {
                    image = gantt.snapshot();
                    natural = gantt.viewSize();
                } else if (const MermaidPieRenderer pie(job.text, MermaidPieRenderer::Target::Reading, job.dpr); pie.isValid()) {
                    image = pie.snapshot();
                    natural = pie.viewSize();
                } else if (const MermaidXYChartRenderer xy(job.text, MermaidXYChartRenderer::Target::Reading,
                                                           job.width, job.dpr); xy.isValid()) {
                    image = xy.snapshot();
                    natural = xy.viewSize();
                }
                if (!image.isNull()) {
                    res = {{}, image, {}, natural};
                    mermaidSource = job.text;
                } else {
                    res = {{}, {}, QCoreApplication::translate("ReadingView", "暂不支持此 Mermaid 语法或图表存在语法错误。"), {}};
                }
                break;
            }
            }
            return {gen, job.diagramId, job.cacheKey, job.sourceKey, mermaidSource,
                    job.available, job.maxDisplayWidth, job.lineHeight, job.baseline, std::move(res)};
        };
        // Each render thread retains font caches. Share a small pool across views.
        static auto *const diagramPool = [] {
            auto *pool = new QThreadPool(qApp);
            pool->setMaxThreadCount(2);
            return pool;
        }();
        asyncDiagramWatcher_.setFuture(QtConcurrent::mapped(diagramPool, asyncJobs, renderOne));
    }
}

int ReadingView::positionForLine(int line) const {
    const auto it = std::upper_bound(points_.cbegin(), points_.cend() - 1, qMax(0, line),
                                     [](int value, const Point &point) { return value < point.line; });
    return (it - 1)->position;
}

int ReadingView::lineForPosition(int position) const {
    const auto it = std::upper_bound(points_.cbegin(), points_.cend() - 1, qMax(0, position),
                                     [](int value, const Point &point) { return value < point.position; });
    return (it - 1)->line;
}

void ReadingView::scrollToLine(int line, bool center) {
    reveal(line);
    line = qBound(0, line, points_.last().line);
    anchoredLine_ = line;
    centered_ = center;
    const auto it = std::lower_bound(points_.cbegin() + 1, points_.cend(), line,
                                     [](const Point &point, int value) { return point.line < value; });
    const auto &a = *(it - 1);
    const auto y = a.y + (it->y - a.y) * (line - a.line) / (it->line - a.line);
    QScopedValueRollback guard(layingOut_, true);
    scrollTimer_.stop();
    verticalScrollBar()->setValue(qRound(y - (center ? viewport()->height() / 2. : 0)));
}

int ReadingView::currentLine() const {
    const auto y = verticalScrollBar()->value();
    const auto it = std::upper_bound(points_.cbegin(), points_.cend() - 1, y + .5,
                                     [](qreal value, const Point &point) { return value < point.y; });
    const auto &a = *(it - 1);
    return a.line + qRound((it->line - a.line) * qMax(0., y - a.y) / qMax(1., it->y - a.y));
}

int ReadingView::syncLine(bool onlyIfUserScrolled) {
    if (onlyIfUserScrolled && !scrollTimer_.isActive()) return -1;
    scrollTimer_.stop();
    return currentLine();
}

QVariantList ReadingView::headings() const {
    QVariantList result;
    for (const auto &block : headings_) {
        result.append(QVariantMap{{"title", block.text()},
                                  {"level", block.blockFormat().headingLevel()},
                                  {"line", sourceLineOf(block)}});
    }
    return result;
}

void ReadingView::jumpToHeading(int index) {
    if (index < 0 || index >= headings_.size()) return;
    anchoredLine_ = -1;
    reveal(sourceLineOf(headings_.at(index)));
    const auto rect = document()->documentLayout()->blockBoundingRect(headings_.at(index));
    verticalScrollBar()->setValue(qRound(rect.top()));
}

void ReadingView::jumpToAnchor(const QString &id) {
    for (int i = 0; i < headings_.size(); ++i) {
        if (headings_.at(i).blockFormat().stringProperty(HeadingId) == id) {
            jumpToHeading(i);
            return;
        }
    }
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().property(AnchorTarget).toStringList().contains(id)) {
            anchoredLine_ = -1;
            const auto rect = document()->documentLayout()->blockBoundingRect(block);
            verticalScrollBar()->setValue(qRound(rect.top()));
            return;
        }
    }
}

void ReadingView::reveal(int line) {
    if (collapsed_.isEmpty()) return;
    int level = 7;
    bool changed = false;
    for (auto it = headings_.crbegin(); it != headings_.crend(); ++it) {
        const auto style = it->blockFormat();
        const int start = sourceLineOf(*it);
        if (start > line || style.headingLevel() >= level) continue;
        level = style.headingLevel();
        if (start < line) changed |= collapsed_.remove(style.stringProperty(HeadingId));
    }
    if (changed) reflow();
}

void ReadingView::setFolding(bool enabled) {
    if (folding_ == enabled) return;
    folding_ = enabled;
    expandAll(true);
}

void ReadingView::expandAll(bool expanded) {
    collapsed_.clear();
    if (!expanded && folding_) {
        for (const auto &block : headings_) collapsed_.insert(block.blockFormat().stringProperty(HeadingId));
    }
    anchoredLine_ = -1;
    if (!rendering_) reflow();
}

QRectF ReadingView::toggleRect(const QTextBlock &block) const {
    const auto rect = document()->documentLayout()->blockBoundingRect(block);
    const auto line = block.layout()->lineAt(block.layout()->lineCount() - 1);
    return {rect.x() + line.naturalTextRect().right() + 10, rect.y() + line.y() + line.ascent() - 18, 24, 26};
}

QRectF ReadingView::taskRect(const QTextBlock &block) const {
    const auto rect = document()->documentLayout()->blockBoundingRect(block);
    const auto line = block.layout()->lineAt(0);
    const QFontMetricsF fm(document()->defaultFont());
    const qreal side = taskBoxSize(document()->defaultFont());
    const qreal centerY = rect.y() + line.y() + line.ascent() - (fm.ascent() - fm.descent()) / 2.0;
    return {rect.x() + block.blockFormat().leftMargin() - 5.0 - side,
            centerY - side / 2.0, side, side};
}

QString ReadingView::interactivePlotHit(const QPointF &viewportPos, QRectF *boxOut) const {
    if (interactivePlots_.isEmpty()) return {};
    const QPointF docPos = viewportPos + QPointF(0, verticalScrollBar()->value());
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) continue;
        const auto style = block.blockFormat();
        if (!style.hasProperty(FigureImage) || !style.hasProperty(DiagramId)) continue;
        const auto id = style.stringProperty(DiagramId);
        const auto it = interactivePlots_.constFind(id);
        if (it == interactivePlots_.cend()) continue;
        const auto rect = document()->documentLayout()->blockBoundingRect(block);
        const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
        if (!box.isValid() || it->naturalSize.width() <= 0.0 || it->naturalSize.height() <= 0.0) continue;
        const qreal sx = box.width() / it->naturalSize.width();
        const qreal sy = box.height() / it->naturalSize.height();
        const QRectF plotRect(box.left() + it->plotArea.left() * sx, box.top() + it->plotArea.top() * sy,
                              it->plotArea.width() * sx, it->plotArea.height() * sy);
        if (plotRect.contains(docPos)) {
            if (boxOut) *boxOut = box;
            return id;
        }
    }
    return {};
}

bool ReadingView::mapPlotPoint(const InteractivePlot &plot, const QRectF &box, const QPointF &docPos, double &mx, double &my) {
    if (plot.naturalSize.width() <= 0.0 || plot.naturalSize.height() <= 0.0
        || plot.plotArea.width() <= 0.0 || plot.plotArea.height() <= 0.0) return false;
    const qreal sx = box.width() / plot.naturalSize.width();
    const qreal sy = box.height() / plot.naturalSize.height();
    const qreal left = box.left() + plot.plotArea.left() * sx;
    const qreal top = box.top() + plot.plotArea.top() * sy;
    const qreal pw = plot.plotArea.width() * sx;
    const qreal ph = plot.plotArea.height() * sy;
    double tx = (docPos.x() - left) / pw;
    double ty = (docPos.y() - top) / ph;
    if (plot.xInvert) tx = 1.0 - tx;
    if (!plot.yInvert) ty = 1.0 - ty;
    if (plot.xLog && plot.state.xMin > 0.0 && plot.state.xMax > 0.0) {
        mx = std::pow(10.0, std::log10(plot.state.xMin) + tx * (std::log10(plot.state.xMax) - std::log10(plot.state.xMin)));
    } else {
        mx = plot.state.xMin + tx * (plot.state.xMax - plot.state.xMin);
    }
    if (plot.yLog && plot.state.yMin > 0.0 && plot.state.yMax > 0.0) {
        my = std::pow(10.0, std::log10(plot.state.yMin) + ty * (std::log10(plot.state.yMax) - std::log10(plot.state.yMin)));
    } else {
        my = plot.state.yMin + ty * (plot.state.yMax - plot.state.yMin);
    }
    return std::isfinite(mx) && std::isfinite(my);
}

void ReadingView::updateInteractivePlot(const QString &id) {
    auto it = interactivePlots_.find(id);
    if (it == interactivePlots_.end()) return;
    const auto res = FunctionPlotRenderer::render(it->source, it->availableWidth, true, 2.0, 1.0, &it->state, false);
    if (!res.error.isEmpty() || res.image.isNull()) return;
    it->image = res.image;
    diagrams_.remove(id);
    viewport()->update();
}

void ReadingView::wheelEvent(QWheelEvent *event) {
    QRectF box;
    const auto id = interactivePlotHit(event->position(), &box);
    if (!id.isEmpty()) {
        auto &plot = interactivePlots_[id];
        const QPointF docPos = event->position() + QPointF(0, verticalScrollBar()->value());
        double mx = 0.0;
        double my = 0.0;
        if (mapPlotPoint(plot, box, docPos, mx, my)) {
            const double delta = event->angleDelta().y() != 0 ? event->angleDelta().y() : event->pixelDelta().y();
            if (delta != 0.0) {
                const double k = std::pow(2.0, -delta / 500.0);
                if (plot.xLog && plot.state.xMin > 0.0 && plot.state.xMax > 0.0 && mx > 0.0) {
                    const double lx = std::log10(mx);
                    plot.state.xMin = std::pow(10.0, lx + (std::log10(plot.state.xMin) - lx) * k);
                    plot.state.xMax = std::pow(10.0, lx + (std::log10(plot.state.xMax) - lx) * k);
                } else {
                    plot.state.xMin = mx + (plot.state.xMin - mx) * k;
                    plot.state.xMax = mx + (plot.state.xMax - mx) * k;
                }
                if (plot.yLog && plot.state.yMin > 0.0 && plot.state.yMax > 0.0 && my > 0.0) {
                    const double ly = std::log10(my);
                    plot.state.yMin = std::pow(10.0, ly + (std::log10(plot.state.yMin) - ly) * k);
                    plot.state.yMax = std::pow(10.0, ly + (std::log10(plot.state.yMax) - ly) * k);
                } else {
                    plot.state.yMin = my + (plot.state.yMin - my) * k;
                    plot.state.yMax = my + (plot.state.yMax - my) * k;
                }
                plot.state.hasHover = true;
                plot.state.hoverX = mx;
                plot.state.hoverY = my;
                hoverPlotId_ = id;
                updateInteractivePlot(id);
            }
        }
        event->accept();
        return;
    }
    QTextEdit::wheelEvent(event);
}

void ReadingView::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        if (!maps_.isEmpty()) {
            QPointF relative;
            const auto id = diagramIdAt(event->pos(), &relative);
            auto map = maps_.find(id);
            if (map != maps_.end()) {
                dragMapId_ = id;
                dragStartPos_ = event->position();
                pressedToggle_ = map->map.toggleAt(relative);
                pressedMapLink_ = pressedToggle_ < 0 ? map->map.linkAt(relative) : QString();
                map->matchStart = map->matchEnd = 0;
                viewport()->update();
                event->accept();
                return;
            }
        }
        QRectF plotBox;
        const auto plotId = interactivePlotHit(event->position(), &plotBox);
        if (!plotId.isEmpty()) {
            dragPlotId_ = plotId;
            dragStartPos_ = event->position();
            dragStartState_ = interactivePlots_.value(plotId).state;
            event->accept();
            return;
        }
        const auto point = event->position() + QPointF(0, verticalScrollBar()->value());
        pressedLink_ = anchorAt(event->pos());
        auto block = cursorForPosition(event->pos()).block();
        auto style = block.blockFormat();
        if (!style.hasProperty(FigureSvgData) && !style.hasProperty(FigureImage)) {
            for (auto candidate = document()->begin(); candidate.isValid(); candidate = candidate.next()) {
                if (!candidate.isVisible()) continue;
                const auto cStyle = candidate.blockFormat();
                if (!cStyle.hasProperty(FigureSvgData) && !cStyle.hasProperty(FigureImage)) continue;
                const auto cRect = document()->documentLayout()->blockBoundingRect(candidate);
                if (cRect.top() > point.y()) break;
                if (cStyle.property(FigureRect).toRectF().translated(cRect.topLeft()).contains(point)) {
                    block = candidate;
                    style = cStyle;
                    break;
                }
            }
        }
        if (style.boolProperty(FrontMatterToggle)) {
            frontMatterExpanded_ = !frontMatterExpanded_;
            anchoredLine_ = -1;
            reflow();
            return;
        }
        if (style.hasProperty(FigureSvgData) || style.hasProperty(FigureImage) || style.hasProperty(CodeText)) {
            const auto rect = document()->documentLayout()->blockBoundingRect(block);
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            if (box.contains(point)) {
                if (style.hasProperty(FigureLink)) {
                    const QString href = style.stringProperty(FigureLink);
                    if (href.startsWith('#')) {
                        jumpToAnchor(QUrl(href).fragment(QUrl::FullyDecoded));
                    } else {
                        const auto url = QUrl::fromLocalFile(directory_ + '/').resolved(QUrl(href));
                        if (url.isLocalFile()) emit localLinkActivated(url);
                        else if (url.scheme() == "http" || url.scheme() == "https" || url.scheme() == "mailto") QDesktopServices::openUrl(url);
                    }
                    return;
                }
                if (style.hasProperty(FigureSvgData)) {
                    const auto svgData = style.property(FigureSvgData).toByteArray();
                    const auto natural = svgNaturalSize(svgData);
                    new ImageViewer(viewport(), {}, natural.isValid() ? natural : box.size(), svgData,
                                    style.boolProperty(DiagramLightBackdrop));
                    return;
                }
                const auto image = style.property(FigureImage).value<QImage>();
                const auto targetSize = style.hasProperty(DiagramSize) ? style.property(DiagramSize).toSizeF()
                    : (style.hasProperty(DiagramId) ? QSizeF(image.size()) : box.size());
                new ImageViewer(viewport(), image, targetSize, {}, style.boolProperty(DiagramLightBackdrop));
                return;
            }
            if (style.hasProperty(CodeText)) {
                const bool toolbar = !style.stringProperty(CodeLanguage).isEmpty();
                auto font = document()->defaultFont();
                if (toolbar) font.setFamily("Arial");
                font.setPixelSize(toolbar ? 12 : qRound(font.pixelSize() * .75));
                const auto text = toolbar ? QStringLiteral("Copy") : QCoreApplication::translate("Web", "复制");
                if (copyRect(rect, font, text, toolbar).contains(point)) {
                    QApplication::clipboard()->setText(style.stringProperty(CodeText));
                    copiedLine_ = sourceLineOf(block);
                    copyTimer_.start(1500);
                    viewport()->update();
                    return;
                }
            }
        }
        if (style.hasProperty(TaskChecked) && taskRect(block).adjusted(-2, -2, 2, 2).contains(point)) {
            emit taskToggled(sourceLineOf(block), !style.boolProperty(TaskChecked));
            return;
        }
        if (!folding_) return QTextEdit::mousePressEvent(event);
        for (const auto &heading : std::as_const(headings_)) {
            if (!heading.isVisible() || !toggleRect(heading).contains(point)) continue;
            const auto id = heading.blockFormat().stringProperty(HeadingId);
            if (!collapsed_.remove(id)) collapsed_.insert(id);
            anchoredLine_ = -1;
            reflow();
            return;
        }
    }
    QTextEdit::mousePressEvent(event);
}

QVariantMap ReadingView::findText() {
    if (!collapsed_.isEmpty()) expandAll(true);
    // Keep a paragraph break per document block, but omit the code panel buttons.
    const auto cursor = textCursor();
    QString text;
    searchStarts_.clear();
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (block.blockNumber()) {
            const auto bStyle = block.blockFormat();
            text += (bStyle.hasProperty(TableColIndex) && bStyle.intProperty(TableColIndex) > 0) ? '\t' : '\n';
        }
        searchStarts_.append(int(text.size()));
        const auto map = maps_.constFind(block.blockFormat().stringProperty(DiagramId));
        if (map != maps_.cend()) text += map->map.visibleText();
        else if (block.blockFormat().hasProperty(MermaidSource)) {
            const auto source = block.blockFormat().stringProperty(MermaidSource);
            if (const MermaidFlowRenderer flow(source); flow.isValid()) text += flow.visibleText();
            else if (const MermaidSequenceRenderer seq(source); seq.isValid()) text += seq.visibleText();
            else if (const MermaidClassRenderer cls(source); cls.isValid()) text += cls.visibleText();
            else if (const MermaidGanttRenderer gantt(source, MermaidGanttRenderer::Target::Reading,
                                                      block.blockFormat().property(DiagramSize).toSizeF().width(),
                                                      devicePixelRatioF()); gantt.isValid()) text += gantt.visibleText();
            else if (const MermaidPieRenderer pie(source, MermaidPieRenderer::Target::Reading, devicePixelRatioF()); pie.isValid()) text += pie.visibleText();
            else text += MermaidXYChartRenderer(source, MermaidXYChartRenderer::Target::Reading,
                                                viewport()->width(), devicePixelRatioF()).visibleText();
        } else if (block.blockFormat().hasProperty(MathSource)) {
            text += block.blockFormat().stringProperty(MathSource);
        } else if (!block.blockFormat().boolProperty(CodeControl)) {
            const auto bText = block.text();
            if (!bText.contains(QChar::ObjectReplacementCharacter)) {
                text += bText;
            } else {
                for (auto it = block.begin(); !it.atEnd(); ++it) {
                    const auto frag = it.fragment();
                    if (frag.charFormat().objectType() == inlineMathObjectType) {
                        text += frag.charFormat().stringProperty(InlineMathTex);
                    } else {
                        text += frag.text();
                    }
                }
            }
        }
    }
    auto offset = [this](int position) {
        const auto block = document()->findBlock(position);
        if (block.blockFormat().boolProperty(CodeControl)) return searchStarts_.at(block.blockNumber());
        const int local = position - block.position();
        if (!block.text().contains(QChar::ObjectReplacementCharacter)) return searchStarts_.at(block.blockNumber()) + local;
        int acc = searchStarts_.at(block.blockNumber());
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto frag = it.fragment();
            const int fStart = frag.position() - block.position();
            if (fStart >= local) break;
            if (frag.charFormat().objectType() == inlineMathObjectType) {
                acc += static_cast<int>(frag.charFormat().stringProperty(InlineMathTex).size());
            } else {
                acc += qMin(local - fStart, frag.length());
            }
        }
        return acc;
    };
    return {{"text", text}, {"start", offset(cursor.selectionStart())}, {"end", offset(cursor.selectionEnd())}};
}

void ReadingView::selectMatch(int start, int end) {
    const bool clearFlow = !matchedFlow_.isNull() || matchedFlowStart_ < matchedFlowEnd_;
    matchedFlowId_.clear();
    matchedFlow_ = {};
    matchedFlowStart_ = 0;
    matchedFlowEnd_ = 0;
    for (auto &map : maps_) map.matchStart = map.matchEnd = 0;
    auto position = [this, start, end](int offset) {
        const auto it = std::upper_bound(searchStarts_.cbegin(), searchStarts_.cend(), offset) - 1;
        const auto block = document()->findBlockByNumber(int(it - searchStarts_.cbegin()));
        auto map = maps_.find(block.blockFormat().stringProperty(DiagramId));
        if (map != maps_.end()) {
            map->matchStart = start - *it;
            map->matchEnd = end - *it;
            return block.position();
        }
        if (block.blockFormat().hasProperty(MermaidSource)) {
            const auto id = block.blockFormat().stringProperty(DiagramId);
            if (matchedFlowId_ != id) {
                const auto source = block.blockFormat().stringProperty(MermaidSource);
                matchedFlowId_ = id;
                matchedFlowStart_ = start - *it;
                matchedFlowEnd_ = end - *it;
                if (const MermaidFlowRenderer flow(source, MermaidFlowRenderer::Target::Reading, devicePixelRatioF()); flow.isValid())
                    matchedFlow_ = flow.snapshot({}, matchedFlowStart_, matchedFlowEnd_);
                else if (const MermaidSequenceRenderer seq(source, MermaidSequenceRenderer::Target::Reading, devicePixelRatioF()); seq.isValid())
                    matchedFlow_ = seq.snapshot({}, matchedFlowStart_, matchedFlowEnd_);
                else if (const MermaidClassRenderer cls(source, MermaidClassRenderer::Target::Reading, devicePixelRatioF()); cls.isValid())
                    matchedFlow_ = cls.snapshot({}, matchedFlowStart_, matchedFlowEnd_);
                else if (const MermaidGanttRenderer gantt(source, MermaidGanttRenderer::Target::Reading,
                                                          block.blockFormat().property(DiagramSize).toSizeF().width(),
                                                          devicePixelRatioF()); gantt.isValid())
                    matchedFlow_ = gantt.snapshot({}, matchedFlowStart_, matchedFlowEnd_);
                else if (const MermaidPieRenderer pie(source, MermaidPieRenderer::Target::Reading, devicePixelRatioF()); pie.isValid())
                    matchedFlow_ = pie.snapshot({}, matchedFlowStart_, matchedFlowEnd_);
                else
                    matchedFlow_ = MermaidXYChartRenderer(source, MermaidXYChartRenderer::Target::Reading,
                                                          qRound((qCeil(width() * devicePixelRatioF()) - qFloor((width() - viewport()->width()) * devicePixelRatioF())) / devicePixelRatioF()),
                                                          devicePixelRatioF()).snapshot({}, matchedFlowStart_, matchedFlowEnd_);
            }
            return block.position();
        }
        if (block.blockFormat().hasProperty(MathSource)) return block.position();
        const int rel = offset - *it;
        if (!block.text().contains(QChar::ObjectReplacementCharacter)) return block.position() + rel;
        int acc = 0;
        for (auto fit = block.begin(); !fit.atEnd(); ++fit) {
            const auto frag = fit.fragment();
            const int len = frag.charFormat().objectType() == inlineMathObjectType
                ? static_cast<int>(frag.charFormat().stringProperty(InlineMathTex).size())
                : frag.length();
            if (rel <= acc + len) {
                if (frag.charFormat().objectType() == inlineMathObjectType) return frag.position() + (rel > acc ? 1 : 0);
                return frag.position() + (rel - acc);
            }
            acc += len;
        }
        return block.position() + block.length() - 1;
    };
    const int first = position(start);
    const int last = position(end);
    if (!collapsed_.isEmpty()) expandAll(true);
    QTextCursor cursor(document());
    cursor.setPosition(first);
    cursor.setPosition(last, QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    ensureCursorVisible();
    if (!maps_.isEmpty() || clearFlow || !matchedFlow_.isNull()) viewport()->update();
}

void ReadingView::mouseMoveEvent(QMouseEvent *event) {
    if (!dragMapId_.isEmpty()) {
        const auto delta = event->position() - dragStartPos_;
        if (!delta.isNull()) {
            pressedToggle_ = -1;
            pressedMapLink_.clear();
            maps_.find(dragMapId_)->map.pan(delta);
            dragStartPos_ = event->position();
            viewport()->update();
        }
        event->accept();
        return;
    }
    if (!maps_.isEmpty()) {
        QPointF relative;
        const auto map = maps_.constFind(diagramIdAt(event->pos(), &relative));
        if (map != maps_.cend()) {
            const bool interactive = map->map.toggleAt(relative) >= 0 || !map->map.linkAt(relative).isEmpty();
            viewport()->setCursor(interactive ? Qt::PointingHandCursor : Qt::ArrowCursor);
            return;
        }
    }
    if (!dragPlotId_.isEmpty() && interactivePlots_.contains(dragPlotId_)) {
        QRectF box;
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            if (!block.isVisible()) continue;
            const auto style = block.blockFormat();
            if (style.stringProperty(DiagramId) == dragPlotId_) {
                const auto rect = document()->documentLayout()->blockBoundingRect(block);
                box = style.property(FigureRect).toRectF().translated(rect.topLeft());
                break;
            }
        }
        auto &plot = interactivePlots_[dragPlotId_];
        if (box.isValid() && plot.naturalSize.width() > 0.0 && plot.naturalSize.height() > 0.0
            && plot.plotArea.width() > 0.0 && plot.plotArea.height() > 0.0) {
            const qreal pw = plot.plotArea.width() * (box.width() / plot.naturalSize.width());
            const qreal ph = plot.plotArea.height() * (box.height() / plot.naturalSize.height());
            const double dx = event->position().x() - dragStartPos_.x();
            const double dy = event->position().y() - dragStartPos_.y();
            const double fx = -(plot.xInvert ? -dx : dx) / pw;
            const double fy = (plot.yInvert ? -dy : dy) / ph;
            if (plot.xLog && dragStartState_.xMin > 0.0 && dragStartState_.xMax > 0.0) {
                const double span = std::log10(dragStartState_.xMax) - std::log10(dragStartState_.xMin);
                plot.state.xMin = std::pow(10.0, std::log10(dragStartState_.xMin) + fx * span);
                plot.state.xMax = std::pow(10.0, std::log10(dragStartState_.xMax) + fx * span);
            } else {
                const double span = dragStartState_.xMax - dragStartState_.xMin;
                plot.state.xMin = dragStartState_.xMin + fx * span;
                plot.state.xMax = dragStartState_.xMax + fx * span;
            }
            if (plot.yLog && dragStartState_.yMin > 0.0 && dragStartState_.yMax > 0.0) {
                const double span = std::log10(dragStartState_.yMax) - std::log10(dragStartState_.yMin);
                plot.state.yMin = std::pow(10.0, std::log10(dragStartState_.yMin) + fy * span);
                plot.state.yMax = std::pow(10.0, std::log10(dragStartState_.yMax) + fy * span);
            } else {
                const double span = dragStartState_.yMax - dragStartState_.yMin;
                plot.state.yMin = dragStartState_.yMin + fy * span;
                plot.state.yMax = dragStartState_.yMax + fy * span;
            }
            double mx = 0.0;
            double my = 0.0;
            if (mapPlotPoint(plot, box, event->position() + QPointF(0, verticalScrollBar()->value()), mx, my)) {
                plot.state.hasHover = true;
                plot.state.hoverX = mx;
                plot.state.hoverY = my;
            }
            updateInteractivePlot(dragPlotId_);
        }
        event->accept();
        return;
    }
    if (!interactivePlots_.isEmpty()) {
        QRectF box;
        const auto id = interactivePlotHit(event->position(), &box);
        if (!id.isEmpty()) {
            if (!hoverPlotId_.isEmpty() && hoverPlotId_ != id && interactivePlots_.contains(hoverPlotId_)) {
                interactivePlots_[hoverPlotId_].state.hasHover = false;
                updateInteractivePlot(hoverPlotId_);
            }
            auto &plot = interactivePlots_[id];
            double mx = 0.0;
            double my = 0.0;
            if (mapPlotPoint(plot, box, event->position() + QPointF(0, verticalScrollBar()->value()), mx, my)) {
                plot.state.hasHover = true;
                plot.state.hoverX = mx;
                plot.state.hoverY = my;
                hoverPlotId_ = id;
                updateInteractivePlot(id);
            }
        } else if (!hoverPlotId_.isEmpty() && interactivePlots_.contains(hoverPlotId_)) {
            interactivePlots_[hoverPlotId_].state.hasHover = false;
            updateInteractivePlot(hoverPlotId_);
            hoverPlotId_.clear();
        }
    }
    QTextEdit::mouseMoveEvent(event);
}

void ReadingView::leaveEvent(QEvent *event) {
    if (!hoverPlotId_.isEmpty() && interactivePlots_.contains(hoverPlotId_)) {
        interactivePlots_[hoverPlotId_].state.hasHover = false;
        updateInteractivePlot(hoverPlotId_);
        hoverPlotId_.clear();
    }
    QTextEdit::leaveEvent(event);
}

void ReadingView::mouseReleaseEvent(QMouseEvent *event) {
    if (!dragMapId_.isEmpty() && event->button() == Qt::LeftButton) {
        if (event->position() == dragStartPos_) {
            if (pressedToggle_ >= 0) {
                auto &map = maps_.find(dragMapId_)->map;
                mapAnimation_.stop();
                animatingMapId_ = dragMapId_;
                animatingToggle_ = pressedToggle_;
                previousMap_ = map;
                map.toggle(pressedToggle_, event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier));
                mapAnimation_.start();
                viewport()->update();
            } else if (!pressedMapLink_.isEmpty()) {
                const auto href = pressedMapLink_;
                dragMapId_.clear();
                pressedMapLink_.clear();
                event->accept();
                if (href.startsWith('#')) {
                    jumpToAnchor(QUrl(href).fragment(QUrl::FullyDecoded));
                } else {
                    const auto url = QUrl::fromLocalFile(directory_ + '/').resolved(QUrl(href));
                    if (url.isLocalFile()) emit localLinkActivated(url);
                    else if (url.scheme() == "http" || url.scheme() == "https" || url.scheme() == "mailto") QDesktopServices::openUrl(url);
                }
                return;
            }
        }
        dragMapId_.clear();
        pressedMapLink_.clear();
        event->accept();
        return;
    }
    if (!dragPlotId_.isEmpty() && event->button() == Qt::LeftButton) {
        dragPlotId_.clear();
        event->accept();
        return;
    }
    QTextEdit::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton || textCursor().hasSelection()) return;
    const auto href = anchorAt(event->pos());
    if (href.isEmpty() || href != pressedLink_) return;
    if (href.startsWith('#')) return jumpToAnchor(QUrl(href).fragment(QUrl::FullyDecoded));
    const auto url = QUrl::fromLocalFile(directory_ + '/').resolved(QUrl(href));
    if (url.isLocalFile()) emit localLinkActivated(url);
    else if (url.scheme() == "http" || url.scheme() == "https" || url.scheme() == "mailto") QDesktopServices::openUrl(url);
}

#include "ReadingView.moc"
