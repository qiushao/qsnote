#include "LiteHtmlWidget.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/BookArchive.h"

#include <QApplication>
#include <QByteArray>
#include <QConicalGradient>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QScrollBar>
#include <QSvgRenderer>
#include <QTimer>
#include <QtMath>
#include <cmath>
#include <litehtml/render_item.h>

namespace {
QColor toQColor(const litehtml::web_color &c) {
    return {c.red, c.green, c.blue, c.alpha};
}

QRectF toQRectF(const litehtml::position &p) {
    return {p.x, p.y, p.width, p.height};
}

QPainterPath roundedRectPath(const QRectF &r, const litehtml::border_radiuses &rad) {
    QPainterPath path;
    const qreal rx = qMax(qMax(rad.top_left_x, rad.top_right_x), qMax(rad.bottom_left_x, rad.bottom_right_x));
    const qreal ry = qMax(qMax(rad.top_left_y, rad.top_right_y), qMax(rad.bottom_left_y, rad.bottom_right_y));
    if (rx <= 0.0 && ry <= 0.0) {
        path.addRect(r);
    } else {
        path.addRoundedRect(r, rx, ry);
    }
    return path;
}

Qt::PenStyle borderPenStyle(litehtml::border_style style) {
    switch (style) {
    case litehtml::border_style_dashed: return Qt::DashLine;
    case litehtml::border_style_dotted: return Qt::DotLine;
    case litehtml::border_style_none:
    case litehtml::border_style_hidden: return Qt::NoPen;
    default: return Qt::SolidLine;
    }
}

bool isCjkCodePoint(uint32_t cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF)
        || (cp >= 0xF900 && cp <= 0xFAFF)
        || (cp >= 0xFE30 && cp <= 0xFE4F)
        || (cp >= 0xFF00 && cp <= 0xFFEF)
        || (cp >= 0x20000 && cp <= 0x2FA1F);
}

QString collectElementText(const litehtml::element::ptr &root) {
    if (!root) return {};
    QString out;
    QList<litehtml::element::ptr> stack{root};
    while (!stack.isEmpty()) {
        const auto el = stack.takeLast();
        if (!el) continue;
        if (el->is_text()) {
            litehtml::string txt;
            el->get_text(txt);
            out += QString::fromUtf8(txt.c_str(), static_cast<qsizetype>(txt.size()));
            continue;
        }
        const auto &kids = el->children();
        for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
            stack.append(*it);
        }
    }
    return out;
}

const char *readerUserCss() {
    // QSNote exports already include the preview theme, including the paper color.
    return "html:not(.qsnote-book), html:not(.qsnote-book) body { background-color: #ffffff; color: #1f2328; margin: 0; padding: 12px 18px; line-height: 1.65; }\n"
           "img { max-width: 100%; }\n"
           "html:not(.qsnote-book) a { color: #0969da; text-decoration: underline; }\n"
           "html:not(.qsnote-book) table { border-collapse: collapse; }\n"
           "html:not(.qsnote-book) td, html:not(.qsnote-book) th { padding: 4px 8px; vertical-align: middle; }\n"
           "table[border] td, table[border] th { border: 1px solid #8c959f; }\n";
}
} // namespace

LiteHtmlWidget::LiteHtmlWidget(const BookArchive *archive, QWidget *parent)
    : QAbstractScrollArea(parent), archive_(archive), defaultFontName_(defaultUiFontFamily().toUtf8()) {
    setFrameShape(QFrame::NoFrame);
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setSingleStep(28);
    horizontalScrollBar()->setSingleStep(28);
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(32);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
        if (!document_) return;
        if (!isVisible()) {
            pendingRelayout_ = true;
            return;
        }
        pendingRelayout_ = false;
        relayout();
        viewport()->update();
    });
}

LiteHtmlWidget::~LiteHtmlWidget() {
    document_.reset();
}

QUrl LiteHtmlWidget::resolveResourceUrl(const char *src, const char *baseurl) const {
    if (!src || !*src) return {};
    QString raw = QString::fromUtf8(src).trimmed();
    if (raw.isEmpty()) return {};
    if (raw.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) return {raw};
    QUrl base = baseUrl_;
    if (baseurl && *baseurl) {
        const QUrl explicitBase(QString::fromUtf8(baseurl));
        if (explicitBase.isValid()) base = explicitBase;
    }
    return base.resolved(QUrl(raw.replace('\\', '/')));
}

