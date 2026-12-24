#include "ReadingView.h"
#include "core/ArticleParser.h"
#include "core/FlowchartRenderer.h"
#include "core/GraphvizRenderer.h"
#include "core/LayerArchRenderer.h"
#include "core/MermaidFlowRenderer.h"
#include "core/MermaidSequenceRenderer.h"
#include "core/MermaidClassRenderer.h"
#include "core/MermaidGanttRenderer.h"
#include "core/MermaidPieRenderer.h"
#include "core/MermaidXYChartRenderer.h"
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
#include <QShortcut>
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
#include <QTextBlock>
#include <QTextFrame>
#include <QUrl>
#include <algorithm>
#include <cmath>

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
    ImageViewer(QWidget *parent, const QImage &image, const QSizeF &size) : QAbstractButton(parent), image_(image), size_(size) {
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
        const auto scale = qMin(1., qMin(width() * .95 / size_.width(), height() * .9 / size_.height()));
        QRectF box(QPointF(), size_ * scale);
        box.moveCenter(QPointF(width() / 2., height() / 2. - 3.5));
        painter.fillRect(box.adjusted(-10, -10, 10, 17), Theme::isDark() ? Qt::black : Qt::white);
        painter.drawImage(box, image_);
    }

private:
    QImage image_;
    QSizeF size_;
};

static QRectF copyRect(const QRectF &rect, const QFont &font, const QString &text, bool toolbar) {
    const auto width = QFontMetricsF(font).horizontalAdvance(text) + (toolbar ? 18 : font.pixelSize() * 1.1 + 2);
    return {rect.right() - width - (toolbar ? 8 : 10), rect.y() + (toolbar ? 10 : .75 * font.pixelSize()),
            width, toolbar ? 21 : font.pixelSize() * 1.8 + 2};
}

static void paintCodePanel(QPainter &painter, const QRectF &rect, qreal header, const QString &language, QFont font, bool copied) {
    const bool dark = Theme::isDark();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    // Approximate the two CSS shadow layers with translucent rounded contours.
    for (int i = -15; i <= 15; ++i) {
        const auto spread = i * 2;
        painter.setBrush(QColor(0, 0, 0, qRound(3.2 * qExp(-i * i / 128.))));
        painter.drawRoundedRect(rect.translated(0, 14).adjusted(-spread, -spread, spread, spread), qMax(0, 8 + spread), qMax(0, 8 + spread));
        painter.setBrush(QColor(0, 0, 0, qRound(2.2 * qExp(-i * i / 50.))));
        painter.drawRoundedRect(rect.translated(0, 4).adjusted(-i, -i, i, i), qMax(0, 8 + i), qMax(0, 8 + i));
    }
    QPainterPath path;
    path.addRoundedRect(rect, 8, 8);
    painter.setClipPath(path);
    painter.fillRect(rect, QColor(dark ? "#282c34" : "#fafafa"));
    painter.fillRect(QRectF(rect.topLeft(), QSizeF(rect.width(), header)), QColor(dark ? "#21252b" : "#ececee"));
    const int size = font.pixelSize();
    int x = 14;
    for (const auto *color : {"#fc625d", "#fdbc40", "#35cd4b"}) {
        painter.setBrush(QColor(color));
        painter.drawEllipse(QRectF(rect.x() + x, rect.y() + size, 12, 12));
        x += 20;
    }
    font.setPixelSize(qRound(size * .75));
    if (!language.isEmpty()) {
        auto label = font;
        label.setFamily("Liberation Mono");
        label.setLetterSpacing(QFont::AbsoluteSpacing, label.pixelSize() * .05);
        painter.setFont(label);
        painter.setPen(QColor(dark ? "#9da4b1" : "#8b8f99"));
        painter.drawText(QRectF(rect.x(), rect.y() + label.pixelSize() * 1.05, rect.width(), label.pixelSize()), Qt::AlignCenter, language.toUpper());
    }
    for (bool toolbar : {false, true}) {
        if (toolbar && language.isEmpty()) break;
        const auto copy = toolbar ? (copied ? QStringLiteral("Copied!") : QStringLiteral("Copy"))
                                  : (copied ? QCoreApplication::translate("Web", "已复制") : QCoreApplication::translate("Web", "复制"));
        if (toolbar) {
            font.setFamily("Arial");
            font.setPixelSize(13);
        }
        painter.setFont(font);
        const auto button = copyRect(rect, font, copy, toolbar);
        painter.setPen(QColor(dark ? (toolbar ? "#485463" : "#3b4048") : "#d8dce2"));
        painter.setBrush(QColor(dark ? (toolbar ? "#242c36" : "#21252b") : "#ffffff"));
        painter.drawRoundedRect(button.adjusted(.5, .5, -.5, -.5), 4, 4);
        painter.setPen(QColor(toolbar ? (dark ? "#e6edf3" : "#000000") : (dark ? "#9da4b1" : "#656d76")));
        painter.drawText(button, Qt::AlignCenter, copy);
    }
    painter.restore();
}

ReadingView::ReadingView(QWidget *parent) : QTextEdit(parent) {
    setFrameShape(QFrame::NoFrame);
    setReadOnly(true);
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
    cancelGraphics();
}

