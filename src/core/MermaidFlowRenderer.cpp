#include "MermaidFlowRenderer.h"

#include <QFontInfo>
#include <QHash>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QQueue>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
QFont labelFont(bool card = false, bool bold = false, bool italic = false) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(16);
    font.setBold(bold);
    font.setItalic(italic);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

constexpr int nodeWidth = 152;
constexpr qreal wrapWidth = 120;
constexpr int cardHeight = 48;
constexpr int exportHeight = 41;
constexpr qreal svgLineStep = 17.6;
constexpr int gap = 40;
constexpr int margin = 12;

QPainterPath roundedPolygonPath(const QList<QPointF> &pts, qreal radius) {
    QPainterPath path;
    const int n = static_cast<int>(pts.size());
    if (n < 3) return path;
    for (int i = 0; i < n; ++i) {
        const QPointF &prev = pts[(i + n - 1) % n];
        const QPointF &curr = pts[i];
        const QPointF &next = pts[(i + 1) % n];
        const QPointF v1 = prev - curr;
        const QPointF v2 = next - curr;
        const qreal len1 = std::hypot(v1.x(), v1.y());
        const qreal len2 = std::hypot(v2.x(), v2.y());
        const qreal r = qMin(radius, qMin(len1, len2) * 0.35);
        const QPointF p1 = len1 > 1e-4 ? curr + v1 * (r / len1) : curr;
        const QPointF p2 = len2 > 1e-4 ? curr + v2 * (r / len2) : curr;
        if (i == 0) path.moveTo(p1);
        else path.lineTo(p1);
        path.quadTo(curr, p2);
    }
    path.closeSubpath();
    return path;
}

void paintSoftShadow(QPainter &painter, const QPainterPath &shape) {
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(15, 23, 42, 10));
    painter.drawPath(shape.translated(0.0, 2.5));
    painter.setBrush(QColor(15, 23, 42, 16));
    painter.drawPath(shape.translated(0.0, 1.2));
    painter.restore();
}

QBrush defaultNodeFillBrush(const QRectF &rect) {
    QLinearGradient grad(rect.topLeft(), rect.bottomLeft());
    grad.setColorAt(0.0, QColor("#faf9ff"));
    grad.setColorAt(1.0, QColor("#eeecff"));
    return grad;
}

void drawArrowHead(QPainter &painter, const QPointF &tip, const QPointF &from, const QColor &color, qreal size = 9.0) {
    const qreal dx = tip.x() - from.x();
    const qreal dy = tip.y() - from.y();
    const qreal len = std::hypot(dx, dy);
    if (len < 1e-4) return;
    const qreal ux = dx / len;
    const qreal uy = dy / len;
    const QPointF base = tip - QPointF(ux * size, uy * size);
    const QPointF notch = tip - QPointF(ux * (size * 0.78), uy * (size * 0.78));
    const QPointF perp(-uy * (size * 0.44), ux * (size * 0.44));
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPolygon(QPolygonF{tip, base + perp, notch, base - perp});
    painter.restore();
}
}

MermaidFlowRenderer::MermaidFlowRenderer(const QString &source, Target target, qreal readingScale) : target_(target) {
    if (parseSimple(source, readingScale)) return;
    fork_ = false;
    join_ = false;
    cycle_ = false;
    diamondIndex_ = -1;
    direction_.clear();
    edgeLabels_.clear();
    edgeBoxes_.clear();
    labels_.clear();
    nodes_.clear();
    size_ = {};
    if (parseStateDiagram(source) || parseGeneral(source)) {
        general_ = true;
        layoutGeneralGraph();
    }
}

