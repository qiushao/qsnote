#include "MermaidFlowRenderer.h"

#include <QFontInfo>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace {
QFont labelFont(bool card = false, bool bold = false, bool italic = false) {
    QFont font("Arial");
    // The HTML cards use system fallback, the SVG labels use the Chinese face.
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(16);
    font.setBold(bold);
    font.setItalic(italic);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    return font;
}

// Mermaid's default neo rectangle and CSS drop-shadow(1px 2px 2px #b9b9b9).
constexpr int nodeWidth = 152;
constexpr qreal wrapWidth = 120;
// In-place Mermaid renders HTML labels (24 px line height), export uses SVG text.
constexpr int cardHeight = 48;
constexpr int exportHeight = 41;
constexpr qreal svgLineStep = 17.6;
constexpr int gap = 40;
constexpr int margin = 8;

QImage nodeShadow(int nodeHeight, int width = nodeWidth) {
    QImage shadow((width + 2 * margin) * 2, (nodeHeight + 2 * margin) * 2, QImage::Format_ARGB32);
    // Integrate the Gaussian kernel along each axis of the stroked rectangle.
    auto coverage = [](int pixel, int length, int offset) {
        const qreal x = (pixel + .5) / 2 - margin - offset;
        const qreal sigma = 2 * std::sqrt(2.);
        return (std::erf((x + .5) / sigma) - std::erf((x - length - .5) / sigma)) / 2;
    };
    for (int y = 0; y < shadow.height(); ++y) {
        const qreal alpha = 255 * coverage(y, nodeHeight, 2);
        for (int x = 0; x < shadow.width(); ++x)
            shadow.setPixel(x, y, qRgba(185, 185, 185, qRound(alpha * coverage(x, width, 1))));
    }
    return shadow;
}
}

