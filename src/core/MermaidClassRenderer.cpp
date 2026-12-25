#include "MermaidClassRenderer.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QQueue>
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
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

constexpr qreal boxPad = 12;
constexpr qreal margin = 12;
constexpr qreal baseGap = 40;

void paintClassCard(QPainter &painter, const QRectF &rect, qreal divider1, qreal divider2) {
    constexpr qreal r = 7.0;
    QPainterPath cardPath;
    cardPath.addRoundedRect(rect, r, r);

    // Soft layered vector shadow.
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(15, 23, 42, 10));
    painter.drawPath(cardPath.translated(0.0, 2.5));
    painter.setBrush(QColor(15, 23, 42, 16));
    painter.drawPath(cardPath.translated(0.0, 1.2));

    // White body + subtle lavender header band clipped to rounded card.
    painter.setClipPath(cardPath);
    painter.fillRect(rect, QColor("#ffffff"));
    QLinearGradient headerGrad(rect.topLeft(), QPointF(rect.left(), rect.top() + divider1));
    headerGrad.setColorAt(0.0, QColor("#f7f5ff"));
    headerGrad.setColorAt(1.0, QColor("#ece8ff"));
    painter.fillRect(QRectF(rect.left(), rect.top(), rect.width(), divider1), headerGrad);

    // Subtle interior dividers.
    painter.setPen(QPen(QColor("#d8d2f4"), 1.0));
    painter.drawLine(QPointF(rect.left(), rect.top() + divider1),
                     QPointF(rect.right(), rect.top() + divider1));
    painter.drawLine(QPointF(rect.left(), rect.top() + divider2),
                     QPointF(rect.right(), rect.top() + divider2));
    painter.restore();

    // Crisp outer border.
    painter.save();
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor("#8b7ad8"), 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(cardPath);
    painter.restore();
}

bool isPureAscii(const QString &s) {
    return std::all_of(s.cbegin(), s.cend(), [](QChar ch) { return ch.unicode() <= 127; });
}
}

MermaidClassRenderer::MermaidClassRenderer(const QString &source, Target target, qreal readingScale) : target_(target) {
    if (parseSimple(source, readingScale)) return;
    horizontal_ = false;
    reverse_ = false;
    classes_.clear();
    relations_.clear();
    size_ = {};
    if (parseExtended(source)) extended_ = true;
}

bool MermaidClassRenderer::parseSimple(const QString &source, qreal readingScale) {
    static const QRegularExpression dirRe(R"(^direction[ \t]+(TD|TB|LR)$)");
    static const QRegularExpression classOpenRe(R"(^class[ \t]+([A-Za-z][A-Za-z0-9_]*)[ \t]*\{$)");
    static const QRegularExpression classDeclRe(R"(^class[ \t]+([A-Za-z][A-Za-z0-9_]*)$)");
    static const QRegularExpression memberRe(R"(^[+\-#~]?[A-Za-z0-9_]+(?:[ \t]+[A-Za-z0-9_]+)*(?:\([A-Za-z0-9_, ]*\))?$)");
    static const QRegularExpression relRe(
        R"re(^([A-Za-z][A-Za-z0-9_]*)(?:[ \t]+"([A-Za-z0-9_*]+)")?[ \t]*(<\|--|--\|>|<\|\.\.|\.\.\|>|\*--|--\*|o--|--o|<--|-->|<\.\.|\.\.>)[ \t]*(?:"([A-Za-z0-9_*]+)"[ \t]+)?([A-Za-z][A-Za-z0-9_]*)(?:[ \t]*:[ \t]*([A-Za-z0-9_ ]+))?$)re");

    const auto lines = source.trimmed().split('\n');
    if (lines.isEmpty() || lines.first().trimmed() != "classDiagram") return false;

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
        classes.append({name, name, {}, {}, {}, {}, 17, 0, 0, 0, 0, 0, 0});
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
            if (!memberRe.match(line).hasMatch()) return false;
            if (line.contains('(')) classes[blockClass].methods.append(line);
            else classes[blockClass].members.append(line);
            continue;
        }

        if (const auto dm = dirRe.match(line); dm.hasMatch()) {
            if (!classes.isEmpty() || !relations.isEmpty()) return false;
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
            if (fromName == toName) return false;
            if ((!startCard.isEmpty() || !endCard.isEmpty()) && (!label.isEmpty() || horizontal_)) return false;
            if (!label.isEmpty() && horizontal_) return false;
            if (!startCard.isEmpty() != !endCard.isEmpty()) return false;

            const int from = ensureClass(fromName);
            const int to = ensureClass(toName);
            // Support linear chains: each relation extends from the last class to a new class.
            if (relations.isEmpty()) {
                if (from != 0 || to != 1) return false;
            } else if (from != relations.last().to || to != static_cast<int>(classes.size()) - 1 || to <= from) {
                return false;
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
            else return false;
            relations.append(rel);
            continue;
        }

        return false;
    }

    if (inBlock || classes.isEmpty()) return false;
    if (classes.size() > 1 && relations.size() != classes.size() - 1) return false;

    const bool card = target_ == Target::Card;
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
        if (target_ != Target::Reading) return 17.;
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
        if (target_ != Target::Reading) return 12.;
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
    return true;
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
        if (!cls.annotation.isEmpty()) text += cls.annotation;
        text += cls.name;
        for (const auto &m : cls.members) text += m;
        for (const auto &m : cls.methods) text += m;
    }
    return text;
}

