#include "MermaidSequenceRenderer.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPolygonF>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <cmath>

namespace {
QFont sequenceFont(bool card = false) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(16);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    return font;
}

constexpr int actorWidth = 150;
constexpr int actorMargin = 50;
constexpr int actorStride = actorWidth + actorMargin;
constexpr int diagramMarginX = 50;
constexpr int diagramMarginY = 10;
constexpr qreal maxStandardTextWidth = 120;

bool isReservedKeyword(const QString &id) {
    static const QSet<QString> keywords{
        "participant", "actor", "as", "note", "loop", "alt", "else", "opt", "par", "and",
        "critical", "option", "break", "rect", "box", "end", "activate", "deactivate",
        "autonumber", "title", "link", "links", "create", "destroy", "properties"
    };
    return keywords.contains(id.toLower());
}
}

MermaidSequenceRenderer::MermaidSequenceRenderer(const QString &source, Target target, qreal readingScale) : target_(target) {
    static const QRegularExpression participantRe(R"(^participant[ \t]+([A-Za-z0-9_]+)(?:[ \t]+as[ \t]+([\p{L}\p{N}][\p{L}\p{N} ._-]*))?$)");
    static const QRegularExpression messageRe(R"(^([A-Za-z0-9_]+)[ \t]*(-->>|->>|-->|->)[ \t]*([A-Za-z0-9_]+)[ \t]*:[ \t]*([\p{L}\p{N}][\p{L}\p{N} ._-]*)$)");

    const auto lines = source.trimmed().split('\n');
    if (lines.isEmpty() || lines.first().trimmed() != "sequenceDiagram") return;

    const QFontMetricsF metrics(sequenceFont(target == Target::Card));
    QHash<QString, int> indexById;
    QList<Participant> participants;
    QList<Message> messages;

    auto ensureParticipant = [&](const QString &id, const QString &label, bool explicitDecl) -> int {
        if (isReservedKeyword(id)) return -1;
        if (metrics.horizontalAdvance(label) > maxStandardTextWidth) return -1;
        const auto it = indexById.constFind(id);
        if (it != indexById.cend()) {
            if (explicitDecl) return -1;
            return it.value();
        }
        const int idx = static_cast<int>(participants.size());
        indexById.insert(id, idx);
        participants.append({id, label});
        return idx;
    };

    for (int i = 1; i < lines.size(); ++i) {
        const auto line = lines[i].trimmed();
        if (line.isEmpty()) continue;

        if (const auto pm = participantRe.match(line); pm.hasMatch()) {
            const QString id = pm.captured(1);
            const QString label = pm.capturedLength(2) > 0 ? pm.captured(2).trimmed() : id;
            if (ensureParticipant(id, label, true) < 0) return;
            continue;
        }

        if (const auto mm = messageRe.match(line); mm.hasMatch()) {
            const QString fromId = mm.captured(1);
            const QString arrow = mm.captured(2);
            const QString toId = mm.captured(3);
            const QString text = mm.captured(4).trimmed();
            if (fromId == toId || metrics.horizontalAdvance(text) > maxStandardTextWidth) return;
            const int from = ensureParticipant(fromId, fromId, false);
            const int to = ensureParticipant(toId, toId, false);
            if (from < 0 || to < 0) return;
            messages.append({from, to, arrow.startsWith("--"), arrow.endsWith(">>"), text});
            continue;
        }

        return;
    }

    if (participants.size() < 2 || messages.isEmpty()) return;

    // Mermaid's calculateTextDimensions measures 16 px sans-serif as 24 px offscreen,
    // 23 px under scaled WebEngine reading views, and 22 px in in-place HTML cards.
    textHeight_ = target == Target::Card ? 22 : (target == Target::Reading && readingScale > 1.01 ? 23 : 24);
    actorHeight_ = 56 + textHeight_;
    const int messageStep = 10 + 2 * textHeight_;
    bottomY_ = actorHeight_ + static_cast<int>(messages.size()) * messageStep + 20;
    const int width = static_cast<int>(participants.size()) * actorStride + actorMargin;
    const int height = bottomY_ + actorHeight_ + 51;

    participants_ = std::move(participants);
    messages_ = std::move(messages);
    size_ = QSizeF(width, height);
}

