#include "MermaidClassRenderer.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPolygonF>
#include <QRegularExpression>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
QFont classFont(bool card = false, bool bold = false, int pixelSize = 16) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(pixelSize);
    font.setBold(bold);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    return font;
}

constexpr qreal boxPad = 12;
constexpr qreal margin = 8;
constexpr qreal baseGap = 40;

QImage boxShadow(int width, int height) {
    const int m = static_cast<int>(margin);
    QImage shadow((width + 2 * m) * 2, (height + 2 * m) * 2, QImage::Format_ARGB32);
    auto coverage = [m](int pixel, int length, int offset) {
        const qreal x = (pixel + .5) / 2 - m - offset;
        const qreal sigma = 2 * std::sqrt(2.);
        return (std::erf((x + .5) / sigma) - std::erf((x - length - .5) / sigma)) / 2;
    };
    for (int y = 0; y < shadow.height(); ++y) {
        const qreal alpha = 255 * coverage(y, height, 2);
        for (int x = 0; x < shadow.width(); ++x)
            shadow.setPixel(x, y, qRgba(185, 185, 185, qRound(alpha * coverage(x, width, 1))));
    }
    return shadow;
}

bool isPureAscii(const QString &s) {
    return std::all_of(s.cbegin(), s.cend(), [](QChar ch) { return ch.unicode() <= 127; });
}
}

