#include "WaveDromRenderer.h"
#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;

// Exact WaveDrom char-width table (wavedrom.min.js module 3).
constexpr std::array<int, 256> kCharWidths = {
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,34,47,74,74,118,89,25,44,44,52,78,37,44,37,37,74,74,74,74,74,74,74,74,74,74,37,37,78,78,78,74,
    135,89,89,96,96,89,81,103,96,37,67,89,74,109,96,103,89,103,96,89,81,96,89,127,89,87,81,37,37,37,61,74,
    44,74,74,67,74,74,37,74,74,30,30,67,30,112,74,74,74,74,44,67,37,74,67,95,66,65,67,44,34,44,78,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    37,43,74,74,74,74,34,74,44,98,49,74,78,0,98,73,53,73,44,44,44,77,71,37,44,44,49,74,111,111,111,81,
    89,89,89,89,89,89,133,96,89,89,89,89,37,37,37,37,96,96,103,103,103,103,103,78,103,96,96,96,96,87,89,81,
    74,74,74,74,74,74,118,67,74,74,74,74,36,36,36,36,74,74,74,74,74,74,74,73,81,74,74,74,74,65,74,65
};

double waveTextWidth(const QString &text, double fontSize = 11.0) {
    // Strip tspan tags? Note: WaveDrom's text-width.js runs on raw string before tspan parse!
    double sum = 0.0;
    for (const QChar ch : text) {
        const auto code = ch.unicode();
        sum += (code < kCharWidths.size()) ? static_cast<double>(kCharWidths[code]) : 114.0;
    }
    return sum * fontSize / 100.0;
}

QFont makeWaveFont(qreal px, bool bold = false, bool italic = false, bool mono = false) {
    QFont font;
    QStringList families;
    if (mono) {
        for (const auto *name : {"Liberation Mono", "DejaVu Sans Mono", "Noto Sans CJK SC"}) {
            if (QFontDatabase::hasFamily(QLatin1String(name))) families.append(QLatin1String(name));
        }
    } else {
        for (const auto *name : {"Helvetica", "Liberation Sans", "Arial", "Noto Sans CJK SC", "DejaVu Sans"}) {
            if (QFontDatabase::hasFamily(QLatin1String(name))) families.append(QLatin1String(name));
        }
    }
    if (!families.isEmpty()) font.setFamilies(families);
    font.setPixelSize(qMax(1, qRound(px)));
    font.setHintingPreference(QFont::PreferNoHinting);
    if (bold) font.setWeight(QFont::Bold);
    if (italic) font.setItalic(true);
    return font;
}

struct TspanRun {
    QString text;
    bool bold = false;
    bool italic = false;
    bool overline = false;
    bool underline = false;
    bool strike = false;
    bool sub = false;
    bool sup = false;
    bool mono = false;
};

QList<TspanRun> parseTspan(const QString &input) {
    QList<TspanRun> runs;
    TspanRun state;
    qsizetype pos = 0;
    const qsizetype n = input.size();

    static const QList<QString> tags = {
        QStringLiteral("<o>"), QStringLiteral("</o>"),
        QStringLiteral("<ins>"), QStringLiteral("</ins>"),
        QStringLiteral("<s>"), QStringLiteral("</s>"),
        QStringLiteral("<sub>"), QStringLiteral("</sub>"),
        QStringLiteral("<sup>"), QStringLiteral("</sup>"),
        QStringLiteral("<b>"), QStringLiteral("</b>"),
        QStringLiteral("<i>"), QStringLiteral("</i>"),
        QStringLiteral("<tt>"), QStringLiteral("</tt>")
    };

    while (pos < n) {
        qsizetype bestPos = n;
        QString bestTag;
        for (const auto &tag : tags) {
            const qsizetype idx = input.indexOf(tag, pos);
            if (idx >= 0 && idx < bestPos) {
                bestPos = idx;
                bestTag = tag;
            }
        }
        if (bestPos > pos) {
            TspanRun run = state;
            run.text = input.mid(pos, bestPos - pos);
            runs.append(std::move(run));
        }
        if (bestPos >= n) break;
        if (bestTag == QLatin1String("<o>")) state.overline = true;
        else if (bestTag == QLatin1String("</o>")) state.overline = false;
        else if (bestTag == QLatin1String("<ins>")) state.underline = true;
        else if (bestTag == QLatin1String("</ins>")) state.underline = false;
        else if (bestTag == QLatin1String("<s>")) state.strike = true;
        else if (bestTag == QLatin1String("</s>")) state.strike = false;
        else if (bestTag == QLatin1String("<sub>")) state.sub = true;
        else if (bestTag == QLatin1String("</sub>")) state.sub = false;
        else if (bestTag == QLatin1String("<sup>")) state.sup = true;
        else if (bestTag == QLatin1String("</sup>")) state.sup = false;
        else if (bestTag == QLatin1String("<b>")) state.bold = true;
        else if (bestTag == QLatin1String("</b>")) state.bold = false;
        else if (bestTag == QLatin1String("<i>")) state.italic = true;
        else if (bestTag == QLatin1String("</i>")) state.italic = false;
        else if (bestTag == QLatin1String("<tt>")) state.mono = true;
        else if (bestTag == QLatin1String("</tt>")) state.mono = false;
        pos = bestPos + bestTag.size();
    }
    return runs;
}

enum class TextAnchor { Start, Middle, End };

void drawTspanText(QPainter &painter, qreal x, qreal y, const QString &text, qreal basePx,
                   const QColor &color, TextAnchor anchor) {
    const auto runs = parseTspan(text);
    if (runs.isEmpty()) return;

    qreal totalW = 0.0;
    QList<qreal> widths;
    widths.reserve(runs.size());
    for (const auto &r : runs) {
        const qreal sz = (r.sub || r.sup) ? (basePx * 0.7) : basePx;
        const QFont f = makeWaveFont(sz, r.bold, r.italic, r.mono);
        const qreal w = QFontMetricsF(f).horizontalAdvance(r.text);
        widths.append(w);
        totalW += w;
    }

    qreal curX = x;
    if (anchor == TextAnchor::Middle) curX -= totalW / 2.0;
    else if (anchor == TextAnchor::End) curX -= totalW;

    painter.save();
    painter.setPen(color);
    for (qsizetype i = 0; i < runs.size(); ++i) {
        const auto &r = runs.at(i);
        const qreal sz = (r.sub || r.sup) ? (basePx * 0.7) : basePx;
        QFont f = makeWaveFont(sz, r.bold, r.italic, r.mono);
        f.setOverline(r.overline);
        f.setUnderline(r.underline);
        f.setStrikeOut(r.strike);
        painter.setFont(f);
        qreal dy = 0.0;
        if (r.sub) dy = basePx * 0.25;
        else if (r.sup) dy = -basePx * 0.35;
        painter.drawText(QPointF(curX, y + dy), r.text);
        curX += widths.at(i);
    }
    painter.restore();
}

// ---------- Brick generator (exact port of wavedrom.min.js modules 7, 8, 9, 10, 15) ----------

QStringList genBrick(const QStringList &texts, int extra, int times) {
    QStringList out;
    if (texts.size() == 4) {
        for (int j = 0; j < times; ++j) {
            out.append(texts.at(0));
            for (int i = 0; i < extra; ++i) out.append(texts.at(1));
            out.append(texts.at(2));
            for (int i = 0; i < extra; ++i) out.append(texts.at(3));
        }
        return out;
    }
    const QString &first = texts.at(0);
    const QString &rest = texts.size() == 1 ? first : texts.at(1);
    out.append(first);
    const int count = times * (2 * (extra + 1)) - 1;
    for (int i = 0; i < count; ++i) out.append(rest);
    return out;
}