QString MermaidSequenceRenderer::visibleText() const {
    QString text;
    for (int i = static_cast<int>(participants_.size()) - 1; i >= 0; --i) text += participants_[i].label;
    for (int i = static_cast<int>(participants_.size()) - 1; i >= 0; --i) text += participants_[i].label;
    for (const auto &msg : messages_) text += msg.text;
    return text;
}

QImage MermaidSequenceRenderer::snapshot(QSize pixels, int start, int end) const {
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
    painter.translate(diagramMarginX, diagramMarginY);
    painter.setRenderHint(QPainter::Antialiasing);

    const QFont font = sequenceFont(card);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    const QColor border("#9370DB");
    const QColor fill("#ECECFF");
    const QColor ink("#333333");

    const int count = static_cast<int>(participants_.size());
    auto actorCenter = [](int index) { return index * actorStride + actorWidth / 2.; };

    // Lifelines: CSS `line { stroke-width: 2px }` overrides the presentation 0.5px attribute.
    painter.setPen(QPen(border, 2.0, Qt::SolidLine, Qt::FlatCap));
    for (int i = 0; i < count; ++i) {
        const qreal cx = actorCenter(i);
        painter.drawLine(QPointF(cx, actorHeight_), QPointF(cx, bottomY_));
    }

    int offset = 0;
    auto drawCenteredText = [&](const QString &label, qreal cx, qreal baseline, qreal highlightTop, const QColor &color) {
        const qreal width = metrics.horizontalAdvance(label);
        const qreal x = cx - width / 2;
        const int length = static_cast<int>(label.size());
        if (start < end && start < offset + length && end > offset) {
            const qreal left = metrics.horizontalAdvance(label, qMax(0, start - offset));
            const qreal right = metrics.horizontalAdvance(label, qMin(length, end - offset));
            painter.fillRect(QRectF(x + left, highlightTop, right - left, 17.5), QColor(0, 115, 255, 204));
        }
        offset += length;
        painter.setPen(color);
        painter.drawText(QPointF(x, baseline), label);
    };

    auto drawActorRow = [&](qreal top) {
        for (int i = count - 1; i >= 0; --i) {
            const QRectF box(i * actorStride, top, actorWidth, actorHeight_);
            painter.setBrush(fill);
            painter.setPen(QPen(border, 1.0));
            painter.drawRoundedRect(box, 6, 6);
            drawCenteredText(participants_[i].label, box.center().x(), box.center().y() + 6.0,
                             box.center().y() - 8.5, Qt::black);
        }
    };

    // Match Mermaid's DOM order: bottom actors (reversed), top actors (reversed), then messages.
    drawActorRow(bottomY_);
    drawActorRow(0);

    const int messageStep = 10 + 2 * textHeight_;
    for (int i = 0; i < messages_.size(); ++i) {
        const auto &msg = messages_[i];
        const qreal msgStartY = actorHeight_ + 10 + i * messageStep;
        const qreal textY = msgStartY + 5;
        const qreal lineY = msgStartY + 2 * textHeight_;
        const qreal fromX = actorCenter(msg.from);
        const qreal toX = actorCenter(msg.to);
        const bool rightward = toX > fromX;
        const qreal x1 = fromX + (rightward ? 1. : -1.);
        const qreal x2 = msg.arrow ? (toX + (rightward ? -7. : 7.)) : (toX + (rightward ? -1. : 4.));
        const qreal textX = qRound((x1 + x2) / 2.);

        drawCenteredText(msg.text, textX, textY + 20.0, textY + 6.2, ink);

        QPen pen(ink, 1.5, Qt::SolidLine, Qt::FlatCap);
        if (msg.dashed) pen.setDashPattern({2.0, 2.0});
        painter.setPen(pen);
        painter.drawLine(QPointF(x1, lineY), QPointF(x2, lineY));

        if (msg.arrow) {
            const qreal dir = rightward ? 1. : -1.;
            painter.setPen(Qt::NoPen);
            painter.setBrush(ink);
            painter.drawPolygon(QPolygonF{
                {x2 - 7.5 * dir, lineY - 5.},
                {x2 + 2.5 * dir, lineY},
                {x2 - 7.5 * dir, lineY + 5.}
            });
        }
    }

    return image;
}
