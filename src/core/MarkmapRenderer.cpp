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
struct RawSpan {
    QString text;
    QString link;
    bool bold = false;
    bool italic = false;
    bool code = false;
    bool strike = false;
};

QString sanitizeLinkUrl(QString raw) {
    raw = raw.trimmed();
    if (raw.isEmpty()) return {};
    if (raw.startsWith('<') && raw.endsWith('>') && raw.size() >= 2) {
        raw = raw.mid(1, raw.size() - 2).trimmed();
    } else {
        const auto space = raw.indexOf(QLatin1Char(' '));
        if (space > 0) raw = raw.left(space).trimmed();
    }
    const auto lower = raw.toLower();
    if (lower.startsWith("javascript:") || lower.startsWith("vbscript:") || lower.startsWith("data:")) return {};
    return raw;
}

bool isWordChar(QChar ch) {
    return ch.isLetterOrNumber();
}

void appendSpan(QList<RawSpan> &out, const QString &text, const QString &link, bool bold, bool italic, bool code, bool strike) {
    if (text.isEmpty()) return;
    if (!out.isEmpty()) {
        auto &last = out.last();
        if (last.link == link && last.bold == bold && last.italic == italic && last.code == code && last.strike == strike && !code) {
            last.text += text;
            return;
        }
    }
    out.append(RawSpan{text, link, bold, italic, code, strike});
}

void appendInlineStyles(const QString &input, const QString &link, QList<RawSpan> &out) {
    const int n = static_cast<int>(input.size());
    int i = 0;
    QString plain;
    auto flushPlain = [&] {
        if (!plain.isEmpty()) {
            appendSpan(out, plain, link, false, false, false, false);
            plain.clear();
        }
    };
    while (i < n) {
        const QChar ch = input.at(i);
        if (ch == QLatin1Char('\\') && i + 1 < n) {
            const QChar next = input.at(i + 1);
            if (QStringLiteral("\\`*_{}[]()#+-.!~").contains(next)) {
                plain.append(next);
                i += 2;
                continue;
            }
        }
        if (ch == QLatin1Char('`')) {
            int ticks = 1;
            while (i + ticks < n && input.at(i + ticks) == QLatin1Char('`')) ++ticks;
            const QString delim(ticks, QLatin1Char('`'));
            const int close = static_cast<int>(input.indexOf(delim, i + ticks));
            if (close > i + ticks) {
                flushPlain();
                auto content = input.mid(i + ticks, close - (i + ticks));
                if (content.size() >= 2 && content.startsWith(' ') && content.endsWith(' ') && !content.trimmed().isEmpty()) {
                    content = content.mid(1, content.size() - 2);
                }
                appendSpan(out, content, link, false, false, true, false);
                i = close + ticks;
                continue;
            }
        }
        if (ch == QLatin1Char('~') && i + 1 < n && input.at(i + 1) == QLatin1Char('~')) {
            const int close = static_cast<int>(input.indexOf(QStringLiteral("~~"), i + 2));
            if (close > i + 2) {
                flushPlain();
                appendSpan(out, input.mid(i + 2, close - (i + 2)), link, false, false, false, true);
                i = close + 2;
                continue;
            }
        }
        if (ch == QLatin1Char('*') || ch == QLatin1Char('_')) {
            const bool underscore = (ch == QLatin1Char('_'));
            int count = 1;
            while (count < 3 && i + count < n && input.at(i + count) == ch) ++count;
            const bool validOpen = (!underscore || i == 0 || !isWordChar(input.at(i - 1)))
                && (i + count < n && !input.at(i + count).isSpace());
            if (validOpen) {
                const QString delim(count, ch);
                int search = i + count;
                int close = -1;
                while (search < n) {
                    const int pos = static_cast<int>(input.indexOf(delim, search));
                    if (pos < 0) break;
                    const bool validClose = (pos > i + count)
                        && !input.at(pos - 1).isSpace()
                        && (!underscore || pos + count >= n || !isWordChar(input.at(pos + count)));
                    if (validClose) {
                        close = pos;
                        break;
                    }
                    search = pos + 1;
                }
                if (close > i + count) {
                    flushPlain();
                    const bool bold = (count >= 2);
                    const bool italic = (count == 1 || count == 3);
                    appendSpan(out, input.mid(i + count, close - (i + count)), link, bold, italic, false, false);
                    i = close + count;
                    continue;
                }
            }
        }
        plain.append(ch);
        ++i;
    }
    flushPlain();
}