void ReadingView::cancelGraphics() {
    ++renderGeneration_;
    rendering_ = false;
    plantUmlPending_.clear();
    graphvizPending_.clear();
    pyplotPending_.clear();
    if (plantUmlRenderer_) {
        auto *renderer = plantUmlRenderer_.data();
        plantUmlRenderer_.clear();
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
    if (graphvizRenderer_) {
        auto *renderer = graphvizRenderer_.data();
        graphvizRenderer_.clear();
        renderer->disconnect(this);
        renderer->cancel();
        if (renderer->isRunning()) {
            renderer->setParent(nullptr);
            connect(renderer, &GraphvizRenderer::finished, renderer, &QObject::deleteLater);
        } else {
            renderer->deleteLater();
        }
    }
    if (pyplotRenderer_) {
        auto *renderer = pyplotRenderer_.data();
        pyplotRenderer_.clear();
        renderer->disconnect(this);
        renderer->cancel();
        renderer->deleteLater();
    }
}

void ReadingView::setSource(const QString &source, const QString &directory, bool reset, int revision, const QString &notebookRoot) {
    cancelGraphics();
    anchoredLine_ = -1;
    copiedLine_ = -1;
    pressedLink_.clear();
    matchedFlowId_.clear();
    matchedFlow_ = {};
    mapAnimation_.stop();
    previousMap_.reset();
    dragMapId_.clear();
    dragPlotId_.clear();
    hoverPlotId_.clear();
    if (reset) {
        collapsed_.clear();
        interactivePlots_.clear();
    }
    source_ = source;
    directory_ = directory;
    notebookRoot_ = notebookRoot;
    renderRevision_ = revision;
    pendingReset_ = reset;
    plantUml_.clear();
    const auto previousGraphviz = reset ? QHash<QString, GraphicResult>{} : graphviz_;
    graphviz_.clear();
    pyplotResults_.clear();
    pyplotHadError_ = false;
    scrollTimer_.stop();
    const auto article = parseArticleMarkdown(source_);
    QSet<QString> queuedGraphviz;
    const auto previousMaps = std::move(maps_);
    maps_.clear();
    int diagramIndex = 0;
    for (const auto &node : article.nodes) {
        if (node.type == CMARK_NODE_CODE_BLOCK) ++diagramIndex;
        if (node.isMarkmap()) {
            const auto id = QStringLiteral("diagram-%1").arg(diagramIndex);
            const auto previous = previousMaps.constFind(id);
            if (!reset && previous != previousMaps.cend() && previous->source == node.text)
                maps_.insert(id, previous.value());
            else
                maps_.insert(id, {node.text, MarkmapRenderer(node.text), {}});
        }
        if (node.isPlantUml() && !plantUmlPending_.contains(node.text)) {
            plantUmlPending_.append(node.text);
        } else if (node.isGraphviz()) {
            const auto key = GraphvizRenderer::engineForLanguage(node.language) + '\n' + node.text;
            const auto cached = previousGraphviz.constFind(key);
            if (cached != previousGraphviz.cend()) {
                graphviz_.insert(key, cached.value());
            } else if (!queuedGraphviz.contains(key)) {
                queuedGraphviz.insert(key);
                graphvizPending_.append({node.language, node.text});
            }
        } else if (node.isPyplot()) {
            pyplotPending_.append(node.text);
        }
    }
    if (plantUmlPending_.isEmpty() && graphvizPending_.isEmpty() && pyplotPending_.isEmpty()) {
        finishRender();
        QTimer::singleShot(0, this, [this, generation = renderGeneration_, revision] {
            if (generation == renderGeneration_) emit rendered(revision);
        });
        return;
    }
    rendering_ = true;
    renderNextGraphic();
}

void ReadingView::renderNextGraphic() {
    if (!plantUmlPending_.isEmpty()) {
        const auto source = plantUmlPending_.takeFirst();
        auto *renderer = new PlantUmlRenderer(this);
        plantUmlRenderer_ = renderer;
        const int generation = renderGeneration_;
        connect(renderer, &PlantUmlRenderer::finished, this, [this, renderer, generation, source](const QByteArray &png, const QString &error) {
            if (plantUmlRenderer_ == renderer) plantUmlRenderer_.clear();
            renderer->deleteLater();
            if (generation != renderGeneration_) return;
            GraphicResult result{png, {}, error, {}};
            if (result.error.isEmpty()) {
                result.image = QImage::fromData(png, "PNG");
                if (result.image.isNull()) result.error = QCoreApplication::translate("Web", "PlantUML 图片无效。");
            }
            plantUml_.insert(source, result);
            renderNextGraphic();
        });
        renderer->render(source);
        return;
    }
    if (!graphvizPending_.isEmpty()) {
        const auto [language, source] = graphvizPending_.takeFirst();
        const auto key = GraphvizRenderer::engineForLanguage(language) + '\n' + source;
        auto *renderer = new GraphvizRenderer(this);
        graphvizRenderer_ = renderer;
        const int generation = renderGeneration_;
        connect(renderer, &GraphvizRenderer::finished, this, [this, renderer, generation, key](const QByteArray &svg, const QString &error) {
            if (graphvizRenderer_ == renderer) graphvizRenderer_.clear();
            renderer->deleteLater();
            if (generation != renderGeneration_) return;
            GraphicResult result{{}, {}, error, {}};
            if (result.error.isEmpty()) {
                const auto raster = GraphvizRenderer::rasterizeSvg(svg, 2.0, 1.0);
                if (raster.png.isEmpty()) {
                    result.error = QCoreApplication::translate("GraphvizRenderer", "未生成有效 SVG 图像。");
                } else {
                    result.png = raster.png;
                    result.image = raster.image;
                    result.displaySize = raster.displaySize;
                }
            }
            graphviz_.insert(key, result);
            renderNextGraphic();
        });
        renderer->render(source, language);
        return;
    }
    if (!pyplotPending_.isEmpty()) {
        const auto source = pyplotPending_.takeFirst();
        auto *renderer = new PyplotRenderer(this);
        pyplotRenderer_ = renderer;
        const int generation = renderGeneration_;
        connect(renderer, &PyplotRenderer::finished, this, [this, renderer, generation](const QByteArray &png, const QString &error) {
            if (pyplotRenderer_ == renderer) pyplotRenderer_.clear();
            renderer->deleteLater();
            if (generation != renderGeneration_) return;
            GraphicResult result{png, {}, error, {}};
            if (result.error.isEmpty()) {
                result.image = QImage::fromData(png, "PNG");
                if (result.image.isNull()) result.error = QCoreApplication::translate("Web", "PlantUML 图片无效。");
            }
            if (!result.error.isEmpty()) pyplotHadError_ = true;
            pyplotResults_.append(result);
            renderNextGraphic();
        });
        // Defer start so synchronous cache hits never re-enter setSource() or emit fallback mid-call.
        QTimer::singleShot(0, renderer, [this, renderer, generation, source, root = notebookRoot_, dir = directory_] {
            if (generation != renderGeneration_ || pyplotRenderer_ != renderer) return;
            renderer->render(source, root, dir, true);
        });
        return;
    }
    rendering_ = false;
    if (pyplotHadError_) {
        QHash<QString, QPair<QByteArray, QString>> plantMap;
        for (auto it = plantUml_.cbegin(); it != plantUml_.cend(); ++it) {
            plantMap.insert(it.key(), {it.value().png, it.value().error});
        }
        QList<QPair<QByteArray, QString>> pyList;
        pyList.reserve(pyplotResults_.size());
        for (const auto &entry : std::as_const(pyplotResults_)) {
            pyList.append({entry.png, entry.error});
        }
        emit pyplotFallbackRequested(renderRevision_, plantMap, pyList);
        return;
    }
    finishRender();
    emit rendered(renderRevision_);
}

void ReadingView::finishRender() {
    if (pendingReset_) {
        moveCursor(QTextCursor::Start);
        verticalScrollBar()->setValue(0);
    }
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
    if (it == maps_.cend()) return diagrams_.value(id);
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
    if (points_.isEmpty() || rendering_) return;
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
    if (viewport()->width() != layoutWidth_) reflow();
    if (anchoredLine_ >= 0) scrollToLine(anchoredLine_, centered_);
}

void ReadingView::paintEvent(QPaintEvent *event) {
    QPainter painter(viewport());
    painter.translate(0, -verticalScrollBar()->value());
    painter.setFont(document()->defaultFont());
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor code(Theme::isDark() ? "#282c34" : "#fcfaf2");
    const qreal scale = devicePixelRatioF();
    auto snap = [scale](qreal value) { return qRound(value * scale) / scale; };
    for (auto [start, end, underline] : decorations) {
        const auto block = document()->findBlock(start);
        if (!block.isVisible()) continue;
        const auto origin = document()->documentLayout()->blockBoundingRect(block).topLeft();
        start -= block.position();
        end -= block.position();
        auto *layout = block.layout();
        const int last = layout->lineForTextPosition(end - 1).lineNumber();
        for (int i = layout->lineForTextPosition(start).lineNumber(); i <= last; ++i) {
            const auto line = layout->lineAt(i);
            const int from = qMax(start, line.textStart());
            int to = qMin(end, line.textStart() + line.textLength());
            while (to > from && block.text().at(to - 1).isSpace()) --to;
            if (underline.isValid()) {
                const auto left = line.cursorToX(from);
                const auto baseline = line.y() + line.ascent();
                painter.fillRect(QRectF(origin + QPointF(left, qRound(baseline) + 1), QSizeF(line.cursorToX(to) - left, 1)), underline);
                continue;
            }
            const auto runs = line.glyphRuns(from, to - from);
            if (runs.isEmpty()) continue;
            const auto face = runs.first().rawFont();
            const auto left = line.cursorToX(from) - (start == from ? 4 : 0);
            const auto right = line.cursorToX(to);
            const auto top = line.y() + line.ascent() - face.ascent() - 2;
            const QRectF rect(QPointF(snap(origin.x() + left), snap(origin.y() + top)),
                              QPointF(snap(origin.x() + right), snap(origin.y() + top + face.ascent() + face.descent() + 4)));
            // Round only the outer ends of a wrapped inline box.
            QPainterPath path;
            path.addRoundedRect(rect.adjusted(from == start ? 0 : -3, 0, to == end ? 0 : 3, 0), 3, 3);
            painter.setClipRect(rect);
            painter.fillPath(path, code);
            painter.setClipping(false);
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QColor border(Theme::isDark() ? "#485463" : "#e3e5e8");
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) continue;
        const auto style = block.blockFormat();
        const auto rect = document()->documentLayout()->blockBoundingRect(block);
        const auto height = block.layout()->lineCount() * style.lineHeight();
        if (style.hasProperty(CodeHeight)) {
            paintCodePanel(painter, QRectF(rect.topLeft(), QSizeF(rect.width(), style.doubleProperty(CodeHeight))),
                           style.lineHeight(), style.stringProperty(CodeLanguage), document()->defaultFont(),
                           copiedLine_ == style.intProperty(SourceLine));
        }
        if (style.hasProperty(RawCodeHeight)) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(Theme::isDark() ? "#282c34" : "#fafafa"));
            painter.drawRoundedRect(QRectF(rect.x() + style.leftMargin() - 16, rect.y() - 16,
                                           rect.width() + 32, style.doubleProperty(RawCodeHeight)), 6, 6);
            painter.restore();
        }
        if (style.hasProperty(TableGrid)) {
            const auto grid = style.property(TableGrid).toList();
            const auto width = grid.last().toDouble() + 1;
            const QColor rule(Theme::isDark() ? "#485463" : "#d8dce2");
            if (style.boolProperty(TableHeader)) {
                painter.fillRect(QRectF(rect.topLeft(), QSizeF(width, height)), QColor(Theme::isDark() ? "#242c36" : "#f6f7f9"));
            }
            for (auto x : grid) painter.fillRect(QRectF(rect.x() + x.toDouble(), rect.y(), 1, height), rule);
            painter.fillRect(QRectF(rect.x(), rect.y(), width, 1), rule);
            painter.fillRect(QRectF(rect.x(), rect.y() + height, width, 1), rule);
        }
        const auto map = maps_.constFind(style.stringProperty(DiagramId));
        if (map != maps_.cend()) {
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            if (previousMap_ && map.key() == animatingMapId_) {
                map->map.transitionFrom(*previousMap_, animatingToggle_, mapAnimation_.currentValue()).paintView(painter, box);
            } else {
                map->map.paintView(painter, box, map->matchStart, map->matchEnd);
            }
        } else if (style.hasProperty(FigureImage)) {
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            const auto diagId = style.stringProperty(DiagramId);
            const auto interactiveIt = interactivePlots_.constFind(diagId);
            auto image = interactiveIt != interactivePlots_.cend()
                ? interactiveIt->image : style.property(FigureImage).value<QImage>();
            if (!matchedFlow_.isNull() && diagId == matchedFlowId_) image = matchedFlow_;
            const bool scaled = box.size() != QSizeF(image.size());
            if (scaled) painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawImage(box, image);
            if (scaled) painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        }
        if (style.hasProperty(QuoteBorder)) {
            painter.fillRect(QRectF(rect.x() + style.leftMargin() - 20, rect.y(), 4, height), QColor(Theme::isDark() ? "#485463" : "#d8dce2"));
        }
        if (style.hasProperty(TaskChecked)) {
            const auto box = taskRect(block);
            const bool checked = style.boolProperty(TaskChecked);
            const QColor accent("#0075ff");
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(checked ? accent : Qt::white);
            painter.setPen(checked ? accent : QColor("#767676"));
            painter.drawRoundedRect(box.adjusted(.5, .5, -.5, -.5), 2, 2);
            if (checked) {
                painter.translate(box.topLeft());
                painter.setPen(QPen(Qt::white, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawPolyline(QPolygonF{{3, 7}, {5, 9}, {10, 4}});
            }
            painter.restore();
        } else if (style.hasProperty(ListNumber)) {
            const int number = style.intProperty(ListNumber);
            const auto line = block.layout()->lineAt(0);
            const QPointF baseline(rect.x() + style.leftMargin(), rect.y() + line.y() + line.ascent());
            const auto color = palette().color(QPalette::Text);
            painter.setPen(color);
            if (number >= 0) {
                const auto label = QString::number(number) + ". ";
                painter.drawText(baseline - QPointF(QFontMetricsF(document()->defaultFont()).horizontalAdvance(label), 0), label);
            } else {
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setBrush(number == -1 ? QBrush(color) : Qt::NoBrush);
                painter.setPen(number == -1 ? QPen(Qt::NoPen) : QPen(color, 1 / scale));
                // Chromium leaves a seven-device-pixel gap in addition to the marker width.
                const auto radius = document()->defaultFont().pixelSize() * 3. / 16;
                painter.drawEllipse(baseline - QPointF(3 * radius + 7 / scale, 2 * radius), radius, radius);
                painter.setRenderHint(QPainter::Antialiasing, false);
            }
        }
        if (style.headingLevel() != 1 && style.headingLevel() != 2) continue;
        if (folding_) {
            const auto center = toggleRect(block).center();
            const bool closed = collapsed_.contains(style.stringProperty(HeadingId));
            painter.save();
            painter.translate(center);
            if (closed) painter.rotate(-90);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(Theme::isDark() ? "#aab6c4" : "#656d76"));
            painter.drawPolygon(QPolygonF{{-4, -3}, {4, -3}, {0, 5}});
            painter.restore();
        }
        const auto bottom = rect.top() + height;
        painter.fillRect(QRectF(rect.x(), bottom + .25 * document()->defaultFont().pixelSize() * 1.5, rect.width(), 1), border);
    }
    painter.end();
    QTextEdit::paintEvent(event);
}