void LiteHtmlWidget::ensureResourceLoaded(const QUrl &url) {
    if (!url.isValid()) return;
    const QString key = url.toString();
    if (imageCache_.contains(key) || svgCache_.contains(key)) return;

    QByteArray bytes;
    bool maybeSvg = false;
    if (url.scheme() == QLatin1String("data")) {
        const QString path = url.path();
        const int comma = static_cast<int>(path.indexOf(','));
        if (comma > 0) {
            const QString meta = path.left(comma);
            maybeSvg = meta.contains(QLatin1String("image/svg+xml"), Qt::CaseInsensitive);
            if (meta.contains(QLatin1String(";base64"), Qt::CaseInsensitive)) {
                bytes = QByteArray::fromBase64(path.mid(comma + 1).toLatin1());
            } else if (maybeSvg) {
                bytes = QUrl::fromPercentEncoding(path.mid(comma + 1).toUtf8()).toUtf8();
            }
        }
    } else if (archive_ && url.scheme() == QLatin1String("qsbook") && url.authority() == QLatin1String("archive")) {
        const auto res = archive_->resource(url);
        bytes = res.bytes;
        maybeSvg = res.mime.toLower().contains("svg")
            || url.path().endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)
            || url.path().endsWith(QLatin1String(".svgz"), Qt::CaseInsensitive);
    }

    if (bytes.isEmpty()) {
        imageCache_.insert(key, {});
        return;
    }
    if (!maybeSvg) {
        const auto prefix = bytes.left(256).trimmed();
        maybeSvg = prefix.startsWith("<svg") || (prefix.startsWith("<?xml") && prefix.contains("<svg"));
    }
    if (maybeSvg) {
        auto renderer = std::make_shared<QSvgRenderer>(bytes);
        if (renderer->isValid()) {
            svgCache_.insert(key, renderer);
            return;
        }
    }
    imageCache_.insert(key, QImage::fromData(bytes));
}

void LiteHtmlWidget::loadUrl(const QUrl &url) {
    if (!archive_ || !url.isValid() || url.scheme() != QLatin1String("qsbook") || url.authority() != QLatin1String("archive")) {
        emit loadFinished(false);
        return;
    }
    const QUrl targetBase = url.adjusted(QUrl::RemoveFragment);
    const QUrl currentBase = currentUrl_.adjusted(QUrl::RemoveFragment);
    if (document_ && targetBase == currentBase) {
        currentUrl_ = url;
        scrollToFragment(url.fragment());
        emit urlChanged(currentUrl_);
        emit loadFinished(true);
        viewport()->update();
        return;
    }

    const auto resource = archive_->resource(url);
    if (resource.bytes.isEmpty()) {
        emit loadFinished(false);
        return;
    }

    QByteArray htmlBytes = resource.bytes;
    if (htmlBytes.startsWith("\xEF\xBB\xBF")) htmlBytes.remove(0, 3);

    currentUrl_ = url;
    baseUrl_ = url.adjusted(QUrl::RemoveFragment | QUrl::RemoveQuery);
    title_.clear();
    imageCache_.clear();
    svgCache_.clear();
    highlightQuery_.clear();
    highlightOccurrence_ = -1;
    highlightRects_.clear();

    document_ = litehtml::document::createFromString(
        litehtml::estring(std::string(htmlBytes.constData(), static_cast<size_t>(htmlBytes.size())), litehtml::encoding::utf_8),
        this, litehtml::master_css, readerUserCss());
    relayout();
    if (!url.fragment().isEmpty()) {
        scrollToFragment(url.fragment());
    } else {
        verticalScrollBar()->setValue(0);
        horizontalScrollBar()->setValue(0);
    }
    emit urlChanged(currentUrl_);
    emit loadFinished(document_ != nullptr);
    viewport()->update();
}

void LiteHtmlWidget::setZoomFactor(qreal zoom) {
    const qreal clamped = qBound(0.25, zoom, 5.0);
    if (qFuzzyCompare(zoomFactor_, clamped)) return;
    const qreal ratio = clamped / zoomFactor_;
    const qreal prevY = verticalScrollBar()->value();
    zoomFactor_ = clamped;
    relayout();
    verticalScrollBar()->setValue(qRound(prevY * ratio));
    viewport()->update();
}

qreal LiteHtmlWidget::scrollY() const {
    return static_cast<qreal>(verticalScrollBar()->value());
}

void LiteHtmlWidget::setScrollY(qreal y) {
    verticalScrollBar()->setValue(qRound(y));
    viewport()->update();
}

void LiteHtmlWidget::relayout() {
    resizeTimer_.stop();
    pendingRelayout_ = false;
    if (!document_) return;
    lastLayoutWidth_ = viewport()->width();
    const qreal vw = qMax(1.0, static_cast<qreal>(lastLayoutWidth_));
    const qreal vh = qMax(1.0, static_cast<qreal>(viewport()->height()));
    const auto cssWidth = static_cast<litehtml::pixel_t>(vw / zoomFactor_);
    document_->render(cssWidth);
    const qreal docW = static_cast<qreal>(document_->width()) * zoomFactor_;
    const qreal docH = static_cast<qreal>(document_->height()) * zoomFactor_;
    verticalScrollBar()->setPageStep(qRound(vh));
    verticalScrollBar()->setRange(0, qMax(0, qCeil(docH - vh)));
    horizontalScrollBar()->setPageStep(qRound(vw));
    horizontalScrollBar()->setRange(0, qMax(0, qCeil(docW - vw)));
    if (!highlightQuery_.isEmpty() && highlightOccurrence_ >= 0) {
        recomputeSearchHighlights();
    }
}