MermaidClassRenderer::MermaidClassRenderer(const QString &source, Target target, qreal readingScale) : target_(target) {
    static const QRegularExpression dirRe(R"(^direction[ \t]+(TD|TB|LR)$)");
    static const QRegularExpression classOpenRe(R"(^class[ \t]+([A-Za-z][A-Za-z0-9_]*)[ \t]*\{$)");
    static const QRegularExpression classDeclRe(R"(^class[ \t]+([A-Za-z][A-Za-z0-9_]*)$)");
    static const QRegularExpression memberRe(R"(^[+\-#~]?[A-Za-z0-9_]+(?:[ \t]+[A-Za-z0-9_]+)*(?:\([A-Za-z0-9_, ]*\))?$)");
    static const QRegularExpression relRe(
        R"re(^([A-Za-z][A-Za-z0-9_]*)(?:[ \t]+"([A-Za-z0-9_*]+)")?[ \t]*(<\|--|--\|>|<\|\.\.|\.\.\|>|\*--|--\*|o--|--o|<--|-->|<\.\.|\.\.>)[ \t]*(?:"([A-Za-z0-9_*]+)"[ \t]+)?([A-Za-z][A-Za-z0-9_]*)(?:[ \t]*:[ \t]*([A-Za-z0-9_ ]+))?$)re");

    const auto lines = source.trimmed().split('\n');
    if (lines.isEmpty() || lines.first().trimmed() != "classDiagram") return;

    QHash<QString, int> indexByName;
    QList<ClassNode> classes;
    QList<Relation> relations;
    bool inBlock = false;
    int blockClass = -1;

    auto ensureClass = [&](const QString &name) -> int {
        const auto it = indexByName.constFind(name);
        if (it != indexByName.cend()) return it.value();
        const int idx = static_cast<int>(classes.size());
        indexByName.insert(name, idx);
        classes.append({name, {}, {}, {}, 17, 0, 0, 0, 0});
        return idx;
    };

    for (int i = 1; i < lines.size(); ++i) {
        const auto line = lines[i].trimmed();
        if (line.isEmpty()) continue;

        if (inBlock) {
            if (line == "}") {
                inBlock = false;
                blockClass = -1;
                continue;
            }
            if (!memberRe.match(line).hasMatch()) return;
            if (line.contains('(')) classes[blockClass].methods.append(line);
            else classes[blockClass].members.append(line);
            continue;
        }

        if (const auto dm = dirRe.match(line); dm.hasMatch()) {
            if (!classes.isEmpty() || !relations.isEmpty()) return;
            horizontal_ = dm.captured(1) == "LR";
            continue;
        }

        if (const auto co = classOpenRe.match(line); co.hasMatch()) {
            blockClass = ensureClass(co.captured(1));
            inBlock = true;
            continue;
        }

        if (const auto cd = classDeclRe.match(line); cd.hasMatch()) {
            ensureClass(cd.captured(1));
            continue;
        }

        if (const auto rm = relRe.match(line); rm.hasMatch()) {
            const QString fromName = rm.captured(1);
            const QString startCard = rm.captured(2);
            const QString op = rm.captured(3);
            const QString endCard = rm.captured(4);
            const QString toName = rm.captured(5);
            const QString label = rm.captured(6).trimmed();
            if (fromName == toName) return;
            if ((!startCard.isEmpty() || !endCard.isEmpty()) && (!label.isEmpty() || horizontal_)) return;
            if (!label.isEmpty() && horizontal_) return;
            if (!startCard.isEmpty() != !endCard.isEmpty()) return;

            const int from = ensureClass(fromName);
            const int to = ensureClass(toName);
            // Support linear chains: each relation extends from the last class to a new class.
            if (relations.isEmpty()) {
                if (from != 0 || to != 1) return;
            } else if (from != relations.last().to || to != static_cast<int>(classes.size()) - 1 || to <= from) {
                return;
            }

            Relation rel;
            rel.from = from;
            rel.to = to;
            rel.dashed = op.contains("..");
            rel.startCard = startCard;
            rel.endCard = endCard;
            rel.label = label;
            if (op == "-->" || op == "..>") rel.endMarker = Marker::Dependency;
            else if (op == "<--" || op == "<..") rel.startMarker = Marker::Dependency;
            else if (op == "--|>" || op == "..|>") rel.endMarker = Marker::Extension;
            else if (op == "<|--" || op == "<|..") rel.startMarker = Marker::Extension;
            else if (op == "*--") rel.startMarker = Marker::Composition;
            else if (op == "--*") rel.endMarker = Marker::Composition;
            else if (op == "o--") rel.startMarker = Marker::Aggregation;
            else if (op == "--o") rel.endMarker = Marker::Aggregation;
            else return;
            relations.append(rel);
            continue;
        }

        return;
    }

    if (inBlock || classes.isEmpty()) return;
    if (classes.size() > 1 && relations.size() != classes.size() - 1) return;

    const bool card = target == Target::Card;
    itemStep_ = card ? 0. : 3.;
    QFont measureNormal = classFont(card, false, 16);
    QFont measureBold = classFont(card, true, 16);
    if (!card) {
        measureNormal.setHintingPreference(QFont::PreferDefaultHinting);
        measureBold.setHintingPreference(QFont::PreferDefaultHinting);
    }
    const QFontMetricsF normalMetrics(measureNormal);
    const QFontMetricsF boldMetrics(measureBold);
    const QFontMetricsF cardMetrics(classFont(card, false, 11));
    auto measureWidth = [&](const QFontMetricsF &metrics, const QString &text) {
        const qreal advance = metrics.horizontalAdvance(text);
        // Chromium SVG getBBox() includes slight subpixel expansion over Qt's Liberation Sans advances.
        return (!card && text.size() > 1) ? advance * 1.002 : advance;
    };

    auto lineHeight = [&](const QString &text) -> qreal {
        if (card) return 24.;
        if (target != Target::Reading) return 17.;
        const bool fallback = text.size() > 1 && !isPureAscii(text);
        const qreal scale = fallback ? qCeil(16 * readingScale) / 16. : readingScale;
        return (qRound(normalMetrics.ascent() * scale) + qRound(normalMetrics.descent() * scale)) / readingScale;
    };

    qreal maxWidth = 0;
    qreal maxHeight = 0;
    for (auto &cls : classes) {
        const qreal lh = lineHeight(cls.name);
        cls.lineHeight = lh;
        const qreal titleW = measureWidth(boldMetrics, cls.name);
        qreal maxItemW = 0;
        for (const auto &m : cls.members) maxItemW = qMax(maxItemW, measureWidth(normalMetrics, m));
        for (const auto &m : cls.methods) maxItemW = qMax(maxItemW, measureWidth(normalMetrics, m));
        // Mermaid measures getBBox() with label centered at x=0 and members/methods starting at x=0.
        const qreal contentW = (cls.members.isEmpty() && cls.methods.isEmpty())
            ? titleW
            : titleW / 2. + qMax(titleW / 2., maxItemW);
        const qreal boxW = contentW + 2 * boxPad;

        const qreal membersH = cls.members.isEmpty()
            ? 0.
            : static_cast<qreal>(cls.members.size()) * lh + static_cast<qreal>(cls.members.size() - 1) * itemStep_;
        const qreal methodsH = cls.methods.isEmpty()
            ? 0.
            : static_cast<qreal>(cls.methods.size()) * lh + static_cast<qreal>(cls.methods.size() - 1) * itemStep_;
        const qreal effectiveMembersH = membersH > 0 ? membersH : boxPad / 2.;

        qreal boxH = 0;
        if (cls.members.isEmpty() && cls.methods.isEmpty()) {
            boxH = lh + 60.;
            cls.divider1 = lh + 24.;
            cls.divider2 = cls.divider1 + 18.;
        } else if (cls.methods.isEmpty()) {
            boxH = lh + membersH + 72.;
            cls.divider1 = lh + 24.;
            cls.divider2 = cls.divider1 + membersH + 24.;
            cls.membersTop = cls.divider1 + boxPad;
        } else {
            boxH = lh + effectiveMembersH + methodsH + 72.;
            cls.divider1 = lh + 24.;
            cls.divider2 = cls.divider1 + (membersH > 0 ? membersH + 24. : 24.);
            cls.membersTop = cls.divider1 + boxPad;
            cls.methodsTop = lh + effectiveMembersH + 60.;
        }

        cls.rect = QRectF(0, 0, boxW, boxH);
        maxWidth = qMax(maxWidth, boxW);
        maxHeight = qMax(maxHeight, boxH);
    }

    auto cardTextHeight = [&]() -> qreal {
        if (card) return 12.;
        if (target != Target::Reading) return 12.;
        return (qRound(cardMetrics.ascent() * readingScale) + qRound(cardMetrics.descent() * readingScale)) / readingScale;
    };

    if (horizontal_) {
        qreal x = margin;
        const qreal centerY = margin + maxHeight / 2.;
        for (auto &cls : classes) {
            cls.rect.moveCenter({x + cls.rect.width() / 2., centerY});
            x = cls.rect.right() + baseGap;
        }
        size_ = QSizeF(x - baseGap + margin, maxHeight + 2 * margin);
    } else {
        const qreal centerX = margin + maxWidth / 2.;
        qreal y = margin;
        for (int i = 0; i < classes.size(); ++i) {
            classes[i].rect.moveTopLeft({centerX - classes[i].rect.width() / 2., y});
            y = classes[i].rect.bottom();
            if (i < relations.size()) {
                auto &rel = relations[i];
                if (!rel.startCard.isEmpty()) {
                    const qreal ch = cardTextHeight();
                    y += baseGap + 20. + 2. * ch;
                } else if (!rel.label.isEmpty()) {
                    const qreal lw = normalMetrics.horizontalAdvance(rel.label) + 4.;
                    const qreal lh = lineHeight(rel.label) + 4.;
                    const qreal totalGap = 2. * baseGap + lh;
                    rel.labelBox = QRectF(centerX - lw / 2., y + baseGap, lw, lh);
                    y += totalGap;
                } else {
                    y += baseGap;
                }
            }
        }
        size_ = QSizeF(maxWidth + 2 * margin, y + margin);
    }

    if (card) size_.setWidth(qCeil(size_.width()));
    classes_ = std::move(classes);
    relations_ = std::move(relations);
}