// One selectable block per row preserves WebEngine's plain-text column and row separators.
static void layoutTable(QTextBlock first, const ParsedArticle &article, const ArticleNode &table) {
    const auto &markers = article.nodes.at(table.children.at(1)).children;
    QList<qreal> widths(markers.size(), 0);
    QList<QList<qreal>> rows;
    auto block = first;
    for (int i = 0; i < table.children.size() - 1; ++i, block = block.next()) {
        QList<qreal> row(markers.size(), 0);
        int column = 0;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            const QFontMetricsF metrics(fragment.charFormat().font());
            const auto parts = fragment.text().split('\t');
            for (int j = 0; j < parts.size(); ++j) {
                if (j) ++column;
                if (column >= markers.size()) qFatal("Tabs inside table cells are unsupported");
                row[column] += metrics.horizontalAdvance(parts.at(j));
                widths[column] = qMax(widths[column], row[column]);
            }
        }
        rows.append(row);
    }
    QVariantList grid{0};
    for (auto width : widths) grid.append(grid.last().toDouble() + width + 25);
    block = first;
    for (int i = 0; i < rows.size(); ++i, block = block.next()) {
        auto style = block.blockFormat();
        style.setProperty(TableGrid, grid);
        style.setProperty(TableHeader, i == 0);
        QList<QTextOption::Tab> tabs;
        for (int j = 0; j < markers.size(); ++j) {
            const auto marker = article.nodes.at(markers.at(j)).text.trimmed();
            const bool left = marker.startsWith(':');
            const bool right = marker.endsWith(':');
            const bool centered = (left && right) || (!left && !right && i == 0);
            const auto align = centered ? .5 : (right ? 1. : 0.);
            const auto x = grid.at(j).toDouble() + 13 + align * (widths[j] - rows[i][j]);
            if (!j) style.setLeftMargin(x);
            else tabs.append(QTextOption::Tab(x - style.leftMargin(), QTextOption::LeftTab));
        }
        style.setTabPositions(tabs);
        QTextCursor(block).setBlockFormat(style);
    }
}