bool MermaidFlowRenderer::parseSimple(const QString &source, qreal readingScale) {
    // Accept a chain, a two-node cycle with optional exit or one level of branches from a single root.
    // Reject the whole block on any unconsumed syntax, including reserved keywords.
    static const QRegularExpression header(R"(^(?:graph|flowchart)[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression node(R"(^([A-Z])(?:\[([^\[\]\n]+)\]|\{([\p{L}\p{N}]+(?: [\p{L}\p{N}]+)*[?？]?)\})?$)");
    static const QRegularExpression edge(R"(^\|([\p{L}\p{N}]+)\|\s*)");
    static const QRegularExpression tokenRe(R"(([ ]*)(?:<(\/?)(b|strong|i|em)>|([\p{L}\p{N}]+)))", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tagRe(R"(^<(\/?)(b|strong|i|em)>$)", QRegularExpression::CaseInsensitiveOption);
    const auto lines = source.trimmed().split('\n');
    direction_ = header.match(lines.first().trimmed()).captured(1);
    if (direction_.isEmpty()) return false;
    QList<QList<Line>> labels;
    QStringList ids;
    const bool isCard = target_ == Target::Card;
    const QFontMetricsF metrics(labelFont(isCard));
    auto isCjk = [](const QString &word) {
        return std::all_of(word.cbegin(), word.cend(), [](QChar ch) { return ch.unicode() >= 0x4E00 && ch.unicode() <= 0x9FFF; });
    };
    auto wrapLabel = [&](const QString &raw, bool diamond) -> QList<Line> {
        if (diamond) {
            return metrics.horizontalAdvance(raw) <= wrapWidth ? QList<Line>{{{raw, false, false}}} : QList<Line>{};
        }
        QString content = raw;
        if (content.size() >= 2 && content.startsWith('"') && content.endsWith('"')) {
            content = content.mid(1, content.size() - 2);
        }
        if (content.contains('"')) return {};
        struct Token {
            QString raw;
            bool isTag = false;
            bool closing = false;
            bool isBold = false;
            bool bold = false;
            bool italic = false;
        };
        QList<Token> tokens;
        QStringList tagStack;
        bool bold = false;
        bool italic = false;
        bool hasTag = false;
        bool hasWord = false;
        bool sawSpaceSinceWord = false;
        qsizetype pos = 0;
        while (pos < content.size()) {
            const auto m = tokenRe.match(content, pos, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (!m.hasMatch()) {
                if (content.mid(pos).trimmed().isEmpty()) break;
                return {};
            }
            pos = m.capturedEnd();
            const bool spaceBefore = !m.captured(1).isEmpty();
            if (spaceBefore) sawSpaceSinceWord = true;
            if (!m.captured(2).isNull() || !m.captured(3).isNull()) {
                hasTag = true;
                const bool closing = !m.captured(2).isEmpty();
                const QString tagName = m.captured(3).toLower();
                const bool isBoldTag = tagName == "b" || tagName == "strong";
                if (!closing) {
                    if (isBoldTag ? bold : italic) return {};
                    tagStack.append(tagName);
                    (isBoldTag ? bold : italic) = true;
                } else {
                    if (tagStack.isEmpty() || tagStack.last() != tagName) return {};
                    tagStack.removeLast();
                    (isBoldTag ? bold : italic) = false;
                }
                tokens.append({m.captured(0).trimmed(), true, closing, isBoldTag, bold, italic});
            } else {
                const QString word = m.captured(4);
                // Reject adjacent tag-separated words without whitespace, where HTML and SVG differ.
                if (hasWord && !sawSpaceSinceWord) return {};
                if (!hasTag && (m.captured(1).size() > 1 || (!hasWord && spaceBefore))) return {};
                hasWord = true;
                sawSpaceSinceWord = false;
                tokens.append({word, false, false, false, bold, italic});
            }
        }
        if (!hasWord || !tagStack.isEmpty()) return {};
        if (!hasTag && content.endsWith(' ')) return {};
        if (isCard) {
            // HTML cards render real <b>/<strong>/<i>/<em> elements with styled metrics and collapsed spaces.
            QList<Line> wrapped;
            Line current;
            qreal currentWidth = 0;
            auto spanWidth = [](const Span &s) { return QFontMetricsF(labelFont(true, s.bold, s.italic)).horizontalAdvance(s.text); };
            auto finishLine = [&](bool trailingSpace) {
                if (current.isEmpty()) return;
                if (trailingSpace) current.last().text += ' ';
                wrapped.append(current);
                current.clear();
                currentWidth = 0;
            };
            for (const auto &tok : tokens) {
                if (tok.isTag) continue;
                const Span candidate{(current.isEmpty() ? QString() : QStringLiteral(" ")) + tok.raw, tok.bold, tok.italic};
                const qreal w = spanWidth(candidate);
                if (currentWidth + w <= wrapWidth) {
                    current.append(candidate);
                    currentWidth += w;
                    continue;
                }
                if (!current.isEmpty()) finishLine(true);
                const Span solo{tok.raw, tok.bold, tok.italic};
                const qreal soloWidth = spanWidth(solo);
                if (soloWidth <= wrapWidth) {
                    current.append(solo);
                    currentWidth = soloWidth;
                    continue;
                }
                if (!isCjk(tok.raw)) return {};
                const QFontMetricsF styledMetrics(labelFont(true, tok.bold, tok.italic));
                QString chunk;
                for (const QChar ch : tok.raw) {
                    if (!chunk.isEmpty() && styledMetrics.horizontalAdvance(chunk + ch) > wrapWidth) {
                        wrapped.append({{chunk, tok.bold, tok.italic}});
                        chunk.clear();
                    }
                    chunk += ch;
                }
                if (!chunk.isEmpty()) {
                    current.append({chunk, tok.bold, tok.italic});
                    currentWidth = styledMetrics.horizontalAdvance(chunk);
                }
            }
            finishLine(false);
            return wrapped;
        }
        // SVG export and reading wrap raw tokens (including tag literals) with normal metrics,
        // then qsnoteMermaidLabels strips tag tokens while preserving empty rows.
        QList<QStringList> rawRows;
        QStringList currentRaw;
        QString currentText;
        for (const auto &tok : tokens) {
            const QString candidate = currentText.isEmpty() ? tok.raw : currentText + ' ' + tok.raw;
            if (metrics.horizontalAdvance(candidate) <= wrapWidth) {
                currentRaw.append(tok.raw);
                currentText = candidate;
                continue;
            }
            if (!currentRaw.isEmpty()) {
                rawRows.append(currentRaw);
                currentRaw.clear();
                currentText.clear();
            }
            if (metrics.horizontalAdvance(tok.raw) <= wrapWidth) {
                currentRaw.append(tok.raw);
                currentText = tok.raw;
                continue;
            }
            if (tok.isTag || !isCjk(tok.raw)) return {};
            QString chunk;
            for (const QChar ch : tok.raw) {
                if (!chunk.isEmpty() && metrics.horizontalAdvance(chunk + ch) > wrapWidth) {
                    rawRows.append({chunk});
                    chunk.clear();
                }
                chunk += ch;
            }
            if (!chunk.isEmpty()) {
                currentRaw.append(chunk);
                currentText = chunk;
            }
        }
        if (!currentRaw.isEmpty()) rawRows.append(currentRaw);
        QList<Line> wrapped;
        bool curBold = false;
        bool curItalic = false;
        for (const auto &row : rawRows) {
            Line styledRow;
            bool firstWord = true;
            for (const auto &item : row) {
                const auto tm = tagRe.match(item);
                if (tm.hasMatch()) {
                    const bool closing = !tm.captured(1).isEmpty();
                    const QString name = tm.captured(2).toLower();
                    if (name == "b" || name == "strong") curBold = !closing;
                    else curItalic = !closing;
                    continue;
                }
                const QString text = firstWord ? item : ' ' + item;
                firstWord = false;
                if (!styledRow.isEmpty() && styledRow.last().bold == curBold && styledRow.last().italic == curItalic) {
                    styledRow.last().text += text;
                } else {
                    styledRow.append({text, curBold, curItalic});
                }
            }
            wrapped.append(styledRow);
        }
        return wrapped;
    };
    bool firstLabelled = false;
    for (int i = 1; i < lines.size(); ++i) {
        const auto parts = lines[i].split("-->");
        bool retryEdge = false;
        if (i > 1) {
            const auto from = parts.first().trimmed();
            if (i == 2 && ids.size() == 2 && from == ids.first()) fork_ = true;
            if (fork_) {
                if (parts.size() != 2) return false;
                // A -> B, A -> C, B -> D, C -> D. The last edge reuses D.
                if (join_) {
                    if (from != ids[2] || parts.last().trimmed() != ids.last()) return false;
                    continue;
                }
                if (i == 3 && lines.size() == 5 && from == ids[1]) join_ = true;
                else if (from != ids.first() || ids.size() >= 4) return false;
            } else if (ids.size() == 3 && from == ids[1]) {
                // A -> B, B -> C, B -> A. Only the two outgoing edges of B may have labels.
                if (firstLabelled || i != lines.size() - 1 || parts.size() != 2) return false;
                retryEdge = true;
            } else if (parts.size() < 2 || from != ids.last()) return false;
        }
        for (int j = i == 1 ? 0 : 1; j < parts.size(); ++j) {
            auto part = parts[j].trimmed();
            if (j > 0 && part.startsWith('|')) {
                const auto annotation = edge.match(part);
                if (!annotation.hasMatch() || metrics.horizontalAdvance(annotation.captured(1)) > wrapWidth) return false;
                if (ids.size() == 1) firstLabelled = true;
                edgeLabels_.append(annotation.captured(1));
                part.remove(0, annotation.capturedLength());
            }
            if (retryEdge && part != ids.first()) return false;
            const auto match = node.match(part);
            if (!match.hasMatch()) return false;
            const auto id = match.captured(1);
            const bool isDiamond = match.capturedLength(3) > 0;
            if (isDiamond) {
                if (ids.size() > 1 || diamondIndex_ >= 0) return false;
                diamondIndex_ = static_cast<int>(ids.size());
            }
            if (ids.contains(id)) {
                if (fork_ || (!retryEdge && ids.size() != 2) || id != ids.first() || match.lastCapturedIndex() != 1
                    || i != lines.size() - 1 || j != parts.size() - 1) return false;
                cycle_ = true;
                continue;
            }
            ids.append(id);
            const auto wrapped = wrapLabel(match.captured(match.lastCapturedIndex()), isDiamond);
            if (wrapped.isEmpty()) return false;
            labels.append(wrapped);
        }
    }
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "BT" || direction_ == "RL";
    const bool retry = cycle_ && labels.size() == 3;
    if (retry || diamondIndex_ >= 0 || !edgeLabels_.isEmpty()) {
        // A partly labelled fork puts its children on different ranks.
        if (horizontal || (!fork_ && !retry) || labels.size() != 3 || (!edgeLabels_.isEmpty() && edgeLabels_.size() != 2)) return false;
        if (diamondIndex_ >= 0 && diamondIndex_ != (retry ? 1 : 0)) return false;
    }
    labels_ = labels;
    auto lineHeight = [&](const QString &label) -> qreal {
        if (target_ != Target::Reading) return exportHeight - 24;
        // SVG snaps ascent and descent independently. Multi-character CJK
        // labels use whole-device-pixel font sizes in the reference views.
        const bool fallback = label.size() > 1 && std::any_of(label.cbegin(), label.cend(), [](QChar ch) { return ch.unicode() > 255; });
        const qreal scale = fallback ? qCeil(16 * readingScale) / 16. : readingScale;
        return (qRound(metrics.ascent() * scale) + qRound(metrics.descent() * scale)) / readingScale;
    };
    qreal extent = margin;
    qreal maxHeight = 0;
    for (const auto &nodeLines : labels) {
        QString plain;
        for (const auto &row : nodeLines) {
            for (const auto &span : row) plain += span.text;
        }
        const auto extra = static_cast<qreal>(nodeLines.size() - 1);
        const qreal height = target_ == Target::Card
            ? cardHeight + extra * 24.
            : lineHeight(plain) + extra * svgLineStep + 24;
        maxHeight = qMax(maxHeight, height);
        nodes_.append(QRectF(horizontal ? extent : margin, horizontal ? margin : extent, nodeWidth, height));
        extent += (horizontal ? nodeWidth : height) + gap;
    }
    if (diamondIndex_ >= 0) {
        auto &diamond = nodes_[diamondIndex_];
        const qreal side = diamond.height() + 126;
        diamond.setSize({side, side});
    }
    qreal labelRank = 0;
    for (const auto &text : edgeLabels_) {
        edgeBoxes_.append(QRectF(0, 0, metrics.horizontalAdvance(text) + 14, lineHeight(text) + 8));
        labelRank = qMax(labelRank, edgeBoxes_.last().height() + gap);
    }
    if (retry) {
        const auto &middle = nodes_[1];
        const qreal axis = margin + middle.width() / 2;
        qreal top = margin;
        for (auto &rect : nodes_) {
            rect.moveTopLeft({axis - rect.width() / 2, top});
            top = rect.bottom() + gap + labelRank;
        }
        size_ = QSizeF(middle.width() + 2 * margin, nodes_.last().bottom() + margin);
        if (!edgeBoxes_.isEmpty()) {
            const qreal sharedLane = (qMin(nodes_.first().width(), middle.width()) - 20) / 6.;
            edgeBoxes_[0].moveCenter({axis, (middle.bottom() + nodes_.last().top()) / 2});
            edgeBoxes_[1].moveCenter({axis + sharedLane, (nodes_.first().bottom() + middle.top()) / 2});
        }
    } else if (fork_) {
        auto &rootRect = nodes_.first();
        qreal cross = margin;
        qreal deepest = 0;
        const int lastBranch = static_cast<int>(nodes_.size()) - (join_ ? 2 : 1);
        for (int i = 1; i <= lastBranch; ++i) {
            auto &leaf = nodes_[i];
            if (horizontal) leaf.moveTopLeft({rootRect.right() + gap, cross});
            else leaf.moveTopLeft({cross, rootRect.bottom() + gap + labelRank});
            cross += (horizontal ? leaf.height() : nodeWidth) + gap;
            deepest = qMax(deepest, leaf.bottom());
        }
        cross += margin - gap;
        const qreal centerY = (nodes_[1 + (lastBranch - 1) / 2].center().y() + nodes_[1 + lastBranch / 2].center().y()) / 2;
        if (horizontal) {
            if (centerY - rootRect.height() / 2 < margin || centerY + rootRect.height() / 2 > cross - margin) {
                labels_.clear();
                return false;
            }
            rootRect.moveCenter({rootRect.center().x(), centerY});
        } else {
            rootRect.moveCenter({cross / 2, rootRect.center().y()});
            if (!edgeBoxes_.isEmpty()) {
                const int limit = join_ ? static_cast<int>(nodes_.size()) - 1 : static_cast<int>(nodes_.size());
                for (int i = 1; i <= lastBranch && i - 1 < edgeBoxes_.size(); ++i) {
                    const qreal startPort = (rootRect.width() - 20) * (qreal(i) / limit - .5);
                    const qreal x0 = rootRect.center().x() + startPort;
                    const qreal y0 = rootRect.bottom() - (diamondIndex_ == 0 ? std::abs(startPort) : 0.);
                    const qreal x1 = nodes_[i].center().x();
                    const qreal y1 = nodes_[i].top();
                    edgeBoxes_[i - 1].moveCenter({(x0 + x1) / 2.0, (y0 + y1) / 2.0});
                }
            }
        }
        if (join_) {
            if (!horizontal) {
                const qreal midY = (rootRect.bottom() + gap + deepest) / 2;
                for (int i = 1; i <= lastBranch; ++i) nodes_[i].moveCenter({nodes_[i].center().x(), midY});
            }
            auto &end = nodes_.last();
            if (horizontal) {
                if (centerY - end.height() / 2 < margin || centerY + end.height() / 2 > cross - margin) {
                    labels_.clear();
                    return false;
                }
                end.moveCenter({nodes_[lastBranch].right() + gap + end.width() / 2, centerY});
            } else {
                end.moveTopLeft({rootRect.left(), deepest + gap});
            }
            deepest = end.bottom();
        }
        size_ = horizontal ? QSizeF(nodes_.last().right() + margin, cross) : QSizeF(cross, deepest + margin);
    }
    if (retry || fork_) {
        if (reverse) {
            for (auto &rect : nodes_) {
                if (horizontal) rect.moveLeft(size_.width() - rect.right());
                else rect.moveTop(size_.height() - rect.bottom());
            }
            for (auto &box : edgeBoxes_) box.moveTop(size_.height() - box.bottom());
        }
        return true;
    }
    size_ = QSizeF(horizontal ? extent - gap + margin : nodeWidth + 2 * margin,
                   horizontal ? maxHeight + 2 * margin : extent - gap + margin);
    for (auto &rect : nodes_) {
        if (horizontal) rect.moveCenter({rect.center().x(), size_.height() / 2});
        if (reverse) rect.moveCenter(QPointF(size_.width(), size_.height()) - rect.center());
    }
    return true;
}

QString MermaidFlowRenderer::visibleText() const {
    if (general_) {
        QString text;
        for (const auto &sg : subgraphs_) text += sg.title;
        for (const auto &edge : graphEdges_) text += edge.label;
        for (const auto &node : graphNodes_) {
            for (const auto &row : node.lines) {
                for (const auto &span : row) text += span.text;
            }
        }
        return text;
    }
    QString text = edgeLabels_.join(QString());
    for (const auto &nodeLines : labels_) {
        for (const auto &row : nodeLines) {
            for (const auto &span : row) text += span.text;
        }
    }
    return text;
}

void MermaidFlowRenderer::paint(QPainter &painter, const QRectF &box, int start, int end) const {
    if (!isValid() || size_.width() <= 0 || size_.height() <= 0 || box.isEmpty()) return;
    painter.save();
    painter.translate(box.topLeft());
    painter.scale(box.width() / size_.width(), box.height() / size_.height());
    if (general_) paintGeneral(painter, start, end);
    else paintSimple(painter, start, end);
    painter.restore();
}

QImage MermaidFlowRenderer::snapshot(QSize pixels, int start, int end) const {
    if (!isValid()) return {};
    const bool card = target_ == Target::Card;
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    if (card) {
        paint(painter, QRectF(QPointF(0, 0), QSizeF(image.size())), start, end);
    } else {
        const QRectF targetRect(0.0, image.height() / 2.0 - size_.height(), size_.width() * 2.0, size_.height() * 2.0);
        paint(painter, targetRect, start, end);
    }
    return image;
}

void MermaidFlowRenderer::paintSimple(QPainter &painter, int start, int end) const {
    const bool card = target_ == Target::Card;
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "RL" || direction_ == "BT";
    const int count = static_cast<int>(labels_.size());
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    const QColor ink("#2c3340");
    const QColor edgeColor("#475569");
    const QColor borderColor("#8b7ad8");
    painter.setFont(labelFont(card));
    const QFontMetricsF metrics(painter.font());
    auto drawEdge = [&](int source, int target, qreal startPort, qreal endPort) {
        const auto &from = nodes_[source];
        const auto &to = nodes_[target];
        const bool backward = source > target;
        painter.save();
        painter.translate(from.center());
        // Draw along the local x axis. The y axis follows the order of children.
        if (!horizontal) {
            painter.rotate(90);
            painter.scale(1, -1);
        }
        if (reverse != backward) painter.scale(-1, 1);
        painter.translate((horizontal ? nodeWidth : from.height()) / 2., 0);
        const auto delta = to.center() - from.center();
        const qreal endY = endPort + (horizontal ? delta.y() : delta.x());
        const qreal length = std::abs(horizontal ? delta.x() : delta.y()) - (horizontal ? nodeWidth : (from.height() + to.height()) / 2);
        const qreal startX = source == diamondIndex_ ? -std::abs(startPort) : 0.;
        const qreal tip = length + (target == diamondIndex_ ? std::abs(endPort) : 0.);
        const qreal shaftEnd = tip - 7.5;
        QPainterPath shaft(QPointF(startX, startPort));
        if (!qFuzzyIsNull(endY - startPort)) {
            const qreal midX = (startX + shaftEnd) / 2.0;
            shaft.cubicTo(midX, startPort, midX, endY, shaftEnd, endY);
        } else {
            shaft.lineTo(shaftEnd, endY);
        }
        painter.setPen(QPen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(shaft);
        drawArrowHead(painter, QPointF(tip, endY), QPointF(shaftEnd - 1.0, endY), edgeColor, 9.0);
        painter.restore();
    };
    const int limit = join_ ? count - 1 : count;
    for (int i = 1; i < limit; ++i) {
        auto port = [&](const QRectF &box) {
            return ((horizontal ? box.height() : box.width()) - 20) * (qreal(i) / limit - .5);
        };
        if (cycle_ && i == 1) {
            const qreal lane = ((horizontal ? nodes_.first().height() : nodeWidth) - 20) / 6.;
            const qreal other = ((horizontal ? nodes_[1].height() : nodes_[1].width()) - 20) / 6.;
            const qreal shared = qMin(lane, other);
            drawEdge(0, 1, -shared, -shared);
            drawEdge(1, 0, shared, shared);
        } else if (fork_) drawEdge(0, i, port(nodes_.first()), 0);
        else drawEdge(i - 1, i, 0, 0);
        if (join_) drawEdge(i, count - 1, 0, port(nodes_.last()));
    }
    int offset = 0;
    auto drawLine = [&](const Line &row, const QRectF &rect, qreal baseline, qreal lineTop, qreal height, bool edge) {
        qreal totalWidth = 0;
        for (const auto &span : row) {
            const QFontMetricsF spanMetrics(labelFont(card, span.bold, span.italic));
            totalWidth += spanMetrics.horizontalAdvance(span.text);
        }
        qreal x = rect.center().x() - totalWidth / 2;
        qreal y = rect.center().y() + baseline;
        for (const auto &span : row) {
            const QFont font = labelFont(card, span.bold, span.italic);
            const QFontMetricsF spanMetrics(font);
            const int length = static_cast<int>(span.text.size());
            if (start < end && start < offset + length && end > offset) {
                const auto left = spanMetrics.horizontalAdvance(span.text, qMax(0, start - offset));
                const auto right = spanMetrics.horizontalAdvance(span.text, qMin(length, end - offset));
                painter.fillRect(QRectF(x + left, lineTop, right - left, height), QColor(edge ? "#1571e2" : "#2f8bff"));
            }
            offset += length;
            painter.setFont(font);
            painter.setPen(ink);
            painter.drawText(QPointF(x, y), span.text);
            x += spanMetrics.horizontalAdvance(span.text);
        }
    };
    for (int i = 0; i < edgeLabels_.size(); ++i) {
        const auto &box = edgeBoxes_[i];
        painter.save();
        painter.setPen(QPen(QColor(203, 213, 225, 190), 1.0));
        painter.setBrush(QColor(255, 255, 255, 238));
        painter.drawRoundedRect(box, 6.0, 6.0);
        painter.restore();
        const qreal edgeBaseline = (metrics.ascent() - metrics.descent()) / 2.0;
        drawLine({{edgeLabels_[i], false, false}}, box, edgeBaseline, box.top() + 2, box.height() - 4, true);
    }
    for (int i = 0; i < count; ++i) {
        const auto &rect = nodes_[i];
        const bool diamond = diamondIndex_ == i;
        QPainterPath shape;
        if (diamond) {
            shape = roundedPolygonPath({
                {rect.center().x(), rect.top()},
                {rect.right(), rect.center().y()},
                {rect.center().x(), rect.bottom()},
                {rect.left(), rect.center().y()}
            }, 4.5);
        } else {
            shape.addRoundedRect(rect, 6.0, 6.0);
        }
        paintSoftShadow(painter, shape);
        painter.save();
        painter.setBrush(defaultNodeFillBrush(rect));
        painter.setPen(QPen(borderColor, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(shape);
        painter.restore();
        const auto &lines = labels_[i];
        const int lineCount = static_cast<int>(lines.size());
        const qreal step = card ? 24. : svgLineStep;
        const qreal textHeight = rect.height() - (diamond ? 150 : 24);
        const qreal singleHeight = textHeight - (lineCount - 1) * step;
        const qreal centerBaseline = (metrics.ascent() - metrics.descent()) / 2.0;
        for (int k = 0; k < lineCount; ++k) {
            const qreal baseline = centerBaseline + (k - (lineCount - 1) / 2.0) * step;
            const qreal lineTop = rect.center().y() + baseline - metrics.ascent();
            const qreal highlightHeight = qMax(singleHeight, metrics.height());
            drawLine(lines[k], rect, baseline, lineTop, highlightHeight, false);
        }
    }
}

namespace {
struct StyleSpec {
    QColor fill;
    QColor stroke;
    QColor textColor;
    qreal strokeWidth = 0;
};

QColor parseCssColor(QString value) {
    value = value.trimmed();
    if (value.isEmpty()) return {};
    if (value.startsWith('#') && value.size() == 4) {
        value = QStringLiteral("#") + value[1] + value[1] + value[2] + value[2] + value[3] + value[3];
    }
    const QColor c(value);
    return c.isValid() ? c : QColor();
}

StyleSpec parseStyleProps(const QString &raw) {
    StyleSpec spec;
    for (const auto &part : raw.split(',', Qt::SkipEmptyParts)) {
        const auto colon = part.indexOf(':');
        if (colon <= 0) continue;
        const auto key = part.left(colon).trimmed().toLower();
        const auto val = part.mid(colon + 1).trimmed();
        if (key == "fill") spec.fill = parseCssColor(val);
        else if (key == "stroke") spec.stroke = parseCssColor(val);
        else if (key == "color") spec.textColor = parseCssColor(val);
        else if (key == "stroke-width") {
            QString num = val;
            if (num.endsWith("px", Qt::CaseInsensitive)) num.chop(2);
            bool ok = false;
            const qreal w = num.toDouble(&ok);
            if (ok && w > 0) spec.strokeWidth = qBound(0.5, w, 6.0);
        }
    }
    return spec;
}

QString unquoteLabel(QString raw) {
    raw = raw.trimmed();
    if (raw.size() >= 2 && ((raw.startsWith('"') && raw.endsWith('"')) || (raw.startsWith('\'') && raw.endsWith('\'')))) {
        raw = raw.mid(1, raw.size() - 2);
    }
    raw.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    raw.replace(QRegularExpression(QStringLiteral(R"(<br\s*/?>)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral("\n"));
    return raw;
}

QPointF shapeBoundaryPoint(const QRectF &rect, const QPointF &target, bool isDiamond, bool isCircle) {
    const QPointF c = rect.center();
    const qreal dx = target.x() - c.x();
    const qreal dy = target.y() - c.y();
    if (qFuzzyIsNull(dx) && qFuzzyIsNull(dy)) return c;
    const qreal rx = rect.width() / 2.0;
    const qreal ry = rect.height() / 2.0;
    if (isCircle) {
        const qreal len = std::hypot(dx / qMax(1.0, rx), dy / qMax(1.0, ry));
        return c + QPointF(dx / len, dy / len);
    }
    if (isDiamond) {
        const qreal t = 1.0 / (std::abs(dx) / qMax(1.0, rx) + std::abs(dy) / qMax(1.0, ry));
        return c + QPointF(dx * t, dy * t);
    }
    const qreal tx = qFuzzyIsNull(dx) ? 1e9 : rx / std::abs(dx);
    const qreal ty = qFuzzyIsNull(dy) ? 1e9 : ry / std::abs(dy);
    const qreal t = qMin(tx, ty);
    return c + QPointF(dx * t, dy * t);
}
} // namespace

bool MermaidFlowRenderer::parseStateDiagram(const QString &source) {
    QString normalized = source;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace('\r', '\n');
    const auto lines = normalized.trimmed().split('\n');
    if (lines.isEmpty()) return false;
    const auto first = lines.first().trimmed();
    if (first != "stateDiagram" && first != "stateDiagram-v2") return false;

    stateDiagram_ = true;
    direction_ = QStringLiteral("TD");
    QHash<QString, int> nodeById;
    QList<int> sgStack;
    int startCounter = 0;
    int endCounter = 0;

    const QFontMetricsF metrics(labelFont(target_ == Target::Card));
    auto makeLines = [&](const QString &raw) -> QList<Line> {
        QList<Line> out;
        for (const auto &seg : unquoteLabel(raw).split('\n')) {
            const auto t = seg.trimmed();
            if (t.isEmpty()) continue;
            if (metrics.horizontalAdvance(t) <= 180.0) {
                out.append({{t, false, false, false}});
            } else {
                QString cur;
                for (const auto &word : t.split(' ', Qt::SkipEmptyParts)) {
                    const QString cand = cur.isEmpty() ? word : cur + ' ' + word;
                    if (!cur.isEmpty() && metrics.horizontalAdvance(cand) > 180.0) {
                        out.append({{cur, false, false, false}});
                        cur = word;
                    } else {
                        cur = cand;
                    }
                }
                if (!cur.isEmpty()) out.append({{cur, false, false, false}});
            }
        }
        return out;
    };

    auto ensureState = [&](const QString &id, const QString &label = {}) -> int {
        const auto it = nodeById.constFind(id);
        if (it != nodeById.cend()) {
            if (!label.isEmpty()) graphNodes_[it.value()].lines = makeLines(label);
            return it.value();
        }
        const int idx = static_cast<int>(graphNodes_.size());
        GraphNode node;
        node.id = id;
        node.shape = NodeShape::Rounded;
        node.lines = makeLines(label.isEmpty() ? id : label);
        node.subgraph = sgStack.isEmpty() ? -1 : sgStack.last();
        graphNodes_.append(node);
        nodeById.insert(id, idx);
        if (!sgStack.isEmpty()) subgraphs_[sgStack.last()].nodeIndices.append(idx);
        return idx;
    };

    auto createPseudo = [&](bool isStart) -> int {
        const int idx = static_cast<int>(graphNodes_.size());
        GraphNode node;
        node.id = isStart ? QStringLiteral("__start_%1").arg(startCounter++) : QStringLiteral("__end_%1").arg(endCounter++);
        node.shape = isStart ? NodeShape::StartCircle : NodeShape::EndCircle;
        node.subgraph = sgStack.isEmpty() ? -1 : sgStack.last();
        graphNodes_.append(node);
        if (!sgStack.isEmpty()) subgraphs_[sgStack.last()].nodeIndices.append(idx);
        return idx;
    };

    static const QRegularExpression dirRe(R"(^direction[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression aliasRe(R"(^state[ \t]+\"([^\"]+)\"[ \t]+as[ \t]+([A-Za-z0-9_]+)$)");
    static const QRegularExpression compositeRe(R"(^state[ \t]+(?:\"([^\"]+)\"[ \t]+as[ \t]+)?([A-Za-z0-9_]+)[ \t]*\{$)");
    static const QRegularExpression transRe(R"(^(\[\*\]|[A-Za-z0-9_]+)[ \t]*-->[ \t]*(\[\*\]|[A-Za-z0-9_]+)(?:[ \t]*:[ \t]*(.+))?$)");
    static const QRegularExpression descRe(R"(^([A-Za-z0-9_]+)[ \t]*:[ \t]*(.+)$)");

    bool inNote = false;
    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines[i];
        const int commentIdx = static_cast<int>(line.indexOf(QStringLiteral("%%")));
        if (commentIdx >= 0) line = line.left(commentIdx);
        line = line.trimmed();
        if (line.isEmpty()) continue;
        if (inNote) {
            if (line.compare("end note", Qt::CaseInsensitive) == 0) inNote = false;
            continue;
        }
        if (line.startsWith("note ", Qt::CaseInsensitive)) {
            if (!line.contains(':')) inNote = true;
            continue;
        }
        if (const auto m = dirRe.match(line); m.hasMatch()) {
            direction_ = m.captured(1);
            continue;
        }
        if (line == "}") {
            if (sgStack.isEmpty()) { graphNodes_.clear(); return false; }
            sgStack.removeLast();
            continue;
        }
        if (const auto m = compositeRe.match(line); m.hasMatch()) {
            const int sgIdx = static_cast<int>(subgraphs_.size());
            Subgraph sg;
            sg.id = m.captured(2);
            sg.title = m.captured(1).isEmpty() ? sg.id : m.captured(1);
            sg.parent = sgStack.isEmpty() ? -1 : sgStack.last();
            subgraphs_.append(sg);
            sgStack.append(sgIdx);
            continue;
        }
        if (const auto m = aliasRe.match(line); m.hasMatch()) {
            ensureState(m.captured(2), m.captured(1));
            continue;
        }
        if (const auto m = transRe.match(line); m.hasMatch()) {
            const QString fromId = m.captured(1);
            const QString toId = m.captured(2);
            const int from = (fromId == "[*]") ? createPseudo(true) : ensureState(fromId);
            const int to = (toId == "[*]") ? createPseudo(false) : ensureState(toId);
            GraphEdge edge;
            edge.from = from;
            edge.to = to;
            edge.label = m.captured(3).trimmed();
            graphEdges_.append(edge);
            continue;
        }
        if (const auto m = descRe.match(line); m.hasMatch()) {
            const int idx = ensureState(m.captured(1));
            graphNodes_[idx].lines.append(makeLines(m.captured(2)));
            continue;
        }
        graphNodes_.clear();
        graphEdges_.clear();
        subgraphs_.clear();
        return false;
    }
    if (!sgStack.isEmpty() || graphNodes_.isEmpty()) {
        graphNodes_.clear();
        graphEdges_.clear();
        subgraphs_.clear();
        return false;
    }
    // Redirect edges targeting a composite state ID to its inner entry/exit states.
    for (const auto &sg : subgraphs_) {
        if (sg.nodeIndices.isEmpty()) continue;
        const auto it = nodeById.constFind(sg.id);
        if (it == nodeById.cend()) continue;
        const int dupIdx = it.value();
        if (graphNodes_[dupIdx].subgraph >= 0) continue;
        const int entryIdx = sg.nodeIndices.first();
        const int exitIdx = sg.nodeIndices.last();
        for (auto &edge : graphEdges_) {
            if (edge.to == dupIdx) edge.to = entryIdx;
            if (edge.from == dupIdx) edge.from = exitIdx;
        }
        // Remove the duplicate outer placeholder node and remap indices.
        graphNodes_.removeAt(dupIdx);
        for (auto &edge : graphEdges_) {
            if (edge.from > dupIdx) --edge.from;
            if (edge.to > dupIdx) --edge.to;
        }
        for (auto &s : subgraphs_) {
            for (int &ni : s.nodeIndices) {
                if (ni > dupIdx) --ni;
            }
        }
        nodeById.clear();
        for (int i = 0; i < graphNodes_.size(); ++i) nodeById.insert(graphNodes_[i].id, i);
    }
    return true;
}

bool MermaidFlowRenderer::parseGeneral(const QString &source) {
    QString normalized = source;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace('\r', '\n');
    const auto rawLines = normalized.trimmed().split('\n');
    if (rawLines.isEmpty()) return false;

    static const QRegularExpression headerRe(R"(^(?:graph|flowchart)(?:[ \t]+(TD|TB|BT|LR|RL))?$)");
    const auto hm = headerRe.match(rawLines.first().trimmed());
    if (!hm.hasMatch()) return false;
    direction_ = hm.captured(1).isEmpty() ? QStringLiteral("TD") : hm.captured(1);

    const bool isCard = target_ == Target::Card;
    const QFontMetricsF baseMetrics(labelFont(isCard));
    auto parseStyledLines = [&](const QString &raw, qreal maxW) -> QList<Line> {
        QList<Line> result;
        const QString cleaned = unquoteLabel(raw);
        static const QRegularExpression tagTokenRe(R"(<(\/?)(b|strong|i|em|u)>)", QRegularExpression::CaseInsensitiveOption);
        bool bold = false;
        bool italic = false;
        bool underline = false;
        for (const auto &para : cleaned.split('\n')) {
            // Split into styled spans.
            QList<Span> spans;
            qsizetype pos = 0;
            auto it = tagTokenRe.globalMatch(para);
            while (it.hasNext()) {
                const auto m = it.next();
                if (m.capturedStart() > pos) {
                    spans.append({para.mid(pos, m.capturedStart() - pos), bold, italic, underline});
                }
                const bool closing = !m.captured(1).isEmpty();
                const auto tag = m.captured(2).toLower();
                if (tag == "b" || tag == "strong") bold = !closing;
                else if (tag == "i" || tag == "em") italic = !closing;
                else if (tag == "u") underline = !closing;
                pos = m.capturedEnd();
            }
            if (pos < para.size()) spans.append({para.mid(pos), bold, italic, underline});

            Line curLine;
            qreal curW = 0;
            auto flushLine = [&] {
                if (!curLine.isEmpty()) {
                    result.append(curLine);
                    curLine.clear();
                    curW = 0;
                }
            };
            auto pushPiece = [&](const QString &piece, bool b, bool itFlag, bool u) {
                if (piece.isEmpty()) return;
                const QFontMetricsF fm(labelFont(isCard, b, itFlag));
                const qreal w = fm.horizontalAdvance(piece);
                if (!curLine.isEmpty() && curW + w > maxW) flushLine();
                if (w <= maxW) {
                    QString text = piece;
                    if (curLine.isEmpty()) {
                        while (text.startsWith(' ')) text.remove(0, 1);
                    }
                    if (!text.isEmpty()) {
                        if (!curLine.isEmpty() && curLine.last().bold == b && curLine.last().italic == itFlag && curLine.last().underline == u) {
                            curLine.last().text += text;
                        } else {
                            curLine.append({text, b, itFlag, u});
                        }
                        curW += fm.horizontalAdvance(text);
                    }
                    return;
                }
                // Wrap long CJK / unspaced strings character by character.
                QString chunk;
                for (const QChar ch : piece) {
                    if (!chunk.isEmpty() && fm.horizontalAdvance(chunk + ch) > maxW) {
                        curLine.append({chunk, b, itFlag, u});
                        flushLine();
                        chunk.clear();
                    }
                    chunk += ch;
                }
                if (!chunk.isEmpty()) {
                    curLine.append({chunk, b, itFlag, u});
                    curW += fm.horizontalAdvance(chunk);
                }
            };
            for (const auto &sp : spans) {
                // Tokenize by spaces while keeping CJK runs splittable.
                QString token;
                for (const QChar ch : sp.text) {
                    if (ch == ' ') {
                        pushPiece(token, sp.bold, sp.italic, sp.underline);
                        token.clear();
                        if (!curLine.isEmpty()) pushPiece(QStringLiteral(" "), sp.bold, sp.italic, sp.underline);
                    } else {
                        token += ch;
                    }
                }
                pushPiece(token, sp.bold, sp.italic, sp.underline);
            }
            flushLine();
        }
        return result;
    };

    QHash<QString, int> nodeById;
    QHash<QString, StyleSpec> classDefs;
    QHash<QString, StyleSpec> nodeStyles;
    QHash<QString, QStringList> nodeClasses;
    QList<int> sgStack;

    auto ensureNode = [&](const QString &id, bool hasDecl, NodeShape shape, const QString &rawLabel, const QString &clsName) -> int {
        const auto it = nodeById.constFind(id);
        int idx = -1;
        if (it != nodeById.cend()) {
            idx = it.value();
            if (hasDecl) {
                graphNodes_[idx].shape = shape;
                const qreal maxW = (shape == NodeShape::Diamond || shape == NodeShape::Circle) ? 120.0 : 180.0;
                const auto parsed = parseStyledLines(rawLabel, maxW);
                if (!parsed.isEmpty()) graphNodes_[idx].lines = parsed;
            }
        } else {
            idx = static_cast<int>(graphNodes_.size());
            GraphNode node;
            node.id = id;
            node.shape = hasDecl ? shape : NodeShape::Rect;
            const qreal maxW = (node.shape == NodeShape::Diamond || node.shape == NodeShape::Circle) ? 120.0 : 180.0;
            node.lines = parseStyledLines(hasDecl ? rawLabel : id, maxW);
            if (node.lines.isEmpty()) node.lines = {{{id, false, false, false}}};
            node.subgraph = sgStack.isEmpty() ? -1 : sgStack.last();
            graphNodes_.append(node);
            nodeById.insert(id, idx);
            if (!sgStack.isEmpty()) subgraphs_[sgStack.last()].nodeIndices.append(idx);
        }
        if (!clsName.isEmpty()) nodeClasses[id].append(clsName);
        return idx;
    };

    auto parseNodeExpr = [&](const QString &expr) -> int {
        QString s = expr.trimmed();
        if (s.isEmpty()) return -1;
        QString clsName;
        const int clsIdx = static_cast<int>(s.lastIndexOf(QStringLiteral(":::")));
        if (clsIdx > 0) {
            clsName = s.mid(clsIdx + 3).trimmed();
            s = s.left(clsIdx).trimmed();
        }
        static const QRegularExpression idRe(R"(^([A-Za-z_][A-Za-z0-9_-]*))");
        const auto im = idRe.match(s);
        if (!im.hasMatch()) return -1;
        const QString id = im.captured(1);
        const QString rest = s.mid(im.capturedLength()).trimmed();
        if (rest.isEmpty()) return ensureNode(id, false, NodeShape::Rect, {}, clsName);

        struct Delim { const char *open; const char *close; NodeShape shape; };
        static constexpr Delim delims[] = {
            {"([", "])", NodeShape::Stadium},
            {"[[", "]]", NodeShape::Subroutine},
            {"[(", ")]", NodeShape::Cylinder},
            {"((", "))", NodeShape::Circle},
            {"{{", "}}", NodeShape::Hexagon},
            {"[/", "/]", NodeShape::Parallelogram},
            {"[", "]", NodeShape::Rect},
            {"(", ")", NodeShape::Rounded},
            {"{", "}", NodeShape::Diamond},
        };
        for (const auto &d : delims) {
            const auto open = QLatin1String(d.open);
            const auto close = QLatin1String(d.close);
            if (rest.startsWith(open) && rest.endsWith(close) && rest.size() >= open.size() + close.size()) {
                const QString inner = rest.mid(open.size(), rest.size() - open.size() - close.size());
                if (inner.trimmed().isEmpty()) return -1;
                return ensureNode(id, true, d.shape, inner, clsName);
            }
        }
        return -1;
    };

    // Match edge operators outside quoted strings and node brackets.
    struct EdgeMatch {
        int start = -1;
        int end = -1;
        QString label;
        EdgeStyle style = EdgeStyle::Solid;
        bool arrowStart = false;
        bool arrowEnd = true;
    };
    auto findNextEdge = [](const QString &stmt, int fromPos) -> EdgeMatch {
        int depthSquare = 0;
        int depthRound = 0;
        int depthCurly = 0;
        bool inQuote = false;
        const int n = static_cast<int>(stmt.size());
        for (int i = fromPos; i < n; ++i) {
            const QChar ch = stmt.at(i);
            if (ch == '"' && (i == 0 || stmt.at(i - 1) != '\\')) {
                inQuote = !inQuote;
                continue;
            }
            if (inQuote) continue;
            if (ch == '[') { ++depthSquare; continue; }
            if (ch == ']') { depthSquare = qMax(0, depthSquare - 1); continue; }
            if (ch == '(') { ++depthRound; continue; }
            if (ch == ')') { depthRound = qMax(0, depthRound - 1); continue; }
            if (ch == '{') { ++depthCurly; continue; }
            if (ch == '}') { depthCurly = qMax(0, depthCurly - 1); continue; }
            if (depthSquare > 0 || depthRound > 0 || depthCurly > 0) continue;

            // Check edge operators starting at i.
            static const QRegularExpression edgeOpRe(
                R"((?:<--+>|<==+>|<-+\.+->|--+[ \t]+([^-\n]+?)[ \t]+--+>|--+[ \t]+([^-\n]+?)[ \t]+---+|-\.[ \t]+([^.\n]+?)[ \t]+\.->|-\.[ \t]+([^.\n]+?)[ \t]+\.-|==+[ \t]+([^=\n]+?)[ \t]+==+>|==+[ \t]+([^=\n]+?)[ \t]+===+|-\.+->|-\.+-|--+>|==+>|---+|===+)(?:[ \t]*\|([^|\n]+)\|)?)");
            const auto m = edgeOpRe.match(stmt, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (m.hasMatch()) {
                // Ensure '-' inside an identifier like `my-node` is not mistaken for an edge (all edge ops are >= 3 chars).
                const QString full = m.captured(0);
                EdgeMatch em;
                em.start = i;
                em.end = static_cast<int>(m.capturedEnd());
                em.arrowStart = full.startsWith('<');
                em.arrowEnd = full.contains('>');
                if (full.contains("==")) em.style = EdgeStyle::Thick;
                else if (full.contains("-.")) em.style = EdgeStyle::Dashed;
                else em.style = EdgeStyle::Solid;
                for (int g = 1; g <= 7; ++g) {
                    if (!m.captured(g).isEmpty()) {
                        em.label = m.captured(g).trimmed();
                        break;
                    }
                }
                return em;
            }
        }
        return {};
    };

    // Split statements by newline and semicolons (outside quotes).
    QStringList statements;
    for (int i = 1; i < rawLines.size(); ++i) {
        QString line = rawLines[i];
        const int commentIdx = static_cast<int>(line.indexOf(QStringLiteral("%%")));
        if (commentIdx >= 0) line = line.left(commentIdx);
        bool inQ = false;
        QString cur;
        for (const QChar ch : line) {
            if (ch == '"') inQ = !inQ;
            if (ch == ';' && !inQ) {
                if (!cur.trimmed().isEmpty()) statements.append(cur.trimmed());
                cur.clear();
            } else {
                cur += ch;
            }
        }
        if (!cur.trimmed().isEmpty()) statements.append(cur.trimmed());
    }

    static const QRegularExpression dirRe(R"(^direction[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression sgIdTitleRe(R"(^subgraph[ \t]+([A-Za-z_][A-Za-z0-9_-]*)[ \t]*\[(.+)\]$)");
    static const QRegularExpression sgSimpleRe(R"(^subgraph[ \t]+(.+)$)");
    static const QRegularExpression styleRe(R"(^style[ \t]+([A-Za-z_][A-Za-z0-9_-]*)[ \t]+(.+)$)");
    static const QRegularExpression classDefRe(R"(^classDef[ \t]+([A-Za-z_][A-Za-z0-9_-]*)[ \t]+(.+)$)");
    static const QRegularExpression classAssignRe(R"(^class[ \t]+([A-Za-z0-9_,-]+)[ \t]+([A-Za-z_][A-Za-z0-9_-]*)$)");

    for (const auto &stmt : statements) {
        if (stmt == "end") {
            if (sgStack.isEmpty()) { graphNodes_.clear(); return false; }
            sgStack.removeLast();
            continue;
        }
        if (const auto m = dirRe.match(stmt); m.hasMatch()) {
            if (sgStack.isEmpty()) direction_ = m.captured(1);
            continue;
        }
        if (const auto m = sgIdTitleRe.match(stmt); m.hasMatch()) {
            const int sgIdx = static_cast<int>(subgraphs_.size());
            subgraphs_.append({m.captured(1), unquoteLabel(m.captured(2)), sgStack.isEmpty() ? -1 : sgStack.last(), {}, {}, {}, {}});
            sgStack.append(sgIdx);
            continue;
        }
        if (const auto m = sgSimpleRe.match(stmt); m.hasMatch()) {
            const int sgIdx = static_cast<int>(subgraphs_.size());
            const auto title = unquoteLabel(m.captured(1));
            subgraphs_.append({title, title, sgStack.isEmpty() ? -1 : sgStack.last(), {}, {}, {}, {}});
            sgStack.append(sgIdx);
            continue;
        }
        if (const auto m = styleRe.match(stmt); m.hasMatch()) {
            nodeStyles.insert(m.captured(1), parseStyleProps(m.captured(2)));
            continue;
        }
        if (const auto m = classDefRe.match(stmt); m.hasMatch()) {
            classDefs.insert(m.captured(1), parseStyleProps(m.captured(2)));
            continue;
        }
        if (const auto m = classAssignRe.match(stmt); m.hasMatch()) {
            const QString cls = m.captured(2);
            for (const auto &nid : m.captured(1).split(',', Qt::SkipEmptyParts)) {
                nodeClasses[nid.trimmed()].append(cls);
            }
            continue;
        }
        if (stmt.startsWith("linkStyle ") || stmt.startsWith("click ")) continue;

        // Parse chain of node groups separated by edge operators: `A & B --> C & D --> E`.
        QList<QList<int>> groups;
        QList<EdgeMatch> edges;
        int pos = 0;
        while (true) {
            const auto em = findNextEdge(stmt, pos);
            const QString chunk = (em.start >= 0 ? stmt.mid(pos, em.start - pos) : stmt.mid(pos)).trimmed();
            if (chunk.isEmpty()) {
                graphNodes_.clear();
                graphEdges_.clear();
                subgraphs_.clear();
                return false;
            }
            // Split `&` outside brackets/quotes.
            QStringList nodeExprs;
            int dSq = 0;
            int dRd = 0;
            int dCu = 0;
            bool inQ = false;
            QString cur;
            for (const QChar ch : chunk) {
                if (ch == '"') inQ = !inQ;
                if (!inQ) {
                    if (ch == '[') ++dSq;
                    else if (ch == ']') dSq = qMax(0, dSq - 1);
                    else if (ch == '(') ++dRd;
                    else if (ch == ')') dRd = qMax(0, dRd - 1);
                    else if (ch == '{') ++dCu;
                    else if (ch == '}') dCu = qMax(0, dCu - 1);
                }
                if (ch == '&' && !inQ && dSq == 0 && dRd == 0 && dCu == 0) {
                    nodeExprs.append(cur.trimmed());
                    cur.clear();
                } else {
                    cur += ch;
                }
            }
            nodeExprs.append(cur.trimmed());
            QList<int> group;
            for (const auto &ne : nodeExprs) {
                const int nid = parseNodeExpr(ne);
                if (nid < 0) {
                    graphNodes_.clear();
                    graphEdges_.clear();
                    subgraphs_.clear();
                    return false;
                }
                group.append(nid);
            }
            groups.append(group);
            if (em.start < 0) break;
            edges.append(em);
            pos = em.end;
        }
        for (int e = 0; e < edges.size(); ++e) {
            for (const int u : groups[e]) {
                for (const int v : groups[e + 1]) {
                    graphEdges_.append({u, v, edges[e].label, edges[e].style, edges[e].arrowStart, edges[e].arrowEnd, false, {}, {}});
                }
            }
        }
    }

    if (!sgStack.isEmpty() || graphNodes_.isEmpty()) {
        graphNodes_.clear();
        graphEdges_.clear();
        subgraphs_.clear();
        return false;
    }

    // Apply classDef and per-node style overrides.
    auto applyStyle = [](GraphNode &n, const StyleSpec &s) {
        if (s.fill.isValid()) n.fill = s.fill;
        if (s.stroke.isValid()) n.stroke = s.stroke;
        if (s.textColor.isValid()) n.textColor = s.textColor;
        if (s.strokeWidth > 0) n.strokeWidth = s.strokeWidth;
    };
    for (auto &n : graphNodes_) {
        for (const auto &cls : nodeClasses.value(n.id)) {
            if (classDefs.contains(cls)) applyStyle(n, classDefs.value(cls));
        }
        if (nodeStyles.contains(n.id)) applyStyle(n, nodeStyles.value(n.id));
    }
    for (auto &sg : subgraphs_) {
        if (nodeStyles.contains(sg.id)) {
            const auto s = nodeStyles.value(sg.id);
            if (s.fill.isValid()) sg.fill = s.fill;
            if (s.stroke.isValid()) sg.stroke = s.stroke;
        }
    }
    Q_UNUSED(baseMetrics);
    return true;
}

void MermaidFlowRenderer::layoutGeneralGraph() {
    const int n = static_cast<int>(graphNodes_.size());
    const bool isCard = target_ == Target::Card;
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "BT" || direction_ == "RL";

    // 1. Measure every node's bounding box based on its wrapped styled lines and shape.
    const qreal lineStep = isCard ? 22.0 : 20.0;
    for (auto &node : graphNodes_) {
        if (node.shape == NodeShape::StartCircle || node.shape == NodeShape::EndCircle) {
            node.rect = QRectF(0, 0, 22, 22);
            continue;
        }
        qreal textW = 0;
        for (const auto &row : node.lines) {
            qreal rowW = 0;
            for (const auto &sp : row) {
                rowW += QFontMetricsF(labelFont(isCard, sp.bold, sp.italic)).horizontalAdvance(sp.text);
            }
            textW = qMax(textW, rowW);
        }
        const qreal textH = qMax(1, static_cast<int>(node.lines.size())) * lineStep;
        qreal w = qMax(80.0, textW + 28.0);
        qreal h = qMax(40.0, textH + 20.0);
        if (node.shape == NodeShape::Diamond) {
            const qreal side = qMax(w, h) * 1.38;
            w = side;
            h = side * 0.78;
        } else if (node.shape == NodeShape::Circle) {
            const qreal d = qMax(54.0, std::hypot(textW, textH) + 22.0);
            w = d;
            h = d;
        } else if (node.shape == NodeShape::Hexagon || node.shape == NodeShape::Parallelogram) {
            w += 24.0;
        } else if (node.shape == NodeShape::Subroutine) {
            w += 18.0;
        } else if (node.shape == NodeShape::Cylinder) {
            h += 16.0;
        } else if (node.shape == NodeShape::Stadium) {
            w += 16.0;
        }
        node.rect = QRectF(0, 0, qCeil(w), qCeil(h));
    }

    // 2. Iterative DFS to detect and mark back-edges (breaking cycles for Sugiyama DAG).
    QList<QList<int>> outEdges(n);
    for (int e = 0; e < graphEdges_.size(); ++e) {
        if (graphEdges_[e].from == graphEdges_[e].to) {
            graphEdges_[e].backEdge = true;
        } else {
            outEdges[graphEdges_[e].from].append(e);
        }
    }
    QList<int> state(n, 0); // 0=unvisited, 1=on stack, 2=done
    for (int root = 0; root < n; ++root) {
        if (state[root] != 0) continue;
        QList<QPair<int, int>> stack;
        state[root] = 1;
        stack.append({root, 0});
        while (!stack.isEmpty()) {
            auto &[u, nextIdx] = stack.last();
            if (nextIdx >= outEdges[u].size()) {
                state[u] = 2;
                stack.removeLast();
                continue;
            }
            const int eIdx = outEdges[u][nextIdx++];
            const int v = graphEdges_[eIdx].to;
            if (state[v] == 1) {
                graphEdges_[eIdx].backEdge = true;
            } else if (state[v] == 0) {
                state[v] = 1;
                stack.append({v, 0});
            }
        }
    }

    // 3. Longest-path layering on DAG edges.
    QList<int> indeg(n, 0);
    QList<QList<int>> dagAdj(n);
    for (const auto &edge : graphEdges_) {
        if (edge.backEdge) continue;
        dagAdj[edge.from].append(edge.to);
        ++indeg[edge.to];
    }
    QQueue<int> q;
    for (int i = 0; i < n; ++i) {
        if (indeg[i] == 0) q.enqueue(i);
    }
    while (!q.isEmpty()) {
        const int u = q.dequeue();
        for (const int v : dagAdj[u]) {
            graphNodes_[v].rank = qMax(graphNodes_[v].rank, graphNodes_[u].rank + 1);
            if (--indeg[v] == 0) q.enqueue(v);
        }
    }
    int maxRank = 0;
    for (const auto &node : graphNodes_) maxRank = qMax(maxRank, node.rank);

    // 4. Group nodes into layers and minimize edge crossings via 4 barycenter sweeps.
    QList<QList<int>> layers(maxRank + 1);
    for (int i = 0; i < n; ++i) {
        graphNodes_[i].order = static_cast<int>(layers[graphNodes_[i].rank].size());
        layers[graphNodes_[i].rank].append(i);
    }
    QList<QList<int>> preds(n);
    QList<QList<int>> succs(n);
    for (const auto &edge : graphEdges_) {
        if (edge.backEdge) continue;
        succs[edge.from].append(edge.to);
        preds[edge.to].append(edge.from);
    }
    auto sortLayerByNeighbors = [&](int r, const QList<QList<int>> &neighbors) {
        auto &layer = layers[r];
        QList<QPair<qreal, int>> keys;
        keys.reserve(layer.size());
        for (int idx = 0; idx < layer.size(); ++idx) {
            const int u = layer[idx];
            const auto &nb = neighbors[u];
            qreal avg = idx;
            if (!nb.isEmpty()) {
                qreal sum = 0;
                for (const int w : nb) sum += graphNodes_[w].order;
                avg = sum / static_cast<qreal>(nb.size());
            }
            // Keep nodes from the same subgraph close together as a gentle tie-breaker.
            const qreal sgBias = graphNodes_[u].subgraph >= 0 ? (graphNodes_[u].subgraph + 1) * 0.01 : 0.0;
            keys.append({avg + sgBias, u});
        }
        std::stable_sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (int idx = 0; idx < keys.size(); ++idx) {
            layer[idx] = keys[idx].second;
            graphNodes_[keys[idx].second].order = idx;
        }
    };
    for (int sweep = 0; sweep < 4; ++sweep) {
        for (int r = 1; r <= maxRank; ++r) sortLayerByNeighbors(r, preds);
        for (int r = maxRank - 1; r >= 0; --r) sortLayerByNeighbors(r, succs);
    }

    // 5. Coordinate assignment: rank axis + centered cross axis.
    const bool hasEdgeLabels = std::any_of(graphEdges_.cbegin(), graphEdges_.cend(), [](const auto &e) { return !e.label.isEmpty(); });
    const qreal rankGap = horizontal ? (hasEdgeLabels ? 72.0 : 54.0) : (hasEdgeLabels ? 58.0 : 44.0);
    const qreal siblingGap = horizontal ? 34.0 : 38.0;
    const qreal outerMargin = 20.0 + (subgraphs_.isEmpty() ? 0.0 : 18.0);

    QList<qreal> rankExtent(maxRank + 1, 0.0);
    QList<qreal> crossSpan(maxRank + 1, 0.0);
    qreal maxCross = 0.0;
    for (int r = 0; r <= maxRank; ++r) {
        qreal cross = 0.0;
        for (int k = 0; k < layers[r].size(); ++k) {
            const auto &rect = graphNodes_[layers[r][k]].rect;
            rankExtent[r] = qMax(rankExtent[r], horizontal ? rect.width() : rect.height());
            cross += (horizontal ? rect.height() : rect.width());
            if (k > 0) cross += siblingGap;
        }
        crossSpan[r] = cross;
        maxCross = qMax(maxCross, cross);
    }

    qreal cursor = outerMargin;
    for (int r = 0; r <= maxRank; ++r) {
        if (r > 0 && !subgraphs_.isEmpty()) {
            const bool startsSubgraph = std::any_of(layers[r].cbegin(), layers[r].cend(), [&](int u) {
                const int sg = graphNodes_[u].subgraph;
                if (sg < 0) return false;
                return std::all_of(preds[u].cbegin(), preds[u].cend(), [&](int p) { return graphNodes_[p].subgraph != sg; });
            });
            if (startsSubgraph) cursor += 30.0;
        }
        qreal cross = outerMargin + (maxCross - crossSpan[r]) / 2.0;
        for (const int u : layers[r]) {
            auto &rect = graphNodes_[u].rect;
            if (horizontal) {
                rect.moveTopLeft({cursor + (rankExtent[r] - rect.width()) / 2.0, cross});
                cross += rect.height() + siblingGap;
            } else {
                rect.moveTopLeft({cross, cursor + (rankExtent[r] - rect.height()) / 2.0});
                cross += rect.width() + siblingGap;
            }
        }
        cursor += rankExtent[r] + rankGap;
    }

    // Reverse direction for BT / RL.
    QRectF allNodes;
    for (const auto &node : graphNodes_) allNodes |= node.rect;
    if (reverse) {
        for (auto &node : graphNodes_) {
            if (horizontal) node.rect.moveLeft(allNodes.left() + allNodes.right() - node.rect.right());
            else node.rect.moveTop(allNodes.top() + allNodes.bottom() - node.rect.bottom());
        }
    }

    // 6. Compute subgraph bounding boxes (bottom-up so nested subgraphs expand outward).
    for (int s = static_cast<int>(subgraphs_.size()) - 1; s >= 0; --s) {
        QRectF box;
        for (const int ni : subgraphs_[s].nodeIndices) box |= graphNodes_[ni].rect;
        for (int child = s + 1; child < subgraphs_.size(); ++child) {
            if (subgraphs_[child].parent == s && subgraphs_[child].rect.isValid()) box |= subgraphs_[child].rect;
        }
        if (box.isValid()) {
            const qreal titleH = subgraphs_[s].title.isEmpty() ? 14.0 : 28.0;
            subgraphs_[s].rect = box.adjusted(-16, -titleH - 8, 16, 16);
        }
    }

    // 7. Route edges (forward Bezier curves, multi-rank skip arcs, back-edge outer return arcs, self-loops) & measure labels.
    QRectF totalBounds = allNodes;
    for (const auto &sg : subgraphs_) {
        if (sg.rect.isValid()) totalBounds |= sg.rect;
    }
    const QFontMetricsF edgeMetrics(labelFont(isCard));
    int backLane = 0;
    int skipLane = 0;
    for (auto &edge : graphEdges_) {
        const auto &fromNode = graphNodes_[edge.from];
        const auto &toNode = graphNodes_[edge.to];
        const auto &fromRect = fromNode.rect;
        const auto &toRect = toNode.rect;
        const bool fromDiamond = fromNode.shape == NodeShape::Diamond;
        const bool toDiamond = toNode.shape == NodeShape::Diamond;
        const bool fromCircle = fromNode.shape == NodeShape::Circle || fromNode.shape == NodeShape::StartCircle || fromNode.shape == NodeShape::EndCircle;
        const bool toCircle = toNode.shape == NodeShape::Circle || toNode.shape == NodeShape::StartCircle || toNode.shape == NodeShape::EndCircle;

        if (edge.from == edge.to) {
            // Self-loop on the right/bottom side of the node.
            const QPointF p0(fromRect.right(), fromRect.center().y() - 8);
            const QPointF p3(fromRect.right(), fromRect.center().y() + 8);
            const QPointF p1(fromRect.right() + 44, fromRect.top() - 10);
            const QPointF p2(fromRect.right() + 44, fromRect.bottom() + 10);
            edge.points = {p0, p1, p2, p3};
            totalBounds |= QRectF(p0, p2).normalized().adjusted(0, -4, 10, 4);
        } else if (edge.backEdge) {
            // Route back-edge along a clean outer corridor so it doesn't slice through intermediate nodes.
            const qreal laneOffset = 36.0 + (backLane++) * 26.0;
            if (horizontal) {
                const qreal laneY = totalBounds.bottom() + laneOffset;
                const QPointF p0(fromRect.center().x(), fromRect.bottom());
                const QPointF p3(toRect.center().x(), toRect.bottom());
                const QPointF p1(p0.x(), laneY);
                const QPointF p2(p3.x(), laneY);
                edge.points = {p0, p1, p2, p3};
                totalBounds |= QRectF(qMin(p0.x(), p3.x()), qMin(p0.y(), p3.y()), qAbs(p3.x() - p0.x()), laneY - qMin(p0.y(), p3.y()) + 12);
            } else {
                const qreal laneX = totalBounds.right() + laneOffset;
                const QPointF p0(fromRect.right(), fromRect.center().y());
                const QPointF p3(toRect.right(), toRect.center().y());
                const QPointF p1(laneX, p0.y());
                const QPointF p2(laneX, p3.y());
                edge.points = {p0, p1, p2, p3};
                totalBounds |= QRectF(qMin(p0.x(), p3.x()), qMin(p0.y(), p3.y()), laneX - qMin(p0.x(), p3.x()) + 12, qAbs(p3.y() - p0.y()));
            }
        } else if (toNode.rank - fromNode.rank > 1) {
            // Multi-rank skip edge: curve around intermediate layers on the left/top corridor.
            qreal corridor = horizontal ? qMin(fromRect.top(), toRect.top()) : qMin(fromRect.left(), toRect.left());
            for (const auto &midNode : graphNodes_) {
                if (midNode.rank > fromNode.rank && midNode.rank < toNode.rank) {
                    corridor = qMin(corridor, horizontal ? midNode.rect.top() : midNode.rect.left());
                }
            }
            const qreal offset = 44.0 + (skipLane++) * 28.0;
            if (horizontal) {
                const qreal laneY = corridor - offset;
                const QPointF p0(fromRect.center().x(), fromRect.top());
                const QPointF p3(toRect.center().x(), toRect.top());
                edge.points = {p0, QPointF(p0.x(), laneY), QPointF(p3.x(), laneY), p3};
                totalBounds |= QRectF(qMin(p0.x(), p3.x()), laneY - 10, qAbs(p3.x() - p0.x()), qMax(p0.y(), p3.y()) - laneY + 10);
            } else {
                const qreal laneX = corridor - offset;
                const QPointF p0(fromRect.left(), fromRect.center().y());
                const QPointF p3(toRect.left(), toRect.center().y());
                edge.points = {p0, QPointF(laneX, p0.y()), QPointF(laneX, p3.y()), p3};
                totalBounds |= QRectF(laneX - 10, qMin(p0.y(), p3.y()), qMax(p0.x(), p3.x()) - laneX + 10, qAbs(p3.y() - p0.y()));
            }
        } else {
            const QPointF p0 = shapeBoundaryPoint(fromRect, toRect.center(), fromDiamond, fromCircle);
            const QPointF p3 = shapeBoundaryPoint(toRect, fromRect.center(), toDiamond, toCircle);
            QPointF p1;
            QPointF p2;
            if (horizontal) {
                const qreal mx = (p0.x() + p3.x()) / 2.0;
                p1 = {mx, p0.y()};
                p2 = {mx, p3.y()};
            } else {
                const qreal my = (p0.y() + p3.y()) / 2.0;
                p1 = {p0.x(), my};
                p2 = {p3.x(), my};
            }
            edge.points = {p0, p1, p2, p3};
        }

        if (!edge.label.isEmpty() && edge.points.size() == 4) {
            const QPointF mid = 0.125 * edge.points[0] + 0.375 * edge.points[1] + 0.375 * edge.points[2] + 0.125 * edge.points[3];
            const qreal lw = edgeMetrics.horizontalAdvance(edge.label) + 12.0;
            const qreal lh = 22.0;
            edge.labelBox = QRectF(mid.x() - lw / 2.0, mid.y() - lh / 2.0, lw, lh);
            totalBounds |= edge.labelBox;
        }
    }

    // 8. Normalize coordinates to positive canvas with clean padding.
    const QPointF shift(16.0 - totalBounds.left(), 16.0 - totalBounds.top());
    for (auto &node : graphNodes_) node.rect.translate(shift);
    for (auto &sg : subgraphs_) {
        if (sg.rect.isValid()) sg.rect.translate(shift);
    }
    for (auto &edge : graphEdges_) {
        for (auto &pt : edge.points) pt += shift;
        if (edge.labelBox.isValid()) edge.labelBox.translate(shift);
    }
    size_ = QSizeF(qCeil(totalBounds.width() + 32.0), qCeil(totalBounds.height() + 32.0));
}

void MermaidFlowRenderer::paintGeneral(QPainter &painter, int start, int end) const {
    const bool card = target_ == Target::Card;
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QColor defaultInk("#2c3340");
    const QColor edgeColor("#475569");
    const QColor defaultStroke("#8b7ad8");

    int offset = 0;
    auto drawHighlightableText = [&](const QString &text, const QFont &font, const QPointF &pos, qreal topY, qreal lineH, const QColor &color) {
        const QFontMetricsF fm(font);
        const int len = static_cast<int>(text.size());
        if (start < end && start < offset + len && end > offset) {
            const qreal left = fm.horizontalAdvance(text, qMax(0, start - offset));
            const qreal right = fm.horizontalAdvance(text, qMin(len, end - offset));
            painter.fillRect(QRectF(pos.x() + left, topY, right - left, lineH), QColor("#2f8bff"));
        }
        offset += len;
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(pos, text);
    };

    // 1. Subgraphs (outer to inner).
    for (const auto &sg : subgraphs_) {
        if (!sg.rect.isValid()) continue;
        painter.save();
        painter.setBrush(sg.fill.isValid() ? sg.fill : QColor(0xff, 0xfd, 0xeb, 215));
        painter.setPen(QPen(sg.stroke.isValid() ? sg.stroke : QColor("#c4b76e"), 1.25));
        painter.drawRoundedRect(sg.rect, 8, 8);
        if (!sg.title.isEmpty()) {
            const QFont titleFont = labelFont(card, true, false);
            const qreal tx = sg.rect.left() + 12.0;
            drawHighlightableText(sg.title, titleFont, QPointF(tx, sg.rect.top() + 20.0), sg.rect.top() + 5.0, 18.0, defaultInk);
        }
        painter.restore();
    }

    // 2. Edges.
    for (const auto &edge : graphEdges_) {
        if (edge.points.size() != 4) continue;
        painter.save();
        const qreal penW = edge.style == EdgeStyle::Thick ? 2.6 : 1.5;
        const Qt::PenStyle penStyle = edge.style == EdgeStyle::Dashed ? Qt::DashLine : Qt::SolidLine;
        painter.setPen(QPen(edgeColor, penW, penStyle, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        QPainterPath path(edge.points[0]);
        path.cubicTo(edge.points[1], edge.points[2], edge.points[3]);
        painter.drawPath(path);
        if (edge.arrowEnd) drawArrowHead(painter, edge.points[3], edge.points[2], edgeColor, edge.style == EdgeStyle::Thick ? 10.5 : 9.0);
        if (edge.arrowStart) drawArrowHead(painter, edge.points[0], edge.points[1], edgeColor, edge.style == EdgeStyle::Thick ? 10.5 : 9.0);
        painter.restore();
    }

    // 3. Edge labels.
    for (const auto &edge : graphEdges_) {
        if (edge.label.isEmpty() || !edge.labelBox.isValid()) continue;
        painter.save();
        painter.setPen(QPen(QColor(203, 213, 225, 190), 1.0));
        painter.setBrush(QColor(255, 255, 255, 238));
        painter.drawRoundedRect(edge.labelBox, 6.0, 6.0);
        const QFont font = labelFont(card);
        const QFontMetricsF fm(font);
        const qreal tx = edge.labelBox.center().x() - fm.horizontalAdvance(edge.label) / 2.0;
        const qreal ty = edge.labelBox.center().y() + (fm.ascent() - fm.descent()) / 2.0;
        drawHighlightableText(edge.label, font, QPointF(tx, ty), edge.labelBox.top() + 2, edge.labelBox.height() - 4, defaultInk);
        painter.restore();
    }

    // 4. Nodes.
    const qreal lineStep = card ? 22.0 : 20.0;
    for (const auto &node : graphNodes_) {
        const auto &r = node.rect;
        const QBrush fillBrush = node.fill.isValid() ? QBrush(node.fill) : defaultNodeFillBrush(r);
        const QColor stroke = node.stroke.isValid() ? node.stroke : defaultStroke;
        const QColor textInk = node.textColor.isValid() ? node.textColor : defaultInk;
        const qreal strokeW = qMax(node.strokeWidth, 1.35);

        painter.save();
        painter.setPen(QPen(stroke, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(fillBrush);

        switch (node.shape) {
        case NodeShape::StartCircle:
            painter.setPen(Qt::NoPen);
            painter.setBrush(defaultInk);
            painter.drawEllipse(r.adjusted(2, 2, -2, -2));
            break;
        case NodeShape::EndCircle:
            painter.setPen(QPen(defaultInk, 1.8));
            painter.setBrush(Qt::white);
            painter.drawEllipse(r.adjusted(1, 1, -1, -1));
            painter.setPen(Qt::NoPen);
            painter.setBrush(defaultInk);
            painter.drawEllipse(r.adjusted(5, 5, -5, -5));
            break;
        case NodeShape::Rect: {
            QPainterPath shape;
            shape.addRoundedRect(r, 6.0, 6.0);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        case NodeShape::Rounded: {
            QPainterPath shape;
            shape.addRoundedRect(r, 10.0, 10.0);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        case NodeShape::Stadium: {
            QPainterPath shape;
            shape.addRoundedRect(r, r.height() / 2.0, r.height() / 2.0);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        case NodeShape::Subroutine: {
            QPainterPath shape;
            shape.addRoundedRect(r, 5.0, 5.0);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            painter.drawLine(QPointF(r.left() + 8, r.top()), QPointF(r.left() + 8, r.bottom()));
            painter.drawLine(QPointF(r.right() - 8, r.top()), QPointF(r.right() - 8, r.bottom()));
            break;
        }
        case NodeShape::Cylinder: {
            const qreal capH = 10.0;
            QPainterPath body;
            body.moveTo(r.left(), r.top() + capH / 2.0);
            body.lineTo(r.left(), r.bottom() - capH / 2.0);
            body.arcTo(QRectF(r.left(), r.bottom() - capH, r.width(), capH), 180, 180);
            body.lineTo(r.right(), r.top() + capH / 2.0);
            body.arcTo(QRectF(r.left(), r.top(), r.width(), capH), 0, 180);
            paintSoftShadow(painter, body);
            painter.drawPath(body);
            painter.drawEllipse(QRectF(r.left(), r.top(), r.width(), capH));
            break;
        }
        case NodeShape::Circle: {
            QPainterPath shape;
            shape.addEllipse(r);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        case NodeShape::Diamond: {
            const auto shape = roundedPolygonPath({
                {r.center().x(), r.top()}, {r.right(), r.center().y()},
                {r.center().x(), r.bottom()}, {r.left(), r.center().y()}
            }, 4.5);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        case NodeShape::Hexagon: {
            const qreal inset = 14.0;
            const auto shape = roundedPolygonPath({
                {r.left() + inset, r.top()}, {r.right() - inset, r.top()},
                {r.right(), r.center().y()}, {r.right() - inset, r.bottom()},
                {r.left() + inset, r.bottom()}, {r.left(), r.center().y()}
            }, 3.5);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        case NodeShape::Parallelogram: {
            const qreal skew = 14.0;
            const auto shape = roundedPolygonPath({
                {r.left() + skew, r.top()}, {r.right(), r.top()},
                {r.right() - skew, r.bottom()}, {r.left(), r.bottom()}
            }, 4.0);
            paintSoftShadow(painter, shape);
            painter.drawPath(shape);
            break;
        }
        }
        painter.restore();

        if (node.lines.isEmpty()) continue;
        const int lineCount = static_cast<int>(node.lines.size());
        const qreal totalH = lineCount * lineStep;
        const qreal startY = r.center().y() - totalH / 2.0 + (node.shape == NodeShape::Cylinder ? 4.0 : 0.0);
        for (int k = 0; k < lineCount; ++k) {
            const auto &row = node.lines[k];
            qreal rowW = 0;
            for (const auto &sp : row) rowW += QFontMetricsF(labelFont(card, sp.bold, sp.italic)).horizontalAdvance(sp.text);
            qreal x = r.center().x() - rowW / 2.0;
            const qreal rowTop = startY + k * lineStep;
            for (const auto &sp : row) {
                QFont f = labelFont(card, sp.bold, sp.italic);
                f.setUnderline(sp.underline);
                const QFontMetricsF fm(f);
                const qreal baseline = rowTop + (lineStep + fm.ascent() - fm.descent()) / 2.0;
                drawHighlightableText(sp.text, f, QPointF(x, baseline), rowTop, lineStep, textInk);
                x += fm.horizontalAdvance(sp.text);
            }
        }
    }
}