MermaidFlowRenderer::MermaidFlowRenderer(const QString &source, Target target, qreal readingScale) : target_(target) {
    // Accept a chain, a two-node cycle with optional exit or one level of branches from a single root.
    // Reject the whole block on any unconsumed syntax, including reserved keywords.
    static const QRegularExpression header(R"(^(?:graph|flowchart)[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression node(R"(^([A-Z])(?:\[([^\[\]\n]+)\]|\{([\p{L}\p{N}]+(?: [\p{L}\p{N}]+)*[?？]?)\})?$)");
    static const QRegularExpression edge(R"(^\|([\p{L}\p{N}]+)\|\s*)");
    static const QRegularExpression tokenRe(R"(([ ]*)(?:<(\/?)(b|strong|i|em)>|([\p{L}\p{N}]+)))", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tagRe(R"(^<(\/?)(b|strong|i|em)>$)", QRegularExpression::CaseInsensitiveOption);
    const auto lines = source.trimmed().split('\n');
    direction_ = header.match(lines.first().trimmed()).captured(1);
    if (direction_.isEmpty()) return;
    QList<QList<Line>> labels;
    QStringList ids;
    const bool isCard = target == Target::Card;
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
                if (parts.size() != 2) return;
                // A -> B, A -> C, B -> D, C -> D. The last edge reuses D.
                if (join_) {
                    if (from != ids[2] || parts.last().trimmed() != ids.last()) return;
                    continue;
                }
                if (i == 3 && lines.size() == 5 && from == ids[1]) join_ = true;
                else if (from != ids.first() || ids.size() >= 4) return;
            } else if (ids.size() == 3 && from == ids[1]) {
                // A -> B, B -> C, B -> A. Only the two outgoing edges of B may have labels.
                if (firstLabelled || i != lines.size() - 1 || parts.size() != 2) return;
                retryEdge = true;
            } else if (parts.size() < 2 || from != ids.last()) return;
        }
        for (int j = i == 1 ? 0 : 1; j < parts.size(); ++j) {
            auto part = parts[j].trimmed();
            if (j > 0 && part.startsWith('|')) {
                const auto annotation = edge.match(part);
                if (!annotation.hasMatch() || metrics.horizontalAdvance(annotation.captured(1)) > wrapWidth) return;
                if (ids.size() == 1) firstLabelled = true;
                edgeLabels_.append(annotation.captured(1));
                part.remove(0, annotation.capturedLength());
            }
            if (retryEdge && part != ids.first()) return;
            const auto match = node.match(part);
            if (!match.hasMatch()) return;
            const auto id = match.captured(1);
            const bool isDiamond = match.capturedLength(3) > 0;
            if (isDiamond) {
                if (ids.size() > 1 || diamondIndex_ >= 0) return;
                diamondIndex_ = static_cast<int>(ids.size());
            }
            if (ids.contains(id)) {
                if (fork_ || (!retryEdge && ids.size() != 2) || id != ids.first() || match.lastCapturedIndex() != 1
                    || i != lines.size() - 1 || j != parts.size() - 1) return;
                cycle_ = true;
                continue;
            }
            ids.append(id);
            const auto wrapped = wrapLabel(match.captured(match.lastCapturedIndex()), isDiamond);
            if (wrapped.isEmpty()) return;
            labels.append(wrapped);
        }
    }
    const bool horizontal = direction_ == "LR" || direction_ == "RL";
    const bool reverse = direction_ == "BT" || direction_ == "RL";
    const bool retry = cycle_ && labels.size() == 3;
    if (retry || diamondIndex_ >= 0 || !edgeLabels_.isEmpty()) {
        // A partly labelled fork puts its children on different ranks.
        if (horizontal || (!fork_ && !retry) || labels.size() != 3 || (!edgeLabels_.isEmpty() && edgeLabels_.size() != 2)) return;
        if (diamondIndex_ >= 0 && diamondIndex_ != (retry ? 1 : 0)) return;
    }
    labels_ = labels;
    auto lineHeight = [&](const QString &label) -> qreal {
        if (target != Target::Reading) return exportHeight - 24;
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
        const qreal height = target == Target::Card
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
        edgeBoxes_.append(QRectF(0, 0, metrics.horizontalAdvance(text) + 4, lineHeight(text) + 4));
        labelRank = qMax(labelRank, edgeBoxes_.last().height() + gap);
    }
    if (retry) {
        const auto &middle = nodes_[1];
        // The diamond outline extends half a pixel to the right of the node axis.
        const qreal axis = margin + middle.width() / 2 - (diamondIndex_ == 1 ? .5 : 0.);
        qreal top = margin;
        for (auto &rect : nodes_) {
            rect.moveTopLeft({axis - rect.width() / 2, top});
            top = rect.bottom() + gap + labelRank;
        }
        // SVG transforms the final rectangle from its center in single precision.
        // Rounding the resulting bottom up for PNG export can add a CSS pixel.
        const auto lastHeight = static_cast<float>(nodes_.last().height());
        const float lastTop = static_cast<float>(nodes_.last().center().y()) - lastHeight / 2;
        size_ = QSizeF(middle.width() + 2 * margin, lastTop + lastHeight + margin);
        if (!edgeBoxes_.isEmpty()) {
            edgeBoxes_[0].moveCenter({axis, (middle.bottom() + nodes_.last().top()) / 2});
            edgeBoxes_[1].moveCenter({axis + (middle.width() - 20) / 6, (nodes_.first().bottom() + middle.top()) / 2});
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
            if (!edgeBoxes_.isEmpty())
                edgeBoxes_[i - 1].moveCenter({leaf.center().x(), rootRect.bottom() + (gap + labelRank) / 2});
            cross += (horizontal ? leaf.height() : nodeWidth) + gap;
            deepest = qMax(deepest, leaf.bottom());
        }
        cross += margin - gap;
        const qreal centerY = (nodes_[1 + (lastBranch - 1) / 2].center().y() + nodes_[1 + lastBranch / 2].center().y()) / 2;
        if (horizontal) {
            if (centerY - rootRect.height() / 2 < margin || centerY + rootRect.height() / 2 > cross - margin) {
                labels_.clear();
                return;
            }
            rootRect.moveCenter({rootRect.center().x(), centerY});
        } else {
            rootRect.moveCenter({cross / 2, rootRect.center().y()});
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
                    return;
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
        return;
    }
    if (cycle_ && horizontal && !qFuzzyCompare(nodes_.first().height(), nodes_[1].height())) {
        // Unequal heights bend both cycle edges at separate x coordinates, adding 20 px separation.
        nodes_[1].translate(20, 0);
        extent += 20;
    }
    size_ = QSizeF(horizontal ? extent - gap + margin : nodeWidth + 2 * margin,
                   horizontal ? maxHeight + 2 * margin : extent - gap + margin);
    for (auto &rect : nodes_) {
        if (horizontal) rect.moveCenter({rect.center().x(), size_.height() / 2});
        if (reverse) rect.moveCenter(QPointF(size_.width(), size_.height()) - rect.center());
    }
}