void LiteHtmlWidget::scrollToFragment(const QString &fragment) {
    if (!document_ || !document_->root() || fragment.isEmpty()) return;
    const QString decoded = QUrl::fromPercentEncoding(fragment.toUtf8());
    const QByteArray escaped = decoded.toUtf8();
    litehtml::element::ptr target = document_->root()->select_one("#" + std::string(escaped.constData(), static_cast<size_t>(escaped.size())));
    if (!target) {
        target = document_->root()->select_one("[name=\"" + std::string(escaped.constData(), static_cast<size_t>(escaped.size())) + "\"]");
    }
    if (target) {
        const auto pos = target->get_placement();
        verticalScrollBar()->setValue(qRound(static_cast<qreal>(pos.y) * zoomFactor_));
    }
}

void LiteHtmlWidget::highlightSearchHit(const QString &query, int occurrence) {
    highlightQuery_ = query;
    highlightOccurrence_ = occurrence;
    recomputeSearchHighlights();
    if (!highlightRects_.isEmpty()) {
        const qreal targetY = highlightRects_.constFirst().top() * zoomFactor_ - static_cast<qreal>(viewport()->height()) / 3.0;
        verticalScrollBar()->setValue(qMax(0, qRound(targetY)));
    }
    viewport()->update();
}

void LiteHtmlWidget::clearSearchHighlight() {
    highlightQuery_.clear();
    highlightOccurrence_ = -1;
    highlightRects_.clear();
    viewport()->update();
}

void LiteHtmlWidget::recomputeSearchHighlights() {
    highlightRects_.clear();
    if (!document_ || !document_->root() || highlightQuery_.isEmpty() || highlightOccurrence_ < 0) return;

    struct Span {
        int start = 0;
        int end = 0;
        litehtml::element::ptr el;
    };
    QString fullText;
    QList<Span> spans;
    QList<litehtml::element::ptr> stack{document_->root()};
    while (!stack.isEmpty()) {
        const auto el = stack.takeLast();
        if (!el) continue;
        if (el->is_text()) {
            litehtml::string txt;
            el->get_text(txt);
            const QString seg = QString::fromUtf8(txt.c_str(), static_cast<qsizetype>(txt.size()));
            if (!seg.isEmpty()) {
                const int s = static_cast<int>(fullText.size());
                fullText += seg;
                spans.append({s, static_cast<int>(fullText.size()), el});
            }
            continue;
        }
        const auto tag = el->get_tagName();
        if (tag && (qstrcmp(tag, "script") == 0 || qstrcmp(tag, "style") == 0)) continue;
        const auto &kids = el->children();
        for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
            stack.append(*it);
        }
    }

    int pos = 0;
    int count = 0;
    int foundAt = -1;
    while ((pos = static_cast<int>(fullText.indexOf(highlightQuery_, pos, Qt::CaseInsensitive))) >= 0) {
        if (count == highlightOccurrence_) {
            foundAt = pos;
            break;
        }
        ++count;
        pos += qMax(1, static_cast<int>(highlightQuery_.size()));
    }
    if (foundAt < 0) return;
    const int foundEnd = foundAt + static_cast<int>(highlightQuery_.size());
    for (const auto &sp : std::as_const(spans)) {
        if (sp.end <= foundAt || sp.start >= foundEnd) continue;
        const auto box = sp.el->get_placement();
        if (box.width > 0 && box.height > 0) highlightRects_.append(toQRectF(box));
    }
}

void LiteHtmlWidget::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), Qt::white);
    if (!document_) return;

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const auto sx = static_cast<qreal>(horizontalScrollBar()->value());
    const auto sy = static_cast<qreal>(verticalScrollBar()->value());
    painter.scale(zoomFactor_, zoomFactor_);

    const litehtml::position clip(
        static_cast<litehtml::pixel_t>(0),
        static_cast<litehtml::pixel_t>(0),
        static_cast<litehtml::pixel_t>(std::ceil(static_cast<qreal>(viewport()->width()) / zoomFactor_)),
        static_cast<litehtml::pixel_t>(std::ceil(static_cast<qreal>(viewport()->height()) / zoomFactor_)));

    const auto docX = static_cast<litehtml::pixel_t>(-sx / zoomFactor_);
    const auto docY = static_cast<litehtml::pixel_t>(-sy / zoomFactor_);

    painterStack_.clear();
    painterStack_.append(&painter);
    document_->draw(reinterpret_cast<litehtml::uint_ptr>(&painter), docX, docY, &clip);
    painterStack_.clear();

    if (!highlightRects_.isEmpty()) {
        painter.fillRect(QRectF(), Qt::transparent);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 224, 102, 145));
        for (const auto &r : std::as_const(highlightRects_)) {
            painter.drawRoundedRect(r.translated(docX, docY), 2.0, 2.0);
        }
    }
}

void LiteHtmlWidget::resizeEvent(QResizeEvent *event) {
    QAbstractScrollArea::resizeEvent(event);
    if (!document_) return;
    if (!isVisible()) {
        pendingRelayout_ = true;
        return;
    }
    const int vw = viewport()->width();
    if (vw == lastLayoutWidth_) {
        const qreal vh = qMax(1.0, static_cast<qreal>(viewport()->height()));
        const qreal docH = static_cast<qreal>(document_->height()) * zoomFactor_;
        verticalScrollBar()->setPageStep(qRound(vh));
        verticalScrollBar()->setRange(0, qMax(0, qCeil(docH - vh)));
        return;
    }
    resizeTimer_.start(QApplication::mouseButtons() != Qt::NoButton ? 120 : 32);
}

