#include "MermaidSequenceRenderer.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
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
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

void paintSeqShadow(QPainter &painter, const QRectF &rect, qreal radius) {
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(15, 23, 42, 10));
    painter.drawRoundedRect(rect.translated(0.0, 2.5), radius, radius);
    painter.setBrush(QColor(15, 23, 42, 16));
    painter.drawRoundedRect(rect.translated(0.0, 1.2), radius, radius);
    painter.restore();
}

QBrush seqCardBrush(const QRectF &rect) {
    QLinearGradient grad(rect.topLeft(), rect.bottomLeft());
    grad.setColorAt(0.0, QColor("#faf9ff"));
    grad.setColorAt(1.0, QColor("#eeecff"));
    return grad;
}

void drawSeqArrowHead(QPainter &painter, const QPointF &tip, qreal dir, const QColor &color) {
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPolygon(QPolygonF{
        tip,
        tip + QPointF(-9.0 * dir, -4.4),
        tip + QPointF(-7.0 * dir, 0.0),
        tip + QPointF(-9.0 * dir, 4.4)
    });
    painter.restore();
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
    if (parseSimple(source, readingScale)) return;
    participants_.clear();
    messages_.clear();
    size_ = {};
    if (parseExtended(source)) {
        extended_ = true;
    } else {
        title_.clear();
        participants_.clear();
        events_.clear();
        activations_.clear();
        blocks_.clear();
        size_ = {};
    }
}

bool MermaidSequenceRenderer::parseSimple(const QString &source, qreal readingScale) {
    static const QRegularExpression participantRe(R"(^participant[ \t]+([A-Za-z0-9_]+)(?:[ \t]+as[ \t]+([\p{L}\p{N}][\p{L}\p{N} ._-]*))?$)");
    static const QRegularExpression messageRe(R"(^([A-Za-z0-9_]+)[ \t]*(-->>|->>|-->|->)[ \t]*([A-Za-z0-9_]+)[ \t]*:[ \t]*([\p{L}\p{N}][\p{L}\p{N} ._-]*)$)");

    const auto lines = source.trimmed().split('\n');
    if (lines.isEmpty() || lines.first().trimmed() != "sequenceDiagram") return false;

    const QFontMetricsF metrics(sequenceFont(target_ == Target::Card));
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
        participants.append({id, label, false, 0, actorWidth});
        return idx;
    };

    for (int i = 1; i < lines.size(); ++i) {
        const auto line = lines[i].trimmed();
        if (line.isEmpty()) continue;

        if (const auto pm = participantRe.match(line); pm.hasMatch()) {
            const QString id = pm.captured(1);
            const QString label = pm.capturedLength(2) > 0 ? pm.captured(2).trimmed() : id;
            if (ensureParticipant(id, label, true) < 0) return false;
            continue;
        }

        if (const auto mm = messageRe.match(line); mm.hasMatch()) {
            const QString fromId = mm.captured(1);
            const QString arrow = mm.captured(2);
            const QString toId = mm.captured(3);
            const QString text = mm.captured(4).trimmed();
            if (fromId == toId || metrics.horizontalAdvance(text) > maxStandardTextWidth) return false;
            const int from = ensureParticipant(fromId, fromId, false);
            const int to = ensureParticipant(toId, toId, false);
            if (from < 0 || to < 0) return false;
            messages.append({from, to, arrow.startsWith("--"), arrow.endsWith(">>"), text});
            continue;
        }

        return false;
    }

    if (participants.size() < 2 || messages.isEmpty()) return false;

    // Mermaid's calculateTextDimensions measures 16 px sans-serif as 24 px offscreen,
    // 23 px under scaled WebEngine reading views, and 22 px in in-place HTML cards.
    textHeight_ = target_ == Target::Card ? 22 : (target_ == Target::Reading && readingScale > 1.01 ? 23 : 24);
    actorHeight_ = 56 + textHeight_;
    const int messageStep = 10 + 2 * textHeight_;
    bottomY_ = actorHeight_ + static_cast<int>(messages.size()) * messageStep + 20;
    const int width = static_cast<int>(participants.size()) * actorStride + actorMargin;
    const int height = bottomY_ + actorHeight_ + 51;

    participants_ = std::move(participants);
    messages_ = std::move(messages);
    size_ = QSizeF(width, height);
    return true;
}