QStringList genFirstWaveBrick(QChar ch, int extra, int times) {
    switch (ch.unicode()) {
    case 'p': return genBrick({QStringLiteral("pclk"), QStringLiteral("111"), QStringLiteral("nclk"), QStringLiteral("000")}, extra, times);
    case 'n': return genBrick({QStringLiteral("nclk"), QStringLiteral("000"), QStringLiteral("pclk"), QStringLiteral("111")}, extra, times);
    case 'P': return genBrick({QStringLiteral("Pclk"), QStringLiteral("111"), QStringLiteral("nclk"), QStringLiteral("000")}, extra, times);
    case 'N': return genBrick({QStringLiteral("Nclk"), QStringLiteral("000"), QStringLiteral("pclk"), QStringLiteral("111")}, extra, times);
    case 'l': case 'L': case '0': return genBrick({QStringLiteral("000")}, extra, times);
    case 'h': case 'H': case '1': return genBrick({QStringLiteral("111")}, extra, times);
    case '=': case '2': return genBrick({QStringLiteral("vvv-2")}, extra, times);
    case '3': return genBrick({QStringLiteral("vvv-3")}, extra, times);
    case '4': return genBrick({QStringLiteral("vvv-4")}, extra, times);
    case '5': return genBrick({QStringLiteral("vvv-5")}, extra, times);
    case 'd': return genBrick({QStringLiteral("ddd")}, extra, times);
    case 'u': return genBrick({QStringLiteral("uuu")}, extra, times);
    case 'z': return genBrick({QStringLiteral("zzz")}, extra, times);
    default: return genBrick({QStringLiteral("xxx")}, extra, times);
    }
}

QStringList genWaveBrick(QChar prev, QChar cur, int extra, int times) {
    auto topClock = [](QChar c) -> QString {
        switch (c.unicode()) {
        case 'p': case 'h': return QStringLiteral("pclk");
        case 'n': case 'l': return QStringLiteral("nclk");
        case 'P': case 'H': return QStringLiteral("Pclk");
        case 'N': case 'L': return QStringLiteral("Nclk");
        default: return {};
        }
    };
    auto botClock = [](QChar c) -> QString {
        switch (c.unicode()) {
        case 'p': case 'P': return QStringLiteral("nclk");
        case 'n': case 'N': return QStringLiteral("pclk");
        default: return {};
        }
    };
    auto botFill = [](QChar c) -> QString {
        switch (c.unicode()) {
        case 'p': case 'P': return QStringLiteral("000");
        case 'n': case 'N': return QStringLiteral("111");
        default: return {};
        }
    };
    auto bodyFor = [](QChar c) -> QString {
        switch (c.unicode()) {
        case 'p': case 'P': case 'h': case 'H': case '1': return QStringLiteral("111");
        case 'n': case 'N': case 'l': case 'L': case '0': return QStringLiteral("000");
        case 'x': return QStringLiteral("xxx");
        case 'd': return QStringLiteral("ddd");
        case 'u': return QStringLiteral("uuu");
        case 'z': return QStringLiteral("zzz");
        case '=': case '2': return QStringLiteral("vvv-2");
        case '3': return QStringLiteral("vvv-3");
        case '4': return QStringLiteral("vvv-4");
        case '5': return QStringLiteral("vvv-5");
        default: return QStringLiteral("xxx");
        }
    };
    auto toState = [](QChar c, QString &suffix) -> QString {
        suffix.clear();
        switch (c.unicode()) {
        case '0': return QStringLiteral("0");
        case '1': return QStringLiteral("1");
        case 'x': return QStringLiteral("x");
        case 'd': return QStringLiteral("d");
        case 'u': return QStringLiteral("u");
        case 'z': return QStringLiteral("z");
        case '=': case '2': suffix = QStringLiteral("-2"); return QStringLiteral("v");
        case '3': suffix = QStringLiteral("-3"); return QStringLiteral("v");
        case '4': suffix = QStringLiteral("-4"); return QStringLiteral("v");
        case '5': suffix = QStringLiteral("-5"); return QStringLiteral("v");
        default: return {};
        }
    };
    auto fromState = [](QChar c, QString &suffix) -> QString {
        suffix.clear();
        switch (c.unicode()) {
        case 'p': case 'P': case 'l': case 'L': case '0': return QStringLiteral("0");
        case 'n': case 'N': case 'h': case 'H': case '1': return QStringLiteral("1");
        case 'x': return QStringLiteral("x");
        case 'd': return QStringLiteral("d");
        case 'u': return QStringLiteral("u");
        case 'z': return QStringLiteral("z");
        case '=': case '2': suffix = QStringLiteral("-2"); return QStringLiteral("v");
        case '3': suffix = QStringLiteral("-3"); return QStringLiteral("v");
        case '4': suffix = QStringLiteral("-4"); return QStringLiteral("v");
        case '5': suffix = QStringLiteral("-5"); return QStringLiteral("v");
        default: return {};
        }
    };

    const QString d = bodyFor(cur);
    QString h = topClock(cur);
    if (!h.isEmpty()) {
        const QString pair = QString(prev) + cur;
        if (pair == QLatin1String("hp") || pair == QLatin1String("Hp")
            || pair == QLatin1String("nh") || pair == QLatin1String("Nh")) h = QStringLiteral("111");
        else if (pair == QLatin1String("ln") || pair == QLatin1String("Ln")
                 || pair == QLatin1String("pl") || pair == QLatin1String("Pl")) h = QStringLiteral("000");
        const QString p = botClock(cur);
        if (p.isEmpty()) return genBrick({h, d}, extra, times);
        return genBrick({h, d, p, botFill(cur)}, extra, times);
    }

    QString dstSuf;
    const QString dst = toState(cur, dstSuf);
    if (dst.isEmpty()) return genBrick({QStringLiteral("xxx")}, extra, times);
    QString srcSuf;
    const QString src = fromState(prev, srcSuf);
    if (src.isEmpty()) return genBrick({QStringLiteral("xxx")}, extra, times);
    return genBrick({src + QLatin1Char('m') + dst + srcSuf + dstSuf, d}, extra, times);
}

QList<double> findLaneMarkers(const QStringList &bricks) {
    QList<double> out;
    int gcount = 0;
    int lcount = 0;
    for (const auto &b : bricks) {
        if (b == QLatin1String("vvv-2") || b == QLatin1String("vvv-3")
            || b == QLatin1String("vvv-4") || b == QLatin1String("vvv-5")) {
            ++lcount;
        } else {
            if (lcount != 0) {
                out.append(static_cast<double>(gcount) - static_cast<double>(lcount + 1) / 2.0);
                lcount = 0;
            }
        }
        ++gcount;
    }
    if (lcount != 0) {
        out.append(static_cast<double>(gcount) - static_cast<double>(lcount + 1) / 2.0);
    }
    return out;
}

QPair<QStringList, int> parseWaveLane(const QString &wave, int extra, int period, int phase) {
    if (wave.isEmpty()) return {{}, 0};
    QList<QChar> chars;
    chars.reserve(wave.size());
    for (const QChar c : wave) chars.append(c);

    qsizetype idx = 0;
    QChar cur = chars.at(idx++);
    int repeat = 1;
    while (idx < chars.size() && (chars.at(idx) == QLatin1Char('.') || chars.at(idx) == QLatin1Char('|'))) {
        ++idx;
        ++repeat;
    }
    QStringList bricks = genFirstWaveBrick(cur, extra, repeat);
    bool subCycle = false;

    while (idx < chars.size()) {
        const QChar prev = cur;
        cur = chars.at(idx++);
        if (cur == QLatin1Char('<')) {
            subCycle = true;
            if (idx >= chars.size()) break;
            cur = chars.at(idx++);
        }
        if (cur == QLatin1Char('>')) {
            subCycle = false;
            if (idx >= chars.size()) break;
            cur = chars.at(idx++);
        }
        repeat = 1;
        while (idx < chars.size() && (chars.at(idx) == QLatin1Char('.') || chars.at(idx) == QLatin1Char('|'))) {
            ++idx;
            ++repeat;
        }
        if (subCycle) bricks.append(genWaveBrick(prev, cur, 0, qMax(1, repeat - period)));
        else bricks.append(genWaveBrick(prev, cur, extra, repeat));
    }

    QStringList shifted;
    const int drop = qBound(0, phase, static_cast<int>(bricks.size()));
    for (int i = 0; i < drop; ++i) shifted.append(bricks.takeFirst());

    int dataSkip = 0;
    if (!shifted.isEmpty()) {
        dataSkip = static_cast<int>(findLaneMarkers(shifted).size());
        if (!bricks.isEmpty()
            && findLaneMarkers({shifted.last()}).size() == 1
            && findLaneMarkers({bricks.first()}).size() == 1) {
            --dataSkip;
        }
    }
    return {bricks, dataSkip};
}

// ---------- Procedural exact brick renderer (matches theme-default.js 20x20 sprites) ----------

QColor valueFillColor(int code) {
    switch (code) {
    case 3: return {QStringLiteral("#fef3c7")};
    case 4: return {QStringLiteral("#ffedd5")};
    case 5: return {QStringLiteral("#e0f2fe")};
    default: return {QStringLiteral("#f8fafc")};
    }
}