static void insertCode(QTextCursor &cursor, const ArticleNode &node, int size, qreal scale) {
    if (!node.language.isEmpty() && node.language != "text") qFatal("Unverified code language");
    const auto header = 2.4 * size;
    // At 16 px Chromium combines the monospace pre and Liberation Mono baselines.
    const auto lineHeight = 1.6 * size + 2 / scale;
    auto code = node.text;
    if (code.endsWith('\n')) code.chop(1);
    auto block = cursor.blockFormat();
    block.setLineHeight(header, QTextBlockFormat::FixedHeight);
    block.setProperty(CodeLanguage, node.language);
    block.setProperty(CodeText, node.text);
    block.setProperty(CodeHeight, header + 32 + (1 + code.count('\n')) * lineHeight);
    block.setProperty(CodeControl, true);
    cursor.setBlockFormat(block);
    // The Web selection contains both controls, even when Prism covers the first button.
    QTextCharFormat control;
    control.setForeground(Qt::transparent);
    cursor.insertText(QCoreApplication::translate("Web", "复制"), control);
    QTextCharFormat format;
    format.setFontFamilies({"Liberation Mono", "Noto Sans CJK SC", "monospace"});
    format.setForeground(QColor(Theme::isDark() ? "#abb2bf" : "#383a42"));
    QTextBlockFormat line;
    line.setProperty(CodeLine, true);
    line.setTopMargin(16);
    line.setLeftMargin(16);
    line.setRightMargin(16);
    line.setLineHeight(lineHeight, QTextBlockFormat::FixedHeight);
    int sourceLine = block.intProperty(SourceLine);
    for (const auto &text : code.split('\n')) {
        line.setProperty(SourceLine, ++sourceLine);
        cursor.insertBlock(line, format);
        cursor.insertText(text, format);
        line.setTopMargin(0);
    }
    if (!node.language.isEmpty()) {
        QTextBlockFormat footer;
        footer.setProperty(CodeControl, true);
        footer.setLineHeight(16, QTextBlockFormat::FixedHeight);
        cursor.insertBlock(footer, control);
        cursor.insertText("Copy", control);
    }
}

