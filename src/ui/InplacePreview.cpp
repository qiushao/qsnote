#include "InplacePreview.h"
#include "MarkdownEditor.h"
#include "Theme.h"
#include "core/CodeSyntaxHighlighter.h"
#include "core/DiagramRuntime.h"
#include "core/FlowchartRenderer.h"
#include "core/FunctionPlotRenderer.h"
#include "core/GraphvizRenderer.h"
#include "core/LayerArchRenderer.h"
#include "core/MarkmapRenderer.h"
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
#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEvent>
#include <QFile>
#include <QFutureWatcher>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QtConcurrentRun>
#include <QTextBlock>
#include <QTextLayout>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/theme.h>
#include <vtextedit/vtextedit.h>

namespace {

QString graphLanguage(const QString &info) {
    const auto language = info.section(QRegularExpression("\\s+"), 0, 0).toLower();
    static const QStringList languages = {"markmap", "layer-arch", "pyplot", "plot", "function-plot", "mermaid", "flow", "flowchart", "dot", "graphviz", "neato", "twopi", "circo", "fdp", "sfdp", "osage", "patchwork", "wave", "wavedrom", "plantuml", "puml", "mathjax"};
    return languages.contains(language) ? language : QString();
}
}// namespace

InplacePreview::InplacePreview(MarkdownEditor *editor, bool)
    : QObject(editor), editor_(editor) {
    connect(&PyplotEnvironment::instance(), &PyplotEnvironment::changed, this, [this] {
        cache_.clear();
        activeImages_.clear();
        refresh();
        publish();
    });
    graphWidth_ = graphWidth();
    editor_->getTextEdit()->viewport()->installEventFilter(this);
    renderTimer_.setSingleShot(true);
    renderTimer_.setInterval(150);
    publishTimer_.setSingleShot(true);
    publishTimer_.setInterval(40);
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(80);
    connect(&renderTimer_, &QTimer::timeout, this, &InplacePreview::renderNext);
    connect(&publishTimer_, &QTimer::timeout, this, &InplacePreview::publish);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
        if (QApplication::mouseButtons() != Qt::NoButton) {
            resizeTimer_.start(160);
            return;
        }
        refresh();
    });
    connect(&asyncWatcher_, &QFutureWatcher<AsyncCardResult>::finished, this, [this] {
        const auto res = asyncWatcher_.result();
        renderedImage(res.generation, res.index, res.image, res.logicalSize, res.error);
    });
    connect(editor_->document(), &QTextDocument::contentsChange, this, [this](int, int removed, int added) {
        if (removed || added) invalidate();
    });
    connect(editor_->getHighlighter(), &vte::MarkdownHighlighter::previewElementsUpdated, this,
            [this](quint64 revision, const QVector<QSharedPointer<const vte::Preview>> &previews) {
                if (!cardsActive_ || revision_ == revision) return;
                revision_ = revision;
                update(previews);
            });
    auto *manager = editor_->getPreviewMgr();
    connect(manager, &vte::PreviewMgr::requestUpdateCodeBlocks, this, &InplacePreview::refresh);
    connect(manager, &vte::PreviewMgr::requestUpdateMathBlocks, this, &InplacePreview::refresh);
}

InplacePreview::~InplacePreview() {
    asyncWatcher_.disconnect(this);
    invalidate();
    if (asyncWatcher_.isRunning()) asyncWatcher_.waitForFinished();
}

int InplacePreview::graphWidth() const {
    // Reserve scrollbar space even when hidden, so preview layout cannot
    // alternate between two widths as the scrollbar appears and disappears.
    const auto *edit = editor_->getTextEdit();
    int contentWidth = edit->contentsRect().width() - edit->verticalScrollBar()->sizeHint().width();
    if (edit->maxContentWidth() > 0) contentWidth = qMin(contentWidth, edit->maxContentWidth());
    return qMax(1, contentWidth - static_cast<int>(2 * editor_->document()->documentMargin()) - 16);
}

bool InplacePreview::eventFilter(QObject *watched, QEvent *event) {
    if (watched == editor_->getTextEdit()->viewport()) {
        if (event->type() == QEvent::Resize) {
            const int width = graphWidth();
            if (width != graphWidth_) {
                graphWidth_ = width;
                if (highlightActive_) {
                    invalidate();
                    resizeTimer_.start(QApplication::mouseButtons() != Qt::NoButton ? 160 : 80);
                }
            }
        } else if (event->type() == QEvent::ScreenChangeInternal || event->type() == QEvent::FontChange) {
            graphWidth_ = graphWidth();
            invalidate();
            QTimer::singleShot(0, this, &InplacePreview::refresh);
        }
    }
    return QObject::eventFilter(watched, event);
}

void InplacePreview::setPyplotContext(const QString &root, const QString &directory) {
    if (notebookRoot_ == root && directory_ == directory) return;
    notebookRoot_ = root;
    directory_ = directory;
    cache_.clear();
    activeImages_.clear();
    refresh();
    publish();
}

void InplacePreview::invalidate() {
    if (asyncCancel_) asyncCancel_->store(true, std::memory_order_relaxed);
    if (cancelRender_) {
        cancelRender_();
        cancelRender_ = {};
    }
    runningGeneration_ = -1;
    ++generation_;
    revision_ = 0;
    requests_.clear();
    next_ = 0;
    renderTimer_.stop();
    publishTimer_.stop();
    resizeTimer_.stop();
}