void drawRightHatch(QPainter &painter, const QPainterPath &clipPoly) {
    painter.save();
    painter.setClipPath(clipPoly, Qt::IntersectClip);
    painter.fillPath(clipPoly, QColor(QStringLiteral("#f1f5f9")));
    painter.setPen(QPen(QColor(QStringLiteral("#94a3b8")), 0.75, Qt::SolidLine, Qt::RoundCap));
    for (int k = 5; k <= 35; k += 5) {
        painter.drawLine(QPointF(static_cast<qreal>(k), 0.0), QPointF(static_cast<qreal>(k - 20), 20.0));
    }
    painter.restore();
}

void drawBrick(QPainter &painter, const QString &name) {
    const QColor waveInk(QStringLiteral("#1e293b"));
    const QColor hiZInk(QStringLiteral("#64748b"));
    const QPen s1(waveInk, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    QPen s3(hiZInk, 1.2, Qt::CustomDashLine, Qt::RoundCap, Qt::RoundJoin);
    s3.setDashPattern({1.5, 3.0});

    if (name == QLatin1String("pclk") || name == QLatin1String("Pclk")) {
        if (name == QLatin1String("Pclk")) {
            QPainterPath arr;
            arr.moveTo(-3.2, 12.0);
            arr.lineTo(0.0, 3.0);
            arr.lineTo(3.2, 12.0);
            arr.cubicTo(1.0, 10.6, -1.0, 10.6, -3.2, 12.0);
            arr.closeSubpath();
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(QStringLiteral("#334155")));
            painter.drawPath(arr);
        }
        painter.setPen(s1);
        painter.setBrush(Qt::NoBrush);
        QPainterPath p;
        p.moveTo(0.0, 20.0);
        p.lineTo(0.0, 0.0);
        p.lineTo(20.0, 0.0);
        painter.drawPath(p);
        return;
    }
    if (name == QLatin1String("nclk") || name == QLatin1String("Nclk")) {
        if (name == QLatin1String("Nclk")) {
            QPainterPath arr;
            arr.moveTo(-3.2, 8.0);
            arr.lineTo(0.0, 17.0);
            arr.lineTo(3.2, 8.0);
            arr.cubicTo(1.0, 9.4, -1.0, 9.4, -3.2, 8.0);
            arr.closeSubpath();
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(QStringLiteral("#334155")));
            painter.drawPath(arr);
        }
        painter.setPen(s1);
        painter.setBrush(Qt::NoBrush);
        QPainterPath p;
        p.moveTo(0.0, 0.0);
        p.lineTo(0.0, 20.0);
        p.lineTo(20.0, 20.0);
        painter.drawPath(p);
        return;
    }
    if (name == QLatin1String("gap")) {
        QPainterPath bg;
        bg.moveTo(7.0, -2.0);
        bg.lineTo(3.0, -2.0);
        bg.cubicTo(-2.0, -2.0, -2.0, 22.0, -7.0, 22.0);
        bg.lineTo(-3.0, 22.0);
        bg.cubicTo(2.0, 22.0, 2.0, -2.0, 7.0, -2.0);
        bg.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawPath(bg);
        painter.setPen(s1);
        painter.setBrush(Qt::NoBrush);
        QPainterPath w1;
        w1.moveTo(-7.0, 22.0);
        w1.cubicTo(-2.0, 22.0, -2.0, -2.0, 3.0, -2.0);
        painter.drawPath(w1);
        QPainterPath w2;
        w2.moveTo(-3.0, 22.0);
        w2.cubicTo(2.0, 22.0, 2.0, -2.0, 7.0, -2.0);
        painter.drawPath(w2);
        return;
    }

    // Constant state bricks.
    if (name == QLatin1String("000")) {
        painter.setPen(s1);
        painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        return;
    }
    if (name == QLatin1String("111")) {
        painter.setPen(s1);
        painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        return;
    }
    if (name == QLatin1String("ddd")) {
        painter.setPen(s3);
        painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        return;
    }
    if (name == QLatin1String("uuu")) {
        painter.setPen(s3);
        painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        return;
    }
    if (name == QLatin1String("zzz")) {
        painter.setPen(QPen(hiZInk, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(QPointF(0.0, 10.0), QPointF(20.0, 10.0));
        return;
    }
    if (name == QLatin1String("xxx")) {
        QPainterPath rect;
        rect.addRect(QRectF(0.0, 0.0, 20.0, 20.0));
        drawRightHatch(painter, rect);
        painter.setPen(s1);
        painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        return;
    }
    if (name.startsWith(QLatin1String("vvv-"))) {
        const int col = name.mid(4).toInt();
        painter.setPen(Qt::NoPen);
        painter.setBrush(valueFillColor(col));
        painter.drawRect(QRectF(0.0, 0.0, 20.0, 20.0));
        painter.setPen(s1);
        painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        return;
    }

    // Transition bricks: "<src>m<dst>[-<srcCol>][-<dstCol>]"
    if (name.size() >= 3 && name.at(1) == QLatin1Char('m')) {
        const QChar src = name.at(0);
        const QChar dst = name.at(2);
        const QStringList parts = name.mid(3).split(QLatin1Char('-'), Qt::SkipEmptyParts);
        int srcCol = 2;
        int dstCol = 2;
        if (src == QLatin1Char('v') && dst == QLatin1Char('v')) {
            if (parts.size() >= 2) { srcCol = parts.at(0).toInt(); dstCol = parts.at(1).toInt(); }
        } else if (src == QLatin1Char('v') && !parts.isEmpty()) {
            srcCol = parts.at(0).toInt();
        } else if (dst == QLatin1Char('v') && !parts.isEmpty()) {
            dstCol = parts.at(0).toInt();
        }

        // 1. Left fill (when src == 'v') or left hatch (when src == 'x').
        if (src == QLatin1Char('v') || src == QLatin1Char('x')) {
            QPainterPath leftPoly;
            if (dst == QLatin1Char('0')) {
                leftPoly.moveTo(0.0, 20.0); leftPoly.lineTo(0.0, 0.0); leftPoly.lineTo(3.0, 0.0); leftPoly.lineTo(9.0, 20.0); leftPoly.closeSubpath();
            } else if (dst == QLatin1Char('1')) {
                leftPoly.moveTo(0.0, 0.0); leftPoly.lineTo(0.0, 20.0); leftPoly.lineTo(3.0, 20.0); leftPoly.lineTo(9.0, 0.0); leftPoly.closeSubpath();
            } else if (dst == QLatin1Char('d')) {
                leftPoly.moveTo(0.0, 0.0); leftPoly.lineTo(0.0, 20.0); leftPoly.lineTo(20.0, 20.0); leftPoly.cubicTo(10.0, 20.0, 7.0, 10.0, 3.0, 0.0); leftPoly.closeSubpath();
            } else if (dst == QLatin1Char('u')) {
                leftPoly.moveTo(0.0, 0.0); leftPoly.lineTo(0.0, 20.0); leftPoly.lineTo(3.0, 20.0); leftPoly.cubicTo(7.0, 10.0, 10.0, 0.0, 20.0, 0.0); leftPoly.closeSubpath();
            } else if (dst == QLatin1Char('z')) {
                leftPoly.moveTo(0.0, 0.0); leftPoly.lineTo(3.0, 0.0); leftPoly.cubicTo(10.0, 10.0, 15.0, 10.0, 20.0, 10.0);
                leftPoly.cubicTo(15.0, 10.0, 10.0, 10.0, 3.0, 20.0); leftPoly.lineTo(0.0, 20.0); leftPoly.closeSubpath();
            } else {
                leftPoly.moveTo(0.0, 0.0); leftPoly.lineTo(3.0, 0.0); leftPoly.lineTo(6.0, 10.0); leftPoly.lineTo(3.0, 20.0); leftPoly.lineTo(0.0, 20.0); leftPoly.closeSubpath();
            }
            if (src == QLatin1Char('v')) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(valueFillColor(srcCol));
                painter.drawPath(leftPoly);
            } else {
                drawRightHatch(painter, leftPoly);
            }
        }

        // 2. Right fill (when dst == 'v') or right hatch (when dst == 'x').
        if (dst == QLatin1Char('v') || dst == QLatin1Char('x')) {
            QPainterPath rightPoly;
            if (src == QLatin1Char('0') || src == QLatin1Char('d')) {
                rightPoly.moveTo(9.0, 0.0); rightPoly.lineTo(20.0, 0.0); rightPoly.lineTo(20.0, 20.0); rightPoly.lineTo(3.0, 20.0); rightPoly.closeSubpath();
            } else if (src == QLatin1Char('1') || src == QLatin1Char('u')) {
                rightPoly.moveTo(3.0, 0.0); rightPoly.lineTo(20.0, 0.0); rightPoly.lineTo(20.0, 20.0); rightPoly.lineTo(9.0, 20.0); rightPoly.closeSubpath();
            } else {
                rightPoly.moveTo(9.0, 0.0); rightPoly.lineTo(20.0, 0.0); rightPoly.lineTo(20.0, 20.0); rightPoly.lineTo(9.0, 20.0); rightPoly.lineTo(6.0, 10.0); rightPoly.closeSubpath();
            }
            if (dst == QLatin1Char('v')) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(valueFillColor(dstCol));
                painter.drawPath(rightPoly);
            } else {
                drawRightHatch(painter, rightPoly);
            }
        }

        // 3. Transition stroke geometry.
        painter.setPen(s1);
        painter.setBrush(Qt::NoBrush);
        auto drawRising = [&] {
            QPainterPath p; p.moveTo(0.0, 20.0); p.lineTo(3.0, 20.0); p.lineTo(9.0, 0.0); p.lineTo(20.0, 0.0); painter.drawPath(p);
        };
        auto drawFalling = [&] {
            QPainterPath p; p.moveTo(0.0, 0.0); p.lineTo(3.0, 0.0); p.lineTo(9.0, 20.0); p.lineTo(20.0, 20.0); painter.drawPath(p);
        };
        auto drawCurveUp = [&] {
            QPainterPath p; p.moveTo(0.0, 20.0); p.lineTo(3.0, 20.0); p.cubicTo(7.0, 10.0, 10.0, 0.0, 20.0, 0.0); painter.drawPath(p);
        };
        auto drawCurveDown = [&] {
            QPainterPath p; p.moveTo(0.0, 0.0); p.lineTo(3.0, 0.0); p.cubicTo(7.0, 10.0, 10.0, 20.0, 20.0, 20.0); painter.drawPath(p);
        };
        auto drawTopToZ = [&] {
            QPainterPath p; p.moveTo(0.0, 0.0); p.lineTo(3.0, 0.0); p.cubicTo(10.0, 10.0, 15.0, 10.0, 20.0, 10.0); painter.drawPath(p);
        };
        auto drawBotToZ = [&] {
            QPainterPath p; p.moveTo(0.0, 20.0); p.lineTo(3.0, 20.0); p.cubicTo(10.0, 10.0, 15.0, 10.0, 20.0, 10.0); painter.drawPath(p);
        };

        const bool srcHigh = (src == QLatin1Char('1') || src == QLatin1Char('u'));
        const bool srcLow = (src == QLatin1Char('0') || src == QLatin1Char('d'));
        const bool srcDouble = (src == QLatin1Char('v') || src == QLatin1Char('x'));
        const bool dstDouble = (dst == QLatin1Char('v') || dst == QLatin1Char('x'));

        if (srcDouble && dstDouble) {
            drawRising();
            drawFalling();
        } else if (srcLow && dstDouble) {
            drawRising();
            painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        } else if (srcHigh && dstDouble) {
            drawFalling();
            painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        } else if (src == QLatin1Char('z') && dstDouble) {
            QPainterPath p1; p1.moveTo(0.0, 10.0); p1.lineTo(6.0, 10.0); p1.lineTo(9.0, 0.0); p1.lineTo(20.0, 0.0); painter.drawPath(p1);
            QPainterPath p2; p2.moveTo(6.0, 10.0); p2.lineTo(9.0, 20.0); p2.lineTo(20.0, 20.0); painter.drawPath(p2);
        } else if (srcDouble && dst == QLatin1Char('0')) {
            drawFalling();
            painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        } else if (srcDouble && dst == QLatin1Char('1')) {
            drawRising();
            painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        } else if (srcDouble && dst == QLatin1Char('d')) {
            drawCurveDown();
            painter.drawLine(QPointF(0.0, 20.0), QPointF(20.0, 20.0));
        } else if (srcDouble && dst == QLatin1Char('u')) {
            drawCurveUp();
            painter.drawLine(QPointF(0.0, 0.0), QPointF(20.0, 0.0));
        } else if (srcDouble && dst == QLatin1Char('z')) {
            drawTopToZ();
            drawBotToZ();
        } else if (src == QLatin1Char('0') && dst == QLatin1Char('0')) {
            QPainterPath p; p.moveTo(0.0, 20.0); p.lineTo(3.0, 20.0); p.lineTo(6.0, 10.0); p.lineTo(9.0, 20.0); p.lineTo(20.0, 20.0); painter.drawPath(p);
        } else if (src == QLatin1Char('1') && dst == QLatin1Char('1')) {
            QPainterPath p; p.moveTo(0.0, 0.0); p.lineTo(3.0, 0.0); p.lineTo(6.0, 10.0); p.lineTo(9.0, 0.0); p.lineTo(20.0, 0.0); painter.drawPath(p);
        } else if (srcLow && dst == QLatin1Char('1')) {
            drawRising();
        } else if (srcHigh && dst == QLatin1Char('0')) {
            drawFalling();
        } else if (srcLow && dst == QLatin1Char('u')) {
            drawCurveUp();
        } else if (srcHigh && dst == QLatin1Char('d')) {
            drawCurveDown();
        } else if (srcLow && dst == QLatin1Char('d')) {
            painter.drawLine(QPointF(0.0, 20.0), QPointF(5.0, 20.0));
            painter.setPen(s3);
            painter.drawLine(QPointF(8.0, 20.0), QPointF(18.0, 20.0));
        } else if (srcHigh && dst == QLatin1Char('u')) {
            painter.drawLine(QPointF(0.0, 0.0), QPointF(5.0, 0.0));
            painter.setPen(s3);
            painter.drawLine(QPointF(8.0, 0.0), QPointF(18.0, 0.0));
        } else if (src == QLatin1Char('d') && dst == QLatin1Char('0')) {
            painter.setPen(s3);
            painter.drawLine(QPointF(0.0, 20.0), QPointF(5.0, 20.0));
            painter.setPen(s1);
            painter.drawLine(QPointF(5.0, 20.0), QPointF(20.0, 20.0));
        } else if (src == QLatin1Char('u') && dst == QLatin1Char('1')) {
            painter.setPen(s3);
            painter.drawLine(QPointF(0.0, 0.0), QPointF(5.0, 0.0));
            painter.setPen(s1);
            painter.drawLine(QPointF(5.0, 0.0), QPointF(20.0, 0.0));
        } else if (srcLow && dst == QLatin1Char('z')) {
            drawBotToZ();
        } else if (srcHigh && dst == QLatin1Char('z')) {
            drawTopToZ();
        } else if (src == QLatin1Char('z') && (dst == QLatin1Char('0') || dst == QLatin1Char('d'))) {
            QPainterPath p; p.moveTo(0.0, 10.0); p.lineTo(6.0, 10.0); p.lineTo(9.0, 20.0); p.lineTo(20.0, 20.0); painter.drawPath(p);
        } else if (src == QLatin1Char('z') && (dst == QLatin1Char('1') || dst == QLatin1Char('u'))) {
            QPainterPath p; p.moveTo(0.0, 10.0); p.lineTo(6.0, 10.0); p.lineTo(9.0, 0.0); p.lineTo(20.0, 0.0); painter.drawPath(p);
        } else if (src == QLatin1Char('z') && dst == QLatin1Char('z')) {
            painter.drawLine(QPointF(0.0, 10.0), QPointF(20.0, 10.0));
        }
    }
}

