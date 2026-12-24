#include "MermaidFlowRenderer.h"

#include <QFontInfo>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <cmath>

namespace {
QFont labelFont(bool card = false) {
    QFont font("Arial");
    // The HTML cards use system fallback, the SVG labels use the Chinese face.
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(16);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    return font;
}

// Mermaid's default neo rectangle and CSS drop-shadow(1px 2px 2px #b9b9b9).
constexpr int nodeWidth = 152;
// In-place Mermaid renders HTML labels (24 px line height), export uses SVG text.
constexpr int cardHeight = 48;
constexpr int exportHeight = 41;
constexpr int gap = 40;
constexpr int margin = 8;

QImage nodeShadow(int nodeHeight) {
    QImage shadow((nodeWidth + 2 * margin) * 2, (nodeHeight + 2 * margin) * 2, QImage::Format_ARGB32);
    // Integrate the Gaussian kernel along each axis of the stroked rectangle.
    auto coverage = [](int pixel, int length, int offset) {
        const qreal x = (pixel + .5) / 2 - margin - offset;
        const qreal sigma = 2 * std::sqrt(2.);
        return (std::erf((x + .5) / sigma) - std::erf((x - length - .5) / sigma)) / 2;
    };
    for (int y = 0; y < shadow.height(); ++y) {
        const qreal alpha = 255 * coverage(y, nodeHeight, 2);
        for (int x = 0; x < shadow.width(); ++x)
            shadow.setPixel(x, y, qRgba(185, 185, 185, qRound(alpha * coverage(x, nodeWidth, 1))));
    }
    return shadow;
}
}

MermaidFlowRenderer::MermaidFlowRenderer(const QString &source) {
    // A chain has no joins, cycles, label redefinitions, edge annotations or directives.
    // Reject the whole block on any unconsumed syntax, including reserved keywords.
    static const QRegularExpression header(R"(^(?:graph|flowchart)[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression node(R"(^([A-Z])(?:\[([\p{L}\p{N}]+(?: [\p{L}\p{N}]+)*)\])?$)");
    const auto lines = source.trimmed().split('\n');
    direction_ = header.match(lines.first().trimmed()).captured(1);
    if (direction_.isEmpty()) return;
    QStringList labels;
    QSet<QString> seen;
    QString last;
    const QFontMetricsF metrics(labelFont());
    for (int i = 1; i < lines.size(); ++i) {
        const auto parts = lines[i].split("-->");
        if (i > 1 && (parts.size() < 2 || parts.first().trimmed() != last)) return;
        for (int j = i == 1 ? 0 : 1; j < parts.size(); ++j) {
            const auto match = node.match(parts[j].trimmed());
            if (!match.hasMatch()) return;
            last = match.captured(1);
            if (seen.contains(last)) return;
            seen.insert(last);
            const auto label = match.capturedLength(2) > 0 ? match.captured(2) : last;
            if (metrics.horizontalAdvance(label) > nodeWidth - 24) return;
            labels.append(label);
        }
    }
    labels_ = labels;
}

QSizeF MermaidFlowRenderer::viewSize() const {
    const int steps = static_cast<int>(labels_.size()) - 1;
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    return QSize(nodeWidth + 2 * margin + (horizontal ? steps * (nodeWidth + gap) : 0),
                 cardHeight + 2 * margin + (horizontal ? 0 : steps * (cardHeight + gap)));
}

QImage MermaidFlowRenderer::snapshot(QSize cardPixels) const {
    const bool card = !cardPixels.isEmpty();
    const int nodeHeight = card ? cardHeight : exportHeight;
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "RL" || direction_ == "BT";
    const int count = static_cast<int>(labels_.size());
    const QPoint stride = horizontal ? QPoint(nodeWidth + gap, 0) : QPoint(0, nodeHeight + gap);
    const auto extent = stride * (count - 1);
    const QSize size(extent.x() + nodeWidth + 2 * margin, extent.y() + nodeHeight + 2 * margin);
    QImage image(card ? cardPixels : size * 2, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.scale(qreal(image.width()) / size.width(), qreal(image.height()) / size.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor ink("#333333");
    painter.setPen(Qt::NoPen);
    painter.setBrush(ink);
    for (int i = 0; i + 1 < count; ++i) {
        painter.save();
        painter.translate(QPointF(margin + nodeWidth / 2., margin + nodeHeight / 2.) + stride * i);
        if (!horizontal) painter.rotate(90);
        painter.translate((horizontal ? nodeWidth : nodeHeight) / 2., 0);
        if (reverse) {
            painter.translate(gap, 0);
            painter.rotate(180);
        }
        painter.fillRect(QRectF(0, -.5, 32, 1), ink);
        painter.drawPolygon(QPolygonF{{25.5, -6.39}, {36, 0}, {25.5, 6.39}});
        painter.restore();
    }
    const auto shadow = nodeShadow(nodeHeight);
    painter.setFont(labelFont(card));
    for (int i = 0; i < count; ++i) {
        const auto pos = stride * i;
        painter.drawImage(QRectF(pos, QSizeF(shadow.size()) / 2), shadow);
        const QRectF rect(pos + QPoint(margin, margin), QSizeF(nodeWidth, nodeHeight));
        painter.setBrush(QColor("#ECECFF"));
        painter.setPen(QColor("#9370DB"));
        painter.drawRect(rect);
        painter.setPen(ink);
        const auto &label = labels_[reverse ? count - 1 - i : i];
        const qreal width = QFontMetricsF(painter.font()).horizontalAdvance(label);
        painter.drawText(rect.center() + QPointF(-width / 2, card ? 5. : 7.5), label);
    }
    return image;
}