void LiteHtmlWidget::showEvent(QShowEvent *event) {
    QAbstractScrollArea::showEvent(event);
    if (pendingRelayout_ && document_) {
        relayout();
        viewport()->update();
    }
}

void LiteHtmlWidget::mouseMoveEvent(QMouseEvent *event) {
    if (!document_) return;
    const auto cx = static_cast<litehtml::pixel_t>(event->position().x() / zoomFactor_);
    const auto cy = static_cast<litehtml::pixel_t>(event->position().y() / zoomFactor_);
    const auto dx = static_cast<litehtml::pixel_t>((event->position().x() + horizontalScrollBar()->value()) / zoomFactor_);
    const auto dy = static_cast<litehtml::pixel_t>((event->position().y() + verticalScrollBar()->value()) / zoomFactor_);
    litehtml::position::vector redraw;
    if (document_->on_mouse_over(dx, dy, cx, cy, redraw)) viewport()->update();
}

void LiteHtmlWidget::mousePressEvent(QMouseEvent *event) {
    if (!document_ || event->button() != Qt::LeftButton) return;
    const auto cx = static_cast<litehtml::pixel_t>(event->position().x() / zoomFactor_);
    const auto cy = static_cast<litehtml::pixel_t>(event->position().y() / zoomFactor_);
    const auto dx = static_cast<litehtml::pixel_t>((event->position().x() + horizontalScrollBar()->value()) / zoomFactor_);
    const auto dy = static_cast<litehtml::pixel_t>((event->position().y() + verticalScrollBar()->value()) / zoomFactor_);
    litehtml::position::vector redraw;
    if (document_->on_lbutton_down(dx, dy, cx, cy, redraw)) viewport()->update();
}

void LiteHtmlWidget::mouseReleaseEvent(QMouseEvent *event) {
    if (!document_ || event->button() != Qt::LeftButton) return;
    const auto cx = static_cast<litehtml::pixel_t>(event->position().x() / zoomFactor_);
    const auto cy = static_cast<litehtml::pixel_t>(event->position().y() / zoomFactor_);
    const auto dx = static_cast<litehtml::pixel_t>((event->position().x() + horizontalScrollBar()->value()) / zoomFactor_);
    const auto dy = static_cast<litehtml::pixel_t>((event->position().y() + verticalScrollBar()->value()) / zoomFactor_);
    litehtml::position::vector redraw;
    if (document_->on_lbutton_up(dx, dy, cx, cy, redraw)) viewport()->update();
}

void LiteHtmlWidget::leaveEvent(QEvent *event) {
    QAbstractScrollArea::leaveEvent(event);
    if (!document_) return;
    litehtml::position::vector redraw;
    if (document_->on_mouse_leave(redraw)) viewport()->update();
}

// ============================================================
// litehtml::document_container
// ============================================================

litehtml::uint_ptr LiteHtmlWidget::create_font(const litehtml::font_description &descr, const litehtml::document *, litehtml::font_metrics *fm) {
    auto *entry = new FontEntry;
    QStringList families;
    for (const auto &part : QString::fromUtf8(descr.family.c_str()).split(',', Qt::SkipEmptyParts)) {
        auto cleaned = part.trimmed();
        if (cleaned.size() >= 2 && ((cleaned.startsWith('"') && cleaned.endsWith('"')) || (cleaned.startsWith('\'') && cleaned.endsWith('\'')))) {
            cleaned = cleaned.mid(1, cleaned.size() - 2);
        }
        if (cleaned.compare(QLatin1String("monospace"), Qt::CaseInsensitive) == 0) {
            families << QStringLiteral("Liberation Mono") << QStringLiteral("monospace");
        } else if (cleaned.compare(QLatin1String("serif"), Qt::CaseInsensitive) == 0) {
            families << QStringLiteral("serif");
        } else if (cleaned.compare(QLatin1String("sans-serif"), Qt::CaseInsensitive) == 0) {
            families << defaultUiFontFamily() << QStringLiteral("sans-serif");
        } else if (!cleaned.isEmpty()) {
            families << cleaned;
        }
    }
    if (families.isEmpty()) families << defaultUiFontFamily();
    entry->font.setFamilies(families);
    entry->font.setPixelSize(qMax(6, qRound(static_cast<qreal>(descr.size))));
    entry->font.setItalic(descr.style == litehtml::font_style_italic);
    entry->font.setWeight(static_cast<QFont::Weight>(qBound(100, descr.weight, 900)));
    entry->decorationLine = descr.decoration_line;
    entry->decorationColor = descr.decoration_color;

    if (fm) {
        const QFontMetricsF metrics(entry->font);
        fm->font_size = static_cast<litehtml::pixel_t>(entry->font.pixelSize());
        fm->ascent = static_cast<litehtml::pixel_t>(metrics.ascent());
        fm->descent = static_cast<litehtml::pixel_t>(metrics.descent());
        fm->height = static_cast<litehtml::pixel_t>(metrics.height());
        fm->x_height = static_cast<litehtml::pixel_t>(metrics.xHeight());
        fm->ch_width = static_cast<litehtml::pixel_t>(metrics.horizontalAdvance(QLatin1Char('0')));
        fm->draw_spaces = (descr.decoration_line != litehtml::text_decoration_line_none);
    }
    return reinterpret_cast<litehtml::uint_ptr>(entry);
}