void drawWaveArrow(QPainter &painter, const QPointF &tip, double angleRad, bool isTail) {
    painter.save();
    painter.translate(tip);
    painter.rotate(qRadiansToDegrees(angleRad));
    QPainterPath arr;
    if (isTail) {
        arr.moveTo(0.0, 0.0);
        arr.lineTo(9.5, -3.8);
        arr.lineTo(7.4, 0.0);
        arr.lineTo(9.5, 3.8);
    } else {
        arr.moveTo(0.0, 0.0);
        arr.lineTo(-9.5, -3.8);
        arr.lineTo(-7.4, 0.0);
        arr.lineTo(-9.5, 3.8);
    }
    arr.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#4f46e5")));
    painter.drawPath(arr);
    painter.restore();
}

void drawArcLabel(QPainter &painter, qreal cx, qreal cy, const QString &label) {
    const qreal rw = waveTextWidth(label, 9.5) + 8.0;
    const qreal rh = 13.5;
    const QRectF pill(cx - rw / 2.0, cy - rh / 2.0, rw, rh);
    painter.save();
    painter.setPen(QPen(QColor(203, 213, 225, 210), 0.9));
    painter.setBrush(QColor(255, 255, 255, 242));
    painter.drawRoundedRect(pill, 4.0, 4.0);
    drawTspanText(painter, cx, cy + 3.2, label, 9.5, QColor(QStringLiteral("#334155")), TextAnchor::Middle);
    painter.restore();
}