static void setArticle(ReadingView &view, const QString &source, const QDir &directory, int viewportWidth, bool folding,
                       const QHash<QString, QPair<QByteArray, QPair<QImage, QString>>> &plantUml,
                       const QHash<QString, ReadingView::GraphicResult> &graphviz,
                       const QList<QPair<QByteArray, QPair<QImage, QString>>> &pyplot, QHash<QString, QByteArray> &diagrams,
                       QHash<QString, ReadingView::InteractivePlot> &interactivePlots) {
    const auto prevInteractive = interactivePlots;
    interactivePlots.clear();
    view.clear();
    view.decorations.clear();
    diagrams.clear();
    auto palette = view.palette();
    palette.setColor(QPalette::Base, Theme::color("window"));
    palette.setColor(QPalette::Text, Theme::color("text"));
    view.setPalette(palette);
    QSettings settings;
    settings.beginGroup("reader");
    QFont font;
    font.setFamilies({settings.value("fontFamily", defaultUiFontFamily()).toString(), "Noto Color Emoji"});
    font.setPixelSize(settings.value("fontSize", 16).toInt());
    const auto spacing = settings.value("lineHeight", 1.75).toDouble();
    const int maxWidth = settings.value("contentWidth", 0).toInt();
    view.document()->setDefaultFont(font);
    int padding = view.width() <= 500 ? 16 : 20;
    if (maxWidth > 0) padding = qMax(padding, (viewportWidth - maxWidth) / 2);
    view.document()->setDocumentMargin(0);
    auto cursor = view.textCursor();
    QTextFrameFormat frame;
    frame.setLeftMargin(padding);
    frame.setRightMargin(padding);
    frame.setBottomMargin(font.pixelSize() + (view.width() <= 500 ? 16 : 60));
    qreal previousMargin = 0;
    bool previousHeading = false;
    bool singleBreak = false;
    bool firstBlock = true;
    int previousList = -1;
    int diagramIndex = 0;
    int pyplotIndex = 0;
    const auto article = parseArticleMarkdown(source);
    QList<int> starts{0};
    for (int i = 0; i < source.size(); ++i) {
        if (source.at(i) == '\n') starts.append(i + 1);
    }
    auto lineOf = [&](int offset) {
        return int(std::upper_bound(starts.cbegin(), starts.cend(), offset) - starts.cbegin()) - 1;
    };
    QHash<int, QTextBlock> tables;
    // The Linux WebEngine sample advances Noto Color Emoji by 20 px at 16 px body size.
    static const QRegularExpression pictograph(R"((?=\p{Extended_Pictographic})\X)");
    QList<QTextCharFormat> formats(article.nodes.size());
    QList<int> parents(article.nodes.size(), -1);
    for (int i = 0; i < article.nodes.size(); ++i) {
        const auto &node = article.nodes.at(i);
        auto format = formats.at(i);
        switch (node.type) {
        case CMARK_NODE_DOCUMENT:
        case CMARK_NODE_BLOCK_QUOTE:
        case CMARK_NODE_LIST:
        case CMARK_NODE_ITEM: break;
        case CMARK_NODE_LINK:
            format.setAnchor(true);
            format.setAnchorHref(node.url);
            format.setForeground(QColor(Theme::isDark() ? "#8cb4ff" : "#3567c7"));
            break;
        case CMARK_NODE_TABLE_ROW: {
            const auto &table = article.nodes.at(parents[i]);
            if (table.children.at(1) == i) {
                // The delimiter row supplies alignment only.
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
                continue;
            }
            if (node.children.size() != article.nodes.at(table.children.at(1)).children.size()) qFatal("Uneven table rows");
            if (table.children.first() == i) {
                format.setFontWeight(QFont::Bold);
                if (Theme::isDark()) format.setForeground(QColor("#e6edf3"));
            } else {
                QTextBlockFormat row;
                row.setProperty(SourceLine, lineOf(node.start));
                row.setLineHeight(cursor.blockFormat().lineHeight(), QTextBlockFormat::FixedHeight);
                cursor.insertBlock(row, format);
            }
            break;
        }
        case CMARK_NODE_TABLE_CELL:
            if (article.nodes.at(parents[i]).children.first() != i) cursor.insertText("\t", format);
            break;
        case CMARK_NODE_CODE_BLOCK:
        case CMARK_NODE_TABLE:
        case CMARK_NODE_HEADING:
        case CMARK_NODE_PARAGRAPH: {
            const bool heading = node.type == CMARK_NODE_HEADING;
            if (heading && node.level > 2) qFatal("Unsupported heading level");
            const auto size = font.pixelSize() * (heading ? 1.5 : 1.);
            QTextBlockFormat block;
            block.setProperty(SourceLine, lineOf(node.start));
            int list = -1;
            int depth = 0;
            for (int j = parents[i]; j >= 0; j = parents[j]) {
                const auto &ancestor = article.nodes.at(j);
                if (ancestor.type == CMARK_NODE_BLOCK_QUOTE) {
                    block.setProperty(QuoteBorder, true);
                    block.setLeftMargin(20);
                    block.setRightMargin(40);
                    format.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#656d76"));
                }
                if (ancestor.type == CMARK_NODE_ITEM) {
                    list = parents[j];
                    const auto &items = article.nodes.at(list);
                    if (!depth && ancestor.children.first() == i) {
                        if (ancestor.checked.has_value()) {
                            block.setProperty(TaskChecked, *ancestor.checked);
                            // Chromium uses a 13 px input with a 4 px left and .6em right margin.
                            block.setLeftMargin(block.leftMargin() + 4 + 13 + 8);
                        } else {
                            const int index = items.children.indexOf(j);
                            block.setProperty(ListNumber, items.listStart < 0 ? -1 : items.listStart + index);
                        }
                    }
                    ++depth;
                }
            }
            if (depth && block.intProperty(ListNumber) < 0) block.setProperty(ListNumber, -depth);
            block.setLeftMargin(block.leftMargin() + depth * 40);
            const bool plantUmlBlock = node.isPlantUml();
            const bool graphvizBlock = node.isGraphviz();
            const bool layerArchBlock = node.isLayerArch();
            const bool simplePlotBlock = node.isSimplePlot();
            const bool functionPlotBlock = node.isFunctionPlot();
            const bool flowchartBlock = node.isFlowchart();
            const bool waveDromBlock = node.isWaveDrom();
            const bool mermaidBlock = node.isMermaid();
            const bool pyplotBlock = node.isPyplot();
            if (node.type == CMARK_NODE_CODE_BLOCK) ++diagramIndex;
            const qreal baseLeft = block.leftMargin();
            const qreal baseRight = block.rightMargin();
            const qreal available = qMax(1., viewportWidth - 2 * padding - baseLeft - baseRight);
            auto svgWidth = [&] {
                // WebEngine lays out the SVG against the device-pixel viewport.
                const qreal dpr = view.devicePixelRatioF();
                const qreal deviceWidth = qCeil(view.width() * dpr) - qFloor((view.width() - viewportWidth) * dpr);
                return available + (maxWidth > 0 ? 0 : deviceWidth / dpr - viewportWidth);
            };
            ReadingView::GraphicResult diagramEntry;
            if (plantUmlBlock) {
                const auto entry = plantUml.value(node.text);
                diagramEntry = {entry.first, entry.second.first, entry.second.second, QSizeF(entry.second.first.size())};
            } else if (graphvizBlock) {
                const auto key = GraphvizRenderer::engineForLanguage(node.language) + '\n' + node.text;
                diagramEntry = graphviz.value(key);
            } else if (layerArchBlock) {
                const auto arch = LayerArchRenderer::render(node.text, available, 2.0, 1.0);
                diagramEntry = {arch.png, arch.image, arch.error, arch.naturalSize};
            } else if (simplePlotBlock) {
                const auto plot = PlotRenderer::renderSimplePlot(node.text, available, 2.0, 1.0);
                diagramEntry = {plot.png, plot.image, plot.error, plot.naturalSize};
            } else if (functionPlotBlock) {
                const auto diagId = QStringLiteral("diagram-%1").arg(diagramIndex);
                const auto prevIt = prevInteractive.constFind(diagId);
                const FunctionPlotRenderer::InteractiveState *prevState =
                    (prevIt != prevInteractive.cend() && prevIt->source == node.text) ? &prevIt->state : nullptr;
                const auto plot = FunctionPlotRenderer::render(node.text, available, true, 2.0, 1.0, prevState);
                diagramEntry = {plot.png, plot.image, plot.error, plot.naturalSize};
                if (plot.error.isEmpty() && !plot.image.isNull() && plot.interactive) {
                    interactivePlots.insert(diagId, {node.text, available, plot.plotArea, plot.naturalSize,
                                                     plot.xLog, plot.yLog, plot.xInvert, plot.yInvert, plot.state, plot.image});
                }
            } else if (flowchartBlock) {
                const auto flow = FlowchartRenderer::render(node.text, 2.0, 1.0);
                diagramEntry = {flow.png, flow.image, flow.error, flow.naturalSize};
            } else if (waveDromBlock) {
                const auto wave = WaveDromRenderer::render(node.text, 2.0, 1.0);
                diagramEntry = {wave.png, wave.image, wave.error, wave.naturalSize};
            } else if (mermaidBlock) {
                QImage image;
                QSizeF natural;
                if (const MermaidFlowRenderer flow(node.text, MermaidFlowRenderer::Target::Reading, view.devicePixelRatioF()); flow.isValid()) {
                    image = flow.snapshot();
                    natural = flow.viewSize();
                } else if (const MermaidSequenceRenderer seq(node.text, MermaidSequenceRenderer::Target::Reading, view.devicePixelRatioF()); seq.isValid()) {
                    image = seq.snapshot();
                    natural = seq.viewSize();
                } else if (const MermaidClassRenderer cls(node.text, MermaidClassRenderer::Target::Reading, view.devicePixelRatioF()); cls.isValid()) {
                    image = cls.snapshot();
                    natural = cls.viewSize();
                } else if (const MermaidGanttRenderer gantt(node.text, MermaidGanttRenderer::Target::Reading,
                                                            qRound((qCeil(view.width() * view.devicePixelRatioF()) - qFloor((view.width() - viewportWidth) * view.devicePixelRatioF())) / view.devicePixelRatioF()),
                                                            view.devicePixelRatioF()); gantt.isValid()) {
                    image = gantt.snapshot();
                    natural = gantt.viewSize();
                } else if (const MermaidPieRenderer pie(node.text, MermaidPieRenderer::Target::Reading, view.devicePixelRatioF()); pie.isValid()) {
                    image = pie.snapshot();
                    natural = pie.viewSize();
                } else {
                    const qreal dpr = view.devicePixelRatioF();
                    const qreal bodyWidth = qRound((qCeil(view.width() * dpr) - qFloor((view.width() - viewportWidth) * dpr)) / dpr);
                    const MermaidXYChartRenderer xy(node.text, MermaidXYChartRenderer::Target::Reading, bodyWidth, dpr);
                    image = xy.snapshot();
                    natural = xy.viewSize();
                }
                QBuffer buffer;
                image.save(&buffer, "PNG");
                diagramEntry = {buffer.data(), image, {}, natural};
                block.setProperty(MermaidSource, node.text);
            } else if (pyplotBlock) {
                const auto entry = pyplot.value(pyplotIndex++);
                diagramEntry = {entry.first, entry.second.first, entry.second.second, QSizeF(entry.second.first.size())};
            }
            const bool diagramSuccess = (plantUmlBlock || graphvizBlock || layerArchBlock || simplePlotBlock || functionPlotBlock || flowchartBlock || waveDromBlock || mermaidBlock || pyplotBlock)
                && diagramEntry.error.isEmpty() && !diagramEntry.image.isNull();
            const bool rawError = (plantUmlBlock || graphvizBlock || layerArchBlock || simplePlotBlock || functionPlotBlock || flowchartBlock || waveDromBlock) && !diagramSuccess;
            const bool graphic = diagramSuccess || node.isMarkmap();
            const auto gap = list >= 0 && list == previousList ? 0 : qMax(previousMargin, graphic ? 16. : size * (heading ? 1.2 : 1.));
            block.setLineHeight(size * (heading ? 1.35 : spacing), QTextBlockFormat::FixedHeight);
            if (heading) {
                block.setHeadingLevel(node.level);
                block.setProperty(HeadingId, node.id);
                if (folding) block.setLineHeight(size * 1.4, QTextBlockFormat::FixedHeight);
                format.setProperty(QTextFormat::FontPixelSize, size);
                format.setFontWeight(QFont::Bold);
            }
            const qreal prePadding = rawError ? 16. : 0.;
            if (firstBlock) {
                firstBlock = false;
                frame.setTopMargin(16 + gap + prePadding);
                view.document()->rootFrame()->setFrameFormat(frame);
                cursor.setBlockFormat(block);
            } else {
                if (previousHeading) {
                    block.setTopMargin(gap + .25 * font.pixelSize() * 1.5 + 1 + prePadding);
                } else if (previousList >= 0 || singleBreak) {
                    block.setTopMargin(gap + prePadding);
                } else {
                    // Paragraphs contribute a blank line to WebEngine plain-text selections.
                    QTextBlockFormat separator;
                    separator.setLineHeight(gap, QTextBlockFormat::FixedHeight);
                    cursor.insertBlock(separator);
                    if (prePadding > 0) block.setTopMargin(prePadding);
                }
                cursor.insertBlock(block, format);
            }
            previousMargin = graphic ? 16. : size * (heading ? .6 : 1.);
            previousHeading = heading;
            singleBreak = node.type == CMARK_NODE_TABLE;
            if (singleBreak) {
                block.setLineHeight(size * spacing + 13, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                tables.insert(i, cursor.block());
                previousMargin += 1;
            } else if (node.isMarkmap()) {
                block.setProperty(DiagramId, QStringLiteral("diagram-%1").arg(diagramIndex));
                block.setProperty(FigureRect, QRectF(baseLeft, 0, svgWidth(), 320));
                block.setLineHeight(320, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                singleBreak = true;
            } else if (diagramSuccess) {
                const auto &image = diagramEntry.image;
                const QSizeF natural = diagramEntry.displaySize.isValid() ? diagramEntry.displaySize : QSizeF(image.size());
                const qreal ratio = natural.width() / natural.height();
                const qreal width = qMin(natural.width(), mermaidBlock ? svgWidth() : available);
                const qreal height = width / ratio;
                const auto lineHeight = font.pixelSize() * spacing;
                const QFontMetricsF metrics(font);
                const auto scale = view.devicePixelRatioF();
                const auto baseline = qFloor((lineHeight * scale + qRound(metrics.ascent() * scale)
                                              - qCeil(metrics.descent() * scale)) / 2) / scale;
                const auto offset = qMax(0., baseline - height);
                const auto id = QStringLiteral("diagram-%1").arg(diagramIndex);
                diagrams.insert(id, diagramEntry.png);
                block.setProperty(DiagramId, id);
                block.setProperty(DiagramSize, natural);
                block.setProperty(FigureImage, image);
                block.setProperty(FigureRect, QRectF(qMax(0., (available - width) / 2.), offset, width, height));
                block.setLineHeight(offset + height + lineHeight - baseline, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                singleBreak = true;
            } else if (rawError) {
                const auto codeLineHeight = 1.6 * font.pixelSize() + 2 / view.devicePixelRatioF();
                auto code = node.text;
                if (code.endsWith('\n')) code.chop(1);
                const auto lines = code.split('\n');
                QTextCharFormat codeFormat = format;
                codeFormat.setFontFamilies({"Liberation Mono", "Noto Sans CJK SC", "monospace"});
                codeFormat.setForeground(QColor(Theme::isDark() ? "#abb2bf" : "#383a42"));
                block.setProperty(CodeLine, true);
                block.setProperty(RawCodeHeight, 32 + lines.size() * codeLineHeight);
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
                    cont.setProperty(SourceLine, ++sourceLine);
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
                errorBlock.setLineHeight(font.pixelSize() * spacing, QTextBlockFormat::FixedHeight);
                errorBlock.setTopMargin(16 + font.pixelSize());
                for (const auto &errLine : message.split('\n')) {
                    cursor.insertBlock(errorBlock, errorFormat);
                    cursor.insertText(errLine, errorFormat);
                    errorBlock.setTopMargin(0);
                }
                previousMargin = font.pixelSize();
                singleBreak = false;
            } else if (node.type == CMARK_NODE_CODE_BLOCK) {
                insertCode(cursor, node, font.pixelSize(), view.devicePixelRatioF());
                singleBreak = true;
                if (node.language.isEmpty()) previousMargin += 16;
            }
            previousList = list;
            break;
        }
        case CMARK_NODE_IMAGE: {
            const auto &info = article.images.value(i);
            const QImage image(directory.filePath(QUrl::fromPercentEncoding(node.url.toUtf8())));
            if (!info.figure || image.isNull()) qFatal("Expected a local figure");
            const qreal available = viewportWidth - 2 * padding;
            const qreal ratio = qreal(image.width()) / image.height();
            qreal width = info.width.toDouble();
            if (info.width.endsWith('%')) width = info.width.chopped(1).toDouble() * available / 100;
            if (info.width.isEmpty()) width = info.height.isEmpty() ? image.width() : info.height.toDouble() * ratio;
            width = qMin(width, available);
            const auto height = info.height.isEmpty() ? width / ratio : info.height.toDouble();
            // The Web selection includes the caption and a line break, without an object replacement character.
            auto block = cursor.blockFormat();
            block.setProperty(FigureImage, image);
            const auto lineHeight = font.pixelSize() * spacing;
            const QFontMetricsF metrics(font);
            // Inline images sit on the baseline. Reserve the descent in device pixels.
            const auto scale = view.devicePixelRatioF();
            const auto baseline = qFloor((lineHeight * scale + qRound(metrics.ascent() * scale)
                                          - qCeil(metrics.descent() * scale)) / 2) / scale;
            const auto offset = qMax(0., baseline - height);
            block.setProperty(FigureRect, QRectF(0, offset, width, height));
            block.setLineHeight(offset + height + lineHeight - baseline, QTextBlockFormat::FixedHeight);
            cursor.setBlockFormat(block);
            if (!info.label.isEmpty()) {
                QTextBlockFormat caption;
                caption.setLineHeight(font.pixelSize() * spacing, QTextBlockFormat::FixedHeight);
                caption.setAlignment(Qt::AlignHCenter);
                format.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#656d76"));
                cursor.insertBlock(caption, format);
                if (node.children.isEmpty()) cursor.insertText(info.label, format);
            }
            singleBreak = true;
            break;
        }
        case CMARK_NODE_STRONG: format.setFontWeight(QFont::Bold); break;
        case CMARK_NODE_CODE:
            padAfter(cursor);
            format.setFontFamilies({"Liberation Mono", "monospace"});
            format.setForeground(QColor(Theme::isDark() ? "#d05a6e" : "#cb1b45"));
            view.decorations.append({cursor.position(), cursor.position() + int(node.text.size()), {}});
            cursor.insertText(node.text, format);
            padAfter(cursor);
            break;
        case CMARK_NODE_TEXT: {
            if (format.isAnchor()) {
                view.decorations.append({cursor.position(), cursor.position() + int(node.text.size()), format.foreground().color()});
            }
            auto matches = pictograph.globalMatch(node.text);
            qsizetype start = 0;
            while (matches.hasNext()) {
                const auto match = matches.next();
                cursor.insertText(node.text.mid(start, match.capturedStart() - start), format);
                auto emoji = format;
                auto bitmap = font;
                const auto size = format.hasProperty(QTextFormat::FontPixelSize)
                        ? format.doubleProperty(QTextFormat::FontPixelSize) : font.pixelSize();
                bitmap.setPixelSize(qRound(size * 1.25));
                emoji.setProperty(QTextFormat::FontPixelSize, bitmap.pixelSize());
                emoji.setFontLetterSpacingType(QFont::AbsoluteSpacing);
                emoji.setFontLetterSpacing(bitmap.pixelSize() - QFontMetricsF(bitmap).horizontalAdvance(match.captured()));
                cursor.insertText(match.captured(), emoji);
                start = match.capturedEnd();
            }
            cursor.insertText(node.text.mid(start), format);
            break;
        }
        default: qFatal("Unsupported reading node %d", node.type);
        }
        for (int child : node.children) {
            parents[child] = i;
            formats[child] = format;
        }
    }
    for (auto it = tables.cbegin(); it != tables.cend(); ++it) layoutTable(it.value(), article, article.nodes.at(it.key()));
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
    // Collapsed table borders are centered on the cell edges.
    const qreal offset = block.blockFormat().hasProperty(TableGrid) ? .5 : 0;
    qreal y = offset;
    for (int i = 0; i < layout->lineCount(); ++i) {
        auto line = layout->lineAt(i);
        qreal above = 0;
        qreal below = 0;
        const auto runs = line.glyphRuns();
        for (const auto &run : runs) {
            // Chromium uses the surrounding text metrics for fallback emoji.
            if (runs.size() > 1 && run.rawFont().familyName() == "Noto Color Emoji") continue;
            const auto font = run.rawFont();
            const auto leading = (height - font.ascent() - font.descent()) / 2;
            above = qMax(above, font.ascent() + leading);
            below = qMax(below, font.descent() + leading);
        }
        // The fold button extends the heading below its text baseline.
        const auto extra = folding && block.blockFormat().headingLevel() ? height * .05 / 1.4 : 0.;
        line.setPosition({line.x(), y + above - line.ascent() - extra / 2});
        y += above + below;
    }
    return y - offset - layout->lineCount() * height;
}

void ReadingView::reflow() {
    QScopedValueRollback guard(layingOut_, true);
    const int scroll = verticalScrollBar()->value();
    const int anchor = textCursor().anchor();
    const int position = textCursor().position();
    const auto scale = devicePixelRatioF();
    QHash<QString, QPair<QByteArray, QPair<QImage, QString>>> plantUml;
    for (auto it = plantUml_.cbegin(); it != plantUml_.cend(); ++it) {
        plantUml.insert(it.key(), {it.value().png, {it.value().image, it.value().error}});
    }
    QList<QPair<QByteArray, QPair<QImage, QString>>> pyplot;
    pyplot.reserve(pyplotResults_.size());
    for (const auto &entry : std::as_const(pyplotResults_)) {
        pyplot.append({entry.png, {entry.image, entry.error}});
    }
    // A vertical scrollbar can change the available width after the first layout.
    for (int pass = 0; pass < 2; ++pass) {
        layoutWidth_ = viewport()->width();
        setArticle(*this, source_, directory_, layoutWidth_, folding_, plantUml, graphviz_, pyplot, diagrams_, interactivePlots_);
        headings_.clear();
        int hiddenLevel = 0;
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            const int level = style.headingLevel();
            if (level) {
                headings_.append(block);
                if (hiddenLevel && level <= hiddenLevel) {
                    hiddenLevel = 0;
                    auto next = style;
                    next.setTopMargin(document()->defaultFont().pixelSize() * 1.5 * 1.45 + 1);
                    QTextCursor(block).setBlockFormat(next);
                }
            }
            if (hiddenLevel) block.setVisible(false);
            else if (level && collapsed_.contains(style.stringProperty(HeadingId))) hiddenLevel = level;
        }
        if (!collapsed_.isEmpty()) document()->markContentsDirty(0, document()->characterCount());
        document()->documentLayout()->documentSize();
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            if (!block.isVisible() || block.text().isEmpty()) continue;
            const auto extra = qRound(positionLines(block, folding_) * scale) / scale;
            if (extra > 0 && block.next().isValid()) {
                auto next = block.next().blockFormat();
                next.setTopMargin(next.topMargin() + extra);
                QTextCursor(block.next()).setBlockFormat(next);
            }
        }
        if (viewport()->width() == layoutWidth_) break;
    }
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
    for (const auto &span : decorations) {
        if (span.underline.isValid()) continue;
        const auto block = document()->findBlock(span.start);
        if (!block.isVisible()) continue;
        const int start = span.start - block.position();
        auto line = block.layout()->lineForTextPosition(start);
        if (line.textStart() == start) line.setPosition(line.position() + QPointF(4, 0));
    }
    // Both axes use the same block boundaries. Blank source lines interpolate
    // between neighbours, and line zero includes the document's top padding.
    points_ = {{0, 0, 0}};
    for (auto block = document()->begin(); block.isValid(); block = block.next()) {
        const auto style = block.blockFormat();
        const int line = style.intProperty(SourceLine);
        if (line <= points_.last().line || !block.isVisible()) continue;
        const auto top = document()->documentLayout()->blockBoundingRect(block).top() - (style.hasProperty(RawCodeHeight) ? 16 : 0);
        points_.append({line, block.position(), top});
    }
    points_.append({int(source_.count('\n')) + 1, document()->characterCount() - 1, document()->size().height()});
    auto cursor = textCursor();
    const int end = document()->characterCount() - 1;
    cursor.setPosition(qMin(anchor, end));
    cursor.setPosition(qMin(position, end), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    verticalScrollBar()->setValue(scroll);
    viewport()->setMouseTracking(!interactivePlots_.isEmpty() || !maps_.isEmpty());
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
        result.append(QVariantMap{{"title", block.text()}, {"level", block.blockFormat().headingLevel()}});
    }
    return result;
}

void ReadingView::jumpToHeading(int index) {
    if (index < 0 || index >= headings_.size()) return;
    anchoredLine_ = -1;
    reveal(headings_.at(index).blockFormat().intProperty(SourceLine));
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
}

void ReadingView::reveal(int line) {
    if (collapsed_.isEmpty()) return;
    int level = 7;
    bool changed = false;
    for (auto it = headings_.crbegin(); it != headings_.crend(); ++it) {
        const auto style = it->blockFormat();
        const int start = style.intProperty(SourceLine);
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
    return {rect.x() + block.blockFormat().leftMargin() - 8 - 13,
            rect.y() + line.y() + line.ascent() - 13, 13, 13};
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
    const auto res = FunctionPlotRenderer::render(it->source, it->availableWidth, true, 2.0, 1.0, &it->state);
    if (!res.error.isEmpty() || res.image.isNull()) return;
    it->image = res.image;
    diagrams_.insert(id, res.png);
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
        const auto block = cursorForPosition(event->pos()).block();
        const auto style = block.blockFormat();
        if (style.hasProperty(FigureImage) || style.hasProperty(CodeText)) {
            const auto rect = document()->documentLayout()->blockBoundingRect(block);
            const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
            if (box.contains(point)) {
                const auto image = style.property(FigureImage).value<QImage>();
                const auto targetSize = style.hasProperty(DiagramSize) ? style.property(DiagramSize).toSizeF()
                    : (style.hasProperty(DiagramId) ? QSizeF(image.size()) : box.size());
                new ImageViewer(viewport(), image, targetSize);
                return;
            }
            if (style.hasProperty(CodeText)) {
                const bool toolbar = !style.stringProperty(CodeLanguage).isEmpty();
                auto font = document()->defaultFont();
                if (toolbar) font.setFamily("Arial");
                font.setPixelSize(toolbar ? 13 : qRound(font.pixelSize() * .75));
                const auto text = toolbar ? QStringLiteral("Copy") : QCoreApplication::translate("Web", "复制");
                if (copyRect(rect, font, text, toolbar).contains(point)) {
                    QApplication::clipboard()->setText(style.stringProperty(CodeText));
                    copiedLine_ = style.intProperty(SourceLine);
                    copyTimer_.start(1500);
                    viewport()->update();
                    return;
                }
            }
        }
        if (style.hasProperty(TaskChecked) && taskRect(block).contains(point)) {
            emit taskToggled(style.intProperty(SourceLine), !style.boolProperty(TaskChecked));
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
        if (block.blockNumber()) text += '\n';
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
        }
        else if (!block.blockFormat().boolProperty(CodeControl)) text += block.text();
    }
    auto offset = [this](int position) {
        const auto block = document()->findBlock(position);
        return searchStarts_.at(block.blockNumber()) + (block.blockFormat().boolProperty(CodeControl) ? 0 : position - block.position());
    };
    return {{"text", text}, {"start", offset(cursor.selectionStart())}, {"end", offset(cursor.selectionEnd())}};
}

void ReadingView::selectMatch(int start, int end) {
    const bool clearFlow = !matchedFlow_.isNull();
    matchedFlowId_.clear();
    matchedFlow_ = {};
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
                if (const MermaidFlowRenderer flow(source, MermaidFlowRenderer::Target::Reading, devicePixelRatioF()); flow.isValid())
                    matchedFlow_ = flow.snapshot({}, start - *it, end - *it);
                else if (const MermaidSequenceRenderer seq(source, MermaidSequenceRenderer::Target::Reading, devicePixelRatioF()); seq.isValid())
                    matchedFlow_ = seq.snapshot({}, start - *it, end - *it);
                else if (const MermaidClassRenderer cls(source, MermaidClassRenderer::Target::Reading, devicePixelRatioF()); cls.isValid())
                    matchedFlow_ = cls.snapshot({}, start - *it, end - *it);
                else if (const MermaidGanttRenderer gantt(source, MermaidGanttRenderer::Target::Reading,
                                                          block.blockFormat().property(DiagramSize).toSizeF().width(),
                                                          devicePixelRatioF()); gantt.isValid())
                    matchedFlow_ = gantt.snapshot({}, start - *it, end - *it);
                else if (const MermaidPieRenderer pie(source, MermaidPieRenderer::Target::Reading, devicePixelRatioF()); pie.isValid())
                    matchedFlow_ = pie.snapshot({}, start - *it, end - *it);
                else
                    matchedFlow_ = MermaidXYChartRenderer(source, MermaidXYChartRenderer::Target::Reading,
                                                          qRound((qCeil(width() * devicePixelRatioF()) - qFloor((width() - viewport()->width()) * devicePixelRatioF())) / devicePixelRatioF()),
                                                          devicePixelRatioF()).snapshot({}, start - *it, end - *it);
            }
            return block.position();
        }
        return block.position() + offset - *it;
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
            viewport()->setCursor(map->map.toggleAt(relative) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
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
        if (pressedToggle_ >= 0 && event->position() == dragStartPos_) {
            auto &map = maps_.find(dragMapId_)->map;
            mapAnimation_.stop();
            animatingMapId_ = dragMapId_;
            animatingToggle_ = pressedToggle_;
            previousMap_ = map;
            map.toggle(pressedToggle_, event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier));
            mapAnimation_.start();
            viewport()->update();
        }
        dragMapId_.clear();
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