QString MermaidSequenceRenderer::visibleText() const {
    if (extended_) {
        QString text = title_;
        for (const auto &p : participants_) text += p.label;
        for (const auto &b : blocks_) {
            text += b.kind + b.label;
            for (const auto &d : b.dividers) text += d.label;
        }
        for (const auto &e : events_) text += e.text;
        return text;
    }
    QString text;
    for (int i = static_cast<int>(participants_.size()) - 1; i >= 0; --i) text += participants_[i].label;
    for (int i = static_cast<int>(participants_.size()) - 1; i >= 0; --i) text += participants_[i].label;
    for (const auto &msg : messages_) text += msg.text;
    return text;
}

void MermaidSequenceRenderer::paint(QPainter &painter, const QRectF &box, int start, int end) const {
    if (!isValid() || size_.width() <= 0 || size_.height() <= 0 || box.isEmpty()) return;
    painter.save();
    painter.translate(box.topLeft());
    painter.scale(box.width() / size_.width(), box.height() / size_.height());
    if (extended_) paintExtended(painter, start, end);
    else paintSimple(painter, start, end);
    painter.restore();
}

QImage MermaidSequenceRenderer::snapshot(QSize pixels, int start, int end) const {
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

void MermaidSequenceRenderer::paintSimple(QPainter &painter, int start, int end) const {
    const bool card = target_ == Target::Card;
    painter.translate(diagramMarginX, diagramMarginY);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QFont font = sequenceFont(card);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    const QColor border("#8b7ad8");
    const QColor ink("#2c3340");
    const QColor edgeColor("#475569");
    const QColor lifelineColor("#cbd5e1");

    const int count = static_cast<int>(participants_.size());
    auto actorCenter = [](int index) { return index * actorStride + actorWidth / 2.; };

    QPen lifelinePen(lifelineColor, 1.5, Qt::DashLine, Qt::RoundCap);
    lifelinePen.setDashPattern({5.0, 4.0});
    painter.setPen(lifelinePen);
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

    const qreal centerBaseline = (metrics.ascent() - metrics.descent()) / 2.0;
    auto drawActorRow = [&](qreal top) {
        for (int i = count - 1; i >= 0; --i) {
            const QRectF box(i * actorStride, top, actorWidth, actorHeight_);
            paintSeqShadow(painter, box, 7.0);
            painter.setBrush(seqCardBrush(box));
            painter.setPen(QPen(border, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawRoundedRect(box, 7.0, 7.0);
            drawCenteredText(participants_[i].label, box.center().x(), box.center().y() + centerBaseline,
                             box.center().y() - 8.5, ink);
        }
    };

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
        const qreal dir = rightward ? 1. : -1.;
        const qreal x1 = fromX + dir;
        const qreal x2 = msg.arrow ? (toX - 7.5 * dir) : (toX - dir);
        const qreal textX = (fromX + toX) / 2.0;

        drawCenteredText(msg.text, textX, textY + 20.0, textY + 6.2, ink);

        QPen pen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        if (msg.dashed) pen.setDashPattern({4.5, 3.5});
        painter.setPen(pen);
        painter.drawLine(QPointF(x1, lineY), QPointF(x2, lineY));

        if (msg.arrow) {
            drawSeqArrowHead(painter, QPointF(toX - dir, lineY), dir, edgeColor);
        }
    }
}

bool MermaidSequenceRenderer::parseExtended(const QString &source) {
    QString normalized = source;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    normalized.replace('\r', '\n');
    const auto lines = normalized.trimmed().split('\n');
    if (lines.isEmpty() || lines.first().trimmed() != "sequenceDiagram") return false;

    const QFontMetricsF metrics(sequenceFont(target_ == Target::Card));
    QHash<QString, int> indexById;
    bool autoNumber = false;
    int msgNumber = 0;

    auto ensureParticipant = [&](const QString &id, const QString &label, bool isActor, bool explicitDecl) -> int {
        if (id.isEmpty() || isReservedKeyword(id)) return -1;
        const auto it = indexById.constFind(id);
        if (it != indexById.cend()) {
            if (explicitDecl) {
                participants_[it.value()].label = label;
                participants_[it.value()].isActor = isActor;
            }
            return it.value();
        }
        const int idx = static_cast<int>(participants_.size());
        indexById.insert(id, idx);
        const qreal bw = qMax(110.0, metrics.horizontalAdvance(label) + 32.0);
        participants_.append({id, label, isActor, 0, bw});
        return idx;
    };

    static const QRegularExpression declRe(R"(^(participant|actor)[ \t]+([A-Za-z0-9_.]+)(?:[ \t]+as[ \t]+(.+))?$)");
    static const QRegularExpression noteRe(R"(^Note[ \t]+(left of|right of|over)[ \t]+([A-Za-z0-9_.]+)(?:[ \t]*,[ \t]*([A-Za-z0-9_.]+))?[ \t]*:[ \t]*(.*)$)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression actRe(R"(^(activate|deactivate)[ \t]+([A-Za-z0-9_.]+)$)");
    static const QRegularExpression blockStartRe(R"(^(loop|alt|opt|par|critical|break|rect)(?:[ \t]+(.*))?$)");
    static const QRegularExpression blockDivRe(R"(^(else|and|option)(?:[ \t]+(.*))?$)");
    static const QRegularExpression msgRe(R"(^([A-Za-z0-9_.]+)[ \t]*(<<-->>|<<->>|-->>|->>|-->|->|--x|-x|--\)|-\))([+-]?)[ \t]*([A-Za-z0-9_.]+)[ \t]*:[ \t]*(.*)$)");

    // Track active bars per participant as a stack of start Y positions.
    QHash<int, QList<qreal>> activeStack;
    QList<int> blockStack;
    const qreal actorBoxH = 56.0;
    qreal cursorY = 0;

    // Pass 1: parse structure and build events + control blocks.
    struct PendingAct {
        int participant = 0;
        bool activate = true;
        int eventIndex = 0;
    };
    QList<PendingAct> pendingActs;

    struct RawBlock {
        QString kind;
        QString label;
        QColor tint;
        int depth = 0;
        int startEvent = 0;
        int endEvent = -1;
        QList<QPair<int, QString>> dividers; // (eventIndex, label)
    };
    QList<RawBlock> rawBlocks;

    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines[i];
        const int commentIdx = static_cast<int>(line.indexOf(QStringLiteral("%%")));
        if (commentIdx >= 0) line = line.left(commentIdx);
        line = line.trimmed();
        if (line.isEmpty()) continue;

        if (line == "autonumber") {
            autoNumber = true;
            continue;
        }
        if (line.startsWith("title:") || line.startsWith("title ")) {
            title_ = line.mid(6).trimmed();
            continue;
        }
        if (const auto dm = declRe.match(line); dm.hasMatch()) {
            const bool isActor = dm.captured(1) == "actor";
            const QString id = dm.captured(2);
            const QString label = dm.captured(3).trimmed().isEmpty() ? id : dm.captured(3).trimmed();
            if (ensureParticipant(id, label, isActor, true) < 0) return false;
            continue;
        }
        if (const auto am = actRe.match(line); am.hasMatch()) {
            const int p = ensureParticipant(am.captured(2), am.captured(2), false, false);
            if (p < 0) return false;
            pendingActs.append({p, am.captured(1) == "activate", static_cast<int>(events_.size())});
            continue;
        }
        if (line == "end") {
            if (blockStack.isEmpty()) return false;
            rawBlocks[blockStack.takeLast()].endEvent = static_cast<int>(events_.size());
            continue;
        }
        if (const auto bm = blockStartRe.match(line); bm.hasMatch()) {
            RawBlock rb;
            rb.kind = bm.captured(1);
            rb.label = bm.captured(2).trimmed();
            if (rb.kind == "rect") {
                static const QRegularExpression rgbRe(R"(rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)(?:\s*,\s*([0-9.]+))?\s*\))");
                if (const auto cm = rgbRe.match(rb.label); cm.hasMatch()) {
                    const int alpha = cm.captured(4).isEmpty() ? 70 : qRound(cm.captured(4).toDouble() * 255);
                    rb.tint = QColor(cm.captured(1).toInt(), cm.captured(2).toInt(), cm.captured(3).toInt(), qBound(20, alpha, 160));
                    rb.label.clear();
                } else {
                    const QColor named(rb.label);
                    rb.tint = named.isValid() ? QColor(named.red(), named.green(), named.blue(), 60) : QColor(200, 220, 255, 60);
                    rb.label.clear();
                }
            }
            rb.depth = static_cast<int>(blockStack.size());
            rb.startEvent = static_cast<int>(events_.size());
            blockStack.append(static_cast<int>(rawBlocks.size()));
            rawBlocks.append(rb);
            continue;
        }
        if (const auto dv = blockDivRe.match(line); dv.hasMatch()) {
            if (blockStack.isEmpty()) return false;
            rawBlocks[blockStack.last()].dividers.append({static_cast<int>(events_.size()), dv.captured(2).trimmed()});
            continue;
        }
        if (const auto nm = noteRe.match(line); nm.hasMatch()) {
            const auto posStr = nm.captured(1).toLower();
            const int p1 = ensureParticipant(nm.captured(2), nm.captured(2), false, false);
            const int p2 = nm.captured(3).isEmpty() ? p1 : ensureParticipant(nm.captured(3), nm.captured(3), false, false);
            if (p1 < 0 || p2 < 0) return false;
            SeqEvent ev;
            ev.kind = SeqEvent::Kind::Note;
            ev.from = qMin(p1, p2);
            ev.to = qMax(p1, p2);
            ev.notePos = posStr == "left of" ? NotePlacement::LeftOf : (posStr == "right of" ? NotePlacement::RightOf : NotePlacement::Over);
            ev.text = nm.captured(4).trimmed();
            ev.text.replace(QRegularExpression(QStringLiteral(R"(<br\s*/?>)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral("\n"));
            events_.append(ev);
            continue;
        }
        if (const auto mm = msgRe.match(line); mm.hasMatch()) {
            const int from = ensureParticipant(mm.captured(1), mm.captured(1), false, false);
            const int to = ensureParticipant(mm.captured(4), mm.captured(4), false, false);
            if (from < 0 || to < 0) return false;
            const QString op = mm.captured(2);
            const QString actMod = mm.captured(3);
            QString text = mm.captured(5).trimmed();
            if (autoNumber) text = QString::number(++msgNumber) + ". " + text;

            SeqEvent ev;
            ev.kind = SeqEvent::Kind::Message;
            ev.from = from;
            ev.to = to;
            ev.text = text;
            if (op == "-->>") ev.arrow = ArrowKind::DashedArrow;
            else if (op == "->>") ev.arrow = ArrowKind::SolidArrow;
            else if (op == "-->") ev.arrow = ArrowKind::DashedLine;
            else if (op == "->") ev.arrow = ArrowKind::SolidLine;
            else if (op == "--x") ev.arrow = ArrowKind::DashedCross;
            else if (op == "-x") ev.arrow = ArrowKind::SolidCross;
            else if (op == "--)") ev.arrow = ArrowKind::DashedAsync;
            else if (op == "-)") ev.arrow = ArrowKind::SolidAsync;
            else if (op == "<<-->>") ev.arrow = ArrowKind::BiDashed;
            else if (op == "<<->>") ev.arrow = ArrowKind::BiSolid;

            const int evIdx = static_cast<int>(events_.size());
            events_.append(ev);
            if (actMod == "+") pendingActs.append({to, true, evIdx});
            else if (actMod == "-") pendingActs.append({from, false, evIdx + 1});
            continue;
        }
        return false;
    }

    if (!blockStack.isEmpty() || participants_.isEmpty() || events_.isEmpty()) return false;

    // Pass 2: compute horizontal participant centers (widening gaps for long messages or notes).
    const int pCount = static_cast<int>(participants_.size());
    QList<qreal> gaps(qMax(0, pCount - 1), 60.0);
    for (int i = 0; i + 1 < pCount; ++i) {
        gaps[i] = qMax(gaps[i], (participants_[i].boxWidth + participants_[i + 1].boxWidth) / 2.0 + 36.0);
    }
    qreal leftExtra = 28.0;
    qreal rightExtra = 28.0;
    for (const auto &ev : events_) {
        if (ev.kind == SeqEvent::Kind::Message) {
            const qreal tw = metrics.horizontalAdvance(ev.text) + 32.0;
            if (ev.from == ev.to) {
                if (ev.from + 1 < pCount) gaps[ev.from] = qMax(gaps[ev.from], tw + 46.0);
                else rightExtra = qMax(rightExtra, tw + 56.0);
            } else {
                const int lo = qMin(ev.from, ev.to);
                const int hi = qMax(ev.from, ev.to);
                qreal span = 0;
                for (int k = lo; k < hi; ++k) span += gaps[k];
                if (tw > span) {
                    const qreal add = (tw - span) / (hi - lo);
                    for (int k = lo; k < hi; ++k) gaps[k] += add;
                }
            }
        } else {
            qreal maxLineW = 0;
            for (const auto &ln : ev.text.split('\n')) maxLineW = qMax(maxLineW, metrics.horizontalAdvance(ln));
            const qreal nw = qMax(90.0, maxLineW + 24.0);
            if (ev.notePos == NotePlacement::LeftOf) {
                if (ev.from == 0) leftExtra = qMax(leftExtra, nw + 24.0);
                else gaps[ev.from - 1] = qMax(gaps[ev.from - 1], nw + 32.0);
            } else if (ev.notePos == NotePlacement::RightOf) {
                if (ev.from == pCount - 1) rightExtra = qMax(rightExtra, nw + 24.0);
                else gaps[ev.from] = qMax(gaps[ev.from], nw + 32.0);
            } else if (ev.from == ev.to) {
                if (ev.from == 0) leftExtra = qMax(leftExtra, nw / 2.0 + 20.0);
                if (ev.from == pCount - 1) rightExtra = qMax(rightExtra, nw / 2.0 + 20.0);
            }
        }
    }
    const qreal blockPadX = rawBlocks.isEmpty() ? 0.0 : 22.0;
    qreal x = leftExtra + blockPadX + participants_[0].boxWidth / 2.0;
    participants_[0].centerX = x;
    for (int i = 1; i < pCount; ++i) {
        x += gaps[i - 1];
        participants_[i].centerX = x;
    }
    const qreal totalWidth = participants_.last().centerX + participants_.last().boxWidth / 2.0 + rightExtra + blockPadX;

    // Pass 3: vertical event layout (accounting for control block headers & dividers).
    topOffset_ = title_.isEmpty() ? 16.0 : 48.0;
    actorHeight_ = static_cast<int>(actorBoxH);
    cursorY = topOffset_ + actorBoxH + 20.0;

    QList<qreal> eventTopY(events_.size(), 0.0);
    QList<qreal> eventBottomY(events_.size(), 0.0);
    for (int i = 0; i < events_.size(); ++i) {
        for (const auto &rb : rawBlocks) {
            if (rb.startEvent == i) cursorY += (rb.kind == "rect" ? 12.0 : 30.0);
            for (const auto &dv : rb.dividers) {
                if (dv.first == i) cursorY += 28.0;
            }
        }
        auto &ev = events_[i];
        eventTopY[i] = cursorY;
        if (ev.kind == SeqEvent::Kind::Message) {
            if (ev.from == ev.to) {
                ev.y = cursorY + 22.0;
                ev.height = 54.0;
                cursorY += 62.0;
            } else {
                ev.y = cursorY + 26.0;
                ev.height = 38.0;
                cursorY += 46.0;
            }
        } else {
            const auto noteLines = ev.text.split('\n');
            qreal maxLineW = 0;
            for (const auto &ln : noteLines) maxLineW = qMax(maxLineW, metrics.horizontalAdvance(ln));
            const qreal nw = qMax(90.0, maxLineW + 24.0);
            const qreal nh = static_cast<qreal>(noteLines.size()) * 20.0 + 16.0;
            qreal nx = participants_[ev.from].centerX - nw / 2.0;
            if (ev.notePos == NotePlacement::LeftOf) nx = participants_[ev.from].centerX - nw - 16.0;
            else if (ev.notePos == NotePlacement::RightOf) nx = participants_[ev.from].centerX + 16.0;
            else if (ev.from != ev.to) {
                const qreal spanW = qMax(nw, participants_[ev.to].centerX - participants_[ev.from].centerX + 40.0);
                nx = (participants_[ev.from].centerX + participants_[ev.to].centerX) / 2.0 - spanW / 2.0;
                ev.noteRect = QRectF(nx, cursorY, spanW, nh);
            }
            if (!ev.noteRect.isValid()) ev.noteRect = QRectF(nx, cursorY, nw, nh);
            ev.y = cursorY + nh / 2.0;
            ev.height = nh;
            cursorY += nh + 14.0;
        }
        eventBottomY[i] = cursorY - 6.0;
        for (const auto &rb : rawBlocks) {
            if (rb.endEvent == i + 1) cursorY += 14.0;
        }
    }
    bottomY_ = static_cast<int>(qCeil(cursorY + 14.0));

    // Resolve activation rectangles.
    auto eventBoundaryY = [&](int evIdx) -> qreal {
        if (evIdx <= 0) return topOffset_ + actorBoxH + 12.0;
        if (evIdx >= events_.size()) return bottomY_ - 10.0;
        return events_[evIdx - 1].y;
    };
    for (const auto &pa : pendingActs) {
        if (pa.activate) {
            const qreal sy = pa.eventIndex < events_.size() ? events_[pa.eventIndex].y : eventBoundaryY(pa.eventIndex);
            activeStack[pa.participant].append(sy);
        } else if (!activeStack[pa.participant].isEmpty()) {
            const int depth = static_cast<int>(activeStack[pa.participant].size()) - 1;
            const qreal sy = activeStack[pa.participant].takeLast();
            const qreal ey = qMax(sy + 14.0, eventBoundaryY(pa.eventIndex));
            activations_.append({pa.participant, depth, sy, ey});
        }
    }
    for (auto it = activeStack.begin(); it != activeStack.end(); ++it) {
        while (!it.value().isEmpty()) {
            const int depth = static_cast<int>(it.value().size()) - 1;
            const qreal sy = it.value().takeLast();
            activations_.append({it.key(), depth, sy, static_cast<qreal>(bottomY_ - 8)});
        }
    }

    // Resolve control blocks.
    for (const auto &rb : rawBlocks) {
        if (rb.endEvent <= rb.startEvent) continue;
        ControlBlock cb;
        cb.kind = rb.kind;
        cb.label = rb.label;
        cb.tint = rb.tint;
        cb.depth = rb.depth;
        cb.firstEvent = rb.startEvent;
        cb.lastEvent = rb.endEvent - 1;
        cb.topY = eventTopY[cb.firstEvent] - (rb.kind == "rect" ? 10.0 : 26.0);
        cb.bottomY = eventBottomY[cb.lastEvent] + 10.0;
        qreal minX = participants_.first().centerX;
        qreal maxX = participants_.last().centerX;
        bool hasSpan = false;
        for (int k = cb.firstEvent; k <= cb.lastEvent; ++k) {
            const auto &ev = events_[k];
            const qreal l = qMin(participants_[ev.from].centerX, participants_[ev.to].centerX);
            const qreal r = qMax(participants_[ev.from].centerX, participants_[ev.to].centerX);
            if (!hasSpan) { minX = l; maxX = r; hasSpan = true; }
            else { minX = qMin(minX, l); maxX = qMax(maxX, r); }
        }
        const qreal pad = 28.0 + (2 - qMin(2, cb.depth)) * 8.0;
        cb.leftX = qMax(10.0, minX - pad);
        cb.rightX = qMin(totalWidth - 10.0, maxX + pad);
        for (const auto &dv : rb.dividers) {
            if (dv.first > cb.firstEvent && dv.first <= cb.lastEvent) {
                cb.dividers.append({dv.second, eventTopY[dv.first] - 20.0});
            }
        }
        blocks_.append(cb);
    }

    size_ = QSizeF(qCeil(totalWidth), qCeil(bottomY_ + actorBoxH + 20.0));
    return true;
}

void MermaidSequenceRenderer::paintExtended(QPainter &painter, int start, int end) const {
    const bool card = target_ == Target::Card;
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QFont font = sequenceFont(card);
    const QFont boldFont = [&] { auto f = font; f.setBold(true); return f; }();
    const QFontMetricsF metrics(font);
    const QColor border("#8b7ad8");
    const QColor fill("#f4f2ff");
    const QColor ink("#2c3340");
    const QColor edgeColor("#475569");

    int offset = 0;
    auto drawHighlightText = [&](const QString &label, const QFont &f, const QPointF &pos, qreal hlTop, const QColor &color) {
        const QFontMetricsF fm(f);
        const int len = static_cast<int>(label.size());
        if (start < end && start < offset + len && end > offset) {
            const qreal left = fm.horizontalAdvance(label, qMax(0, start - offset));
            const qreal right = fm.horizontalAdvance(label, qMin(len, end - offset));
            painter.fillRect(QRectF(pos.x() + left, hlTop, right - left, 18.0), QColor(0, 115, 255, 204));
        }
        offset += len;
        painter.setFont(f);
        painter.setPen(color);
        painter.drawText(pos, label);
    };

    // 0. Title.
    if (!title_.isEmpty()) {
        const QFont titleFont = [&] { auto f = boldFont; f.setPixelSize(18); return f; }();
        const QFontMetricsF tfm(titleFont);
        drawHighlightText(title_, titleFont, QPointF((size_.width() - tfm.horizontalAdvance(title_)) / 2.0, 30.0), 14.0, ink);
    }

    // 1. Background rect highlights.
    for (const auto &cb : blocks_) {
        if (cb.kind == "rect") {
            painter.save();
            painter.setPen(Qt::NoPen);
            painter.setBrush(cb.tint);
            painter.drawRoundedRect(QRectF(cb.leftX, cb.topY, cb.rightX - cb.leftX, cb.bottomY - cb.topY), 6.0, 6.0);
            painter.restore();
        }
    }

    // 2. Lifelines.
    QPen lifelinePen(QColor("#cbd5e1"), 1.5, Qt::DashLine, Qt::RoundCap);
    lifelinePen.setDashPattern({5.0, 4.0});
    painter.setPen(lifelinePen);
    for (const auto &p : participants_) {
        painter.drawLine(QPointF(p.centerX, topOffset_ + actorHeight_), QPointF(p.centerX, bottomY_));
    }

    // 3. Activation bars.
    for (const auto &act : activations_) {
        const qreal cx = participants_[act.participant].centerX + act.depth * 5.0;
        const QRectF bar(cx - 5.0, act.startY, 10.0, act.endY - act.startY);
        painter.setBrush(QColor("#eef2ff"));
        painter.setPen(QPen(border, 1.2));
        painter.drawRoundedRect(bar, 3.0, 3.0);
    }

    // 4. Participant boxes / stick-figure actors (top & bottom).
    auto drawParticipants = [&](qreal topY, bool countText) {
        for (const auto &p : participants_) {
            if (p.isActor) {
                const qreal cx = p.centerX;
                painter.setPen(QPen(border, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(fill);
                painter.drawEllipse(QPointF(cx, topY + 10.0), 8.0, 8.0);
                painter.drawLine(QPointF(cx, topY + 18.0), QPointF(cx, topY + 32.0));
                painter.drawLine(QPointF(cx - 11.0, topY + 23.0), QPointF(cx + 11.0, topY + 23.0));
                painter.drawLine(QPointF(cx, topY + 32.0), QPointF(cx - 9.0, topY + 42.0));
                painter.drawLine(QPointF(cx, topY + 32.0), QPointF(cx + 9.0, topY + 42.0));
                const qreal tw = metrics.horizontalAdvance(p.label);
                if (countText) drawHighlightText(p.label, font, QPointF(cx - tw / 2.0, topY + 60.0), topY + 45.0, ink);
                else { painter.setFont(font); painter.setPen(ink); painter.drawText(QPointF(cx - tw / 2.0, topY + 60.0), p.label); }
            } else {
                const QRectF box(p.centerX - p.boxWidth / 2.0, topY, p.boxWidth, actorHeight_);
                paintSeqShadow(painter, box, 7.0);
                painter.setBrush(seqCardBrush(box));
                painter.setPen(QPen(border, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawRoundedRect(box, 7.0, 7.0);
                const qreal tw = metrics.horizontalAdvance(p.label);
                const qreal ty = box.center().y() + (metrics.ascent() - metrics.descent()) / 2.0;
                if (countText) drawHighlightText(p.label, font, QPointF(box.center().x() - tw / 2.0, ty), box.center().y() - 9.0, ink);
                else { painter.setFont(font); painter.setPen(ink); painter.drawText(QPointF(box.center().x() - tw / 2.0, ty), p.label); }
            }
        }
    };
    drawParticipants(topOffset_, true);
    drawParticipants(bottomY_, false);

    // 5. Control blocks (loop/alt/opt/par/critical/break).
    const QFont smallBold = [&] { auto f = boldFont; f.setPixelSize(13); return f; }();
    const QFont smallFont = [&] { auto f = font; f.setPixelSize(13); return f; }();
    for (const auto &cb : blocks_) {
        if (cb.kind == "rect") continue;
        const QRectF box(cb.leftX, cb.topY, cb.rightX - cb.leftX, cb.bottomY - cb.topY);
        painter.setBrush(QColor(248, 247, 255, 90));
        painter.setPen(QPen(QColor("#b8ace8"), 1.25));
        painter.drawRoundedRect(box, 6.0, 6.0);

        const qreal badgeW = qMax(50.0, QFontMetricsF(smallBold).horizontalAdvance(cb.kind) + 18.0);
        const qreal badgeH = 21.0;
        QPainterPath badge;
        badge.moveTo(box.left(), box.top() + 6.0);
        badge.quadTo(box.left(), box.top(), box.left() + 6.0, box.top());
        badge.lineTo(box.left() + badgeW, box.top());
        badge.lineTo(box.left() + badgeW, box.top() + badgeH - 6.0);
        badge.lineTo(box.left() + badgeW - 6.0, box.top() + badgeH);
        badge.lineTo(box.left(), box.top() + badgeH);
        badge.closeSubpath();
        painter.setBrush(fill);
        painter.setPen(QPen(QColor("#b8ace8"), 1.1));
        painter.drawPath(badge);
        drawHighlightText(cb.kind, smallBold, QPointF(box.left() + 7.0, box.top() + 15.0), box.top() + 2.0, QColor("#4c3d8f"));
        if (!cb.label.isEmpty()) {
            drawHighlightText('[' + cb.label + ']', smallFont, QPointF(box.left() + badgeW + 8.0, box.top() + 15.0), box.top() + 2.0, edgeColor);
        }
        for (const auto &dv : cb.dividers) {
            QPen divPen(QColor("#b8ace8"), 1.1, Qt::DashLine);
            divPen.setDashPattern({4.0, 3.0});
            painter.setPen(divPen);
            painter.drawLine(QPointF(box.left(), dv.y), QPointF(box.right(), dv.y));
            if (!dv.label.isEmpty()) {
                drawHighlightText('[' + dv.label + ']', smallFont, QPointF(box.left() + 8.0, dv.y + 15.0), dv.y + 2.0, edgeColor);
            }
        }
    }

    // 6. Events (messages & notes).
    auto drawEndGlyph = [&](const QPointF &tip, qreal dir, ArrowKind kind) {
        painter.save();
        if (kind == ArrowKind::SolidCross || kind == ArrowKind::DashedCross) {
            painter.setPen(QPen(edgeColor, 1.8, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(tip + QPointF(-4, -4), tip + QPointF(4, 4));
            painter.drawLine(tip + QPointF(-4, 4), tip + QPointF(4, -4));
        } else if (kind == ArrowKind::SolidAsync || kind == ArrowKind::DashedAsync) {
            painter.setPen(QPen(edgeColor, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawLine(tip, tip + QPointF(-8.5 * dir, -4.5));
            painter.drawLine(tip, tip + QPointF(-8.5 * dir, 4.5));
        } else if (kind == ArrowKind::SolidArrow || kind == ArrowKind::DashedArrow || kind == ArrowKind::BiSolid || kind == ArrowKind::BiDashed) {
            drawSeqArrowHead(painter, tip, dir, edgeColor);
        }
        painter.restore();
    };

    for (const auto &ev : events_) {
        if (ev.kind == SeqEvent::Kind::Note) {
            paintSeqShadow(painter, ev.noteRect, 6.0);
            painter.setBrush(QColor("#fffbeb"));
            painter.setPen(QPen(QColor("#d9b85c"), 1.25));
            painter.drawRoundedRect(ev.noteRect, 6.0, 6.0);
            const auto noteLines = ev.text.split('\n');
            for (int k = 0; k < noteLines.size(); ++k) {
                const qreal lw = metrics.horizontalAdvance(noteLines[k]);
                const qreal lx = ev.noteRect.center().x() - lw / 2.0;
                const qreal ly = ev.noteRect.top() + 21.0 + k * 20.0;
                drawHighlightText(noteLines[k], font, QPointF(lx, ly), ly - 15.0, ink);
            }
            continue;
        }
        const bool dashed = ev.arrow == ArrowKind::DashedArrow || ev.arrow == ArrowKind::DashedLine
            || ev.arrow == ArrowKind::DashedCross || ev.arrow == ArrowKind::DashedAsync || ev.arrow == ArrowKind::BiDashed;
        QPen pen(edgeColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        if (dashed) pen.setDashPattern({4.5, 3.5});

        if (ev.from == ev.to) {
            const qreal x0 = participants_[ev.from].centerX;
            const qreal loopW = 36.0;
            const qreal y1 = ev.y;
            const qreal y2 = ev.y + 26.0;
            const qreal r = 6.0;
            drawHighlightText(ev.text, font, QPointF(x0 + 8.0, y1 - 6.0), y1 - 21.0, ink);
            QPainterPath loopPath(QPointF(x0, y1));
            loopPath.lineTo(x0 + loopW - r, y1);
            loopPath.quadTo(x0 + loopW, y1, x0 + loopW, y1 + r);
            loopPath.lineTo(x0 + loopW, y2 - r);
            loopPath.quadTo(x0 + loopW, y2, x0 + loopW - r, y2);
            loopPath.lineTo(x0 + 6.0, y2);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(loopPath);
            drawEndGlyph(QPointF(x0, y2), -1.0, ev.arrow);
        } else {
            const qreal x1 = participants_[ev.from].centerX;
            const qreal x2 = participants_[ev.to].centerX;
            const qreal dir = x2 > x1 ? 1.0 : -1.0;
            const qreal tw = metrics.horizontalAdvance(ev.text);
            drawHighlightText(ev.text, font, QPointF((x1 + x2 - tw) / 2.0, ev.y - 7.0), ev.y - 22.0, ink);
            const bool hasEndArrow = ev.arrow == ArrowKind::SolidArrow || ev.arrow == ArrowKind::DashedArrow
                || ev.arrow == ArrowKind::BiSolid || ev.arrow == ArrowKind::BiDashed;
            const bool hasStartArrow = ev.arrow == ArrowKind::BiSolid || ev.arrow == ArrowKind::BiDashed;
            const qreal lineStart = hasStartArrow ? x1 + 6.5 * dir : x1;
            const qreal lineEnd = hasEndArrow ? x2 - 6.5 * dir : x2;
            painter.setPen(pen);
            painter.drawLine(QPointF(lineStart, ev.y), QPointF(lineEnd, ev.y));
            drawEndGlyph(QPointF(x2, ev.y), dir, ev.arrow);
            if (hasStartArrow) {
                drawEndGlyph(QPointF(x1, ev.y), -dir, ev.arrow);
            }
        }
    }
}
