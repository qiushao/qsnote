#include "MarkmapRenderer.h"

#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <cmath>

namespace {
// Classic theme and sibling IDs from @markmap/core and @markmap/render 1.1.1.
// MIT, copyright (c) 2020 Gerald. See resources/web/vendor/markmap/LICENSES.txt.
quint32 labelHash(const QString &text) {
    quint32 hash = 2166136261U;
    for (const auto ch : text) hash = (hash ^ ch.unicode()) * 16777619U;
    return hash;
}

QFont labelFont(int size) {
    QFont font("Arial");
    font.setPixelSize(size);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

// Each step covers the horizontal interval up to 'end', including the level gap.
struct Step {
    qreal end;
    qreal y;
    int sibling;
};
struct Contour {
    QList<Step> top;
    QList<Step> bottom;
};

void appendTail(QList<Step> &line, const QList<Step> &other) {
    for (const auto &step : other) {
        if (line.isEmpty() || step.end > line.last().end) line.append(step);
    }
}
}

MarkmapRenderer::MarkmapRenderer(const QString &source) {
    // Only accept unambiguous ATX headings and plain, two-space nested bullets.
    // Markmap-specific options, notes, rich text and directives need the web parser.
    static const QRegularExpression entry(
        R"(^(?:(#{1,6})|((?:  )*)[-+*]) ([\p{L}\p{N}][\p{L}\p{M}\p{N} ,，。！？、：()（）-]*)$)");
    nodes_.append(Node{});
    QList<int> headings{0};
    QList<int> bullets;
    int firstLevel = 0;
    for (const auto &line : source.split('\n')) {
        if (line.trimmed().isEmpty()) continue;
        const auto match = entry.match(line);
        const int level = static_cast<int>(match.capturedLength(1));
        const int indent = static_cast<int>(match.capturedLength(2) / 2);
        if (!match.hasMatch() || (!level && (indent > bullets.size() || indent > 64))) {
            nodes_.clear();
            return;
        }
        if (nodes_.size() == 1) firstLevel = level;
        if (level) {
            while (headings.size() < level) headings.append(headings.last());
            headings.resize(level);
            bullets.clear();
        } else {
            bullets.resize(indent);
        }
        int parent = bullets.isEmpty() ? headings.last() : bullets.last();
        const int index = static_cast<int>(nodes_.size());
        nodes_[parent].children.append(index);
        nodes_.append(Node{});
        nodes_.last().label = match.captured(3).trimmed();
        if (level) headings.append(index);
        else bullets.append(index);
    }
    if (nodes_.size() == 1) {
        nodes_.clear();
        return;
    }
    if (firstLevel == 1 && nodes_.first().children.size() == 1) root_ = 1;
    layout();
    const int limit = QImageReader::allocationLimit();
    if (limit > 0 && (bounds_.width() + 41) * (bounds_.height() + 41) * 16 > limit * 1048576.0) nodes_.clear();
}

void MarkmapRenderer::layout() {
    static constexpr QRgb palette[] = {0x1f77b4, 0xff7f0e, 0x2ca02c, 0xd62728, 0x9467bd,
                                       0x8c564b, 0xe377c2, 0x7f7f7f, 0xbcbd22, 0x17becf};
    // Measure at higher precision to retain the fractional advances used by Canvas.
    const QFontMetricsF metrics(labelFont(256));
    QList<QString> ids(nodes_.size());
    ids[root_] = "root";
    nodes_[root_].stroke = 4;
    for (int index = root_; index < nodes_.size(); ++index) {
        auto &node = nodes_[index];
        node.color = QColor::fromRgb(palette[labelHash(ids[index]) % 10]);
        node.rect = QRectF(node.rect.left(), -10, 16 + metrics.horizontalAdvance(node.label.simplified()) / 16, 20);
        QHash<QString, int> counts;
        for (int i = 0; i < node.children.size(); ++i) {
            const int child = node.children[i];
            const auto &label = nodes_[child].label;
            const int ordinal = counts[label]++;
            auto key = ids[index] + QChar::Null + label;
            if (ordinal) key += QChar::Null + QString::number(ordinal);
            ids[child] = QString::number(labelHash(key), 36).rightJustified(7, '0');
            nodes_[child].stroke = (node.stroke + 1) / 2;
            nodes_[child].rect.moveLeft(node.rect.right() + 80);
        }
    }
    // Nodes are in document order, so a reverse pass visits children first.
    QList<Contour> contours(nodes_.size());
    for (int index = static_cast<int>(nodes_.size()) - 1; index >= root_; --index) {
        const auto &node = nodes_[index];
        auto &children = contours[index];
        for (int i = 0; i < node.children.size(); ++i) {
            const int child = node.children[i];
            auto &next = contours[child];

            // Separate overlapping contours by 5 px for siblings, 10 px for cousins.
            qreal offset = 0;
            int a = 0;
            int b = 0;
            while (a < children.bottom.size() && b < next.top.size()) {
                const auto &above = children.bottom[a];
                const auto &below = next.top[b];
                const qreal gap = above.y - below.y + (a || b ? 30 : 25);
                if (gap > offset) {
                    // Share extra space across any shorter intervening subtrees.
                    for (int j = above.sibling + 1; j < i; ++j) {
                        nodes_[node.children[j]].rect.translate(0, (gap - offset) * (j - above.sibling) / (i - above.sibling));
                    }
                    offset = gap;
                }
                if (above.end <= below.end) ++a;
                if (below.end <= above.end) ++b;
            }
            nodes_[child].rect.translate(0, offset);
            for (auto *line : {&next.top, &next.bottom}) {
                for (auto &step : *line) {
                    step.y += offset;
                    step.sibling = i;
                }
            }
            appendTail(children.top, next.top);
            appendTail(next.bottom, children.bottom);
            children.bottom = std::move(next.bottom);
        }
        const qreal middle = children.bottom.isEmpty() ? 0 : children.bottom.first().y / 2;
        for (const int child : node.children) nodes_[child].rect.translate(0, -middle);
        for (auto *line : {&children.top, &children.bottom}) {
            for (auto &step : *line) step.y -= middle;
            line->prepend({node.rect.right() + 80, 0, 0});
        }
    }
    bounds_ = {};
    // Resolve relative offsets in parent-first order. Include the stroke and toggle.
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        for (const int child : node.children) nodes_[child].rect.translate(0, node.rect.center().y());
        const qreal radius = node.children.isEmpty() ? node.stroke / 2 : 6.75;
        bounds_ |= node.rect.adjusted(-node.stroke / 2, 0, radius, node.stroke / 2 + radius);
    }
}

