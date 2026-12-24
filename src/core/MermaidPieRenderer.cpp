#include "MermaidPieRenderer.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr qreal pieMargin = 40;
constexpr qreal legendRectSize = 18;
constexpr qreal legendSpacing = 4;
constexpr qreal pieHeight = 450;
constexpr qreal pieWidth = 450;
constexpr qreal outerStrokeWidth = 2;
constexpr qreal textPosition = 0.75;
constexpr qreal radius = pieWidth / 2.0 - pieMargin;
constexpr int titleFontSize = 25;
constexpr int sliceFontSize = 17;
constexpr int legendFontSize = 17;

const std::array<QColor, 12> &piePalette() {
    static const std::array<QColor, 12> palette = {{
        QColor(236, 236, 255),
        QColor(255, 255, 222),
        QColor(181, 255, 32),
        QColor(185, 185, 255),
        QColor(255, 255, 69),
        QColor(215, 255, 134),
        QColor(255, 134, 255),
        QColor(32, 255, 255),
        QColor(255, 32, 32),
        QColor(255, 32, 255),
        QColor(32, 255, 143),
        QColor(255, 83, 83),
    }};
    return palette;
}

QFont pieFont(bool card, int pixelSize) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(pixelSize);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    return font;
}

QString formatJsNumber(double value) {
    if (std::floor(value) == value && std::abs(value) < 1e15) {
        return QString::number(static_cast<qint64>(value));
    }
    return QString::number(value, 'g', 15);
}
}

