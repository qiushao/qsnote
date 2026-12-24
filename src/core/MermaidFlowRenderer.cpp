#include "MermaidFlowRenderer.h"

#include <QFontInfo>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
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

MermaidFlowRenderer::MermaidFlowRenderer(const QString &source, Target target, qreal readingScale) : target_(target) {
    // Accept a chain or one level of branches from a single root.
    // Reject the whole block on any unconsumed syntax, including reserved keywords.
    static const QRegularExpression header(R"(^(?:graph|flowchart)[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression node(R"(^([A-Z])(?:\[([\p{L}\p{N}]+(?: [\p{L}\p{N}]+)*)\])?$)");
    const auto lines = source.trimmed().split('\n');
    direction_ = header.match(lines.first().trimmed()).captured(1);
    if (direction_.isEmpty()) return;
    QStringList labels;
    QSet<QString> seen;
    QString root;
    QString last;
    const QFontMetricsF metrics(labelFont());
    for (int i = 1; i < lines.size(); ++i) {
        const auto parts = lines[i].split("-->");
        if (i > 1) {
            const auto from = parts.first().trimmed();
            if (i == 2 && labels.size() == 2 && from == root) fork_ = true;
            if (fork_) {
                if (parts.size() != 2 || from != root || labels.size() >= 4) return;
            } else if (parts.size() < 2 || from != last) return;
        }
        for (int j = i == 1 ? 0 : 1; j < parts.size(); ++j) {
            const auto match = node.match(parts[j].trimmed());
            if (!match.hasMatch()) return;
            last = match.captured(1);
            if (root.isEmpty()) root = last;
            if (seen.contains(last)) return;
            seen.insert(last);
            const auto label = match.capturedLength(2) > 0 ? match.captured(2) : last;
            if (metrics.horizontalAdvance(label) > nodeWidth - 24) return;
            labels.append(label);
        }
    }
    labels_ = labels;
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "BT" || direction_ == "RL";
    qreal extent = margin;
    qreal maxHeight = 0;
    for (const auto &label : labels_) {
        qreal height = target == Target::Card ? cardHeight : exportHeight;
        if (target == Target::Reading) {
            // SVG snaps ascent and descent independently. Multi-character CJK
            // labels use whole-device-pixel font sizes in the reference views.
            const bool fallback = label.size() > 1 && std::any_of(label.cbegin(), label.cend(), [](QChar ch) { return ch.unicode() > 255; });
            const qreal scale = fallback ? qCeil(16 * readingScale) / 16. : readingScale;
            height = 24 + (qRound(metrics.ascent() * scale) + qRound(metrics.descent() * scale)) / readingScale;
        }
        maxHeight = qMax(maxHeight, height);
        nodes_.append(QRectF(horizontal ? extent : margin, horizontal ? margin : extent, nodeWidth, height));
        extent += (horizontal ? nodeWidth : height) + gap;
    }
    if (fork_) {
        auto &rootRect = nodes_.first();
        qreal cross = margin;
        qreal deepest = 0;
        for (int i = 1; i < nodes_.size(); ++i) {
            auto &leaf = nodes_[i];
            if (horizontal) leaf.moveTopLeft({rootRect.right() + gap, cross});
            else leaf.moveTopLeft({cross, rootRect.bottom() + gap});
            cross += (horizontal ? leaf.height() : nodeWidth) + gap;
            deepest = qMax(deepest, leaf.bottom());
        }
        cross += margin - gap;
        if (horizontal) rootRect.moveCenter({rootRect.center().x(), cross / 2});
        else rootRect.moveCenter({cross / 2, rootRect.center().y()});
        size_ = horizontal ? QSizeF(nodes_.last().right() + margin, cross) : QSizeF(cross, deepest + margin);
        if (reverse) {
            for (auto &rect : nodes_) {
                if (horizontal) rect.moveLeft(size_.width() - rect.right());
                else rect.moveTop(size_.height() - rect.bottom());
            }
        }
        return;
    }
    size_ = QSizeF(horizontal ? extent - gap + margin : nodeWidth + 2 * margin,
                   horizontal ? maxHeight + 2 * margin : extent - gap + margin);
    for (auto &rect : nodes_) {
        if (horizontal) rect.moveCenter({rect.center().x(), size_.height() / 2});
        if (reverse) rect.moveCenter(QPointF(size_.width(), size_.height()) - rect.center());
    }
}

QImage MermaidFlowRenderer::snapshot(QSize pixels, int start, int end) const {
    const bool card = target_ == Target::Card;
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "RL" || direction_ == "BT";
    const int count = static_cast<int>(labels_.size());
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    if (card) {
        painter.scale(qreal(image.width()) / size_.width(), qreal(image.height()) / size_.height());
    } else {
        // The SVG viewBox stays centered when the canvas rounds up to whole CSS pixels.
        painter.translate(0, image.height() / 2. - size_.height());
        painter.scale(2, 2);
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor ink("#333333");
    const auto shadow = nodeShadow(card ? cardHeight : exportHeight);
    painter.setFont(labelFont(card));
    const QFontMetricsF metrics(painter.font());
    for (int i = 1; i < count; ++i) {
        const auto &from = nodes_[fork_ ? 0 : i - 1];
        painter.save();
        painter.translate(from.center());
        // Draw along the local x axis. The y axis follows the order of children.
        if (!horizontal) {
            painter.rotate(90);
            painter.scale(1, -1);
        }
        if (reverse) painter.scale(-1, 1);
        painter.translate((horizontal ? nodeWidth : from.height()) / 2., 0);
        const qreal span = horizontal ? from.height() : nodeWidth;
        // Mermaid distributes the ports along the edge with 10 px inset at both ends.
        const qreal port = fork_ ? (span - 20) * (qreal(i) / count - .5) : 0;
        const qreal endY = horizontal ? nodes_[i].center().y() - from.center().y() : nodes_[i].center().x() - from.center().x();
        QPainterPath shaft(QPointF(0, port));
        if (!qFuzzyIsNull(port - endY)) {
            const qreal bend = std::copysign(10. / std::sqrt(2.), port);
            const qreal mid = gap / 2.;
            shaft.lineTo(mid - std::abs(bend), port);
            shaft.quadTo(mid, port, mid, port + bend);
            shaft.lineTo(mid, endY - bend);
            shaft.quadTo(mid, endY, mid + std::abs(bend), endY);
        }
        shaft.lineTo(32, endY);
        painter.strokePath(shaft, QPen(ink));
        painter.translate(0, endY);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawPolygon(QPolygonF{{25.5, -6.39}, {36, 0}, {25.5, 6.39}});
        painter.restore();
    }
    int offset = 0;
    for (int i = 0; i < count; ++i) {
        const auto &rect = nodes_[i];
        painter.drawImage(rect.adjusted(-margin, -margin, margin, margin), shadow);
        painter.setBrush(QColor("#ECECFF"));
        painter.setPen(QColor("#9370DB"));
        painter.drawRect(rect);
        painter.setPen(ink);
        const auto &label = labels_[i];
        const auto origin = rect.center() + QPointF(-metrics.horizontalAdvance(label) / 2, card ? 5. : 28. - rect.height() / 2);
        const int length = static_cast<int>(label.size());
        if (start < end && start < offset + length && end > offset) {
            const auto left = metrics.horizontalAdvance(label, qMax(0, start - offset));
            const auto right = metrics.horizontalAdvance(label, qMin(length, end - offset));
            const qreal top = rect.top() + qRound(rect.height()) / 2. - qRound(metrics.ascent() / 2.);
            painter.fillRect(QRectF(origin.x() + left, top, right - left, rect.height() - 24), QColor("#2f8bff"));
        }
        offset += length;
        painter.drawText(origin, label);
    }
    return image;
}