QStringList buildTickLabels(const QJsonObject &section, const QString &key, int count, int xMinOffset) {
    if (!section.contains(key)) return {};
    const auto val = section.value(key);
    QStringList raw;
    if (val.isString()) {
        raw = val.toString().split(QLatin1Char(' '));
    } else if (val.isDouble() || val.isBool()) {
        const double start = (val.isBool() ? (val.toBool() ? 1.0 : 0.0) : val.toDouble()) + static_cast<double>(xMinOffset);
        QStringList out;
        for (int u = 0; u < count; ++u) out.append(QString::number(start + static_cast<double>(u)));
        return out;
    } else if (val.isArray()) {
        for (const auto &v : val.toArray()) {
            raw.append(v.isDouble() ? QString::number(v.toDouble()) : v.toString());
        }
    } else {
        return {};
    }
    if (raw.isEmpty()) return {};
    if (raw.size() == 1) {
        bool ok = false;
        const double start = raw.first().toDouble(&ok);
        if (!ok) return raw;
        QStringList out;
        for (int u = 0; u < count; ++u) out.append(QString::number(start + static_cast<double>(u)));
        return out;
    }
    if (raw.size() == 2) {
        bool ok0 = false;
        bool ok1 = false;
        const double start = raw.at(0).toDouble(&ok0);
        const double step = raw.at(1).toDouble(&ok1);
        if (ok0 && ok1) {
            int decimals = 0;
            const auto dot = raw.at(1).indexOf(QLatin1Char('.'));
            if (dot >= 0) decimals = static_cast<int>(raw.at(1).size() - dot - 1);
            QStringList out;
            for (int u = 0; u < count; ++u) {
                out.append(QString::number(step * static_cast<double>(u) + start * step, 'f', decimals));
            }
            return out;
        }
    }
    return raw;
}

// ---------- Bit-field register renderer (exact port of wavedrom.min.js module 35) ----------