MermaidPieRenderer::MermaidPieRenderer(const QString &source, Target target, qreal readingScale)
    : target_(target), readingScale_(readingScale) {
    QString normalized = source;
    normalized.replace("\r\n", "\n");
    normalized.replace('\r', '\n');
    const auto lines = normalized.split('\n');

    int idx = 0;
    while (idx < lines.size() && lines[idx].trimmed().isEmpty()) ++idx;
    if (idx >= lines.size()) return;

    const QString firstLine = lines[idx].trimmed();
    if (firstLine.startsWith("%%") || firstLine == "---") return;

    static const QRegularExpression headerRe(R"(^pie(?:[ \t]+(showData))?(?:[ \t]+title[ \t]+(.+))?$)");
    const auto hm = headerRe.match(firstLine);
    if (!hm.hasMatch()) return;

    bool showData = !hm.captured(1).isEmpty();
    QString title = hm.captured(2).trimmed();
    ++idx;

    static const QRegularExpression titleRe(R"(^title(?:[ \t]+(.*))?$)");
    static const QRegularExpression sectionRe(R"re(^"([^"\n]*)"[ \t]*:[ \t]*(\d+(?:\.\d+)?)$)re");

    QList<Entry> entries;
    QSet<QString> seen;

    for (; idx < lines.size(); ++idx) {
        const QString line = lines[idx].trimmed();
        if (line.isEmpty()) continue;
        if (line.startsWith("%%")) {
            if (line.startsWith("%%{")) return;
            continue;
        }
        if (line == "showData") {
            showData = true;
            continue;
        }
        if (const auto tm = titleRe.match(line); tm.hasMatch()) {
            title = tm.captured(1).trimmed();
            continue;
        }
        if (const auto sm = sectionRe.match(line); sm.hasMatch()) {
            const QString label = sm.captured(1).trimmed();
            bool ok = false;
            const double value = sm.captured(2).toDouble(&ok);
            if (!ok || !std::isfinite(value) || value < 0.0) return;
            if (seen.contains(label)) continue;
            seen.insert(label);
            Entry entry;
            entry.label = label;
            entry.value = value;
            entry.colorIndex = static_cast<int>(entries.size()) % 12;
            entries.append(std::move(entry));
            continue;
        }
        return;
    }

    if (entries.isEmpty()) return;

    double total = 0.0;
    for (const auto &entry : entries) total += entry.value;
    if (!(total > 0.0)) return;

    for (auto &entry : entries) {
        entry.legendText = showData
            ? QStringLiteral("%1 [%2]").arg(entry.label, formatJsNumber(entry.value))
            : entry.label;
    }

    // Match Mermaid's createPieArcs: filter >= 1% for arc layout, then keep rounded percent != 0%.
    QList<int> arcIndices;
    double arcTotal = 0.0;
    for (int i = 0; i < entries.size(); ++i) {
        if (entries[i].value / total * 100.0 >= 1.0) {
            arcIndices.append(i);
            arcTotal += entries[i].value;
        }
    }
    if (arcIndices.isEmpty() || !(arcTotal > 0.0)) return;

    QList<Slice> slices;
    constexpr qreal twoPi = 2.0 * M_PI;
    qreal angle = 0.0;
    for (const int ei : arcIndices) {
        const qreal span = twoPi * (entries[ei].value / arcTotal);
        const qreal nextAngle = angle + span;
        const int pct = static_cast<int>(std::floor(entries[ei].value / total * 100.0 + 0.5));
        if (pct > 0) {
            const qreal mid = 0.5 * (angle + nextAngle);
            const qreal labelR = radius * textPosition;
            Slice s;
            s.entryIndex = ei;
            s.startAngle = angle;
            s.endAngle = nextAngle;
            s.percentText = QStringLiteral("%1%").arg(pct);
            s.labelX = labelR * std::sin(mid);
            s.labelY = -labelR * std::cos(mid);
            slices.append(std::move(s));
        }
        angle = nextAngle;
    }
    if (slices.isEmpty()) return;

    const bool card = target == Target::Card;
    // Measure at 16x pixel size to match Chromium's unhinted subpixel SVG getBoundingClientRect().
    auto measureWidth = [card, target, readingScale](int pixelSize, const QString &text) {
        QFont font = pieFont(card, pixelSize * 16);
        font.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF fm(font);
        const QRectF tight = fm.tightBoundingRect(text);
        qreal width = qMax(fm.horizontalAdvance(text), tight.right() + 0.55 * 16.0) / 16.0;
        if (target == Target::Reading && readingScale > 1.0) {
            const qreal scaledPx = static_cast<qreal>(pixelSize) * readingScale;
            if (std::floor(scaledPx) != scaledPx
                && std::any_of(text.cbegin(), text.cend(), [](QChar ch) { return ch.unicode() > 127; })) {
                const qreal rounded = qRound(scaledPx * 64.0) / 64.0;
                const qreal delta = (rounded == scaledPx) ? (1.0 / 64.0) : (rounded - scaledPx);
                width += delta / readingScale;
            }
        }
        return width;
    };

    qreal maxLegendW = 0.0;
    for (const auto &entry : entries) {
        maxLegendW = qMax(maxLegendW, measureWidth(legendFontSize, entry.legendText));
    }
    const qreal rightEdge = pieWidth + pieMargin + legendRectSize + legendSpacing + maxLegendW;
    const qreal titleW = title.isEmpty() ? 0.0 : measureWidth(titleFontSize, title);
    const qreal titleLeft = pieWidth / 2.0 - titleW / 2.0;
    const qreal titleRight = pieWidth / 2.0 + titleW / 2.0;

    viewMinX_ = qMin(0.0, titleLeft);
    const qreal viewWidth = qMax(rightEdge, titleRight) - viewMinX_;
    size_ = QSizeF(viewWidth, pieHeight);

    title_ = std::move(title);
    entries_ = std::move(entries);
    slices_ = std::move(slices);
}

QString MermaidPieRenderer::visibleText() const {
    QString text;
    for (const auto &slice : slices_) text += slice.percentText;
    if (!title_.isEmpty()) text += title_;
    for (const auto &entry : entries_) text += entry.legendText;
    return text;
}

QImage MermaidPieRenderer::snapshot(QSize pixels, int start, int end) const {
    const bool card = target_ == Target::Card;
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    const qreal sx = static_cast<qreal>(image.width()) / size_.width();
    const qreal sy = static_cast<qreal>(image.height()) / size_.height();
    QPainter painter(&image);
    painter.scale(sx, sy);
    painter.setRenderHint(QPainter::Antialiasing);

    const qreal originX = pieWidth / 2.0 - viewMinX_;
    const qreal originY = pieHeight / 2.0;
    const auto &palette = piePalette();

    // 1. Outer circle.
    painter.save();
    painter.translate(originX, originY);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(Qt::black, outerStrokeWidth));
    const qreal outerR = radius + outerStrokeWidth / 2.0;
    painter.drawEllipse(QPointF(0, 0), outerR, outerR);

    // 2. Pie slices (each rendered at 0.7 opacity as a single SVG path element).
    const qreal fullCircle = 2.0 * M_PI - 1e-6;
    for (const auto &slice : slices_) {
        const qreal span = slice.endAngle - slice.startAngle;
        QPainterPath path;
        if (span >= fullCircle) {
            path.addEllipse(QPointF(0, 0), radius, radius);
        } else {
            const qreal startDeg = 90.0 - qRadiansToDegrees(slice.startAngle);
            const qreal spanDeg = -qRadiansToDegrees(span);
            path.moveTo(0, 0);
            path.arcTo(QRectF(-radius, -radius, 2.0 * radius, 2.0 * radius), startDeg, spanDeg);
            path.closeSubpath();
        }
        QColor fill = palette.at(entries_[slice.entryIndex].colorIndex);
        fill.setAlpha(178);
        QColor stroke = Qt::black;
        stroke.setAlpha(178);
        painter.setBrush(fill);
        painter.setPen(Qt::NoPen);
        painter.drawPath(path);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(stroke, 2.0, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        painter.drawPath(path);
    }
    painter.restore();

    const QFont sliceFont = pieFont(card, sliceFontSize);
    const QFont titleFont = pieFont(card, titleFontSize);
    const QFont legendFont = pieFont(card, legendFontSize);
    const QFontMetricsF sliceMetrics(sliceFont);
    const QFontMetricsF titleMetrics(titleFont);
    const QFontMetricsF legendMetrics(legendFont);

    int offset = 0;
    auto drawTextWithHighlight = [&](const QString &text, const QFont &font, const QFontMetricsF &m,
                                     qreal x, qreal baseline, const QColor &color) {
        const int length = static_cast<int>(text.size());
        if (start < end && start < offset + length && end > offset) {
            const qreal left = m.horizontalAdvance(text, qMax(0, start - offset));
            const qreal right = m.horizontalAdvance(text, qMin(length, end - offset));
            painter.fillRect(QRectF(x + left, baseline - m.ascent() + 0.5, right - left, m.ascent() + m.descent() - 0.5),
                             QColor(0, 115, 255, 204));
        }
        offset += length;
        QFont scaledFont = font;
        scaledFont.setPointSizeF(static_cast<qreal>(font.pixelSize()) * sy * 72.0 / 96.0);
        scaledFont.setHintingPreference(QFont::PreferDefaultHinting);
        painter.save();
        painter.resetTransform();
        painter.setFont(scaledFont);
        painter.setPen(color);
        painter.drawText(QPointF(x * sx, baseline * sy), text);
        painter.restore();
    };

    // 3. Slice percentage labels (DOM order #1).
    const QColor sliceInk("#333333");
    for (const auto &slice : slices_) {
        const qreal tw = sliceMetrics.horizontalAdvance(slice.percentText);
        drawTextWithHighlight(slice.percentText, sliceFont, sliceMetrics,
                              originX + slice.labelX - tw / 2.0, originY + slice.labelY, sliceInk);
    }

    // 4. Title (DOM order #2).
    if (!title_.isEmpty()) {
        const qreal tw = titleMetrics.horizontalAdvance(title_);
        drawTextWithHighlight(title_, titleFont, titleMetrics,
                              originX - tw / 2.0, originY - (pieHeight - 50.0) / 2.0, Qt::black);
    }

    // 5. Legend swatches and labels (DOM order #3).
    const qreal legendRowH = legendRectSize + legendSpacing;
    const qreal legendOffsetY = legendRowH * static_cast<qreal>(entries_.size()) / 2.0;
    const qreal legendX = originX + 12.0 * legendRectSize;
    for (int i = 0; i < entries_.size(); ++i) {
        const qreal ly = originY + static_cast<qreal>(i) * legendRowH - legendOffsetY;
        const QColor swatch = palette.at(entries_[i].colorIndex);
        painter.setBrush(swatch);
        painter.setPen(QPen(swatch, 1.0));
        painter.drawRect(QRectF(legendX, ly, legendRectSize, legendRectSize));
        drawTextWithHighlight(entries_[i].legendText, legendFont, legendMetrics,
                              legendX + legendRectSize + legendSpacing,
                              ly + legendRectSize - legendSpacing, Qt::black);
    }

    return image;
}