void LiteHtmlWidget::delete_font(litehtml::uint_ptr hFont) {
    delete reinterpret_cast<FontEntry *>(hFont);
}

litehtml::pixel_t LiteHtmlWidget::text_width(const char *text, litehtml::uint_ptr hFont) {
    const auto *entry = reinterpret_cast<const FontEntry *>(hFont);
    if (!entry || !text) return 0;
    const QFontMetricsF metrics(entry->font);
    return static_cast<litehtml::pixel_t>(metrics.horizontalAdvance(QString::fromUtf8(text)));
}

void LiteHtmlWidget::draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr hFont, litehtml::web_color color, const litehtml::position &pos) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const auto *entry = reinterpret_cast<const FontEntry *>(hFont);
    if (!painter || !entry || !text) return;
    const QString str = QString::fromUtf8(text);
    const QFontMetricsF metrics(entry->font);
    const QColor fg = toQColor(color);
    painter->setFont(entry->font);
    painter->setPen(fg);
    const qreal baselineY = static_cast<qreal>(pos.y) + metrics.ascent();
    painter->drawText(QPointF(pos.x, baselineY), str);
    if (entry->decorationLine != litehtml::text_decoration_line_none) {
        const QColor decColor = entry->decorationColor.is_current_color ? fg : toQColor(entry->decorationColor);
        painter->setPen(QPen(decColor, qMax(1.0, static_cast<qreal>(entry->font.pixelSize()) * 0.06)));
        if (entry->decorationLine & litehtml::text_decoration_line_underline) {
            const qreal y = baselineY + qMax(1.5, metrics.descent() * 0.35);
            painter->drawLine(QPointF(pos.x, y), QPointF(pos.x + pos.width, y));
        }
        if (entry->decorationLine & litehtml::text_decoration_line_line_through) {
            const qreal y = baselineY - metrics.xHeight() * 0.45;
            painter->drawLine(QPointF(pos.x, y), QPointF(pos.x + pos.width, y));
        }
        if (entry->decorationLine & litehtml::text_decoration_line_overline) {
            const qreal y = static_cast<qreal>(pos.y) + 1.0;
            painter->drawLine(QPointF(pos.x, y), QPointF(pos.x + pos.width, y));
        }
    }
}

litehtml::pixel_t LiteHtmlWidget::pt_to_px(float pt) const {
    return static_cast<litehtml::pixel_t>(pt * 96.0f / 72.0f);
}

litehtml::pixel_t LiteHtmlWidget::get_default_font_size() const {
    return 16;
}

const char *LiteHtmlWidget::get_default_font_name() const {
    return defaultFontName_.constData();
}

