#include "MarkmapRenderer.h"

#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace {
// Classic and cards themes and sibling IDs from @markmap/core and @markmap/render 1.1.1.
// MIT, copyright (c) 2020 Gerald. See resources/web/vendor/markmap/LICENSES.txt.
quint32 labelHash(const QString &text) {
    quint32 hash = 2166136261U;
    for (const auto ch : text) hash = (hash ^ ch.unicode()) * 16777619U;
    return hash;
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

// Convert the tree, leaving the authored fence and its line numbers untouched.
// Unknown directives or ambiguous indentation keep the original Mermaid path.
QString MarkmapRenderer::fromMermaid(const QString &source) {
    const auto text = source.trimmed();
    if (!text.startsWith("mindmap")) return {};
    const auto lines = text.split('\n');
    if (lines.first().trimmed() != "mindmap") return {};
    static const QRegularExpression shape(
        R"(^[\p{L}\p{N}_-]*(?:\(\((.+)\)\)|\[(.+)\]|\((.+)\)|\{\{(.+)\}\}|\)\)(.+)\(\(|\)(.+)\()$)");
    static const QRegularExpression labelText(R"(^[\p{L}\p{M}\p{N}\p{S} ,，。！？、：()（）.:!?&*/-]+$)");
    QList<int> indents;
    QStringList result;
    for (int i = 1; i < lines.size(); ++i) {
        auto label = lines[i].trimmed();
        if (label.isEmpty() || label.startsWith("%%")) continue;
        // Shape decorations have no counterpart in the Markmap theme.
        if (!result.isEmpty() && (label.startsWith(":::") || (label.startsWith("::icon(") && label.endsWith(')')))) continue;
        const int indent = static_cast<int>(lines[i].indexOf(label));
        while (!indents.isEmpty() && indent < indents.last()) indents.removeLast();
        if (indents.isEmpty() && !result.isEmpty()) return {};
        if (indents.isEmpty() || indent > indents.last()) indents.append(indent);
        if (indents.size() == 1 && !result.isEmpty()) return {};
        const auto match = shape.match(label);
        if (match.hasMatch()) {
            label = match.captured(match.lastCapturedIndex()).trimmed();
            if (label.size() >= 2 && label.startsWith('"') && label.endsWith('"')) label = label.mid(1, label.size() - 2);
        } else if (label.contains('(') || label.contains(')')) return {};
        if (!labelText.match(label).hasMatch() || label.contains('<') || label.contains('>') || indents.size() > 66) return {};
        const auto prefix = result.isEmpty() ? QStringLiteral("# ") : QString(2 * (indents.size() - 2), ' ') + "- ";
        result.append(prefix + label);
    }
    return result.join('\n');
}

QFont MarkmapRenderer::Node::font(int size) const {
    QFont font("Arial");
    font.setPixelSize(size);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setBold(style == Bold);
    font.setItalic(style == Italic);
    return font;
}

MarkmapRenderer::MarkmapRenderer(const QString &source) {
    // Accept a standalone theme setting, ATX headings and two-space nested bullets.
    static const QRegularExpression theme(R"(^---\nmarkmap:\n  theme: (cards|classic)\n---\n)");
    const auto options = theme.match(source);
    cards_ = options.captured(1) == "cards";
    static const QRegularExpression entry(
        R"(^(?:(#{1,6})|((?:  )*)[-+*]) (.+)$)");
    static const QRegularExpression emphasis(R"(^(\*{1,2})(.+)\1$)");
    static const QRegularExpression text(R"(^[\p{L}\p{N}][\p{L}\p{M}\p{N} ,，。！？、：()（）-]*$)");
    static const QRegularExpression link(R"(^\[([^\]]+)\]\(https?://[a-zA-Z0-9._/-]+\)$)");
    nodes_.append(Node{});
    QList<int> headings{0};
    QList<int> bullets;
    int firstLevel = 0;
    for (const auto &line : source.mid(options.capturedLength()).split('\n')) {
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
        auto &node = nodes_.last();
        auto label = match.captured(3);
        if (label.startsWith('*')) {
            const auto styled = emphasis.match(label);
            node.style = styled.capturedLength(1) == 2 ? Node::Bold : Node::Italic;
            label = styled.captured(2);
        } else if (label.startsWith('[')) {
            // Static snapshots only. Interactive links require the original SVG hit targets.
            node.style = Node::Link;
            hasLinks_ = true;
            label = link.match(label).captured(1);
        }
        if (!text.match(label).hasMatch() || (node.style != Node::Plain && label.endsWith(' '))) {
            nodes_.clear();
            return;
        }
        node.label = label.trimmed();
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

QPointF MarkmapRenderer::anchor(const Node &node) const {
    return {node.rect.right(), cards_ ? node.rect.center().y() : node.rect.bottom() + node.stroke / 2};
}

void MarkmapRenderer::layout() {
    static constexpr QRgb palette[] = {0x1f77b4, 0xff7f0e, 0x2ca02c, 0xd62728, 0x9467bd,
                                       0x8c564b, 0xe377c2, 0x7f7f7f, 0xbcbd22, 0x17becf};
    // Measure at higher precision to retain the fractional advances used by Canvas.
    QList<QString> ids(nodes_.size());
    ids[root_] = "root";
    const auto inset = padding();
    const qreal height = 20 + inset.top() + inset.bottom();
    nodes_[root_].stroke = cards_ ? 2.5 : 4;
    for (int index = root_; index < nodes_.size(); ++index) {
        auto &node = nodes_[index];
        node.color = QColor::fromRgb(palette[labelHash(ids[index]) % 10]);
        const QFontMetricsF metrics(node.font(256));
        node.rect = QRectF(node.rect.left(), -height / 2, inset.left() + inset.right() + metrics.horizontalAdvance(node.label.simplified()) / 16, height);
        QHash<QString, int> counts;
        for (int i = 0; i < node.children.size(); ++i) {
            const int child = node.children[i];
            const auto &label = nodes_[child].label;
            const int ordinal = counts[label]++;
            auto key = ids[index] + QChar::Null + label;
            if (ordinal) key += QChar::Null + QString::number(ordinal);
            ids[child] = QString::number(labelHash(key), 36).rightJustified(7, '0');
            nodes_[child].visible = node.visible && !node.folded;
            nodes_[child].stroke = cards_ ? 1.5 : (node.stroke + 1) / 2;
            nodes_[child].rect.moveLeft(node.rect.right() + 80);
        }
    }
    // Nodes are in document order, so a reverse pass visits children first.
    QList<Contour> contours(nodes_.size());
    for (int index = static_cast<int>(nodes_.size()) - 1; index >= root_; --index) {
        const auto &node = nodes_[index];
        auto &children = contours[index];
        if (!node.visible) continue;
        for (int i = 0; !node.folded && i < node.children.size(); ++i) {
            const int child = node.children[i];
            auto &next = contours[child];

            // Separate overlapping contours by 5 px for siblings, 10 px for cousins.
            qreal offset = 0;
            int a = 0;
            int b = 0;
            while (a < children.bottom.size() && b < next.top.size()) {
                const auto &above = children.bottom[a];
                const auto &below = next.top[b];
                const qreal gap = above.y - below.y + height + (a || b ? 10 : 5);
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
        if (!node.visible) continue;
        for (const int child : node.children) nodes_[child].rect.translate(0, node.rect.center().y());
        const auto half = node.stroke / 2;
        const qreal right = node.children.isEmpty() ? half : (cards_ ? 5.75 : 6.75);
        bounds_ |= node.rect.adjusted(-half, cards_ ? -half : 0, right, cards_ ? half : half + right);
    }
}

void MarkmapRenderer::fit(QSizeF size) {
    scale_ = std::clamp(qMin((size.width() - 40) / bounds_.width(), (size.height() - 40) / bounds_.height()), .1, 2.);
    origin_ = QPointF(size.width(), size.height()) / 2 - bounds_.center() * scale_;
}

int MarkmapRenderer::toggleAt(QPointF point) const {
    point = (point - origin_) / scale_;
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        if (node.visible && !node.children.isEmpty() && QLineF(point, anchor(node)).length() <= 10) return i;
    }
    return -1;
}

void MarkmapRenderer::toggle(int index, bool subtree) {
    const auto fixed = anchor(nodes_[index]);
    const bool folded = !nodes_[index].folded;
    QList<int> pending{index};
    while (!pending.isEmpty()) {
        auto &node = nodes_[pending.takeLast()];
        node.folded = folded;
        if (subtree) pending.append(node.children);
    }
    layout();
    // Keep the clicked toggle pinned while siblings move.
    origin_ += (fixed - anchor(nodes_[index])) * scale_;
}

MarkmapRenderer MarkmapRenderer::transitionFrom(const MarkmapRenderer &before, int index, qreal progress) const {
    auto frame = *this;
    const auto pivot = anchor(nodes_[index]);
    const auto shift = pivot - before.anchor(before.nodes_[index]);
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &old = before.nodes_[i];
        auto &node = frame.nodes_[i];
        if (!old.visible && !node.visible) continue;
        // A disappearing or entering branch meets the fixed toggle at its left end.
        const auto collapsed = pivot - QPointF(0, cards_ ? node.rect.height() / 2 : node.rect.height() + node.stroke / 2);
        const auto from = old.visible ? old.rect.topLeft() + shift : collapsed;
        const auto to = node.visible ? node.rect.topLeft() : collapsed;
        node.rect.moveTopLeft(from + (to - from) * progress);
        if (old.visible != node.visible) node.opacity = node.visible ? progress : 1 - progress;
        node.visible = true;
    }
    return frame;
}

QString MarkmapRenderer::visibleText() const {
    QString text;
    for (const auto &node : nodes_) {
        if (node.visible) text += node.label.simplified();
    }
    return text;
}

void MarkmapRenderer::paintView(QPainter &painter, const QRectF &box, int start, int end) const {
    painter.save();
    painter.setClipRect(box, Qt::IntersectClip);
    painter.translate(box.topLeft() + origin_);
    painter.scale(scale_, scale_);
    paint(painter, start, end);
    painter.restore();
}

void MarkmapRenderer::paint(QPainter &painter, int start, int end) const {
    painter.setBrush(Qt::NoBrush);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        if (!node.visible) continue;
        for (const int child : node.children) {
            const auto &target = nodes_[child];
            if (!target.visible) continue;
            painter.setOpacity(target.opacity);
            const auto from = anchor(node);
            const QPointF to(target.rect.left(), anchor(target).y());
            const qreal mid = (from.x() + to.x()) / 2;
            QPainterPath path(from);
            path.cubicTo(mid, from.y(), mid, to.y(), to.x(), to.y());
            painter.setPen(QPen(target.color, target.stroke, Qt::SolidLine, Qt::FlatCap));
            painter.drawPath(path);
        }
    }
    int offset = 0;
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        if (!node.visible) continue;
        painter.setOpacity(node.opacity);
        if (cards_ && node.opacity < 1) {
            painter.save();
            const auto center = node.rect.center();
            const auto scale = .6 + .4 * node.opacity;
            painter.translate(center);
            painter.scale(scale, scale);
            painter.translate(-center);
        }
        const auto point = anchor(node);
        painter.setPen(QPen(node.color, node.stroke, Qt::SolidLine, Qt::FlatCap));
        if (cards_) {
            painter.setBrush(Qt::white);
            painter.drawRoundedRect(node.rect, 8, 8);
        } else {
            painter.drawLine(QPointF(node.rect.left(), point.y()), point);
        }
        if (!node.children.isEmpty()) {
            painter.setPen(QPen(node.color, 1.5));
            painter.setBrush(node.folded ? node.color : QColor(Qt::white));
            const qreal radius = cards_ ? 5 : 6;
            painter.drawEllipse(point, radius, radius);
        }
        const auto label = node.label.simplified();
        const auto textRect = node.rect.marginsRemoved(padding());
        if (start < end && start < offset + label.size() && end > offset) {
            painter.fillRect(textRect, QColor("#add6ff"));
        }
        offset += static_cast<int>(label.size());
        painter.setFont(node.font(16));
        const auto ink = cards_ ? QColor(0x22, 0x22, 0x22) : QColor(0x33, 0x33, 0x33);
        painter.setPen(node.style == Node::Link ? QColor(0, 151, 230) : ink);
        painter.drawText(textRect.topLeft() + QPointF(0, 15.6), label);
        if (cards_ && node.opacity < 1) painter.restore();
    }
}

QSizeF MarkmapRenderer::viewSize() const {
    return {std::round(bounds_.width() * 100) / 100 + 40, std::round(bounds_.height() * 100) / 100 + 40};
}

QImage MarkmapRenderer::snapshot(QSize pixels) const {
    const auto view = bounds_.adjusted(-20, -20, 20, 20);
    const bool card = !pixels.isEmpty();
    if (!card) pixels = QSize(qCeil(viewSize().width()), qCeil(viewSize().height())) * 2;
    const int limit = QImageReader::allocationLimit();
    if (limit > 0 && qint64(pixels.width()) * pixels.height() * 4 > qint64(limit) * 1048576) return {};
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return {};
    const qreal scale = qMin(image.width() / view.width(), image.height() / view.height());
    image.fill(cards_ ? QColor(0xf6, 0xf7, 0xf9) : QColor(Qt::white));
    if (cards_ && !card) {
        // SVG export centers the view in a rounded canvas. One axis can have
        // transparent margins. Use the canvas's 8-bit premultiplied edge coverage.
        const auto gap = QSizeF(image.size()) - view.size() * scale;
        const bool rows = gap.height() > gap.width();
        const auto margin = qMax(gap.width(), gap.height()) / 2;
        for (int i = 0; i < margin; ++i) {
            const int alpha = qRound(qMax(0., 1 + i - margin) * 255);
            const auto channel = [alpha](int c) { return c * (alpha + 1) / 256; };
            const QRgb pixel = qRgba(channel(246), channel(247), channel(249), alpha);
            for (int j = 0; j < (rows ? image.width() : image.height()); ++j) {
                image.setPixel(rows ? j : i, rows ? i : j, pixel);
                image.setPixel(rows ? j : image.width() - 1 - i, rows ? image.height() - 1 - i : j, pixel);
            }
        }
    }
    QPainter painter(&image);
    painter.translate(image.width() / 2.0, image.height() / 2.0);
    // Inplace canvas draws the SVG at its original aspect ratio before scaling to integer pixels.
    if (cards_ && card) painter.scale(image.width() / view.width(), image.height() / view.height());
    else painter.scale(scale, scale);
    painter.translate(-view.center());
    paint(painter);
    return image;
}