QString MermaidClassRenderer::visibleText() const {
    QString text;
    for (const auto &rel : relations_) {
        if (!rel.label.isEmpty()) text += rel.label;
    }
    for (const auto &rel : relations_) {
        if (!rel.startCard.isEmpty()) text += rel.startCard;
        if (!rel.endCard.isEmpty()) text += rel.endCard;
    }
    for (const auto &cls : classes_) {
        text += cls.name;
        for (const auto &m : cls.members) text += m;
        for (const auto &m : cls.methods) text += m;
    }
    return text;
}

QImage MermaidClassRenderer::snapshot(QSize pixels, int start, int end) const {
    const bool card = target_ == Target::Card;
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    if (card) {
        painter.scale(qreal(image.width()) / size_.width(), qreal(image.height()) / size_.height());
    } else {
        painter.translate(0, image.height() / 2. - size_.height());
        painter.scale(2, 2);
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::Antialiasing);

    const QColor border("#9370DB");
    const QColor fill("#ECECFF");
    const QColor ink("#333333");
    const QFont normalFont = classFont(card, false, 16);
    const QFont boldFont = classFont(card, true, 16);
    const QFont cardFont = classFont(card, false, 11);
    const QFontMetricsF normalMetrics(normalFont);
    const QFontMetricsF boldMetrics(boldFont);
    const QFontMetricsF cardMetrics(cardFont);

    // Draw relations first (under boxes and labels).
    for (const auto &rel : relations_) {
        const auto &fromRect = classes_[rel.from].rect;
        const auto &toRect = classes_[rel.to].rect;

        auto drawMarker = [&](QPointF tip, qreal angleDeg, Marker marker, bool atStart) {
            if (marker == Marker::None) return;
            painter.save();
            painter.translate(tip);
            painter.rotate(angleDeg);
            if (atStart) painter.scale(-1, 1);
            if (marker == Marker::Dependency) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(ink);
                // Tip at x=-4 from target edge, wings at x=-13, notch at x=-8.
                painter.drawPolygon(QPolygonF{{-4., 0.}, {-13., 6.}, {-8., 0.}, {-13., -6.}});
            } else if (marker == Marker::Extension) {
                painter.setPen(QPen(ink, 2.0));
                painter.setBrush(Qt::NoBrush);
                painter.drawPolygon(QPolygonF{{-8., 0.}, {-17.25, 6.5}, {-17.25, -6.5}});
            } else if (marker == Marker::Composition || marker == Marker::Aggregation) {
                painter.setPen(marker == Marker::Composition ? QPen(Qt::NoPen) : QPen(ink, 2.0));
                painter.setBrush(marker == Marker::Composition ? QBrush(ink) : QBrush(Qt::NoBrush));
                painter.drawPolygon(QPolygonF{{-2.25, 0.}, {-10.75, 6.}, {-19.25, 0.}, {-10.75, -6.}});
            }
            painter.restore();
        };

        auto insetFor = [](Marker m) -> qreal {
            if (m == Marker::Dependency) return 6.;
            if (m == Marker::Extension || m == Marker::Composition || m == Marker::Aggregation) return 17.25;
            return 0.;
        };

        QPointF p1 = horizontal_ ? QPointF(fromRect.right(), fromRect.center().y()) : QPointF(fromRect.center().x(), fromRect.bottom());
        QPointF p2 = horizontal_ ? QPointF(toRect.left(), toRect.center().y()) : QPointF(toRect.center().x(), toRect.top());
        const qreal angle = horizontal_ ? 0. : 90.;
        const qreal startInset = insetFor(rel.startMarker);
        const qreal endInset = insetFor(rel.endMarker) + (rel.dashed && rel.endMarker == Marker::Extension ? 4. : 0.);
        QPointF s1 = horizontal_ ? QPointF(p1.x() + startInset, p1.y()) : QPointF(p1.x(), p1.y() + startInset);
        QPointF s2 = horizontal_ ? QPointF(p2.x() - endInset, p2.y()) : QPointF(p2.x(), p2.y() - endInset);

        QPen pen(ink, 1.0, Qt::SolidLine, Qt::FlatCap);
        if (rel.dashed) pen.setDashPattern({2.0, 2.0});
        painter.setPen(pen);
        painter.drawLine(s1, s2);

        drawMarker(p1, angle, rel.startMarker, true);
        drawMarker(p2, angle, rel.endMarker, false);
    }

    int offset = 0;
    auto drawTextWithHighlight = [&](const QString &text, const QFont &font, const QFontMetricsF &m,
                                     qreal x, qreal baseline, qreal highlightTop, qreal highlightHeight,
                                     const QColor &highlightColor) {
        const int length = static_cast<int>(text.size());
        if (start < end && start < offset + length && end > offset) {
            const qreal left = m.horizontalAdvance(text, qMax(0, start - offset));
            const qreal right = m.horizontalAdvance(text, qMin(length, end - offset));
            painter.fillRect(QRectF(x + left, highlightTop, right - left, highlightHeight), highlightColor);
        }
        offset += length;
        painter.setFont(font);
        painter.setPen(ink);
        painter.drawText(QPointF(x, baseline), text);
    };

    // 1. Edge labels
    for (const auto &rel : relations_) {
        if (rel.label.isEmpty()) continue;
        painter.fillRect(rel.labelBox, fill);
        const qreal w = normalMetrics.horizontalAdvance(rel.label);
        const qreal x = rel.labelBox.center().x() - w / 2.;
        const qreal h = rel.labelBox.height() - 4.;
        drawTextWithHighlight(rel.label, normalFont, normalMetrics, x,
                              rel.labelBox.top() + 16., rel.labelBox.top() + 2., h,
                              QColor("#2f8bff"));
    }

    // 2. Cardinalities
    for (const auto &rel : relations_) {
        const auto &fromRect = classes_[rel.from].rect;
        const auto &toRect = classes_[rel.to].rect;
        const qreal cx = fromRect.center().x();
        if (!rel.startCard.isEmpty()) {
            const qreal w = cardMetrics.horizontalAdvance(rel.startCard);
            const qreal tx = cx - 5. - w;
            const qreal ty = fromRect.bottom() + 10.;
            drawTextWithHighlight(rel.startCard, cardFont, cardMetrics, tx, ty + 4., ty - 6., 12.,
                                  QColor(0, 115, 255, 204));
        }
        if (!rel.endCard.isEmpty()) {
            const qreal tx = cx + 11.;
            const qreal ty = toRect.top() - 16.;
            drawTextWithHighlight(rel.endCard, cardFont, cardMetrics, tx, ty + 4., ty - 6., 12.,
                                  QColor(0, 115, 255, 204));
        }
    }

    // 3. Class boxes and text
    for (const auto &cls : classes_) {
        const auto &rect = cls.rect;
        painter.drawImage(rect.adjusted(-margin, -margin, margin, margin),
                          boxShadow(qRound(rect.width()), qRound(rect.height())));
        painter.setBrush(fill);
        painter.setPen(QPen(border, 1.3));
        painter.drawRect(rect);
        painter.drawLine(QPointF(rect.left(), rect.top() + cls.divider1),
                         QPointF(rect.right(), rect.top() + cls.divider1));
        painter.drawLine(QPointF(rect.left(), rect.top() + cls.divider2),
                         QPointF(rect.right(), rect.top() + cls.divider2));

        const qreal lh = cls.lineHeight;
        const qreal baselineOffset = card ? 17. : 33. - lh;
        const qreal titleW = boldMetrics.horizontalAdvance(cls.name);
        const qreal titleTop = rect.top() + boxPad;
        const qreal hlTopOffset = 1.;
        drawTextWithHighlight(cls.name, boldFont, boldMetrics, rect.center().x() - titleW / 2.,
                              titleTop + baselineOffset, titleTop + hlTopOffset, lh, QColor("#2f8bff"));

        const qreal itemX = rect.left() + boxPad;
        for (int j = 0; j < cls.members.size(); ++j) {
            const qreal rowTop = rect.top() + cls.membersTop + j * (lh + itemStep_);
            drawTextWithHighlight(cls.members[j], normalFont, normalMetrics, itemX,
                                  rowTop + baselineOffset, rowTop + hlTopOffset, lh, QColor("#2f8bff"));
        }
        for (int j = 0; j < cls.methods.size(); ++j) {
            const qreal rowTop = rect.top() + cls.methodsTop + j * (lh + itemStep_);
            drawTextWithHighlight(cls.methods[j], normalFont, normalMetrics, itemX,
                                  rowTop + baselineOffset, rowTop + hlTopOffset, lh, QColor("#2f8bff"));
        }
    }

    return image;
}