WaveDromRenderer::Result renderRegister(const QJsonArray &regArr, const QJsonObject &cfg, qreal scale, qreal zoom, bool encodePng) {
    WaveDromRenderer::Result out;
    auto optInt = [&](const QString &k, int minVal, int defVal) {
        if (cfg.contains(k) && cfg.value(k).isDouble()) {
            const double v = cfg.value(k).toDouble();
            if (v > static_cast<double>(minVal)) return static_cast<int>(v);
        }
        return defVal;
    };
    const int vspace = optInt(QStringLiteral("vspace"), 19, 80);
    const int hspace = optInt(QStringLiteral("hspace"), 39, 800);
    const int lanes = optInt(QStringLiteral("lanes"), 0, 1);
    const int bits = optInt(QStringLiteral("bits"), 4, 32);
    const int fontsize = optInt(QStringLiteral("fontsize"), 5, 14);
    const int mod = qMax(1, bits / lanes);

    struct Field {
        int bits = 0;
        int lsb = 0;
        int lsbm = 0;
        int msb = 0;
        int msbm = 0;
        bool hasName = false;
        QString name;
        bool hasType = false;
        int type = 0;
        QStringList attrs;
    };

    QList<Field> fields;
    int maxAttrs = 0;
    int cursorBit = 0;
    for (const auto &v : regArr) {
        const auto obj = v.toObject();
        Field f;
        f.bits = qMax(1, obj.value(QStringLiteral("bits")).toInt(1));
        f.lsb = cursorBit;
        f.lsbm = cursorBit % mod;
        cursorBit += f.bits;
        f.msb = cursorBit - 1;
        f.msbm = f.msb % mod;
        if (obj.contains(QStringLiteral("name")) && !obj.value(QStringLiteral("name")).isUndefined() && !obj.value(QStringLiteral("name")).isNull()) {
            f.hasName = true;
            const auto nv = obj.value(QStringLiteral("name"));
            f.name = nv.isDouble() ? QString::number(nv.toDouble()) : nv.toString();
        }
        if (obj.contains(QStringLiteral("type")) && obj.value(QStringLiteral("type")).isDouble()) {
            f.hasType = true;
            f.type = obj.value(QStringLiteral("type")).toInt();
        }
        if (obj.contains(QStringLiteral("attr"))) {
            const auto av = obj.value(QStringLiteral("attr"));
            if (av.isArray()) {
                for (const auto &a : av.toArray()) f.attrs.append(a.isDouble() ? QString::number(a.toDouble()) : a.toString());
            } else if (!av.isNull()) {
                f.attrs.append(av.isDouble() ? QString::number(av.toDouble()) : av.toString());
            }
            maxAttrs = qMax(maxAttrs, static_cast<int>(f.attrs.size()));
        }
        fields.append(std::move(f));
    }

    const auto viewW = static_cast<qreal>(hspace + 9);
    const auto viewH = static_cast<qreal>((vspace + 16 * maxAttrs) * lanes + 5);
    const QSize logical(qMax(1, qCeil(viewW * zoom)), qMax(1, qCeil(viewH * zoom)));
    const QSize pixels(qMax(1, qCeil(static_cast<qreal>(logical.width()) * scale)),
                       qMax(1, qCeil(static_cast<qreal>(logical.height()) * scale)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    const qreal sx = static_cast<qreal>(pixels.width()) / viewW;
    const qreal sy = static_cast<qreal>(pixels.height()) / viewH;
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(sx, sy);

    static const QHash<int, QColor> typeColors = {
        {2, QColor(QStringLiteral("#fee2e2"))},
        {3, QColor(QStringLiteral("#dcfce7"))},
        {4, QColor(QStringLiteral("#e0f2fe"))},
        {5, QColor(QStringLiteral("#fef3c7"))},
        {6, QColor(QStringLiteral("#d1fae5"))},
        {7, QColor(QStringLiteral("#ede9fe"))}
    };
    const qreal step = static_cast<qreal>(hspace) / static_cast<qreal>(mod);
    const QColor borderColor(QStringLiteral("#475569"));
    const QColor tickColor(QStringLiteral("#94a3b8"));
    const QColor bitNumColor(QStringLiteral("#64748b"));
    const QColor fieldInk(QStringLiteral("#1e293b"));

    for (int lane = 0; lane < lanes; ++lane) {
        painter.save();
        painter.translate(4.5, static_cast<qreal>((lanes - lane - 1) * vspace) + 0.5);

        const QRectF regBox(0.0, static_cast<qreal>(vspace) / 4.0,
                            static_cast<qreal>(hspace), static_cast<qreal>(vspace) / 2.0);
        QPainterPath framePath;
        framePath.addRoundedRect(regBox, 6.0, 6.0);

        // Soft layered vector shadow.
        painter.save();
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(15, 23, 42, 10));
        painter.drawPath(framePath.translated(0.0, 2.2));
        painter.setBrush(QColor(15, 23, 42, 14));
        painter.drawPath(framePath.translated(0.0, 1.0));

        // Clipped white base + pastel field fills + internal dividers/ticks.
        painter.setClipPath(framePath);
        painter.fillRect(regBox, QColor(QStringLiteral("#ffffff")));

        for (const auto &f : fields) {
            int t = 0;
            int r = mod - 1;
            if (f.lsb / mod == lane) {
                t = f.lsbm;
                if (f.msb / mod == lane) r = f.msbm;
            } else if (f.msb / mod == lane) {
                r = f.msbm;
            } else {
                continue;
            }
            if (!f.hasName || f.hasType) {
                QColor fill(QStringLiteral("#f1f5f9"));
                if (f.hasType && typeColors.contains(f.type)) {
                    fill = typeColors.value(f.type);
                }
                painter.setPen(Qt::NoPen);
                painter.setBrush(fill);
                painter.drawRect(QRectF(step * static_cast<qreal>(mod - r - 1), regBox.top(),
                                        step * static_cast<qreal>(r - t + 1), regBox.height()));
            }
        }

        int bitIdx = lane * mod;
        for (int i = mod - 1; i > 0; --i) {
            ++bitIdx;
            const qreal x = static_cast<qreal>(i) * step;
            bool isBoundary = false;
            for (const auto &f : fields) {
                if (f.lsb == bitIdx) { isBoundary = true; break; }
            }
            if (isBoundary) {
                painter.setPen(QPen(borderColor, 1.2, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(x, regBox.top()), QPointF(x, regBox.bottom()));
            } else {
                painter.setPen(QPen(tickColor, 1.0, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(x, regBox.top()), QPointF(x, regBox.top() + regBox.height() / 8.0));
                painter.drawLine(QPointF(x, regBox.bottom() - regBox.height() / 8.0), QPointF(x, regBox.bottom()));
            }
        }
        painter.restore();

        // Crisp rounded outer border.
        painter.save();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(borderColor, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(framePath);
        painter.restore();

        // Bit numbers, field names, attributes.
        for (const auto &f : fields) {
            int t = 0;
            int r = mod - 1;
            int nLo = lane * mod;
            int nHi = (lane + 1) * mod - 1;
            if (f.lsb / mod == lane) {
                t = f.lsbm;
                nLo = f.lsb;
                if (f.msb / mod == lane) { r = f.msbm; nHi = f.msb; }
            } else if (f.msb / mod == lane) {
                r = f.msbm;
                nHi = f.msb;
            } else {
                continue;
            }
            const qreal topY = static_cast<qreal>(vspace) / 5.0;
            drawTspanText(painter, step / 2.0 + step * static_cast<qreal>(mod - t - 1), topY,
                          QString::number(nLo), static_cast<qreal>(fontsize) * 0.85, bitNumColor, TextAnchor::Middle);
            if (t != r) {
                drawTspanText(painter, step / 2.0 + step * static_cast<qreal>(mod - r - 1), topY,
                              QString::number(nHi), static_cast<qreal>(fontsize) * 0.85, bitNumColor, TextAnchor::Middle);
            }
            if (f.hasName) {
                const qreal midX = step / 2.0 + step * (static_cast<qreal>(mod) - static_cast<qreal>(r + t) / 2.0 - 1.0);
                drawTspanText(painter, midX, static_cast<qreal>(vspace) / 2.0 + 4.5,
                              f.name, static_cast<qreal>(fontsize), fieldInk, TextAnchor::Middle);
            }
            for (qsizetype ai = 0; ai < f.attrs.size(); ++ai) {
                const qreal midX = step / 2.0 + step * (static_cast<qreal>(mod) - static_cast<qreal>(r + t) / 2.0 - 1.0);
                drawTspanText(painter, midX, static_cast<qreal>(vspace) + static_cast<qreal>(ai) * 16.0,
                              f.attrs.at(ai), static_cast<qreal>(fontsize) * 0.9, borderColor, TextAnchor::Middle);
            }
        }
        painter.restore();
    }
    painter.end();

    if (encodePng) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {
            out.error = QStringLiteral("Failed to encode WaveDrom PNG");
            return out;
        }
        out.png = png;
    }
    out.image = image;
    out.logicalSize = logical;
    out.naturalSize = QSizeF(viewW, viewH);
    return out;
}

} // namespace

WaveDromRenderer::Result WaveDromRenderer::render(const QString &source, qreal scale, qreal zoom, bool encodePng) {
    Result out;
    QJsonParseError jsonErr;
    const QJsonDocument doc = QJsonDocument::fromJson(source.toUtf8(), &jsonErr);
    if (jsonErr.error != QJsonParseError::NoError) {
        out.error = jsonErr.errorString();
        return out;
    }
    if (!doc.isObject()) {
        out.error = QStringLiteral("wavedrom: expected root JSON object");
        return out;
    }
    const QJsonObject root = doc.object();
    if (root.contains(QLatin1String("reg")) && root.value(QLatin1String("reg")).isArray()) {
        return renderRegister(root.value(QLatin1String("reg")).toArray(), root.value(QLatin1String("config")).toObject(), scale, zoom, encodePng);
    }
    if (!root.contains(QLatin1String("signal")) || !root.value(QLatin1String("signal")).isArray()) {
        out.error = QStringLiteral("wavedrom: expected signal or reg array");
        return out;
    }

    // Parse config, head, foot (exact port of parse-config module 14).
    const QJsonObject cfg = root.value(QLatin1String("config")).toObject();
    int hscale = 1;
    if (cfg.contains(QLatin1String("hscale")) && cfg.value(QLatin1String("hscale")).isDouble()) {
        const double raw = cfg.value(QLatin1String("hscale")).toDouble();
        hscale = qBound(1, raw > 0.0 ? qRound(raw) : 1, 100);
    }
    const bool drawMarks = !cfg.contains(QLatin1String("marks")) || cfg.value(QLatin1String("marks")).toBool(true);

    int xMinCfg = 0;
    int xMaxCfg = 1000000000;
    if (cfg.contains(QLatin1String("hbounds")) && cfg.value(QLatin1String("hbounds")).isArray()) {
        const auto hb = cfg.value(QLatin1String("hbounds")).toArray();
        if (hb.size() == 2 && hb.at(0).isDouble() && hb.at(1).isDouble()) {
            const int b0 = static_cast<int>(std::floor(hb.at(0).toDouble()));
            const int b1 = static_cast<int>(std::ceil(hb.at(1).toDouble()));
            if (b0 < b1) {
                xMinCfg = 2 * b0;
                xMaxCfg = 2 * b1;
            }
        }
    }

    const QJsonObject head = root.value(QLatin1String("head")).toObject();
    const QJsonObject foot = root.value(QLatin1String("foot")).toObject();
    const int yh0 = (head.contains(QLatin1String("tick")) || head.contains(QLatin1String("tock"))) ? 20 : 0;
    const int yh1 = (head.contains(QLatin1String("text")) && !head.value(QLatin1String("text")).toString().isEmpty()) ? 46 : 0;
    const int yf0 = (foot.contains(QLatin1String("tick")) || foot.contains(QLatin1String("tock"))) ? 20 : 0;
    const int yf1 = (foot.contains(QLatin1String("text")) && !foot.value(QLatin1String("text")).toString().isEmpty()) ? 46 : 0;

    // Iterative group traversal (exact port of rec module 18).
    struct GroupBox {
        int x = 0;
        int y = 0;
        int height = 0;
        bool hasName = false;
        QString name;
    };
    struct WalkFrame {
        QJsonArray arr;
        qsizetype idx = 0;
        int deltaX = 10;
        int startY = 0;
        bool hasName = false;
        QString name;
        bool isRoot = false;
    };

    QList<QJsonObject> rawLanes;
    QList<int> laneIndents;
    QList<GroupBox> groups;

    int curX = 0;
    int curY = 0;
    QList<WalkFrame> walkStack;
    {
        WalkFrame rootFrame;
        rootFrame.arr = root.value(QLatin1String("signal")).toArray();
        rootFrame.isRoot = true;
        if (!rootFrame.arr.isEmpty() && (rootFrame.arr.at(0).isString() || rootFrame.arr.at(0).isDouble())) {
            rootFrame.hasName = true;
            rootFrame.name = rootFrame.arr.at(0).isDouble() ? QString::number(rootFrame.arr.at(0).toDouble()) : rootFrame.arr.at(0).toString();
            rootFrame.deltaX = 25;
        }
        curX += rootFrame.deltaX;
        walkStack.append(std::move(rootFrame));
    }

    while (!walkStack.isEmpty()) {
        auto &top = walkStack.last();
        if (top.idx >= top.arr.size()) {
            const int endX = curX;
            curX -= top.deltaX;
            if (!top.isRoot) {
                groups.append({endX, top.startY, curY - top.startY, top.hasName, top.name});
            }
            walkStack.removeLast();
            continue;
        }
        const auto item = top.arr.at(top.idx++);
        if (item.isArray()) {
            WalkFrame child;
            child.arr = item.toArray();
            child.startY = curY;
            if (!child.arr.isEmpty() && (child.arr.at(0).isString() || child.arr.at(0).isDouble())) {
                child.hasName = true;
                child.name = child.arr.at(0).isDouble() ? QString::number(child.arr.at(0).toDouble()) : child.arr.at(0).toString();
                child.deltaX = 25;
            }
            curX += child.deltaX;
            walkStack.append(std::move(child));
        } else if (item.isObject()) {
            rawLanes.append(item.toObject());
            laneIndents.append(curX);
            ++curY;
        }
    }

    // Parse lanes into bricks, data labels, and gaps.
    struct ParsedLane {
        QString name;
        double phaseProp = 0.0;
        int period = 1;
        QString wave;
        QString node;
        QStringList bricks;
        QStringList data;
    };

    constexpr qreal kXs = 20.0;
    constexpr qreal kYs = 20.0;
    constexpr qreal kY0 = 5.0;
    constexpr qreal kYo = 30.0;
    constexpr qreal kTgo = -10.0;
    constexpr qreal kYm = 15.0;
    constexpr qreal kXlabel = 6.0;

    QList<ParsedLane> lanes;
    lanes.reserve(rawLanes.size());
    int maxBricks = 0;
    double maxLabelLen = 0.0;

    for (qsizetype i = 0; i < rawLanes.size(); ++i) {
        const auto &obj = rawLanes.at(i);
        ParsedLane pl;
        pl.name = obj.contains(QLatin1String("name")) ? obj.value(QLatin1String("name")).toString() : QStringLiteral(" ");
        if (pl.name.isEmpty()) pl.name = QStringLiteral(" ");
        pl.period = qMax(1, qRound(obj.value(QLatin1String("period")).toDouble(1.0)));
        const double rawPhase = obj.value(QLatin1String("phase")).toDouble(0.0);
        pl.phaseProp = rawPhase + static_cast<double>(xMinCfg) / 2.0;
        pl.wave = obj.value(QLatin1String("wave")).toString();
        pl.node = obj.value(QLatin1String("node")).toString();

        const int phaseSteps = qRound(2.0 * rawPhase) + xMinCfg;
        int dataSkip = 0;
        if (!pl.wave.isEmpty()) {
            const auto parsed = parseWaveLane(pl.wave, pl.period * hscale - 1, pl.period, phaseSteps);
            pl.bricks = parsed.first;
            dataSkip = parsed.second;
        }
        if (obj.contains(QLatin1String("data"))) {
            const auto dv = obj.value(QLatin1String("data"));
            QStringList allData;
            if (dv.isString()) allData = dv.toString().split(QLatin1Char(' '));
            else if (dv.isArray()) {
                for (const auto &v : dv.toArray()) allData.append(v.isDouble() ? QString::number(v.toDouble()) : v.toString());
            }
            if (dataSkip < allData.size()) pl.data = allData.mid(dataSkip);
        }

        maxBricks = qMax(maxBricks, static_cast<int>(pl.bricks.size()));
        const double gl = waveTextWidth(pl.name, 11.0) + static_cast<double>(laneIndents.at(i));
        maxLabelLen = qMax(maxLabelLen, gl);
        lanes.append(std::move(pl));
    }

    const int xmax = qMin(maxBricks, xMaxCfg - xMinCfg);
    const int xg = static_cast<int>(std::ceil((maxLabelLen - kTgo) / kXs) * kXs);
    constexpr qreal outerPad = 6.0;
    const qreal viewW = static_cast<qreal>(xg) + kXs * static_cast<qreal>(xmax + 1) + 2.0 * outerPad;
    const qreal viewH = static_cast<qreal>(lanes.size()) * kYo + static_cast<qreal>(yh0 + yh1 + yf0 + yf1) + 2.0 * outerPad;

    const QSize logical(qMax(1, qCeil(viewW * zoom)), qMax(1, qCeil(viewH * zoom)));
    const QSize pixels(qMax(1, qCeil(static_cast<qreal>(logical.width()) * scale)),
                       qMax(1, qCeil(static_cast<qreal>(logical.height()) * scale)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    const qreal sx = static_cast<qreal>(pixels.width()) / viewW;
    const qreal sy = static_cast<qreal>(pixels.height()) / viewH;

    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(sx, sy);
    painter.translate(outerPad, outerPad);

    const qreal baseFontPx = 11.0 * 96.0 / 72.0; // CSS 11pt = 14.67 px
    const QColor signalColor(QStringLiteral("#4338ca"));
    const QColor arcColor(QStringLiteral("#4f46e5"));
    const QColor mutedColor(QStringLiteral("#64748b"));
    const QColor dataInk(QStringLiteral("#1e293b"));

    // Translate into lanes frame: translate(xg + 0.5, yh0 + yh1 + 0.5).
    painter.save();
    painter.translate(static_cast<qreal>(xg) + 0.5, static_cast<qreal>(yh0 + yh1) + 0.5);

    // 1. Subtle alternating lane bands, grid marks, head/foot text & ticks/tocks.
    const int mstep = 2 * hscale;
    const qreal stepPx = static_cast<qreal>(mstep) * kXs;
    const int numMarks = xmax / mstep;
    const qreal lanesH = static_cast<qreal>(lanes.size()) * kYo;
    const qreal waveAreaW = static_cast<qreal>(xmax) * kXs;

    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#f8fafc")));
    for (qsizetype i = 0; i < lanes.size(); i += 2) {
        painter.drawRoundedRect(QRectF(0.0, static_cast<qreal>(i) * kYo + 1.0, waveAreaW, kYo - 2.0), 4.0, 4.0);
    }
    painter.restore();

    if (drawMarks) {
        QPen markPen(QColor(QStringLiteral("#cbd5e1")), 0.85, Qt::CustomDashLine, Qt::RoundCap);
        markPen.setDashPattern({3.0, 3.5});
        painter.setPen(markPen);
        for (int a = 0; a <= numMarks; ++a) {
            const qreal mx = static_cast<qreal>(a) * stepPx;
            painter.drawLine(QPointF(mx, 0.0), QPointF(mx, lanesH));
        }
    }

    if (yh1 > 0) {
        drawTspanText(painter, waveAreaW / 2.0, yh0 ? -33.0 : -13.0,
                      head.value(QLatin1String("text")).toString(), baseFontPx, dataInk, TextAnchor::Middle);
    }
    if (yf1 > 0) {
        drawTspanText(painter, waveAreaW / 2.0, lanesH + (yf0 ? 45.0 : 25.0),
                      foot.value(QLatin1String("text")).toString(), baseFontPx, dataInk, TextAnchor::Middle);
    }
    const auto drawTicks = [&](const QJsonObject &sec, const QString &key, qreal offsetX, qreal ty, int count) {
        const auto labels = buildTickLabels(sec, key, count, xMinCfg / 2);
        for (int u = 0; u < count && u < labels.size(); ++u) {
            drawTspanText(painter, static_cast<qreal>(u) * stepPx + offsetX, ty,
                          labels.at(u), baseFontPx * 0.85, mutedColor, TextAnchor::Middle);
        }
    };
    drawTicks(head, QStringLiteral("tick"), 0.0, -5.0, numMarks + 1);
    drawTicks(head, QStringLiteral("tock"), stepPx / 2.0, -5.0, numMarks);
    drawTicks(foot, QStringLiteral("tick"), 0.0, 15.0 + lanesH, numMarks + 1);
    drawTicks(foot, QStringLiteral("tock"), stepPx / 2.0, 15.0 + lanesH, numMarks);

    // 2. Signal lanes (names, bricks, data labels).
    for (qsizetype i = 0; i < lanes.size(); ++i) {
        const auto &lane = lanes.at(i);
        painter.save();
        painter.translate(0.0, kY0 + static_cast<qreal>(i) * kYo);

        if (!lane.name.trimmed().isEmpty()) {
            drawTspanText(painter, kTgo, kYm, lane.name, baseFontPx, signalColor, TextAnchor::End);
        }

        const double ph = lane.phaseProp;
        const double phOff = ph > 0.0 ? (std::ceil(2.0 * ph) - 2.0 * ph) : (-2.0 * ph);
        painter.save();
        painter.translate(phOff * kXs, 0.0);
        for (qsizetype bi = 0; bi < lane.bricks.size(); ++bi) {
            painter.save();
            painter.translate(static_cast<qreal>(bi) * kXs, 0.0);
            drawBrick(painter, lane.bricks.at(bi));
            painter.restore();
        }
        if (!lane.data.isEmpty()) {
            const auto markers = findLaneMarkers(lane.bricks);
            for (qsizetype mi = 0; mi < markers.size() && mi < lane.data.size(); ++mi) {
                drawTspanText(painter, markers.at(mi) * kXs + kXlabel, kYm,
                              lane.data.at(mi), baseFontPx * 0.92, dataInk, TextAnchor::Middle);
            }
        }
        painter.restore();
        painter.restore();
    }

    // 3. Wave gaps ('|') overlay (render-gaps module 22).
    for (qsizetype i = 0; i < lanes.size(); ++i) {
        const auto &lane = lanes.at(i);
        if (!lane.wave.contains(QLatin1Char('|'))) continue;
        painter.save();
        painter.translate(0.0, kY0 + static_cast<qreal>(i) * kYo);
        const int phaseSteps = qRound(2.0 * (lane.phaseProp - static_cast<double>(xMinCfg) / 2.0)) + xMinCfg;
        int pos = 0;
        bool subCycle = false;
        for (qsizetype k = 0; k < lane.wave.size(); ++k) {
            QChar c = lane.wave.at(k);
            if (c == QLatin1Char('<')) { subCycle = true; continue; }
            if (c == QLatin1Char('>')) { subCycle = false; continue; }
            pos += subCycle ? 1 : 2 * lane.period;
            if (c == QLatin1Char('|')) {
                const qreal gx = kXs * static_cast<qreal>((pos - (subCycle ? 0 : lane.period)) * hscale - phaseSteps);
                painter.save();
                painter.translate(gx, 0.0);
                drawBrick(painter, QStringLiteral("gap"));
                painter.restore();
            }
        }
        painter.restore();
    }

    // 4. Arcs & Edges (render-arcs module 20 + arc-shape module 2).
    QHash<QChar, QPointF> nodes;
    for (qsizetype i = 0; i < lanes.size(); ++i) {
        const auto &lane = lanes.at(i);
        if (lane.node.isEmpty()) continue;
        const int phaseSteps = qRound(2.0 * (lane.phaseProp - static_cast<double>(xMinCfg) / 2.0)) + xMinCfg;
        for (qsizetype k = 0; k < lane.node.size(); ++k) {
            const QChar ch = lane.node.at(k);
            if (ch == QLatin1Char('.')) continue;
            const qreal nx = kXs * static_cast<qreal>(2 * static_cast<int>(k) * lane.period * hscale - phaseSteps) + kXlabel;
            const qreal ny = static_cast<qreal>(i) * kYo + kY0 + 0.5 * kYs;
            nodes.insert(ch, {nx, ny});
        }
    }

    if (root.contains(QLatin1String("edge")) && root.value(QLatin1String("edge")).isArray()) {
        for (const auto &ev : root.value(QLatin1String("edge")).toArray()) {
            const QString rawEdge = ev.toString();
            const auto sp = rawEdge.indexOf(QLatin1Char(' '));
            const QString spec = sp < 0 ? rawEdge : rawEdge.left(sp);
            const QString label = sp < 0 ? QString() : rawEdge.mid(sp + 1);
            if (spec.size() < 3) continue;
            const QChar fromCh = spec.at(0);
            const QChar toCh = spec.at(spec.size() - 1);
            const QString shape = spec.mid(1, spec.size() - 2);
            if (!nodes.contains(fromCh) || !nodes.contains(toCh)) continue;

            const QPointF from = nodes.value(fromCh);
            const QPointF to = nodes.value(toCh);
            const qreal dx = to.x() - from.x();
            const qreal dy = to.y() - from.y();
            qreal lx = (from.x() + to.x()) / 2.0;
            const qreal ly = (from.y() + to.y()) / 2.0;

            const bool hasEndArrow = shape.endsWith(QLatin1Char('>'));
            const bool hasStartArrow = shape.startsWith(QLatin1Char('<'));
            const QString core = shape.mid(hasStartArrow ? 1 : 0, shape.size() - (hasStartArrow ? 1 : 0) - (hasEndArrow ? 1 : 0));

            QPainterPath path;
            path.moveTo(from);
            double startAng = std::atan2(dy, dx);
            double endAng = startAng;
            if (core == QLatin1String("~")) {
                path.cubicTo(from.x() + 0.7 * dx, from.y(), from.x() + 0.3 * dx, to.y(), to.x(), to.y());
                startAng = dx >= 0 ? 0.0 : kPi;
                endAng = startAng;
            } else if (core == QLatin1String("-~")) {
                path.cubicTo(from.x() + 0.7 * dx, from.y(), to.x(), to.y(), to.x(), to.y());
                if (!label.isEmpty()) lx = from.x() + 0.75 * dx;
                startAng = dx >= 0 ? 0.0 : kPi;
                endAng = std::atan2(dy, 0.3 * dx);
            } else if (core == QLatin1String("~-")) {
                path.cubicTo(from.x(), from.y(), from.x() + 0.3 * dx, to.y(), to.x(), to.y());
                if (!label.isEmpty()) lx = from.x() + 0.25 * dx;
                startAng = std::atan2(dy, 0.3 * dx);
                endAng = dx >= 0 ? 0.0 : kPi;
            } else if (core == QLatin1String("-|")) {
                path.lineTo(to.x(), from.y());
                path.lineTo(to.x(), to.y());
                if (!label.isEmpty()) lx = to.x();
                startAng = dx >= 0 ? 0.0 : kPi;
                endAng = dy >= 0 ? (kPi / 2.0) : (-kPi / 2.0);
            } else if (core == QLatin1String("|-")) {
                path.lineTo(from.x(), to.y());
                path.lineTo(to.x(), to.y());
                if (!label.isEmpty()) lx = from.x();
                startAng = dy >= 0 ? (kPi / 2.0) : (-kPi / 2.0);
                endAng = dx >= 0 ? 0.0 : kPi;
            } else if (core == QLatin1String("-|-")) {
                path.lineTo(from.x() + dx / 2.0, from.y());
                path.lineTo(from.x() + dx / 2.0, to.y());
                path.lineTo(to.x(), to.y());
                startAng = dx >= 0 ? 0.0 : kPi;
                endAng = startAng;
            } else {
                path.lineTo(to);
            }

            painter.setPen(QPen(arcColor, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
            if (hasEndArrow) drawWaveArrow(painter, to, endAng, false);
            if (hasStartArrow) drawWaveArrow(painter, from, startAng, true);
            if (!label.isEmpty()) drawArcLabel(painter, lx, ly, label);
        }
    }

    for (auto it = nodes.cbegin(); it != nodes.cend(); ++it) {
        if (it.key() == it.key().toLower() && it.value().x() > 0.0) {
            drawArcLabel(painter, it.value().x(), it.value().y(), QString(it.key()));
        }
    }

    painter.restore(); // leave lanes frame

    // 5. Group brackets & rotated group names (render-groups module 23, in root coordinates).
    for (const auto &g : groups) {
        const qreal gx = static_cast<qreal>(g.x) + 0.5;
        const qreal gy = static_cast<qreal>(g.y) * kYo + 3.5 + static_cast<qreal>(yh0 + yh1);
        const qreal gh = static_cast<qreal>(g.height) * kYo - 16.0;
        QPainterPath br;
        br.moveTo(gx, gy);
        br.cubicTo(gx - 3.0, gy, gx - 5.0, gy + 2.0, gx - 5.0, gy + 5.0);
        br.lineTo(gx - 5.0, gy + 5.0 + gh);
        br.cubicTo(gx - 5.0, gy + 8.0 + gh, gx - 3.0, gy + 10.0 + gh, gx, gy + 10.0 + gh);
        painter.setPen(QPen(QColor(QStringLiteral("#6366f1")), 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(br);

        if (g.hasName) {
            const auto tx = static_cast<qreal>(g.x - 10);
            const qreal ty = kYo * (static_cast<qreal>(g.y) + static_cast<qreal>(g.height) / 2.0) + static_cast<qreal>(yh0 + yh1);
            painter.save();
            painter.translate(tx, ty);
            painter.rotate(270.0);
            drawTspanText(painter, 0.0, 0.0, g.name, baseFontPx, signalColor, TextAnchor::Middle);
            painter.restore();
        }
    }

    painter.end();

    if (encodePng) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {
            out.error = QStringLiteral("Failed to encode WaveDrom PNG");
            return out;
        }
        out.png = png;
    }
    out.image = image;
    out.logicalSize = logical;
    out.naturalSize = QSizeF(viewW, viewH);
    return out;
}