QList<RawSpan> parseInlineSpans(const QString &raw) {
    QList<RawSpan> spans;
    const int n = static_cast<int>(raw.size());
    int i = 0;
    int segmentStart = 0;
    while (i < n) {
        if (raw.at(i) == QLatin1Char('\\') && i + 1 < n) {
            i += 2;
            continue;
        }
        if (raw.at(i) == QLatin1Char('`')) {
            int ticks = 1;
            while (i + ticks < n && raw.at(i + ticks) == QLatin1Char('`')) ++ticks;
            const int close = static_cast<int>(raw.indexOf(QString(ticks, QLatin1Char('`')), i + ticks));
            if (close > i + ticks) {
                i = close + ticks;
                continue;
            }
        }
        if (raw.at(i) == QLatin1Char('[')) {
            int closeBracket = -1;
            int depth = 1;
            for (int k = i + 1; k < n; ++k) {
                if (raw.at(k) == QLatin1Char('\\') && k + 1 < n) { ++k; continue; }
                if (raw.at(k) == QLatin1Char('[')) ++depth;
                else if (raw.at(k) == QLatin1Char(']')) {
                    --depth;
                    if (depth == 0) { closeBracket = k; break; }
                }
            }
            if (closeBracket > i + 1 && closeBracket + 1 < n && raw.at(closeBracket + 1) == QLatin1Char('(')) {
                int closeParen = -1;
                int pDepth = 1;
                for (int k = closeBracket + 2; k < n; ++k) {
                    if (raw.at(k) == QLatin1Char('\\') && k + 1 < n) { ++k; continue; }
                    if (raw.at(k) == QLatin1Char('(')) ++pDepth;
                    else if (raw.at(k) == QLatin1Char(')')) {
                        --pDepth;
                        if (pDepth == 0) { closeParen = k; break; }
                    }
                }
                if (closeParen > closeBracket + 2) {
                    const auto url = sanitizeLinkUrl(raw.mid(closeBracket + 2, closeParen - (closeBracket + 2)));
                    if (!url.isEmpty()) {
                        if (i > segmentStart) appendInlineStyles(raw.mid(segmentStart, i - segmentStart), {}, spans);
                        appendInlineStyles(raw.mid(i + 1, closeBracket - (i + 1)), url, spans);
                        i = closeParen + 1;
                        segmentStart = i;
                        continue;
                    }
                }
            }
        }
        ++i;
    }
    if (segmentStart < n) appendInlineStyles(raw.mid(segmentStart), {}, spans);

    // Collapse internal whitespace runs while keeping inter-span boundary spaces.
    static const QRegularExpression wsRun(QStringLiteral("\\s+"));
    for (auto &span : spans) {
        if (!span.code) span.text.replace(wsRun, QStringLiteral(" "));
    }
    while (!spans.isEmpty() && !spans.first().code) {
        while (spans.first().text.startsWith(QLatin1Char(' '))) spans.first().text.remove(0, 1);
        if (spans.first().text.isEmpty()) spans.removeFirst();
        else break;
    }
    while (!spans.isEmpty() && !spans.last().code) {
        while (spans.last().text.endsWith(QLatin1Char(' '))) spans.last().text.chop(1);
        if (spans.last().text.isEmpty()) spans.removeLast();
        else break;
    }
    return spans;
}
}