void MarkmapRenderer::paint(QPainter &painter) const {
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(labelFont(16));
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        for (const int child : node.children) {
            const auto &target = nodes_[child];
            const auto start = node.anchor();
            const QPointF end(target.rect.left(), target.anchor().y());
            const qreal mid = (start.x() + end.x()) / 2;
            QPainterPath path(start);
            path.cubicTo(mid, start.y(), mid, end.y(), end.x(), end.y());
            painter.setPen(QPen(target.color, target.stroke, Qt::SolidLine, Qt::FlatCap));
            painter.drawPath(path);
        }
    }
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        const auto end = node.anchor();
        painter.setPen(QPen(node.color, node.stroke, Qt::SolidLine, Qt::FlatCap));
        painter.drawLine(QPointF(node.rect.left(), end.y()), end);
        if (!node.children.isEmpty()) {
            painter.setPen(QPen(node.color, 1.5));
            painter.setBrush(Qt::white);
            painter.drawEllipse(end, 6, 6);
        }
        painter.setPen(QColor(0x33, 0x33, 0x33));
        painter.drawText(node.rect.topLeft() + QPointF(8, 15.6), node.label.simplified());
    }
}

QSizeF MarkmapRenderer::viewSize() const {
    return {std::round(bounds_.width() * 100) / 100 + 40, std::round(bounds_.height() * 100) / 100 + 40};
}

QImage MarkmapRenderer::snapshot(QSize pixels) const {
    const auto view = bounds_.adjusted(-20, -20, 20, 20);
    if (pixels.isEmpty()) pixels = QSize(qCeil(viewSize().width()), qCeil(viewSize().height())) * 2;
    const int limit = QImageReader::allocationLimit();
    if (limit > 0 && qint64(pixels.width()) * pixels.height() * 4 > qint64(limit) * 1048576) return {};
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return {};
    image.fill(Qt::white);
    QPainter painter(&image);
    const qreal scale = qMin(image.width() / view.width(), image.height() / view.height());
    painter.translate(image.width() / 2.0, image.height() / 2.0);
    painter.scale(scale, scale);
    painter.translate(-view.center());
    paint(painter);
    return image;
}
