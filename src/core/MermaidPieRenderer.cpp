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
constexpr qreal textPosition = 0.75;
constexpr qreal radius = pieWidth / 2.0 - pieMargin;
constexpr int titleFontSize = 25;
constexpr int sliceFontSize = 17;
constexpr int legendFontSize = 17;

const std::array<QColor, 12> &piePalette() {
    static const std::array<QColor, 12> palette = {{
        QColor("#6366f1"),
        QColor("#38bdf8"),
        QColor("#34d399"),
        QColor("#fbbf24"),
        QColor("#f472b6"),
        QColor("#a78bfa"),
        QColor("#fb923c"),
        QColor("#2dd4bf"),
        QColor("#f87171"),
        QColor("#818cf8"),
        QColor("#4ade80"),
        QColor("#94a3b8"),
    }};
    return palette;
}

QFont pieFont(bool card, int pixelSize, bool bold = false) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(pixelSize);
    font.setBold(bold);
    font.setHintingPreference(QFont::PreferNoHinting);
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

void MermaidPieRenderer::paint(QPainter &painter, const QRectF &box, int start, int end) const {
    if (!isValid() || size_.width() <= 0 || size_.height() <= 0 || box.isEmpty()) return;
    const bool card = target_ == Target::Card;

    painter.save();
    painter.translate(box.topLeft());
    painter.scale(box.width() / size_.width(), box.height() / size_.height());
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const qreal originX = pieWidth / 2.0 - viewMinX_;
    const qreal originY = pieHeight / 2.0;
    const auto &palette = piePalette();

    // 1. Soft shadow beneath the pie disc + slices with crisp white separators.
    painter.save();
    painter.translate(originX, originY);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(15, 23, 42, 12));
    painter.drawEllipse(QPointF(0.0, 4.0), radius + 1.0, radius + 1.0);
    painter.setBrush(QColor(15, 23, 42, 16));
    painter.drawEllipse(QPointF(0.0, 2.0), radius, radius);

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
        const QColor fill = palette.at(entries_[slice.entryIndex].colorIndex);
        painter.setBrush(fill);
        painter.setPen(span >= fullCircle ? Qt::NoPen : QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
    }
    painter.restore();

    const QFont sliceFont = pieFont(card, sliceFontSize, true);
    const QFont titleFont = pieFont(card, titleFontSize, true);
    const QFont legendFont = pieFont(card, legendFontSize, false);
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
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(QPointF(x, baseline), text);
    };

    // 2. Slice percentage labels with luminance-aware contrast.
    for (const auto &slice : slices_) {
        const QColor fill = palette.at(entries_[slice.entryIndex].colorIndex);
        const qreal luma = 0.299 * fill.redF() + 0.587 * fill.greenF() + 0.114 * fill.blueF();
        const QColor labelColor = luma > 0.65 ? QColor("#1e293b") : QColor("#ffffff");
        const qreal tw = sliceMetrics.horizontalAdvance(slice.percentText);
        const qreal baseline = originY + slice.labelY + (sliceMetrics.ascent() - sliceMetrics.descent()) / 2.0 - 4.0;
        drawTextWithHighlight(slice.percentText, sliceFont, sliceMetrics,
                              originX + slice.labelX - tw / 2.0, baseline, labelColor);
    }

    // 3. Title.
    const QColor ink("#1e293b");
    if (!title_.isEmpty()) {
        const qreal tw = titleMetrics.horizontalAdvance(title_);
        drawTextWithHighlight(title_, titleFont, titleMetrics,
                              originX - tw / 2.0, originY - (pieHeight - 50.0) / 2.0, ink);
    }

    // 4. Legend swatches and labels.
    const qreal legendRowH = legendRectSize + legendSpacing + 2.0;
    const qreal legendOffsetY = legendRowH * static_cast<qreal>(entries_.size()) / 2.0;
    const qreal legendX = originX + 12.0 * legendRectSize;
    for (int i = 0; i < entries_.size(); ++i) {
        const qreal ly = originY + static_cast<qreal>(i) * legendRowH - legendOffsetY;
        const QColor swatch = palette.at(entries_[i].colorIndex);
        painter.setBrush(swatch);
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(QRectF(legendX, ly, legendRectSize, legendRectSize), 4.5, 4.5);
        const qreal textBaseline = ly + legendRectSize / 2.0 + (legendMetrics.ascent() - legendMetrics.descent()) / 2.0;
        drawTextWithHighlight(entries_[i].legendText, legendFont, legendMetrics,
                              legendX + legendRectSize + legendSpacing + 4.0,
                              textBaseline, QColor("#334155"));
    }

    painter.restore();
}

QImage MermaidPieRenderer::snapshot(QSize pixels, int start, int end) const {
    if (!isValid()) return {};
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paint(painter, QRectF(QPointF(0, 0), QSizeF(image.size())), start, end);
    return image;
}