void InplacePreview::setRenderingActive(bool active, bool split) {
    const bool cards = active && !split;
    if (highlightActive_ == active && cardsActive_ == cards) return;
    highlightActive_ = active;
    cardsActive_ = cards;
    refresh();
    if (!active) {
        runningGeneration_ = -1;
    }
}

void InplacePreview::refresh() {
    ++refreshId_;
    invalidate();
    QSettings settings;
    const bool live = editor_->isLivePreviewMode();
    QVector<vte::PreviewElementType> types;
    if (cardsActive_ && (live || settings.value("editor/inplacePreview", true).toBool())) {
        if (live || settings.value("editor/previewMath", true).toBool()) types.append(vte::PreviewElementType::Math);
        if (live || settings.value("editor/previewGraphs", true).toBool() || settings.value("editor/previewMath", true).toBool()) types.append(vte::PreviewElementType::Code);
    }
    editor_->getHighlighter()->setPreviewSnapshotTypes(types);
    if (!highlightActive_) return;
    // Defer out of config and layout callbacks.
    QTimer::singleShot(0, editor_->getHighlighter(), &vte::MarkdownHighlighter::updateHighlight);
}

InplacePreview::Image InplacePreview::codeCard(const Request &request) const {
    const bool fenced = request.language == "codeblock";
    if (fenced && !CodeSyntaxHighlighter::supportsLanguage(request.codeLanguage)) return {};
    const int width = graphWidth();
    const int left = fenced ? 23 : 19;
    if (width <= 2 * left) return {};
    const int pixels = qMax(11, qRound(editor_->editorFontPointSize() * editor_->logicalDpiY() / 72.0 * 0.92));
    QFont font(fenced ? "Liberation Mono" : "monospace");
    font.setPixelSize(pixels);
    const QFontMetricsF metrics(font);
    const int columns = qFloor((width - 2 * left) / metrics.horizontalAdvance(QLatin1Char(' ')));
    auto label = font;
    label.setPixelSize(11);
    label.setLetterSpacing(QFont::AbsoluteSpacing, 0.66);
    const auto language = request.codeLanguage.toUpper();
    if (fenced && (QFontInfo(font).family() != font.family()
        || width < 2 * (21 + 52) + QFontMetricsF(label).horizontalAdvance(language))) return {};
    // Expand tabs and preserve all Unicode characters natively.
    auto text = request.text;
    if (text.endsWith('\n')) text.chop(1);
    QStringList lines{QString()};
    for (const auto ch : text) {
        if (ch == '\n') lines.append(QString());
        else if (ch == '\t') lines.last().append(QString(8 - lines.last().size() % 8, ' '));
        else lines.last().append(ch);
    }
    Q_UNUSED(columns);
    // Indented code has an extra inline monospace line box inside the preformatted block.
    const int textHeight = qRound(pixels * 1.6);
    const int lineHeight = textHeight + (fenced ? 0 : 2);
    const auto scale = editor_->devicePixelRatioF() * 2;
    const auto height = (fenced ? 80 : 36) + lines.size() * lineHeight;
    if (height > qFloor(static_cast<qreal>(cache_.maxCost()) * 1024 / (width * scale * scale * 4))) return {};
    const QSize size(width, static_cast<int>(height));
    QPixmap pixmap(size * scale);
    if (pixmap.isNull()) return {};
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.scale(scale, scale);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = Theme::isDark();
    const auto frame = QRectF(QPointF(), size).adjusted(fenced ? 6 : 2, fenced ? 4 : 2, fenced ? -6 : -2, fenced ? -12 : -4);
    QPainterPath shape;
    const int radius = fenced ? 8 : 6;
    shape.addRoundedRect(frame, radius, radius);
    painter.fillPath(shape, QColor(dark ? "#3b4048" : "#e2e5ea"));
    QPainterPath inner;
    inner.addRoundedRect(frame.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
    painter.fillPath(inner, QColor(dark ? "#282c34" : "#fafafa"));
    if (fenced) {
        painter.setClipPath(inner);
        painter.fillRect(QRect(6, 5, width - 12, 34), QColor(dark ? "#21252b" : "#ececee"));
        painter.setPen(Qt::NoPen);
        int x = 21;
        for (const auto color : {"#fc625d", "#fdbc40", "#35cd4b"}) {
            painter.setBrush(QColor(color));
            painter.drawEllipse(x, 16, 12, 12);
            x += 20;
        }
        painter.setFont(label);
        painter.setPen(QColor(dark ? "#9da4b1" : "#8b8f99"));
        painter.drawText(QRect(0, 16, width, 12), Qt::AlignCenter, language);
    }
    const QColor baseColor(dark ? "#abb2bf" : "#383a42");
    const auto lineTokens = (fenced && !CodeSyntaxHighlighter::isPlainLanguage(request.codeLanguage))
        ? CodeSyntaxHighlighter::highlightLines(lines.join('\n'), request.codeLanguage, dark)
        : QList<QList<CodeSyntaxHighlighter::Token>>{};
    int baseline = (fenced ? 53 : 17) + qFloor((textHeight + metrics.ascent() - metrics.descent()) / 2);
    for (int row = 0; row < lines.size(); ++row) {
        const auto &line = lines.at(row);
        if (row >= lineTokens.size() || lineTokens.at(row).isEmpty()) {
            painter.setPen(baseColor);
            painter.setFont(font);
            painter.drawText(left, baseline, line);
        } else {
            qreal x = left;
            int pos = 0;
            for (const auto &tok : lineTokens.at(row)) {
                const int start = qBound(pos, tok.start, static_cast<int>(line.size()));
                const int end = qBound(start, tok.start + tok.length, static_cast<int>(line.size()));
                if (start > pos) {
                    const auto plainSeg = line.mid(pos, start - pos);
                    painter.setPen(baseColor);
                    painter.setFont(font);
                    painter.drawText(QPointF(x, baseline), plainSeg);
                    x += metrics.horizontalAdvance(plainSeg);
                }
                if (end > start) {
                    const auto tokSeg = line.mid(start, end - start);
                    auto drawFont = font;
                    drawFont.setBold(tok.bold);
                    drawFont.setItalic(tok.italic);
                    painter.setPen(tok.color);
                    painter.setFont(drawFont);
                    painter.drawText(QPointF(x, baseline), tokSeg);
                    x += QFontMetricsF(drawFont).horizontalAdvance(tokSeg);
                }
                pos = end;
            }
            if (pos < line.size()) {
                const auto tail = line.mid(pos);
                painter.setPen(baseColor);
                painter.setFont(font);
                painter.drawText(QPointF(x, baseline), tail);
            }
        }
        baseline += lineHeight;
    }
    painter.end();
    if (fenced) {
        QGraphicsScene scene;
        auto *shadow = new QGraphicsDropShadowEffect;
        shadow->setOffset(0, 3 * scale);
        shadow->setBlurRadius(18 * scale);
        shadow->setColor(QColor(0, 0, 0, dark ? 82 : 20));
        scene.addPixmap(pixmap)->setGraphicsEffect(shadow);
        pixmap.fill(Qt::transparent);
        QPainter composite(&pixmap);
        scene.render(&composite, QRectF(), pixmap.rect());
    }
    return {pixmap, size};
}

InplacePreview::Image InplacePreview::diagramCard(const Request &request) const {
    auto paint = [this](const auto &renderer) -> Image {
        if (!renderer.isValid()) return {};
        // Unlike export, the card canvas rounds after applying zoom and device scale.
        const auto logical = renderer.viewSize() * renderStyle_.value("zoom").toDouble(1.0);
        const auto pixels = logical * (2 * renderStyle_.value("scale").toDouble(1.0));
        auto image = renderer.snapshot({qCeil(pixels.width()), qCeil(pixels.height())});
        return {QPixmap::fromImage(std::move(image)), QSize(qCeil(logical.width()), qCeil(logical.height()))};
    };
    if (request.language == "mermaid") {
        if (auto card = paint(MermaidFlowRenderer(request.text, MermaidFlowRenderer::Target::Card)); !card.pixmap.isNull())
            return card;
        if (auto card = paint(MermaidSequenceRenderer(request.text, MermaidSequenceRenderer::Target::Card,
                                                      renderStyle_.value("scale").toDouble(1.0))); !card.pixmap.isNull())
            return card;
        if (auto card = paint(MermaidClassRenderer(request.text, MermaidClassRenderer::Target::Card)); !card.pixmap.isNull())
            return card;
        if (auto card = paint(MermaidGanttRenderer(request.text, MermaidGanttRenderer::Target::Card, graphWidth())); !card.pixmap.isNull())
            return card;
        if (auto card = paint(MermaidPieRenderer(request.text, MermaidPieRenderer::Target::Card)); !card.pixmap.isNull())
            return card;
        return paint(MermaidXYChartRenderer(request.text, MermaidXYChartRenderer::Target::Card));
    }
    return paint(MarkmapRenderer(request.text));
}

InplacePreview::Image InplacePreview::mathCard(const Request &request) const {
    const QString tex = request.language == "mathjax" ? MathRenderer::stripDelimiters(request.text) : request.text;
    const qreal fontSize = renderStyle_.value("fontSize").toDouble(16.0) * (request.display ? 1.15 : 1.0);
    const QColor fg(renderStyle_.value("color").toString());
    const qreal scale = renderStyle_.value("scale").toDouble(1.0) * 2.0;
    const auto result = MathRenderer::render(tex, request.display, fontSize, fg, scale);
    if (result.isValid()) {
        return {QPixmap::fromImage(result.image),
                QSize(qCeil(result.logicalSize.width()), qCeil(result.logicalSize.height()))};
    }
    // Render parse error natively in red so incomplete typing never wakes WebEngine.
    const QString msg = result.error.isEmpty() ? QStringLiteral("Math error") : result.error;
    QFont errFont(renderStyle_.value("fontFamily").toString());
    errFont.setPixelSize(qMax(11, qRound(renderStyle_.value("fontSize").toDouble(14.0) * 0.85)));
    const QFontMetricsF fm(errFont);
    const int w = qBound(40, qCeil(fm.horizontalAdvance(msg)) + 12, qMax(120, graphWidth()));
    const int h = qMax(20, qCeil(fm.height()) + 8);
    QImage img(QSize(qCeil(w * scale), qCeil(h * scale)), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(scale);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setFont(errFont);
    p.setPen(QColor("#b42318"));
    p.drawText(QRectF(6, 4, w - 12, h - 8), Qt::AlignVCenter | Qt::AlignLeft, msg);
    p.end();
    return {QPixmap::fromImage(std::move(img)), QSize(w, h)};
}

InplacePreview::Image InplacePreview::metadataCard() const {
    const qreal scale = editor_->devicePixelRatioF() * 2;
    const qreal pixels = editor_->editorFontPointSize() * editor_->logicalDpiY() / 72.0 * 0.88;
    const int width = graphWidth();
    QFont font(editor_->getTextEdit()->font().family());
    auto layout = [&](QTextLayout &text, qreal size) {
        font.setPixelSize(qRound(size * scale));
        font.setLetterSpacing(QFont::PercentageSpacing, 100 * size * scale / font.pixelSize());
        text.setFont(font);
        text.beginLayout();
        auto line = text.createLine();
        line.setLineWidth(width * scale);
        text.endLayout();
        return line;
    };
    QTextLayout label(QCoreApplication::translate("Web", "文档元数据"));
    QTextLayout arrow(QStringLiteral("▸"));
    const auto title = layout(label, pixels);
    const auto marker = layout(arrow, pixels * 0.8);
    // Match the inline-flex badge: 10px horizontal padding, 6px gap and a 1px border.
    const int badgeWidth = qRound((title.naturalTextWidth() + marker.naturalTextWidth()) / scale) + 28;
    if (badgeWidth + 4 > width || title.textLength() != label.text().size()) return {};
    const int badgeHeight = qRound(pixels * 1.75) + 10;
    const QSize size(width, badgeHeight + 10);
    QPixmap pixmap(size * scale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool dark = Theme::isDark();
    painter.setPen(QPen(QColor(dark ? "#485463" : "#cfd1c7"), scale));
    painter.setBrush(QColor(dark ? "#262b36" : "#f1f3f6"));
    painter.drawRoundedRect(QRectF(2.5 * scale, 4.5 * scale, (badgeWidth - 1) * scale, (badgeHeight - 1) * scale),
                            5.5 * scale, 5.5 * scale);
    painter.setPen(QColor(dark ? "#aab6c4" : "#4d524c"));
    auto top = [&](const QTextLine &line, qreal height) {
        const int ascent = qRound(line.ascent() / scale);
        const int descent = qRound(line.descent() / scale);
        const int baseline = 4 + qFloor((badgeHeight - height) / 2) + qFloor((height - ascent - descent) / 2) + ascent;
        return baseline * scale - line.ascent();
    };
    marker.draw(&painter, QPointF(13 * scale, top(marker, pixels * 0.8 * 1.75)));
    title.draw(&painter, QPointF(19 * scale + marker.naturalTextWidth(), top(title, pixels * 1.75)));
    painter.end();
    return {pixmap, size};
}

void InplacePreview::update(const QVector<QSharedPointer<const vte::Preview>> &previews) {
    const auto revision = revision_;
    invalidate();
    revision_ = revision;
    const auto previousImages = activeImages_;
    activeImages_.clear();
    requests_.clear();
    next_ = 0;
    QSettings settings;
    const bool live = editor_->isLivePreviewMode();
    if (!live && !settings.value("editor/inplacePreview", true).toBool()) {
        publish();
        return;
    }
    const bool mathEnabled = live || settings.value("editor/previewMath", true).toBool();
    const bool graphsEnabled = live || settings.value("editor/previewGraphs", true).toBool();
    const auto fontSize = editor_->editorFontPointSize();
    const auto color = QColor(editor_->theme()->editorStyle(vte::Theme::Text).m_textColor).name();
    const auto surface = QColor(editor_->theme()->editorStyle(vte::Theme::Text).m_backgroundColor).name();
    const auto fontFamily = editor_->getTextEdit()->font().family();
    const bool dark = Theme::isDark();
    const auto scale = editor_->devicePixelRatioF();
    // Web jobs must use the same style snapshot as their cache keys, even when queued.
    renderStyle_ = {{"fontSize", fontSize * editor_->logicalDpiY() / 72.0}, {"dpi", editor_->logicalDpiY()},
                    {"zoom", static_cast<double>(fontSize) / editor_->baseEditorFontPointSize()},
                    {"color", color}, {"surface", surface}, {"fontFamily", fontFamily},
                    {"dark", dark}, {"scale", scale}, {"graphWidth", graphWidth()}};
    auto appendRequest = [&](Request request) {
        auto identity = renderStyle_;
        identity.insert("language", request.language);
        identity.insert("codeLanguage", request.codeLanguage);
        identity.insert("text", request.text);
        identity.insert("display", request.display);
        if (request.language == "frontmatter") identity.insert("label", QCoreApplication::translate("Web", "文档元数据"));
        // PlantUML can read external files. Keep unchanged cards during edits,
        // but do not reuse the previous PNG on an explicit refresh.
        if (request.language == "plantuml" || request.language == "puml") identity.insert("refresh", qint64(refreshId_));
        if (request.language == "pyplot") {
            identity.insert("directory", directory_);
            identity.insert("interpreter", PyplotEnvironment::interpreter());
        }
        if (GraphvizRenderer::isGraphvizLanguage(request.language)) {
            identity.insert("graphvizLocal", !DiagramRuntime::graphviz().isEmpty());
        }
        const auto digest = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
        auto cached = [&](const QString &key) -> const Image * {
            const auto previous = previousImages.constFind(key);
            return previous != previousImages.cend() ? &previous.value() : cache_.object(key);
        };
        const bool article = request.language == "toc" || request.language == "alert" || request.language == "steps";
        const bool diagram = request.language == "markmap" || request.language == "mermaid";
        const bool math = request.language == "math" || request.language == "mathjax";
        const bool card = article || diagram || math || request.language == "frontmatter" || request.language == "indentedcode" || request.language == "codeblock";
        request.key = (card ? "qt-v1-" : "renderer-v1-") + digest;
        const auto *image = cached(request.key);
        requests_.append(request);
        if (image) {
            activeImages_.insert(request.key, *image);
            attach(static_cast<int>(requests_.size()) - 1, *image);
        }
    };
    for (const auto &preview: previews) {
        Request request;
        request.preview = preview;
        if (preview->type() == vte::PreviewElementType::Math && mathEnabled) {
            const auto math = preview.staticCast<const vte::MathPreview>();
            request.language = "math";
            request.text = math->expression();
            const auto &source = math->sourceMarkdown();
            if (source.startsWith("\\begin{")) {
                // cmark strips the environment along with the Markdown container prefixes.
                const auto opening = source.section('\n', 0, 0);
                const auto closing = source.section('\n', -1);
                const auto end = closing.indexOf("\\end{");
                request.text.prepend(opening + '\n');
                if (end >= 0) request.text.append(closing.mid(end));
            }
            request.display = math->isDisplayMath();
        } else if (preview->type() == vte::PreviewElementType::Code) {
            const auto code = preview.staticCast<const vte::CodePreview>();
            request.language = graphLanguage(code->language());
            if (!request.language.isEmpty()) {
                if (request.language == "mathjax" ? !mathEnabled : !graphsEnabled) continue;
            } else if (live) {
                request.language = "codeblock";
                request.codeLanguage = code->language().section(QRegularExpression("\\s+"), 0, 0).toLower();
            } else {
                continue;
            }
            request.text = code->code();
            if (request.language == "mermaid") {
                const auto map = MarkmapRenderer::fromMermaid(request.text);
                if (!map.isEmpty()) {
                    request.language = "markmap";
                    request.text = map;
                }
            }
            request.display = true;
        } else {
            continue;
        }
        if (request.language == "pyplot" && !PyplotEnvironment::executionError(notebookRoot_, directory_).isEmpty()) {
            if (!live) continue;
            // Match Preview fallback: show disabled pyplot blocks as Python code cards.
            request.language = "codeblock";
            request.codeLanguage = "python";
        }
        appendRequest(std::move(request));
    }
    if (live || graphsEnabled) {
        const auto &codeBlocks = editor_->getHighlighter()->getCodeBlocks();
        // Both the fenced regions and the document are in source order.
        auto code = codeBlocks.cbegin();
        auto isAlertTag = [](const QString &rest) {
            if (!rest.startsWith(QLatin1String("alert-")) || rest.size() <= 6) return false;
            for (int k = 6; k < rest.size(); ++k) {
                const QChar c = rest.at(k);
                if (!(c.isLetterOrNumber() || c == QLatin1Char('_'))) return false;
            }
            return true;
        };
        int openBlock = -1;
        int openColons = 0;
        QString openKind;
        QStringList lines;
        for (auto block = editor_->document()->firstBlock(); block.isValid(); block = block.next()) {
            const int bn = block.blockNumber();
            const QString text = block.text();
            if (openBlock >= 0) lines.append(text);
            while (code != codeBlocks.cend() && code->m_endBlock < bn) ++code;
            if (code != codeBlocks.cend() && code->m_startBlock <= bn) continue;
            int pos = 0;
            while (pos < text.size() && pos < 3 && text.at(pos) == QLatin1Char(' ')) ++pos;
            int colons = 0;
            while (pos + colons < text.size() && text.at(pos + colons) == QLatin1Char(':')) ++colons;
            if (colons < 3) continue;
            const QString rest = text.mid(pos + colons).trimmed();
            if (openBlock < 0) {
                if (rest == QLatin1String("steps") || isAlertTag(rest)) {
                    openBlock = bn;
                    openColons = colons;
                    openKind = rest == QLatin1String("steps") ? QStringLiteral("steps") : QStringLiteral("alert");
                    lines = {text};
                }
            } else if (rest.isEmpty() && colons >= openColons) {
                Request request;
                request.language = openKind;
                request.text = lines.join('\n');
                request.startBlock = openBlock;
                request.endBlock = bn;
                request.display = true;
                appendRequest(std::move(request));
                openBlock = -1;
                openColons = 0;
                openKind.clear();
                lines.clear();
            }
        }
    }
    if (live) {
        const auto &lp = editor_->getHighlighter()->getLivePreviewData();
        QHash<int, vte::md::LivePreviewBlockDecor> decors;
        decors.reserve(lp.m_blockDecors.size());
        for (const auto &d: lp.m_blockDecors) decors.insert(d.m_blockNumber, d);

        auto rangeLines = [this](int sb, int eb) {
            QStringList out;
            for (int bn = sb; bn <= eb; ++bn) {
                const auto blk = editor_->document()->findBlockByNumber(bn);
                if (blk.isValid()) out.append(blk.text());
            }
            return out;
        };

        static const QRegularExpression ghAlertRe(R"(^\s*>\s*\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*$)",
                                                  QRegularExpression::CaseInsensitiveOption);

        for (const auto &range: lp.m_blockRanges) {
            const auto firstBlk = editor_->document()->findBlockByNumber(range.m_startBlock);
            const auto lastBlk = editor_->document()->findBlockByNumber(range.m_endBlock);
            if (!firstBlk.isValid() || !lastBlk.isValid()) continue;
            const QString firstText = firstBlk.text();

            // 1. GitHub-style Alerts (> [!NOTE] ...)
            if (ghAlertRe.match(firstText).hasMatch()) {
                Request request;
                request.language = "alert";
                request.text = rangeLines(range.m_startBlock, range.m_endBlock).join('\n');
                request.startBlock = range.m_startBlock;
                request.endBlock = range.m_endBlock;
                request.display = true;
                appendRequest(std::move(request));
                continue;
            }

            // 2. Front matter (--- ... --- at document start)
            if (range.m_startBlock == 0 && range.m_endBlock > 0 &&
                (firstText.trimmed() == QLatin1String("---") || firstText.trimmed() == QLatin1String("+++")) &&
                lastBlk.text().trimmed() == firstText.trimmed()) {
                Request request;
                request.language = "frontmatter";
                request.text = rangeLines(range.m_startBlock, range.m_endBlock).join('\n');
                request.startBlock = range.m_startBlock;
                request.endBlock = range.m_endBlock;
                request.display = true;
                appendRequest(std::move(request));
                continue;
            }

            // 3. Standalone [[toc]]
            if (range.m_startBlock == range.m_endBlock &&
                firstText.trimmed().compare(QLatin1String("[[toc]]"), Qt::CaseInsensitive) == 0) {
                QStringList tocLines;
                int minLevel = 6;
                QList<QPair<int, QString>> headings;
                for (const auto &hr: editor_->getHighlighter()->getHeaderRegions()) {
                    const auto hb = editor_->document()->findBlock(hr.m_startPos);
                    if (!hb.isValid()) continue;
                    const QString line = hb.text().trimmed();
                    int level = 0;
                    while (level < line.size() && level < 6 && line.at(level) == QLatin1Char('#')) ++level;
                    QString title = level > 0 ? line.mid(level).trimmed() : line;
                    if (level == 0) {
                        const auto next = hb.next();
                        level = (next.isValid() && next.text().trimmed().startsWith(QLatin1Char('='))) ? 1 : 2;
                    }
                    if (!title.isEmpty()) {
                        minLevel = qMin(minLevel, level);
                        headings.append({level, title});
                    }
                }
                for (const auto &h: headings) {
                    tocLines.append(QString(qMax(0, h.first - minLevel) * 2, QLatin1Char(' ')) + QStringLiteral("- ") + h.second);
                }
                Request request;
                request.language = "toc";
                request.text = tocLines.isEmpty() ? QStringLiteral("- (无标题)") : tocLines.join('\n');
                request.startBlock = range.m_startBlock;
                request.endBlock = range.m_endBlock;
                request.display = true;
                appendRequest(std::move(request));
                continue;
            }

            // 4. Indented code block (m_codeBlock && !m_codeBlockFirst)
            const auto dIt = decors.constFind(range.m_startBlock);
            if (dIt != decors.cend() && dIt->m_codeBlock && !dIt->m_codeBlockFirst) {
                QStringList stripped;
                for (const auto &line: rangeLines(range.m_startBlock, range.m_endBlock)) {
                    if (line.startsWith(QLatin1String("    "))) stripped.append(line.mid(4));
                    else if (line.startsWith(QLatin1Char('\t'))) stripped.append(line.mid(1));
                    else stripped.append(line);
                }
                Request request;
                request.language = "indentedcode";
                request.text = stripped.join('\n');
                request.startBlock = range.m_startBlock;
                request.endBlock = range.m_endBlock;
                request.display = true;
                appendRequest(std::move(request));
            }
        }
    }
    publishTimer_.start();
    // With no rendered elements there is no preview-driven fold to refresh.
    if (!requests_.isEmpty()) {
        bool hasUncachedCard = false;
        for (const auto &r : requests_) {
            if (!r.item && !r.language.isEmpty()) {
                const bool card = r.language == "toc" || r.language == "alert" || r.language == "steps"
                    || r.language == "markmap" || r.language == "mermaid" || r.language == "math"
                    || r.language == "mathjax" || r.language == "frontmatter"
                    || r.language == "indentedcode" || r.language == "codeblock";
                if (card) {
                    hasUncachedCard = true;
                    break;
                }
            }
        }
        renderTimer_.start(hasUncachedCard ? 0 : 150);
    }
}

void InplacePreview::renderNext() {
    if (!cardsActive_ || requests_.isEmpty() || runningGeneration_ >= 0 || renderTimer_.isActive()) return;
    while (next_ < requests_.size() && (requests_[next_].item || requests_[next_].language.isEmpty())) ++next_;
    if (next_ >= requests_.size()) {
        publish();
        // A fresh highlighter publication applies preview-driven source folding.
        QTimer::singleShot(0, editor_->getHighlighter(), &vte::MarkdownHighlighter::updateHighlight);
        return;
    }
    const auto &request = requests_[next_];
    const bool article = request.language == "toc" || request.language == "alert" || request.language == "steps";
    const bool diagram = request.language == "markmap" || request.language == "mermaid";
    const bool math = request.language == "math" || request.language == "mathjax";
    const bool card = article || diagram || math || request.language == "frontmatter"
        || request.language == "indentedcode" || request.language == "codeblock";
    if (card) {
        Image painted;
        if (article) painted = articleCard(request);
        else if (diagram) painted = diagramCard(request);
        else if (math) painted = mathCard(request);
        else painted = request.language == "frontmatter" ? metadataCard() : codeCard(request);
        if (!painted.pixmap.isNull()) {
            cacheImage(request.key, painted);
            activeImages_.insert(request.key, painted);
            attach(next_, painted);
            publishTimer_.start();
        }
        ++next_;
        QTimer::singleShot(0, this, &InplacePreview::renderNext);
        return;
    }
    const bool localGraphviz = GraphvizRenderer::isGraphvizLanguage(request.language)
        && (request.language == "sfdp" || !DiagramRuntime::graphviz().isEmpty());
    runningGeneration_ = generation_;
    runningIndex_ = next_;
    if (request.language == "pyplot") {
        auto *renderer = new PyplotRenderer(this);
        cancelRender_ = [this, renderer] {
            renderer->disconnect(this);
            renderer->cancel();
            renderer->deleteLater();
        };
        connect(renderer, &PyplotRenderer::finished, this,
                [this, renderer, generation = generation_, index = next_](const QByteArray &png, const QString &error) {
                    const auto image = QImage::fromData(png);
                    rendered(generation, index, QString::fromLatin1(png.toBase64()), image.width(), image.height(), error);
                    if (!error.isEmpty()) emit editor_->pyplotError(error);
                    renderer->deleteLater();
                });
        renderer->render(request.text, notebookRoot_, directory_);
        return;
    }
    if (request.language == "layer-arch" || request.language == "plot" || request.language == "function-plot"
        || request.language == "flow" || request.language == "flowchart"
        || request.language == "wave" || request.language == "wavedrom") {
        const QString lang = request.language;
        const QString text = request.text;
        const qreal defaultW = lang == "layer-arch" ? 680.0 : 800.0;
        const qreal available = renderStyle_.value("graphWidth").toDouble(defaultW);
        const qreal scale = renderStyle_.value("scale").toDouble(1.0);
        const qreal zoom = renderStyle_.value("zoom").toDouble(1.0);
        const int gen = generation_;
        const int idx = next_;
        if (asyncCancel_) asyncCancel_->store(true, std::memory_order_relaxed);
        auto cancel = std::make_shared<std::atomic_bool>(false);
        asyncCancel_ = cancel;
        cancelRender_ = [cancel] { cancel->store(true, std::memory_order_relaxed); };
        asyncWatcher_.setFuture(QtConcurrent::run([gen, idx, cancel, lang, text, available, scale, zoom]() -> AsyncCardResult {
            if (cancel->load(std::memory_order_relaxed)) return {gen, idx, {}, {}, {}};
            if (lang == "layer-arch") {
                const auto r = LayerArchRenderer::render(text, available, scale * 2.0, zoom);
                return {gen, idx, r.image, r.logicalSize, r.error};
            }
            if (lang == "plot") {
                const auto r = PlotRenderer::renderSimplePlot(text, available, scale * 2.0, zoom);
                return {gen, idx, r.image, r.logicalSize, r.error};
            }
            if (lang == "function-plot") {
                const auto r = FunctionPlotRenderer::render(text, available, false, scale * 2.0, zoom);
                return {gen, idx, r.image, r.logicalSize, r.error};
            }
            if (lang == "flow" || lang == "flowchart") {
                const auto r = FlowchartRenderer::render(text, scale * 2.0, zoom);
                return {gen, idx, r.image, r.logicalSize, r.error};
            }
            const auto r = WaveDromRenderer::render(text, scale * 2.0, zoom);
            return {gen, idx, r.image, r.logicalSize, r.error};
        }));
        return;
    }
    if (localGraphviz) {
        auto *renderer = new GraphvizRenderer(this);
        cancelRender_ = [this, renderer] {
            renderer->disconnect(this);
            renderer->cancel();
            // kill() is asynchronous. Retire the renderer after QProcess has reaped the child.
            if (renderer->isRunning()) {
                renderer->setParent(nullptr);
                connect(renderer, &GraphvizRenderer::finished, renderer, &QObject::deleteLater);
            } else {
                renderer->deleteLater();
            }
        };
        const qreal scale = renderStyle_.value("scale").toDouble(1.0);
        const qreal zoom = renderStyle_.value("zoom").toDouble(1.0);
        connect(renderer, &GraphvizRenderer::finished, this,
                [this, renderer, generation = generation_, index = next_, scale, zoom](const QByteArray &svg, const QString &error) {
                    if (!error.isEmpty()) {
                        rendered(generation, index, {}, 0, 0, error);
                    } else {
                        const auto raster = GraphvizRenderer::rasterizeSvg(svg, scale * 2.0, zoom);
                        if (raster.png.isEmpty()) {
                            rendered(generation, index, {}, 0, 0, QCoreApplication::translate("GraphvizRenderer", "未生成有效 SVG 图像。"));
                        } else {
                            rendered(generation, index, QString::fromLatin1(raster.png.toBase64()),
                                     raster.logicalSize.width(), raster.logicalSize.height(), {});
                        }
                    }
                    renderer->deleteLater();
                });
        renderer->render(request.text, request.language, request.language == "sfdp");
        return;
    }
    if (request.language == "plantuml" || request.language == "puml") {
        auto *renderer = new PlantUmlRenderer(this);
        cancelRender_ = [this, renderer] {
            renderer->disconnect(this);
            renderer->cancel();
            // kill() is asynchronous. Retire the renderer after QProcess has reaped the child.
            if (renderer->isRunning()) connect(renderer, &PlantUmlRenderer::finished, renderer, &QObject::deleteLater);
            else renderer->deleteLater();
        };
        connect(renderer, &PlantUmlRenderer::finished, this,
                [this, renderer, generation = generation_, index = next_,
                 scale = renderStyle_.value("scale").toDouble(1.0),
                 zoom = renderStyle_.value("zoom").toDouble(1.0)](const QByteArray &svg, const QString &error) {
                    if (error.isEmpty()) {
                        const auto raster = PlantUmlRenderer::rasterizeSvg(svg, scale * 2.0, zoom);
                        if (raster.image.isNull()) {
                            rendered(generation, index, {}, 0, 0, QCoreApplication::translate("PlantUmlRenderer", "未生成有效 SVG 图像。"));
                        } else {
                            renderedImage(generation, index, raster.image, raster.logicalSize, {});
                        }
                    } else {
                        rendered(generation, index, {}, 0, 0, error);
                    }
                    renderer->deleteLater();
                });
        renderer->render(request.text);
        return;
    }
    rendered(generation_, next_, {}, 0, 0, QCoreApplication::translate("InplacePreview", "当前图表引擎未安装或暂不支持：%1").arg(request.language));
}

void InplacePreview::renderedImage(int generation, int index, const QImage &img, const QSize &logicalSize, const QString &error) {
    if (generation != runningGeneration_ || index != runningIndex_ || generation < 0) return;
    runningGeneration_ = -1;
    cancelRender_ = {};
    if (generation == generation_ && index < requests_.size()) {
        Image image{QPixmap::fromImage(img), logicalSize};
        if (!image.pixmap.isNull() && logicalSize.width() > 0 && logicalSize.height() > 0) {
            attach(index, image);
            activeImages_.insert(requests_[index].key, image);
            cacheImage(requests_[index].key, image);
        } else if (!error.isEmpty()) {
            qWarning().noquote() << QCoreApplication::translate("InplacePreview", "就地预览渲染失败（%1）：").arg(requests_[index].language) << error;
        }
        next_ = index + 1;
        publishTimer_.start();
    }
    QTimer::singleShot(0, this, &InplacePreview::renderNext);
}

void InplacePreview::rendered(int generation, int index, const QString &png, int width, int height, const QString &error) {
    // A late or duplicate response must not unlock another render using the same page.
    if (generation != runningGeneration_ || index != runningIndex_ || generation < 0) return;
    runningGeneration_ = -1;
    cancelRender_ = {};
    if (generation == generation_ && index < requests_.size()) {
        Image image{QPixmap(), QSize(width, height)};
        image.pixmap.loadFromData(QByteArray::fromBase64(png.toLatin1()), "PNG");
        if (!image.pixmap.isNull() && width > 0 && height > 0) {
            // Native PNGs have no editor zoom applied yet.
            const auto &language = requests_[index].language;
            if (language == "pyplot" || language == "plantuml" || language == "puml") {
                image.size *= static_cast<double>(editor_->editorFontPointSize()) / editor_->baseEditorFontPointSize();
            }
            attach(index, image);
            activeImages_.insert(requests_[index].key, image);
            cacheImage(requests_[index].key, image);
        } else if (!error.isEmpty()) {
            qWarning().noquote() << QCoreApplication::translate("InplacePreview", "就地预览渲染失败（%1）：").arg(requests_[index].language) << error;
        }
        next_ = index + 1;
        publishTimer_.start();
    }
    QTimer::singleShot(0, this, &InplacePreview::renderNext);
}

void InplacePreview::cacheImage(const QString &key, const Image &image) {
    const qint64 bytes = image.pixmap.width() * static_cast<qint64>(image.pixmap.height()) * 4;
    cache_.insert(key, new Image(image), (bytes + 1023) / 1024);
}

void InplacePreview::attach(int index, const Image &image) {
    auto &request = requests_[index];
    const auto &preview = request.preview;
    const auto block = preview ? editor_->document()->findBlock(preview->endPos() - 1)
                               : editor_->document()->findBlockByNumber(request.endBlock);
    if (!block.isValid()) return;
    auto item = QSharedPointer<vte::PreviewItem>::create();
    item->m_blockNumber = block.blockNumber();
    item->m_blockPos = block.position();
    item->m_isBlockwise = !preview || preview->placement() == vte::PreviewPlacement::BlockAfterSource;
    item->m_startPos = preview ? qMax(preview->startPos(), block.position()) : block.position();
    item->m_endPos = preview ? preview->endPos() : block.position() + block.length() - 1;
    item->m_padding = vte::PreviewMgr::calculateBlockMargin(block, qRound(editor_->getTextEdit()->tabStopDistance()));
    item->m_name = "inplace-" + request.key;
    item->m_image = image.pixmap;
    item->m_logicalSize = image.size;
    if (!preview || (preview->type() == vte::PreviewElementType::Code && request.language != "mathjax")) {
        const int width = qMax(1, graphWidth() - item->m_padding);
        if (item->m_logicalSize.width() > width) {
            item->m_logicalSize.scale(width, item->m_logicalSize.height(), Qt::KeepAspectRatio);
        }
        static const QStringList transparentBlocks = {"codeblock", "indentedcode", "steps", "alert", "toc", "frontmatter"};
        if (!transparentBlocks.contains(request.language)) {
            item->m_backgroundColor = qRgb(255, 255, 255);
        }
    }
    request.item = item;
}

void InplacePreview::publish() {
    publishTimer_.stop();
    QVector<QSharedPointer<vte::PreviewItem>> math, graphs;
    for (const auto &request: requests_) {
        if (!request.item) continue;
        if (request.preview && request.preview->type() == vte::PreviewElementType::Math) math.append(request.item);
        else
            graphs.append(request.item);
    }
    editor_->getPreviewMgr()->updateMathBlocks(math);
    editor_->getPreviewMgr()->updateCodeBlocks(graphs);
}