void MermaidClassRenderer::paint(QPainter &painter, const QRectF &box, int start, int end) const {
    if (!isValid() || size_.width() <= 0 || size_.height() <= 0 || box.isEmpty()) return;
    painter.save();
    painter.translate(box.topLeft());
    painter.scale(box.width() / size_.width(), box.height() / size_.height());
    if (extended_) paintExtended(painter, start, end);
    else paintSimple(painter, start, end);
    painter.restore();
}

QImage MermaidClassRenderer::snapshot(QSize pixels, int start, int end) const {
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

void MermaidClassRenderer::paintSimple(QPainter &painter, int start, int end) const {
    const bool card = target_ == Target::Card;
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QColor ink("#2c3340");
    const QColor edgeColor("#475569");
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
                painter.setBrush(edgeColor);
                painter.drawPolygon(QPolygonF{{-1., 0.}, {-11., 5.0}, {-8.5, 0.}, {-11., -5.0}});
            } else if (marker == Marker::Extension) {
                painter.setPen(QPen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(Qt::white);
                painter.drawPolygon(QPolygonF{{-1.5, 0.}, {-13.5, 6.2}, {-13.5, -6.2}});
            } else if (marker == Marker::Composition || marker == Marker::Aggregation) {
                painter.setPen(QPen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(marker == Marker::Composition ? QBrush(edgeColor) : QBrush(Qt::white));
                painter.drawPolygon(QPolygonF{{-1.5, 0.}, {-9.0, 5.2}, {-16.5, 0.}, {-9.0, -5.2}});
            }
            painter.restore();
        };

        auto insetFor = [](Marker m) -> qreal {
            if (m == Marker::Dependency) return 8.;
            if (m == Marker::Extension) return 13.5;
            if (m == Marker::Composition || m == Marker::Aggregation) return 16.5;
            return 0.;
        };

        const QPointF p1 = horizontal_ ? QPointF(fromRect.right(), fromRect.center().y()) : QPointF(fromRect.center().x(), fromRect.bottom());
        const QPointF p2 = horizontal_ ? QPointF(toRect.left(), toRect.center().y()) : QPointF(toRect.center().x(), toRect.top());
        const qreal angle = horizontal_ ? 0. : 90.;
        const qreal startInset = insetFor(rel.startMarker);
        const qreal endInset = insetFor(rel.endMarker);
        const QPointF s1 = horizontal_ ? QPointF(p1.x() + startInset, p1.y()) : QPointF(p1.x(), p1.y() + startInset);
        const QPointF s2 = horizontal_ ? QPointF(p2.x() - endInset, p2.y()) : QPointF(p2.x(), p2.y() - endInset);

        QPen pen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        if (rel.dashed) pen.setDashPattern({4.5, 3.5});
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
        const QRectF pill = rel.labelBox.adjusted(-4.0, -2.0, 4.0, 2.0);
        painter.save();
        painter.setPen(QPen(QColor(203, 213, 225, 190), 1.0));
        painter.setBrush(QColor(255, 255, 255, 238));
        painter.drawRoundedRect(pill, 6.0, 6.0);
        painter.restore();
        const qreal w = normalMetrics.horizontalAdvance(rel.label);
        const qreal x = pill.center().x() - w / 2.;
        const qreal ty = pill.center().y() + (normalMetrics.ascent() - normalMetrics.descent()) / 2.0;
        drawTextWithHighlight(rel.label, normalFont, normalMetrics, x,
                              ty, pill.top() + 2., pill.height() - 4.,
                              QColor("#2f8bff"));
    }

    // 2. Cardinalities
    for (const auto &rel : relations_) {
        const auto &fromRect = classes_[rel.from].rect;
        const auto &toRect = classes_[rel.to].rect;
        const qreal cx = fromRect.center().x();
        if (!rel.startCard.isEmpty()) {
            const qreal w = cardMetrics.horizontalAdvance(rel.startCard);
            const qreal tx = cx - 6. - w;
            const qreal ty = fromRect.bottom() + 12.;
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
        paintClassCard(painter, rect, cls.divider1, cls.divider2);

        const qreal lh = cls.lineHeight;
        const qreal titleW = boldMetrics.horizontalAdvance(cls.name);
        const qreal headerCenterY = rect.top() + cls.divider1 / 2.0;
        const qreal titleBaseline = headerCenterY + (boldMetrics.ascent() - boldMetrics.descent()) / 2.0;
        drawTextWithHighlight(cls.name, boldFont, boldMetrics, rect.center().x() - titleW / 2.,
                              titleBaseline, rect.top() + boxPad, lh, QColor("#2f8bff"));

        const qreal itemX = rect.left() + boxPad;
        const qreal baselineOffset = (lh + normalMetrics.ascent() - normalMetrics.descent()) / 2.0;
        for (int j = 0; j < cls.members.size(); ++j) {
            const qreal rowTop = rect.top() + cls.membersTop + j * (lh + itemStep_);
            drawTextWithHighlight(cls.members[j], normalFont, normalMetrics, itemX,
                                  rowTop + baselineOffset, rowTop, lh, QColor("#2f8bff"));
        }
        for (int j = 0; j < cls.methods.size(); ++j) {
            const qreal rowTop = rect.top() + cls.methodsTop + j * (lh + itemStep_);
            drawTextWithHighlight(cls.methods[j], normalFont, normalMetrics, itemX,
                                  rowTop + baselineOffset, rowTop, lh, QColor("#2f8bff"));
        }
    }
}

namespace {
QString formatGenerics(QString s) {
    // Mermaid generics: List~String~ -> List<String>, Map~K, V~ -> Map<K, V>
    while (true) {
        const int first = static_cast<int>(s.indexOf('~'));
        if (first < 0) break;
        const int second = static_cast<int>(s.indexOf('~', first + 1));
        if (second < 0) break;
        s[first] = '<';
        s[second] = '>';
    }
    return s;
}

QPointF rectBoundary(const QRectF &rect, const QPointF &target) {
    const QPointF c = rect.center();
    const qreal dx = target.x() - c.x();
    const qreal dy = target.y() - c.y();
    if (qFuzzyIsNull(dx) && qFuzzyIsNull(dy)) return c;
    const qreal tx = qFuzzyIsNull(dx) ? 1e9 : (rect.width() / 2.0) / std::abs(dx);
    const qreal ty = qFuzzyIsNull(dy) ? 1e9 : (rect.height() / 2.0) / std::abs(dy);
    const qreal t = qMin(tx, ty);
    return c + QPointF(dx * t, dy * t);
}
} // namespace

bool MermaidClassRenderer::parseExtended(const QString &source) {
    QString normalized = source;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace('\r', '\n');
    const auto lines = normalized.trimmed().split('\n');
    if (lines.isEmpty() || lines.first().trimmed() != "classDiagram") return false;

    static const QRegularExpression dirRe(R"(^direction[ \t]+(TD|TB|BT|LR|RL)$)");
    static const QRegularExpression classOpenRe(R"(^class[ \t]+([A-Za-z_][A-Za-z0-9_~,-]*)(?:[ \t]*\[\"([^\"]+)\"\])?[ \t]*\{$)");
    static const QRegularExpression classDeclRe(R"(^class[ \t]+([A-Za-z_][A-Za-z0-9_~,-]*)(?:[ \t]*\[\"([^\"]+)\"\])?$)");
    static const QRegularExpression annoStandaloneRe(R"(^(<<[^>]+>>)[ \t]+([A-Za-z_][A-Za-z0-9_~,-]*)$)");
    static const QRegularExpression annoInlineRe(R"(^(<<[^>]+>>)$)");
    static const QRegularExpression relRe(
        R"re(^([A-Za-z_][A-Za-z0-9_~,-]*)(?:[ \t]+"([^"]+)")?[ \t]*(<\|--|--\|>|<\|\.\.|\.\.\|>|\*--|--\*|o--|--o|<--|-->|<\.\.|\.\.>|---*|\.\.+)[ \t]*(?:"([^"]+)"[ \t]+)?([A-Za-z_][A-Za-z0-9_~,-]*)(?:[ \t]*:[ \t]*(.+))?$)re");
    static const QRegularExpression inlineMemberRe(R"(^([A-Za-z_][A-Za-z0-9_~,-]*)[ \t]*:[ \t]*(.+)$)");

    QHash<QString, int> indexById;
    bool inBlock = false;
    int blockClass = -1;

    auto ensureClass = [&](const QString &rawId, const QString &displayName = {}) -> int {
        const QString baseId = rawId.section('~', 0, 0);
        const auto it = indexById.constFind(baseId);
        if (it != indexById.cend()) {
            if (!displayName.isEmpty()) classes_[it.value()].name = formatGenerics(displayName);
            else if (rawId.contains('~') && !classes_[it.value()].name.contains('<')) classes_[it.value()].name = formatGenerics(rawId);
            return it.value();
        }
        const int idx = static_cast<int>(classes_.size());
        indexById.insert(baseId, idx);
        const QString shown = formatGenerics(displayName.isEmpty() ? rawId : displayName);
        classes_.append({baseId, shown, {}, {}, {}, {}, 18, 0, 0, 0, 0, 0, 0});
        return idx;
    };

    auto addMemberLine = [&](int clsIdx, const QString &raw) {
        const QString formatted = formatGenerics(raw.trimmed());
        if (formatted.isEmpty()) return;
        if (annoInlineRe.match(formatted).hasMatch()) {
            classes_[clsIdx].annotation = formatted;
        } else if (formatted.contains('(')) {
            classes_[clsIdx].methods.append(formatted);
        } else {
            classes_[clsIdx].members.append(formatted);
        }
    };

    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines[i];
        const int commentIdx = static_cast<int>(line.indexOf(QStringLiteral("%%")));
        if (commentIdx >= 0) line = line.left(commentIdx);
        line = line.trimmed();
        if (line.isEmpty()) continue;

        if (inBlock) {
            if (line == "}") {
                inBlock = false;
                blockClass = -1;
                continue;
            }
            addMemberLine(blockClass, line);
            continue;
        }

        if (const auto dm = dirRe.match(line); dm.hasMatch()) {
            const QString d = dm.captured(1);
            horizontal_ = (d == "LR" || d == "RL");
            reverse_ = (d == "BT" || d == "RL");
            continue;
        }
        if (line.startsWith("note ") || line.startsWith("namespace ")) continue;
        if (line == "}") continue;

        if (const auto co = classOpenRe.match(line); co.hasMatch()) {
            blockClass = ensureClass(co.captured(1), co.captured(2));
            inBlock = true;
            continue;
        }
        if (const auto cd = classDeclRe.match(line); cd.hasMatch()) {
            ensureClass(cd.captured(1), cd.captured(2));
            continue;
        }
        if (const auto an = annoStandaloneRe.match(line); an.hasMatch()) {
            const int idx = ensureClass(an.captured(2));
            classes_[idx].annotation = an.captured(1);
            continue;
        }
        if (const auto rm = relRe.match(line); rm.hasMatch()) {
            const QString op = rm.captured(3);
            const int from = ensureClass(rm.captured(1));
            const int to = ensureClass(rm.captured(5));
            Relation rel;
            rel.from = from;
            rel.to = to;
            rel.dashed = op.contains("..");
            rel.startCard = rm.captured(2);
            rel.endCard = rm.captured(4);
            rel.label = formatGenerics(rm.captured(6).trimmed());
            if (op == "-->" || op == "..>") rel.endMarker = Marker::Dependency;
            else if (op == "<--" || op == "<..") rel.startMarker = Marker::Dependency;
            else if (op == "--|>" || op == "..|>") rel.endMarker = Marker::Extension;
            else if (op == "<|--" || op == "<|..") rel.startMarker = Marker::Extension;
            else if (op == "*--") rel.startMarker = Marker::Composition;
            else if (op == "--*") rel.endMarker = Marker::Composition;
            else if (op == "o--") rel.startMarker = Marker::Aggregation;
            else if (op == "--o") rel.endMarker = Marker::Aggregation;
            relations_.append(rel);
            continue;
        }
        if (const auto im = inlineMemberRe.match(line); im.hasMatch()) {
            const int idx = ensureClass(im.captured(1));
            addMemberLine(idx, im.captured(2));
            continue;
        }
        classes_.clear();
        relations_.clear();
        return false;
    }

    if (inBlock || classes_.isEmpty()) {
        classes_.clear();
        relations_.clear();
        return false;
    }

    // 1. Measure every class box.
    const bool card = target_ == Target::Card;
    const QFontMetricsF normalMetrics(classFont(card, false, 15));
    const QFontMetricsF boldMetrics(classFont(card, true, 16));
    const QFontMetricsF annoMetrics(classFont(card, false, 13));
    const qreal lh = 21.0;

    for (auto &cls : classes_) {
        cls.lineHeight = lh;
        qreal w = boldMetrics.horizontalAdvance(cls.name);
        if (!cls.annotation.isEmpty()) w = qMax(w, annoMetrics.horizontalAdvance(cls.annotation));
        for (const auto &m : cls.members) w = qMax(w, normalMetrics.horizontalAdvance(m));
        for (const auto &m : cls.methods) w = qMax(w, normalMetrics.horizontalAdvance(m));
        const qreal boxW = qMax(110.0, static_cast<qreal>(qCeil(w + 2 * boxPad + 8.0)));

        const qreal headerH = (cls.annotation.isEmpty() ? 0.0 : 18.0) + lh + 18.0;
        const qreal membersH = cls.members.isEmpty() ? 10.0 : static_cast<qreal>(cls.members.size()) * lh + 14.0;
        const qreal methodsH = cls.methods.isEmpty() ? 10.0 : static_cast<qreal>(cls.methods.size()) * lh + 14.0;
        cls.divider1 = headerH;
        cls.membersTop = headerH + 7.0;
        cls.divider2 = headerH + membersH;
        cls.methodsTop = cls.divider2 + 7.0;
        cls.rect = QRectF(0, 0, boxW, qCeil(headerH + membersH + methodsH));
    }

    // 2. Layered Sugiyama ranking (orient inheritance parent -> child for clean top-down trees).
    const int n = static_cast<int>(classes_.size());
    QList<QList<int>> adj(n);
    QList<int> indeg(n, 0);
    QList<QPair<int, int>> oriented;
    for (const auto &rel : relations_) {
        if (rel.from == rel.to) continue;
        // Put superclass / container on top: `<|--`, `<|..`, `*--`, `o--` go from->to; `--|>`, `..|>`, `--*`, `--o` go to->from.
        const bool flip = (rel.endMarker == Marker::Extension || rel.endMarker == Marker::Composition || rel.endMarker == Marker::Aggregation)
            && rel.startMarker == Marker::None;
        const int u = flip ? rel.to : rel.from;
        const int v = flip ? rel.from : rel.to;
        oriented.append({u, v});
    }
    // Break cycles via iterative DFS before longest-path ranking.
    QList<QList<int>> rawOut(n);
    for (int e = 0; e < oriented.size(); ++e) rawOut[oriented[e].first].append(e);
    QList<bool> isBack(oriented.size(), false);
    QList<int> dfsState(n, 0);
    for (int root = 0; root < n; ++root) {
        if (dfsState[root] != 0) continue;
        QList<QPair<int, int>> stack{{root, 0}};
        dfsState[root] = 1;
        while (!stack.isEmpty()) {
            auto &[u, idx] = stack.last();
            if (idx >= rawOut[u].size()) { dfsState[u] = 2; stack.removeLast(); continue; }
            const int eIdx = rawOut[u][idx++];
            const int v = oriented[eIdx].second;
            if (dfsState[v] == 1) isBack[eIdx] = true;
            else if (dfsState[v] == 0) { dfsState[v] = 1; stack.append({v, 0}); }
        }
    }
    for (int e = 0; e < oriented.size(); ++e) {
        if (isBack[e]) continue;
        adj[oriented[e].first].append(oriented[e].second);
        ++indeg[oriented[e].second];
    }
    QQueue<int> q;
    for (int i = 0; i < n; ++i) {
        if (indeg[i] == 0) q.enqueue(i);
    }
    while (!q.isEmpty()) {
        const int u = q.dequeue();
        for (const int v : adj[u]) {
            classes_[v].rank = qMax(classes_[v].rank, classes_[u].rank + 1);
            if (--indeg[v] == 0) q.enqueue(v);
        }
    }
    int maxRank = 0;
    for (const auto &c : classes_) maxRank = qMax(maxRank, c.rank);

    QList<QList<int>> layers(maxRank + 1);
    for (int i = 0; i < n; ++i) {
        classes_[i].order = static_cast<int>(layers[classes_[i].rank].size());
        layers[classes_[i].rank].append(i);
    }
    QList<QList<int>> preds(n);
    QList<QList<int>> succs(n);
    for (int e = 0; e < oriented.size(); ++e) {
        if (isBack[e]) continue;
        succs[oriented[e].first].append(oriented[e].second);
        preds[oriented[e].second].append(oriented[e].first);
    }
    auto sortLayer = [&](int r, const QList<QList<int>> &nb) {
        auto &layer = layers[r];
        QList<QPair<qreal, int>> keys;
        for (int idx = 0; idx < layer.size(); ++idx) {
            const int u = layer[idx];
            qreal avg = idx;
            if (!nb[u].isEmpty()) {
                qreal sum = 0;
                for (const int w : nb[u]) sum += classes_[w].order;
                avg = sum / static_cast<qreal>(nb[u].size());
            }
            keys.append({avg, u});
        }
        std::stable_sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (int idx = 0; idx < keys.size(); ++idx) {
            layer[idx] = keys[idx].second;
            classes_[keys[idx].second].order = idx;
        }
    };
    for (int s = 0; s < 4; ++s) {
        for (int r = 1; r <= maxRank; ++r) sortLayer(r, preds);
        for (int r = maxRank - 1; r >= 0; --r) sortLayer(r, succs);
    }

    // 3. Coordinate assignment.
    const qreal rankGap = 62.0;
    const qreal siblingGap = 38.0;
    const qreal pad = 20.0;
    QList<qreal> rankExtent(maxRank + 1, 0.0);
    QList<qreal> crossSpan(maxRank + 1, 0.0);
    qreal maxCross = 0.0;
    for (int r = 0; r <= maxRank; ++r) {
        qreal cross = 0.0;
        for (int k = 0; k < layers[r].size(); ++k) {
            const auto &rc = classes_[layers[r][k]].rect;
            rankExtent[r] = qMax(rankExtent[r], horizontal_ ? rc.width() : rc.height());
            cross += (horizontal_ ? rc.height() : rc.width());
            if (k > 0) cross += siblingGap;
        }
        crossSpan[r] = cross;
        maxCross = qMax(maxCross, cross);
    }
    qreal cursor = pad;
    for (int r = 0; r <= maxRank; ++r) {
        qreal cross = pad + (maxCross - crossSpan[r]) / 2.0;
        for (const int u : layers[r]) {
            auto &rc = classes_[u].rect;
            if (horizontal_) {
                rc.moveTopLeft({cursor + (rankExtent[r] - rc.width()) / 2.0, cross});
                cross += rc.height() + siblingGap;
            } else {
                rc.moveTopLeft({cross, cursor + (rankExtent[r] - rc.height()) / 2.0});
                cross += rc.width() + siblingGap;
            }
        }
        cursor += rankExtent[r] + rankGap;
    }

    QRectF bounds;
    for (const auto &c : classes_) bounds |= c.rect;
    if (reverse_) {
        for (auto &c : classes_) {
            if (horizontal_) c.rect.moveLeft(bounds.left() + bounds.right() - c.rect.right());
            else c.rect.moveTop(bounds.top() + bounds.bottom() - c.rect.bottom());
        }
    }

    // 4. Route relations & label boxes.
    for (auto &rel : relations_) {
        const auto &fr = classes_[rel.from].rect;
        const auto &tr = classes_[rel.to].rect;
        const QPointF p0 = rectBoundary(fr, tr.center());
        const QPointF p3 = rectBoundary(tr, fr.center());
        QPointF p1;
        QPointF p2;
        if (horizontal_) {
            const qreal mx = (p0.x() + p3.x()) / 2.0;
            p1 = {mx, p0.y()};
            p2 = {mx, p3.y()};
        } else {
            const qreal my = (p0.y() + p3.y()) / 2.0;
            p1 = {p0.x(), my};
            p2 = {p3.x(), my};
        }
        rel.points = {p0, p1, p2, p3};
        if (!rel.label.isEmpty()) {
            const QPointF mid = 0.125 * p0 + 0.375 * p1 + 0.375 * p2 + 0.125 * p3;
            const qreal lw = normalMetrics.horizontalAdvance(rel.label) + 10.0;
            rel.labelBox = QRectF(mid.x() - lw / 2.0, mid.y() - 10.5, lw, 21.0);
            bounds |= rel.labelBox;
        }
    }

    const QPointF shift(16.0 - bounds.left(), 16.0 - bounds.top());
    for (auto &c : classes_) c.rect.translate(shift);
    for (auto &rel : relations_) {
        for (auto &pt : rel.points) pt += shift;
        if (rel.labelBox.isValid()) rel.labelBox.translate(shift);
    }
    size_ = QSizeF(qCeil(bounds.width() + 32.0), qCeil(bounds.height() + 32.0));
    return true;
}