void LiteHtmlWidget::draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &marker) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter) return;
    if (!marker.image.empty()) {
        const QUrl resolved = resolveResourceUrl(marker.image.c_str(), marker.baseurl);
        const QImage img = imageCache_.value(resolved.toString());
        if (!img.isNull()) {
            painter->drawImage(toQRectF(marker.pos), img);
            return;
        }
    }
    const QColor color = toQColor(marker.color);
    const QRectF r = toQRectF(marker.pos);
    painter->save();
    switch (marker.marker_type) {
    case litehtml::list_style_type_disc:
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawEllipse(r);
        break;
    case litehtml::list_style_type_circle:
        painter->setPen(QPen(color, 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(r);
        break;
    case litehtml::list_style_type_square:
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawRect(r);
        break;
    default:
        break;
    }
    painter->restore();
}

void LiteHtmlWidget::load_image(const char *src, const char *baseurl, bool) {
    const QUrl resolved = resolveResourceUrl(src, baseurl);
    if (!resolved.isValid()) return;
    ensureResourceLoaded(resolved);
}

void LiteHtmlWidget::get_image_size(const char *src, const char *baseurl, litehtml::size &sz) {
    sz.width = 0;
    sz.height = 0;
    const QUrl resolved = resolveResourceUrl(src, baseurl);
    if (!resolved.isValid()) return;
    ensureResourceLoaded(resolved);
    const QString key = resolved.toString();
    if (const auto svgIt = svgCache_.constFind(key); svgIt != svgCache_.cend() && *svgIt) {
        const QSize def = (*svgIt)->defaultSize();
        const QSizeF vb = (*svgIt)->viewBoxF().size();
        const QSizeF s = (def.width() > 0 && def.height() > 0) ? QSizeF(def) : vb;
        sz.width = static_cast<litehtml::pixel_t>(s.width());
        sz.height = static_cast<litehtml::pixel_t>(s.height());
        return;
    }
    const auto it = imageCache_.constFind(key);
    if (it != imageCache_.cend() && !it->isNull()) {
        sz.width = static_cast<litehtml::pixel_t>(it->width());
        sz.height = static_cast<litehtml::pixel_t>(it->height());
    }
}

void LiteHtmlWidget::draw_image(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const std::string &url, const std::string &base_url) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter) return;
    const QUrl resolved = resolveResourceUrl(url.c_str(), base_url.c_str());
    ensureResourceLoaded(resolved);
    const QString key = resolved.toString();
    const auto svg = svgCache_.value(key);
    const QImage img = svg ? QImage() : imageCache_.value(key);
    if (!svg && img.isNull()) return;

    auto paintTile = [&](const QRectF &target) {
        if (svg) {
            painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
            svg->render(painter, target);
        } else {
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter->drawImage(target, img);
        }
    };

    painter->save();
    painter->setClipPath(roundedRectPath(toQRectF(layer.clip_box), layer.border_radius), Qt::IntersectClip);
    const QRectF origin = toQRectF(layer.origin_box);
    const QRectF border = toQRectF(layer.border_box);
    if (layer.repeat == litehtml::background_repeat_no_repeat) {
        paintTile(origin);
    } else if (origin.width() > 0 && origin.height() > 0) {
        const bool repX = (layer.repeat == litehtml::background_repeat_repeat || layer.repeat == litehtml::background_repeat_repeat_x);
        const bool repY = (layer.repeat == litehtml::background_repeat_repeat || layer.repeat == litehtml::background_repeat_repeat_y);
        const qreal startX = repX ? origin.x() - std::ceil((origin.x() - border.left()) / origin.width()) * origin.width() : origin.x();
        const qreal startY = repY ? origin.y() - std::ceil((origin.y() - border.top()) / origin.height()) * origin.height() : origin.y();
        const qreal endX = repX ? border.right() : origin.right();
        const qreal endY = repY ? border.bottom() : origin.bottom();
        const int ny = qMax(1, qCeil((endY - startY) / origin.height()));
        const int nx = qMax(1, qCeil((endX - startX) / origin.width()));
        for (int iy = 0; iy < ny; ++iy) {
            const qreal y = startY + iy * origin.height();
            for (int ix = 0; ix < nx; ++ix) {
                const qreal x = startX + ix * origin.width();
                paintTile(QRectF(x, y, origin.width(), origin.height()));
            }
        }
    }
    painter->restore();
}

void LiteHtmlWidget::draw_solid_fill(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::web_color &color) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter || color.alpha == 0) return;
    painter->save();
    if (layer.is_root) {
        painter->fillRect(QRectF(0, 0, static_cast<qreal>(viewport()->width()) / zoomFactor_,
                                 static_cast<qreal>(viewport()->height()) / zoomFactor_), toQColor(color));
    } else {
        painter->setClipPath(roundedRectPath(toQRectF(layer.clip_box), layer.border_radius), Qt::IntersectClip);
        painter->fillPath(roundedRectPath(toQRectF(layer.border_box), layer.border_radius), toQColor(color));
    }
    painter->restore();
}

void LiteHtmlWidget::draw_linear_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::background_layer::linear_gradient &gradient) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter) return;
    QLinearGradient grad(gradient.start.x, gradient.start.y, gradient.end.x, gradient.end.y);
    for (const auto &pt : gradient.color_points) {
        grad.setColorAt(qBound(0.0, static_cast<qreal>(pt.offset), 1.0), toQColor(pt.color));
    }
    painter->save();
    painter->setClipPath(roundedRectPath(toQRectF(layer.clip_box), layer.border_radius), Qt::IntersectClip);
    painter->fillPath(roundedRectPath(toQRectF(layer.border_box), layer.border_radius), grad);
    painter->restore();
}

void LiteHtmlWidget::draw_radial_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::background_layer::radial_gradient &gradient) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter) return;
    QRadialGradient grad(gradient.position.x, gradient.position.y, qMax(gradient.radius.x, gradient.radius.y));
    for (const auto &pt : gradient.color_points) {
        grad.setColorAt(qBound(0.0, static_cast<qreal>(pt.offset), 1.0), toQColor(pt.color));
    }
    painter->save();
    painter->setClipPath(roundedRectPath(toQRectF(layer.clip_box), layer.border_radius), Qt::IntersectClip);
    painter->fillPath(roundedRectPath(toQRectF(layer.border_box), layer.border_radius), grad);
    painter->restore();
}

void LiteHtmlWidget::draw_conic_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer, const litehtml::background_layer::conic_gradient &gradient) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter) return;
    QConicalGradient grad(gradient.position.x, gradient.position.y, 90.0 - static_cast<qreal>(gradient.angle));
    for (const auto &pt : gradient.color_points) {
        grad.setColorAt(qBound(0.0, static_cast<qreal>(pt.offset), 1.0), toQColor(pt.color));
    }
    painter->save();
    painter->setClipPath(roundedRectPath(toQRectF(layer.clip_box), layer.border_radius), Qt::IntersectClip);
    painter->fillPath(roundedRectPath(toQRectF(layer.border_box), layer.border_radius), grad);
    painter->restore();
}