QString MermaidFlowRenderer::visibleText() const {
    QString text = edgeLabels_.join(QString());
    for (const auto &nodeLines : labels_) {
        for (const auto &row : nodeLines) {
            for (const auto &span : row) text += span.text;
        }
    }
    return text;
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
    QHash<int, QImage> shadows;
    auto rectShadow = [&](int height) -> const QImage & {
        auto it = shadows.find(height);
        if (it == shadows.end()) it = shadows.insert(height, nodeShadow(height));
        return it.value();
    };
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
        QPainterPath shaft(QPointF(source == diamondIndex_ ? -std::abs(startPort) : 0., startPort));
        if (!qFuzzyIsNull(endY - startPort)) {
            const qreal bend = std::copysign(qMin(10. / std::sqrt(2.), std::abs(endY - startPort) / 2), endY - startPort);
            const qreal mid = (backward || (cycle_ && count == 2) || (join_ && target == count - 1)) ? length - gap / 2. : gap / 2.;
            shaft.lineTo(mid - std::abs(bend), startPort);
            shaft.quadTo(mid, startPort, mid, startPort + bend);
            shaft.lineTo(mid, endY - bend);
            shaft.quadTo(mid, endY, mid + std::abs(bend), endY);
        }
        const qreal tip = length + (target == diamondIndex_ ? std::abs(endPort) : 0);
        shaft.lineTo(tip - 8, endY);
        painter.strokePath(shaft, QPen(ink));
        painter.translate(tip - gap, endY);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawPolygon(QPolygonF{{25.5, -6.39}, {36, 0}, {25.5, 6.39}});
        painter.restore();
    };
    const int limit = join_ ? count - 1 : count;
    for (int i = 1; i < limit; ++i) {
        // Mermaid distributes the ports along the edge with 10 px inset at both ends.
        auto port = [&](const QRectF &box) {
            return ((horizontal ? box.height() : box.width()) - 20) * (qreal(i) / limit - .5);
        };
        if (cycle_ && i == 1) {
            const qreal lane = ((horizontal ? nodes_.first().height() : nodeWidth) - 20) / 6.;
            const qreal other = ((horizontal ? nodes_[1].height() : nodes_[1].width()) - 20) / 6.;
            drawEdge(0, 1, -lane, -other);
            drawEdge(1, 0, other, lane);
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
        const qreal y = rect.center().y() + baseline;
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
        painter.fillRect(box, QColor(232, 232, 232, 102));
        drawLine({{edgeLabels_[i], false, false}}, box, 16. - box.height() / 2, box.top() + 2, box.height() - 4, true);
    }
    for (int i = 0; i < count; ++i) {
        const auto &rect = nodes_[i];
        painter.setBrush(QColor("#ECECFF"));
        painter.setPen(QColor("#9370DB"));
        const bool diamond = diamondIndex_ == i;
        if (diamond) {
            // The SVG polygon is shifted half a pixel to the right of its text.
            const qreal side = rect.width() / std::sqrt(2.);
            const int pixels = qRound(side);
            const auto square = QRectF(-side / 2, -side / 2, side, side);
            painter.save();
            painter.translate(rect.center() + QPointF(.5, 0));
            painter.rotate(45);
            // Keep the CSS (1, 2) shadow offset in screen coordinates after rotation.
            const QPointF offsetInSquare(3 / std::sqrt(2.) - 1, 1 / std::sqrt(2.) - 2);
            painter.drawImage(square.adjusted(-margin, -margin, margin, margin).translated(offsetInSquare), nodeShadow(pixels, pixels));
            painter.drawRect(square);
            painter.restore();
        } else {
            painter.drawImage(rect.adjusted(-margin, -margin, margin, margin), rectShadow(qRound(rect.height())));
            painter.drawRect(rect);
        }
        const auto &lines = labels_[i];
        const int lineCount = static_cast<int>(lines.size());
        const qreal step = card ? 24. : svgLineStep;
        const qreal textHeight = rect.height() - (diamond ? 150 : 24);
        const qreal singleHeight = textHeight - (lineCount - 1) * step;
        for (int k = 0; k < lineCount; ++k) {
            const qreal baseline = card ? 5. + (k - (lineCount - 1) / 2.) * 24. : 16. - textHeight / 2 + k * svgLineStep;
            const qreal lineCenterY = rect.center().y() - textHeight / 2 + singleHeight / 2 + k * step;
            const qreal lineTop = lineCount > 1
                ? rect.center().y() + baseline - (metrics.ascent() - 1)
                : lineCenterY + (qRound(singleHeight) - singleHeight) / 2 - qRound(metrics.ascent() / 2.);
            const qreal highlightHeight = lineCount > 1 ? qMax(singleHeight, metrics.height()) : singleHeight;
            drawLine(lines[k], rect, baseline, lineTop, highlightHeight, false);
        }
    }
    return image;
}