void MermaidClassRenderer::paintExtended(QPainter &painter, int start, int end) const {
    const bool card = target_ == Target::Card;
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QColor ink("#2c3340");
    const QColor edgeColor("#475569");
    const QFont normalFont = classFont(card, false, 15);
    const QFont boldFont = classFont(card, true, 16);
    const QFont annoFont = classFont(card, false, 13);
    const QFont cardFont = classFont(card, false, 12);
    const QFontMetricsF normalMetrics(normalFont);
    const QFontMetricsF boldMetrics(boldFont);
    const QFontMetricsF annoMetrics(annoFont);
    const QFontMetricsF cardMetrics(cardFont);

    int offset = 0;
    auto drawText = [&](const QString &text, const QFont &font, const QFontMetricsF &fm, const QPointF &pos, qreal topY, qreal h, const QColor &color = QColor("#2c3340")) {
        const int len = static_cast<int>(text.size());
        if (start < end && start < offset + len && end > offset) {
            const qreal left = fm.horizontalAdvance(text, qMax(0, start - offset));
            const qreal right = fm.horizontalAdvance(text, qMin(len, end - offset));
            painter.fillRect(QRectF(pos.x() + left, topY, right - left, h), QColor("#2f8bff"));
        }
        offset += len;
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(pos, text);
    };

    auto drawUmlMarker = [&](Marker marker, const QPointF &tip, const QPointF &from) {
        if (marker == Marker::None) return;
        const qreal dx = tip.x() - from.x();
        const qreal dy = tip.y() - from.y();
        const qreal len = std::hypot(dx, dy);
        if (len < 1e-4) return;
        const qreal ux = dx / len;
        const qreal uy = dy / len;
        const QPointF perp(-uy, ux);
        painter.save();
        painter.setPen(QPen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (marker == Marker::Dependency) {
            painter.drawLine(tip, tip - QPointF(ux * 10, uy * 10) + perp * 4.8);
            painter.drawLine(tip, tip - QPointF(ux * 10, uy * 10) - perp * 4.8);
        } else if (marker == Marker::Extension) {
            painter.setBrush(Qt::white);
            painter.drawPolygon(QPolygonF{tip, tip - QPointF(ux * 12, uy * 12) + perp * 6.2, tip - QPointF(ux * 12, uy * 12) - perp * 6.2});
        } else if (marker == Marker::Composition || marker == Marker::Aggregation) {
            painter.setBrush(marker == Marker::Composition ? QBrush(edgeColor) : QBrush(Qt::white));
            const QPointF mid = tip - QPointF(ux * 8, uy * 8);
            const QPointF back = tip - QPointF(ux * 16, uy * 16);
            painter.drawPolygon(QPolygonF{tip, mid + perp * 5.2, back, mid - perp * 5.2});
        }
        painter.restore();
    };

    // 1. Relation curves + markers.
    for (const auto &rel : relations_) {
        if (rel.points.size() != 4) continue;
        painter.save();
        QPen pen(edgeColor, 1.5, rel.dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        if (rel.dashed) pen.setDashPattern({4.5, 3.5});
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        QPainterPath path(rel.points[0]);
        path.cubicTo(rel.points[1], rel.points[2], rel.points[3]);
        painter.drawPath(path);
        drawUmlMarker(rel.endMarker, rel.points[3], rel.points[2]);
        drawUmlMarker(rel.startMarker, rel.points[0], rel.points[1]);
        painter.restore();
    }

    // 2. Relation labels.
    for (const auto &rel : relations_) {
        if (rel.label.isEmpty() || !rel.labelBox.isValid()) continue;
        painter.save();
        painter.setPen(QPen(QColor(203, 213, 225, 190), 1.0));
        painter.setBrush(QColor(255, 255, 255, 238));
        painter.drawRoundedRect(rel.labelBox, 6.0, 6.0);
        painter.restore();
        const qreal tx = rel.labelBox.center().x() - normalMetrics.horizontalAdvance(rel.label) / 2.0;
        const qreal ty = rel.labelBox.center().y() + (normalMetrics.ascent() - normalMetrics.descent()) / 2.0;
        drawText(rel.label, normalFont, normalMetrics, QPointF(tx, ty), rel.labelBox.top() + 2, rel.labelBox.height() - 4, ink);
    }

    // 3. Cardinalities.
    for (const auto &rel : relations_) {
        if (rel.points.size() != 4) continue;
        if (!rel.startCard.isEmpty()) {
            const QPointF pt = rel.points[0] + QPointF(6, -6);
            drawText(rel.startCard, cardFont, cardMetrics, pt, pt.y() - 12, 14, edgeColor);
        }
        if (!rel.endCard.isEmpty()) {
            const QPointF pt = rel.points[3] + QPointF(6, -6);
            drawText(rel.endCard, cardFont, cardMetrics, pt, pt.y() - 12, 14, edgeColor);
        }
    }

    // 4. Class boxes.
    for (const auto &cls : classes_) {
        const auto &r = cls.rect;
        paintClassCard(painter, r, cls.divider1, cls.divider2);

        qreal y = r.top() + 10.0;
        if (!cls.annotation.isEmpty()) {
            const qreal aw = annoMetrics.horizontalAdvance(cls.annotation);
            drawText(cls.annotation, annoFont, annoMetrics, QPointF(r.center().x() - aw / 2.0, y + annoMetrics.ascent()), y, 16, QColor("#6b5ca5"));
            y += 18.0;
        }
        const qreal tw = boldMetrics.horizontalAdvance(cls.name);
        drawText(cls.name, boldFont, boldMetrics, QPointF(r.center().x() - tw / 2.0, y + boldMetrics.ascent()), y, cls.lineHeight, ink);

        const qreal itemX = r.left() + boxPad;
        for (int j = 0; j < cls.members.size(); ++j) {
            const qreal rowTop = r.top() + cls.membersTop + j * cls.lineHeight;
            drawText(cls.members[j], normalFont, normalMetrics, QPointF(itemX, rowTop + normalMetrics.ascent()), rowTop, cls.lineHeight, ink);
        }
        for (int j = 0; j < cls.methods.size(); ++j) {
            const qreal rowTop = r.top() + cls.methodsTop + j * cls.lineHeight;
            drawText(cls.methods[j], normalFont, normalMetrics, QPointF(itemX, rowTop + normalMetrics.ascent()), rowTop, cls.lineHeight, ink);
        }
    }
}