// Convert the tree, leaving the authored fence and its line numbers untouched.
QString MarkmapRenderer::fromMermaid(const QString &source) {
    const auto text = source.trimmed();
    if (!text.startsWith("mindmap")) return {};
    const auto lines = text.split('\n');
    if (lines.first().trimmed() != "mindmap") return {};
    static const QRegularExpression shape(
        R"(^[\p{L}\p{N}_-]*(?:\(\((.+)\)\)|\[(.+)\]|\((.+)\)|\{\{(.+)\}\}|\)\)(.+)\(\(|\)(.+)\()$)");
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
        if (label.isEmpty() || label.contains('<') || label.contains('>') || indents.size() > 66) return {};
        const auto prefix = result.isEmpty() ? QStringLiteral("# ") : QString(2 * (indents.size() - 2), ' ') + "- ";
        result.append(prefix + label);
    }
    return result.join('\n');
}

QFont MarkmapRenderer::Span::font(int size) const {
    QFont font(code ? QStringLiteral("monospace") : QStringLiteral("Arial"));
    if (code) font.setStyleHint(QFont::Monospace);
    font.setPixelSize(size);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setBold(bold);
    font.setItalic(italic);
    return font;
}

MarkmapRenderer::MarkmapRenderer(const QString &source) {
    QString body = source;
    body.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    body.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    int initialExpandLevel = -1;
    if (body.startsWith(QStringLiteral("---\n"))) {
        const int endFm = static_cast<int>(body.indexOf(QStringLiteral("\n---\n"), 3));
        const int endFmEof = (endFm < 0 && body.endsWith(QStringLiteral("\n---"))) ? static_cast<int>(body.size()) - 4 : endFm;
        if (endFmEof >= 3) {
            const auto fmLines = body.mid(4, endFmEof - 4).split(QLatin1Char('\n'));
            static const QRegularExpression themeRe(R"(^\s*theme\s*:\s*['"]?(cards|classic)['"]?\s*$)");
            static const QRegularExpression expandRe(R"(^\s*initialExpandLevel\s*:\s*(-?\d+)\s*$)");
            for (const auto &fmLine : fmLines) {
                if (const auto m = themeRe.match(fmLine); m.hasMatch()) cards_ = (m.captured(1) == QStringLiteral("cards"));
                if (const auto m = expandRe.match(fmLine); m.hasMatch()) initialExpandLevel = m.captured(1).toInt();
            }
            body = endFm >= 0 ? body.mid(endFm + 5) : QString();
        }
    }

    static const QRegularExpression headingRe(R"(^(#{1,6})\s+(.+)$)");
    static const QRegularExpression bulletRe(R"(^([ \t]*)(?:[-+*]|\d+[.)])\s+(.+)$)");
    nodes_.append(Node{});
    QList<int> headings{0};
    QList<int> bullets;
    QList<int> bulletIndents;
    QList<int> depths{0};
    int firstLevel = 0;

    for (const auto &rawLine : body.split(QLatin1Char('\n'))) {
        const auto trimmed = rawLine.trimmed();
        if (trimmed.isEmpty() || (trimmed.startsWith(QStringLiteral("<!--")) && trimmed.endsWith(QStringLiteral("-->")))) continue;
        int level = 0;
        int indentWidth = 0;
        QString labelText;
        if (const auto hm = headingRe.match(rawLine); hm.hasMatch()) {
            level = static_cast<int>(hm.capturedLength(1));
            labelText = hm.captured(2);
        } else if (const auto bm = bulletRe.match(rawLine); bm.hasMatch()) {
            for (const QChar ch : bm.captured(1)) indentWidth += (ch == QLatin1Char('\t') ? 2 : 1);
            labelText = bm.captured(2);
        } else {
            nodes_.clear();
            return;
        }
        if (nodes_.size() == 1) firstLevel = level;
        int parent = 0;
        if (level > 0) {
            while (headings.size() < level) headings.append(headings.last());
            headings.resize(level);
            bullets.clear();
            bulletIndents.clear();
            parent = headings.last();
        } else {
            while (!bulletIndents.isEmpty() && indentWidth <= bulletIndents.last()) {
                bulletIndents.removeLast();
                bullets.removeLast();
            }
            if (bullets.size() > 64) {
                nodes_.clear();
                return;
            }
            parent = bullets.isEmpty() ? headings.last() : bullets.last();
        }
        const auto parsedSpans = parseInlineSpans(labelText);
        if (parsedSpans.isEmpty()) {
            nodes_.clear();
            return;
        }
        const int index = static_cast<int>(nodes_.size());
        nodes_[parent].children.append(index);
        nodes_.append(Node{});
        depths.append(depths[parent] + 1);
        auto &node = nodes_.last();
        for (const auto &rs : parsedSpans) {
            node.spans.append(Span{rs.text, rs.link, rs.bold, rs.italic, rs.code, rs.strike, 0, 0});
            node.label += rs.text;
        }
        if (level > 0) {
            headings.append(index);
        } else {
            bullets.append(index);
            bulletIndents.append(indentWidth);
        }
    }
    if (nodes_.size() == 1) {
        nodes_.clear();
        return;
    }
    if (firstLevel == 1 && nodes_.first().children.size() == 1) root_ = 1;
    if (initialExpandLevel >= 0) {
        const int baseDepth = depths[root_];
        for (int i = root_; i < nodes_.size(); ++i) {
            if (!nodes_[i].children.isEmpty() && depths[i] - baseDepth >= initialExpandLevel) {
                nodes_[i].folded = true;
            }
        }
    }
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
        qreal textWidth = 0;
        for (auto &span : node.spans) {
            span.x = textWidth;
            const QFontMetricsF metrics(span.font(span.code ? 224 : 256));
            span.width = metrics.horizontalAdvance(span.text) / 16.0 + (span.code ? 8.0 : 0.0);
            textWidth += span.width;
        }
        node.rect = QRectF(node.rect.left(), -height / 2, inset.left() + inset.right() + textWidth, height);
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

QString MarkmapRenderer::linkAt(QPointF point) const {
    point = (point - origin_) / scale_;
    for (int i = root_; i < nodes_.size(); ++i) {
        const auto &node = nodes_[i];
        if (!node.visible) continue;
        const auto textRect = node.rect.marginsRemoved(padding());
        if (!textRect.contains(point)) continue;
        const qreal localX = point.x() - textRect.left();
        for (const auto &span : node.spans) {
            if (!span.link.isEmpty() && localX >= span.x && localX <= span.x + span.width) return span.link;
        }
    }
    return {};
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
        if (node.visible) text += node.label;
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
        const auto textRect = node.rect.marginsRemoved(padding());
        if (start < end && start < offset + node.label.size() && end > offset) {
            painter.fillRect(textRect, QColor("#add6ff"));
        }
        offset += static_cast<int>(node.label.size());
        const auto ink = cards_ ? QColor(0x22, 0x22, 0x22) : QColor(0x33, 0x33, 0x33);
        const QColor linkColor(0, 151, 230);
        for (const auto &span : node.spans) {
            const qreal sx = textRect.left() + span.x;
            if (span.code) {
                painter.save();
                painter.setPen(Qt::NoPen);
                painter.setBrush(cards_ ? QColor(0xec, 0xee, 0xf2) : QColor(0xf0, 0xf2, 0xf5));
                painter.drawRoundedRect(QRectF(sx + 1, textRect.top() + 1, span.width - 2, textRect.height() - 2), 3, 3);
                painter.restore();
                painter.setFont(span.font(14));
                painter.setPen(!span.link.isEmpty() ? linkColor : QColor(0xb5, 0x2a, 0x4a));
                painter.drawText(QPointF(sx + 4, textRect.top() + 15.0), span.text);
            } else {
                painter.setFont(span.font(16));
                painter.setPen(!span.link.isEmpty() ? linkColor : ink);
                painter.drawText(QPointF(sx, textRect.top() + 15.6), span.text);
            }
            if (span.strike) {
                painter.setPen(QPen(!span.link.isEmpty() ? linkColor : ink, 1.0));
                const qreal strikeY = textRect.top() + 10.5;
                painter.drawLine(QPointF(sx, strikeY), QPointF(sx + span.width, strikeY));
            }
        }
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