void LiteHtmlWidget::draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &borders, const litehtml::position &draw_pos, bool) {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    if (!painter) return;
    const QRectF r = toQRectF(draw_pos);
    painter->save();
    auto drawSide = [&](const litehtml::border &b, const QPointF &p1, const QPointF &p2) {
        if (b.width <= 0 || b.color.alpha == 0) return;
        const auto penStyle = borderPenStyle(b.style);
        if (penStyle == Qt::NoPen) return;
        painter->setPen(QPen(toQColor(b.color), static_cast<qreal>(b.width), penStyle, Qt::FlatCap));
        painter->drawLine(p1, p2);
    };
    drawSide(borders.top, QPointF(r.left(), r.top() + borders.top.width / 2.0),
             QPointF(r.right(), r.top() + borders.top.width / 2.0));
    drawSide(borders.bottom, QPointF(r.left(), r.bottom() - borders.bottom.width / 2.0),
             QPointF(r.right(), r.bottom() - borders.bottom.width / 2.0));
    drawSide(borders.left, QPointF(r.left() + borders.left.width / 2.0, r.top()),
             QPointF(r.left() + borders.left.width / 2.0, r.bottom()));
    drawSide(borders.right, QPointF(r.right() - borders.right.width / 2.0, r.top()),
             QPointF(r.right() - borders.right.width / 2.0, r.bottom()));
    painter->restore();
}

void LiteHtmlWidget::set_caption(const char *caption) {
    title_ = caption ? QString::fromUtf8(caption) : QString();
}

void LiteHtmlWidget::set_base_url(const char *base_url) {
    if (!base_url || !*base_url) return;
    const QUrl resolved = baseUrl_.resolved(QUrl(QString::fromUtf8(base_url)));
    if (resolved.scheme() == QLatin1String("qsbook") && resolved.authority() == QLatin1String("archive")) {
        baseUrl_ = resolved;
    }
}

void LiteHtmlWidget::link(const std::shared_ptr<litehtml::document> &, const litehtml::element::ptr &) {}

void LiteHtmlWidget::on_anchor_click(const char *url, const litehtml::element::ptr &) {
    if (!url || !*url) return;
    const QUrl target = resolveResourceUrl(url, nullptr);
    if (target.scheme() == QLatin1String("qsbook") && target.authority() == QLatin1String("archive")) {
        QTimer::singleShot(0, this, [this, target] { loadUrl(target); });
    }
}

void LiteHtmlWidget::on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) {}

void LiteHtmlWidget::set_cursor(const char *cursor) {
    if (cursor && qstrcmp(cursor, "pointer") == 0) viewport()->setCursor(Qt::PointingHandCursor);
    else if (cursor && qstrcmp(cursor, "text") == 0) viewport()->setCursor(Qt::IBeamCursor);
    else viewport()->setCursor(Qt::ArrowCursor);
}

void LiteHtmlWidget::transform_text(litehtml::string &text, litehtml::text_transform tt) {
    if (text.empty() || tt == litehtml::text_transform_none) return;
    QString str = QString::fromUtf8(text.c_str(), static_cast<qsizetype>(text.size()));
    if (tt == litehtml::text_transform_uppercase) str = str.toUpper();
    else if (tt == litehtml::text_transform_lowercase) str = str.toLower();
    else if (tt == litehtml::text_transform_capitalize && !str.isEmpty()) str[0] = str[0].toUpper();
    const QByteArray utf8 = str.toUtf8();
    text.assign(utf8.constData(), static_cast<size_t>(utf8.size()));
}

void LiteHtmlWidget::import_css(litehtml::string &text, const litehtml::string &url, litehtml::string &baseurl) {
    if (!archive_) return;
    const QUrl resolved = resolveResourceUrl(url.c_str(), baseurl.c_str());
    if (resolved.scheme() != QLatin1String("qsbook") || resolved.authority() != QLatin1String("archive")) return;
    const auto res = archive_->resource(resolved);
    if (res.bytes.isEmpty()) return;
    QByteArray css = res.bytes;
    if (css.startsWith("\xEF\xBB\xBF")) css.remove(0, 3);
    text.assign(css.constData(), static_cast<size_t>(css.size()));
    const QByteArray newBase = resolved.adjusted(QUrl::RemoveFilename | QUrl::RemoveQuery | QUrl::RemoveFragment).toEncoded();
    baseurl.assign(newBase.constData(), static_cast<size_t>(newBase.size()));
}

void LiteHtmlWidget::set_clip(const litehtml::position &pos, const litehtml::border_radiuses &bdr_radius) {
    if (painterStack_.isEmpty()) return;
    auto *painter = painterStack_.last();
    painter->save();
    painter->setClipPath(roundedRectPath(toQRectF(pos), bdr_radius), Qt::IntersectClip);
}

void LiteHtmlWidget::del_clip() {
    if (painterStack_.isEmpty()) return;
    painterStack_.last()->restore();
}

void LiteHtmlWidget::get_viewport(litehtml::position &viewportRect) const {
    viewportRect.x = 0;
    viewportRect.y = 0;
    viewportRect.width = static_cast<litehtml::pixel_t>(static_cast<qreal>(viewport()->width()) / zoomFactor_);
    viewportRect.height = static_cast<litehtml::pixel_t>(static_cast<qreal>(viewport()->height()) / zoomFactor_);
}

litehtml::element::ptr LiteHtmlWidget::create_element(const char *, const litehtml::string_map &, const std::shared_ptr<litehtml::document> &) {
    return nullptr;
}

void LiteHtmlWidget::get_media_features(litehtml::media_features &media) const {
    media.type = litehtml::media_type_screen;
    media.width = static_cast<litehtml::pixel_t>(static_cast<qreal>(viewport()->width()) / zoomFactor_);
    media.height = static_cast<litehtml::pixel_t>(static_cast<qreal>(viewport()->height()) / zoomFactor_);
    media.device_width = media.width;
    media.device_height = media.height;
    media.color = 8;
    media.monochrome = 0;
    media.color_index = 256;
    media.resolution = 96;
}

void LiteHtmlWidget::get_language(litehtml::string &language, litehtml::string &culture) const {
    language = "zh";
    culture = "CN";
}

void LiteHtmlWidget::split_text(const char *text, const std::function<void(const char *)> &on_word,
                                const std::function<void(const char *)> &on_space) {
    if (!text || !*text) return;
    const QString str = QString::fromUtf8(text);
    QString word;
    auto flushWord = [&] {
        if (!word.isEmpty()) {
            const QByteArray utf8 = word.toUtf8();
            on_word(utf8.constData());
            word.clear();
        }
    };
    for (const QChar ch : str) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            flushWord();
            const QByteArray sp = QString(ch).toUtf8();
            on_space(sp.constData());
            continue;
        }
        if (isCjkCodePoint(ch.unicode())) {
            flushWord();
            const QByteArray cjk = QString(ch).toUtf8();
            on_word(cjk.constData());
            continue;
        }
        word += ch;
    }
    flushWord();
}

// ============================================================
// Inspection Helpers
// ============================================================

QString LiteHtmlWidget::firstElementText(const QString &selector) const {
    if (!document_ || !document_->root()) return {};
    const auto el = document_->root()->select_one(selector.toStdString());
    return collectElementText(el);
}

QList<QUrl> LiteHtmlWidget::linkUrls() const {
    QList<QUrl> out;
    if (!document_ || !document_->root()) return out;
    for (const auto &el : document_->root()->select_all("a[href]")) {
        out.append(resolveResourceUrl(el->get_attr("href"), nullptr));
    }
    return out;
}

QList<QSize> LiteHtmlWidget::imageNaturalSizes() const {
    QList<QSize> out;
    if (!document_ || !document_->root()) return out;
    for (const auto &el : document_->root()->select_all("img")) {
        const QUrl resolved = resolveResourceUrl(el->get_attr("src"), nullptr);
        const QString key = resolved.toString();
        if (const auto svg = svgCache_.value(key)) {
            const QSize def = svg->defaultSize();
            out.append(def.isValid() ? def : svg->viewBoxF().size().toSize());
        } else {
            const QImage img = imageCache_.value(key);
            out.append(img.isNull() ? QSize(0, 0) : img.size());
        }
    }
    return out;
}

QList<QRectF> LiteHtmlWidget::imageDisplayRects() const {
    QList<QRectF> out;
    if (!document_ || !document_->root()) return out;
    for (const auto &el : document_->root()->select_all("img")) {
        out.append(toQRectF(el->get_placement()));
    }
    return out;
}

QList<QRectF> LiteHtmlWidget::elementRects(const QString &selector) const {
    QList<QRectF> out;
    if (!document_ || !document_->root()) return out;
    for (const auto &el : document_->root()->select_all(selector.toStdString())) {
        out.append(toQRectF(el->get_placement()));
    }
    return out;
}

QColor LiteHtmlWidget::elementBackground(const QString &selector) const {
    if (!document_ || !document_->root()) return {};
    const auto el = document_->root()->select_one(selector.toStdString());
    if (!el) return {};
    return toQColor(el->css().get_bg().m_color);
}

QPair<int, int> LiteHtmlWidget::firstTableShape() const {
    if (!document_ || !document_->root()) return {0, 0};
    const auto table = document_->root()->select_one("table");
    if (!table) return {0, 0};
    const auto rows = table->select_all("tr");
    int cols = 0;
    const auto &row = rows.size() > 1 ? *std::next(rows.begin()) : rows.front();
    cols = static_cast<int>(row->select_all("td").size() + row->select_all("th").size());
    return {static_cast<int>(rows.size()), cols};
}

bool LiteHtmlWidget::activateLink(int index) {
    const auto links = linkUrls();
    if (index < 0 || index >= links.size()) return false;
    const auto &target = links.at(index);
    if (target.scheme() != QLatin1String("qsbook") || target.authority() != QLatin1String("archive")) return false;
    loadUrl(target);
    return true;
}
