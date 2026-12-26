#include "FlowchartRenderer.h"
#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
constexpr qreal kLineWidth = 3.0;
constexpr qreal kLineLength = 50.0;
constexpr qreal kTextMargin = 10.0;
constexpr qreal kFontSize = 14.0;

QFont makeFlowFont() {
    QFont font;
    QStringList families;
    for (const auto *name : {"Arial", "Liberation Sans", "Noto Sans CJK SC", "DejaVu Sans"}) {
        if (QFontDatabase::hasFamily(QLatin1String(name))) families.append(QLatin1String(name));
    }
    if (!families.isEmpty()) font.setFamilies(families);
    font.setPixelSize(qRound(kFontSize));
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QPainterPath roundedFlowPolygon(const QList<QPointF> &pts, qreal radius) {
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

void paintFlowShadow(QPainter &painter, const QPainterPath &shape) {
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(15, 23, 42, 10));
    painter.drawPath(shape.translated(0.0, 2.5));
    painter.setBrush(QColor(15, 23, 42, 16));
    painter.drawPath(shape.translated(0.0, 1.2));
    painter.restore();
}

QSizeF measureMultiline(const QFontMetricsF &fm, const QString &text, qreal &lineHeightOut) {
    // Raphael uses 1.2 * fontSize per line in SVG tspan stacking.
    const qreal singleH = fm.height();
    lineHeightOut = qMax(singleH, kFontSize * 1.2);
    const QStringList lines = text.split(QLatin1Char('\n'));
    qreal maxW = 0.0;
    for (const auto &line : lines) {
        maxW = qMax(maxW, fm.horizontalAdvance(line));
    }
    const qreal totalH = lines.size() <= 1 ? singleH : (singleH + static_cast<qreal>(lines.size() - 1) * lineHeightOut);
    return {maxW, totalH};
}

struct ParsedNode {
    QString key;
    QString symbolType;
    QString text;
    QString flowstate;
    QHash<QString, QString> params;
    QHash<QString, QJsonObject> lineStyle;

    QString nextKey;
    QString dirNext;
    QString yesKey;
    QString dirYes;
    QString yesAnnotation;
    QString noKey;
    QString dirNo;
    QString noAnnotation;
    QString path1Key;
    QString dirPath1;
    QString path1Annotation;
    QString path2Key;
    QString dirPath2;
    QString path2Annotation;
    QString path3Key;
    QString dirPath3;
    QString path3Annotation;
};

struct LayoutSymbol {
    QString key;
    QString symbolType;
    QString text;
    QHash<QString, QString> params;
    QHash<QString, QJsonObject> lineStyle;

    qreal x = 0.0;
    qreal y = 0.0;
    qreal width = 0.0;
    qreal height = 0.0;
    qreal textX = 0.0; // offset inside symbol local bbox
    qreal textW = 0.0;
    qreal textH = 0.0;
    qreal lineH = 0.0;
    bool positioned = false;
    bool pathOk = false;

    int nextIdx = -1;
    QString nextDir;
    int yesIdx = -1;
    QString yesDir;
    QString yesAnn;
    int noIdx = -1;
    QString noDir;
    QString noAnn;
    int path1Idx = -1;
    QString path1Dir;
    QString path1Ann;
    int path2Idx = -1;
    QString path2Dir;
    QString path2Ann;
    int path3Idx = -1;
    QString path3Dir;
    QString path3Ann;

    int leftLines = 0;
    int rightLines = 0;
    int topLines = 0;
    int bottomLines = 0;
    bool leftEnd = false;

    [[nodiscard]] QPointF center() const { return {x + width / 2.0, y + height / 2.0}; }
    [[nodiscard]] QPointF top() const { return {x + width / 2.0, y}; }
    [[nodiscard]] QPointF bottom() const { return {x + width / 2.0, y + height}; }
    [[nodiscard]] QPointF left() const {
        if (symbolType == QLatin1String("inputoutput")
            || symbolType == QLatin1String("input")
            || symbolType == QLatin1String("output")) {
            return {x + kTextMargin, y + height / 2.0};
        }
        return {x, y + height / 2.0};
    }
    [[nodiscard]] QPointF right() const {
        if (symbolType == QLatin1String("inputoutput")
            || symbolType == QLatin1String("input")
            || symbolType == QLatin1String("output")) {
            return {x + width - kTextMargin, y + height / 2.0};
        }
        return {x + width, y + height / 2.0};
    }
};

struct PathCmd {
    char op = 'M'; // 'M', 'L', 'C'
    qreal x = 0.0;
    qreal y = 0.0;
    qreal c1x = 0.0;
    qreal c1y = 0.0;
    qreal c2x = 0.0;
    qreal c2y = 0.0;
};

struct RenderedLine {
    QList<PathCmd> cmds;
    QString label;
    QPointF labelPos;
    bool labelRightAlign = false;
    QColor stroke = Qt::black;
    qreal strokeWidth = kLineWidth;

    [[nodiscard]] QRectF bbox() const {
        if (cmds.isEmpty()) return {};
        qreal minX = cmds.first().x;
        qreal maxX = minX;
        qreal minY = cmds.first().y;
        qreal maxY = minY;
        for (const auto &c : cmds) {
            minX = qMin(minX, c.x);
            maxX = qMax(maxX, c.x);
            minY = qMin(minY, c.y);
            maxY = qMax(maxY, c.y);
            if (c.op == 'C') {
                minX = std::min({minX, c.c1x, c.c2x});
                maxX = std::max({maxX, c.c1x, c.c2x});
                minY = std::min({minY, c.c1y, c.c2y});
                maxY = std::max({maxY, c.c1y, c.c2y});
            }
        }
        return {QPointF(minX, minY), QPointF(maxX, maxY)};
    }
};

struct Intersection {
    qreal x = 0.0;
    qreal y = 0.0;
    bool onLine1 = false;
    bool onLine2 = false;
};

Intersection checkLineIntersection(qreal x1, qreal y1, qreal x2, qreal y2,
                                   qreal x3, qreal y3, qreal x4, qreal y4) {
    Intersection res;
    const qreal denom = (y4 - y3) * (x2 - x1) - (x4 - x3) * (y2 - y1);
    if (std::fabs(denom) < 1e-9) return res;
    const qreal a = y1 - y3;
    const qreal b = x1 - x3;
    const qreal num1 = (x4 - x3) * a - (y4 - y3) * b;
    const qreal num2 = (x2 - x1) * a - (y2 - y1) * b;
    const qreal u1 = num1 / denom;
    const qreal u2 = num2 / denom;
    res.x = x1 + u1 * (x2 - x1);
    res.y = y1 + u1 * (y2 - y1);
    res.onLine1 = (u1 > 0.0 && u1 < 1.0);
    res.onLine2 = (u2 > 0.0 && u2 < 1.0);
    return res;
}

bool isValidSymbolType(const QString &t) {
    return t == QLatin1String("start") || t == QLatin1String("end")
        || t == QLatin1String("operation") || t == QLatin1String("inputoutput")
        || t == QLatin1String("input") || t == QLatin1String("output")
        || t == QLatin1String("subroutine") || t == QLatin1String("condition")
        || t == QLatin1String("parallel");
}

QString extractParen(const QString &token) {
    const auto a = token.indexOf(QLatin1Char('('));
    const auto b = token.indexOf(QLatin1Char(')'));
    if (a >= 0 && b > a) return token.mid(a + 1, b - a - 1);
    return {};
}

QString extractKey(const QString &token) {
    const auto a = token.indexOf(QLatin1Char('('));
    const auto b = token.indexOf(QLatin1Char(')'));
    if (a >= 0 && b > a) return token.left(a).trimmed();
    return token.trimmed();
}

void drawArrowBlock(QPainter &painter, const QPointF &prev, const QPointF &tip, const QColor &color, qreal lw) {
    const double angle = std::atan2(tip.y() - prev.y(), tip.x() - prev.x());
    const qreal len = qMax(9.0, lw * 4.8);
    const qreal halfW = qMax(4.2, lw * 2.2);
    painter.save();
    painter.translate(tip);
    painter.rotate(qRadiansToDegrees(angle));
    QPainterPath arrow;
    arrow.moveTo(0.0, 0.0);
    arrow.lineTo(-len, -halfW);
    arrow.lineTo(-len * 0.78, 0.0);
    arrow.lineTo(-len, halfW);
    arrow.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPath(arrow);
    painter.restore();
}

} // namespace

FlowchartRenderer::Result FlowchartRenderer::render(const QString &source, qreal scale, qreal zoom, bool encodePng) {
    Result out;
    QString text = source;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text = text.trimmed();
    if (text.isEmpty()) {
        out.error = QStringLiteral("flowchart: empty input");
        return out;
    }

    // Merge continuation lines without ->, =>, @> onto preceding line.
    QStringList lines = text.split(QLatin1Char('\n'));
    QStringList merged;
    for (const auto &raw : lines) {
        if (!merged.isEmpty()
            && !raw.contains(QLatin1String("->"))
            && !raw.contains(QLatin1String("=>"))
            && !raw.contains(QLatin1String("@>"))) {
            merged.last() += QLatin1Char('\n') + raw;
        } else {
            merged.append(raw);
        }
    }

    QHash<QString, ParsedNode> parsedMap;
    QString startKey;

    for (const auto &rawLine : merged) {
        QString line = rawLine.trimmed();
        if (line.isEmpty()) continue;

        if (line.contains(QLatin1String("=>"))) {
            const auto arrowPos = line.indexOf(QLatin1String("=>"));
            const QString left = line.left(arrowPos).trimmed();
            QString right = line.mid(arrowPos + 2);

            ParsedNode node;
            const auto parenStart = left.indexOf(QLatin1Char('('));
            const auto parenEnd = left.indexOf(QLatin1Char(')'));
            if (parenStart >= 0 && parenEnd > parenStart) {
                node.key = left.left(parenStart).trimmed();
                const QString paramStr = left.mid(parenStart + 1, parenEnd - parenStart - 1);
                for (const auto &part : paramStr.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    const auto eq = part.indexOf(QLatin1Char('='));
                    if (eq > 0) {
                        node.params.insert(part.left(eq).trimmed(), part.mid(eq + 1).trimmed());
                    }
                }
            } else {
                node.key = left;
            }

            const auto colonSpace = right.indexOf(QLatin1String(": "));
            if (colonSpace >= 0) {
                node.symbolType = right.left(colonSpace).trimmed();
                node.text = right.mid(colonSpace + 2);
            } else {
                node.symbolType = right.trimmed();
            }

            // Strip :$function and :>link[target] without executing any script.
            if (!node.text.isEmpty() && node.text.contains(QLatin1String(":$"))) {
                node.text = node.text.left(node.text.indexOf(QLatin1String(":$")));
            } else if (node.symbolType.contains(QLatin1String(":$"))) {
                node.symbolType = node.symbolType.left(node.symbolType.indexOf(QLatin1String(":$")));
            } else if (!node.text.isEmpty() && node.text.contains(QLatin1String(":>"))) {
                node.text = node.text.left(node.text.indexOf(QLatin1String(":>")));
            } else if (node.symbolType.contains(QLatin1String(":>"))) {
                node.symbolType = node.symbolType.left(node.symbolType.indexOf(QLatin1String(":>")));
            }

            const auto nlPos = node.symbolType.indexOf(QLatin1Char('\n'));
            if (nlPos >= 0) node.symbolType = node.symbolType.left(nlPos);
            node.symbolType = node.symbolType.trimmed();

            if (!node.text.isEmpty() && node.text.contains(QLatin1Char('|'))) {
                const auto lastPipe = node.text.lastIndexOf(QLatin1Char('|'));
                node.flowstate = node.text.mid(lastPipe + 1).trimmed();
                node.text = node.text.left(lastPipe);
            }

            parsedMap.insert(node.key, node);
        } else if (line.contains(QLatin1String("->"))) {
            const QStringList parts = line.split(QLatin1String("->"));
            for (qsizetype i = 0; i < parts.size(); ++i) {
                QString seg = parts.at(i).trimmed();
                QString inside = extractParen(seg);
                QString annotation;
                if (!inside.isEmpty()) {
                    const auto commaPos = inside.indexOf(QLatin1Char(','));
                    const QString beforeComma = commaPos >= 0 ? inside.left(commaPos) : inside;
                    const auto atPos = beforeComma.indexOf(QLatin1Char('@'));
                    if (atPos >= 0) {
                        annotation = beforeComma.mid(atPos + 1).trimmed();
                        inside.remove(QLatin1Char('@') + annotation);
                    }
                }
                const QString key = extractKey(seg);
                if (!parsedMap.contains(key)) {
                    out.error = QStringLiteral("flowchart: unknown symbol '%1'").arg(key);
                    return out;
                }
                auto &sym = parsedMap[key];
                if (startKey.isEmpty()) startKey = key;

                QString branch = QStringLiteral("next");
                QString dir;
                if (!inside.isEmpty()) {
                    QString norm = inside.trimmed();
                    if (norm == QLatin1String("true")) norm = QStringLiteral("yes");
                    else if (norm == QLatin1String("false")) norm = QStringLiteral("no");
                    else if (norm.startsWith(QLatin1String("true,"))) norm.replace(0, 4, QStringLiteral("yes"));
                    else if (norm.startsWith(QLatin1String("false,"))) norm.replace(0, 5, QStringLiteral("no"));

                    const auto commaPos = norm.indexOf(QLatin1Char(','));
                    if (commaPos >= 0) {
                        branch = norm.left(commaPos).trimmed();
                        dir = norm.mid(commaPos + 1).trimmed();
                    } else if (norm == QLatin1String("yes") || norm == QLatin1String("no")
                               || norm == QLatin1String("path1") || norm == QLatin1String("path2")
                               || norm == QLatin1String("path3")) {
                        branch = norm;
                    } else {
                        branch = QStringLiteral("next");
                        dir = norm;
                    }
                }

                if (!annotation.isEmpty()) {
                    if (sym.symbolType == QLatin1String("condition")) {
                        if (branch == QLatin1String("yes")) sym.yesAnnotation = annotation;
                        else sym.noAnnotation = annotation;
                    } else if (sym.symbolType == QLatin1String("parallel")) {
                        if (branch == QLatin1String("path1")) sym.path1Annotation = annotation;
                        else if (branch == QLatin1String("path2")) sym.path2Annotation = annotation;
                        else if (branch == QLatin1String("path3")) sym.path3Annotation = annotation;
                    }
                }

                if (i + 1 < parts.size()) {
                    const QString nextKey = extractKey(parts.at(i + 1).trimmed());
                    if (!parsedMap.contains(nextKey)) {
                        out.error = QStringLiteral("flowchart: unknown symbol '%1'").arg(nextKey);
                        return out;
                    }
                    if (branch == QLatin1String("yes")) {
                        sym.yesKey = nextKey;
                        sym.dirYes = dir;
                    } else if (branch == QLatin1String("no")) {
                        sym.noKey = nextKey;
                        sym.dirNo = dir;
                    } else if (branch == QLatin1String("path1")) {
                        sym.path1Key = nextKey;
                        sym.dirPath1 = dir;
                    } else if (branch == QLatin1String("path2")) {
                        sym.path2Key = nextKey;
                        sym.dirPath2 = dir;
                    } else if (branch == QLatin1String("path3")) {
                        sym.path3Key = nextKey;
                        sym.dirPath3 = dir;
                    } else {
                        sym.nextKey = nextKey;
                        sym.dirNext = dir;
                    }
                }
            }
        } else if (line.contains(QLatin1String("@>"))) {
            const QStringList parts = line.split(QLatin1String("@>"));
            for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
                const QString fromKey = extractKey(parts.at(i).trimmed());
                const QString toRaw = parts.at(i + 1).trimmed();
                const QString toKey = extractKey(toRaw);
                if (!parsedMap.contains(fromKey) || !parsedMap.contains(toKey)) {
                    out.error = QStringLiteral("flowchart: unknown symbol in style rule");
                    return out;
                }
                const QString jsonStr = extractParen(toRaw);
                QJsonParseError jsonErr;
                const QJsonDocument doc = QJsonDocument::fromJson((jsonStr.isEmpty() ? QStringLiteral("{}") : jsonStr).toUtf8(), &jsonErr);
                if (jsonErr.error != QJsonParseError::NoError || !doc.isObject()) {
                    out.error = QStringLiteral("flowchart: invalid style JSON: %1").arg(jsonErr.errorString());
                    return out;
                }
                parsedMap[fromKey].lineStyle.insert(toKey, doc.object());
            }
        }
    }

    if (startKey.isEmpty() || !parsedMap.contains(startKey)) {
        out.error = QStringLiteral("flowchart: missing start symbol or connections");
        return out;
    }

    // Build reachable symbol list iteratively (matching flowchart.js DFS build order).
    const QFont font = makeFlowFont();
    const QFontMetricsF fm(font);

    QList<LayoutSymbol> symbols;
    QHash<QString, int> symIndex;

    auto ensureSymbol = [&](const QString &key, int &outIdx) -> bool {
        const auto found = symIndex.constFind(key);
        if (found != symIndex.cend()) {
            outIdx = found.value();
            return true;
        }
        const auto pIt = parsedMap.constFind(key);
        if (pIt == parsedMap.cend()) {
            out.error = QStringLiteral("flowchart: unknown symbol '%1'").arg(key);
            return false;
        }
        const auto &pn = pIt.value();
        if (!isValidSymbolType(pn.symbolType)) {
            out.error = QStringLiteral("Wrong symbol type: %1").arg(pn.symbolType);
            return false;
        }
        LayoutSymbol ls;
        ls.key = pn.key;
        ls.symbolType = pn.symbolType;
        ls.text = pn.text;
        if (ls.text.isEmpty() && ls.symbolType == QLatin1String("start")) ls.text = QStringLiteral("Start");
        if (ls.text.isEmpty() && ls.symbolType == QLatin1String("end")) ls.text = QStringLiteral("End");
        ls.params = pn.params;
        ls.lineStyle = pn.lineStyle;
        ls.nextDir = pn.dirNext;
        ls.yesAnn = pn.yesAnnotation;
        ls.noAnn = pn.noAnnotation;
        ls.path1Ann = pn.path1Annotation;
        ls.path2Ann = pn.path2Annotation;
        ls.path3Ann = pn.path3Annotation;

        // Resolve Condition directions (exact port of flowchart.js Condition constructor).
        if (ls.symbolType == QLatin1String("condition")) {
            ls.yesDir = pn.dirYes;
            ls.noDir = pn.dirNo;
            if (ls.noDir.isEmpty() && ls.yesDir == QLatin1String("right")) ls.noDir = QStringLiteral("bottom");
            else if (ls.yesDir.isEmpty() && ls.noDir == QLatin1String("bottom")) ls.yesDir = QStringLiteral("right");
            if (ls.yesDir.isEmpty()) ls.yesDir = QStringLiteral("bottom");
            if (ls.noDir.isEmpty()) ls.noDir = QStringLiteral("right");
        } else if (ls.symbolType == QLatin1String("parallel")) {
            const bool hasP1 = !pn.path1Key.isEmpty();
            const bool hasP2 = !pn.path2Key.isEmpty();
            const bool hasP3 = !pn.path3Key.isEmpty();
            if (hasP1 && !pn.dirPath1.isEmpty() && hasP2 && pn.dirPath2.isEmpty() && hasP3 && pn.dirPath3.isEmpty()) {
                if (pn.dirPath1 == QLatin1String("right")) { ls.path1Dir = QStringLiteral("right"); ls.path2Dir = QStringLiteral("bottom"); ls.path3Dir = QStringLiteral("top"); }
                else if (pn.dirPath1 == QLatin1String("top")) { ls.path1Dir = QStringLiteral("top"); ls.path2Dir = QStringLiteral("right"); ls.path3Dir = QStringLiteral("bottom"); }
                else if (pn.dirPath1 == QLatin1String("left")) { ls.path1Dir = QStringLiteral("left"); ls.path2Dir = QStringLiteral("right"); ls.path3Dir = QStringLiteral("bottom"); }
                else { ls.path1Dir = QStringLiteral("bottom"); ls.path2Dir = QStringLiteral("right"); ls.path3Dir = QStringLiteral("top"); }
            } else if (hasP1 && pn.dirPath1.isEmpty() && hasP2 && !pn.dirPath2.isEmpty() && hasP3 && pn.dirPath3.isEmpty()) {
                if (pn.dirPath2 == QLatin1String("right")) { ls.path1Dir = QStringLiteral("bottom"); ls.path2Dir = QStringLiteral("right"); ls.path3Dir = QStringLiteral("top"); }
                else if (pn.dirPath2 == QLatin1String("left")) { ls.path1Dir = QStringLiteral("bottom"); ls.path2Dir = QStringLiteral("left"); ls.path3Dir = QStringLiteral("right"); }
                else { ls.path1Dir = QStringLiteral("right"); ls.path2Dir = QStringLiteral("bottom"); ls.path3Dir = QStringLiteral("top"); }
            } else {
                ls.path1Dir = pn.dirPath1.isEmpty() ? QStringLiteral("bottom") : pn.dirPath1;
                ls.path2Dir = pn.dirPath2.isEmpty() ? QStringLiteral("right") : pn.dirPath2;
                ls.path3Dir = pn.dirPath3.isEmpty() ? QStringLiteral("top") : pn.dirPath3;
            }
        }

        // Measure text and compute exact symbol geometry.
        const QSizeF ts = measureMultiline(fm, ls.text, ls.lineH);
        ls.textW = ts.width();
        ls.textH = ts.height();
        if (ls.symbolType == QLatin1String("condition")) {
            const qreal e = (ls.textW + 3.0 * kTextMargin) * 1.5;
            qreal s = (ls.textH + 2.0 * kTextMargin) * 1.5;
            s = qMax(0.5 * e, s);
            ls.width = e;
            ls.height = s;
            ls.textX = e / 4.0 + kTextMargin / 2.0;
        } else if (ls.symbolType == QLatin1String("inputoutput")
                   || ls.symbolType == QLatin1String("input")
                   || ls.symbolType == QLatin1String("output")) {
            const qreal e = ls.textW + 4.0 * kTextMargin;
            const qreal s = ls.textH + 2.0 * kTextMargin;
            ls.width = e + 2.0 * kTextMargin;
            ls.height = s;
            ls.textX = 3.0 * kTextMargin;
        } else if (ls.symbolType == QLatin1String("subroutine")) {
            ls.width = ls.textW + 4.0 * kTextMargin;
            ls.height = ls.textH + 2.0 * kTextMargin;
            ls.textX = 2.0 * kTextMargin;
        } else {
            ls.width = ls.textW + 2.0 * kTextMargin;
            ls.height = ls.textH + 2.0 * kTextMargin;
            ls.textX = kTextMargin;
        }
        // initialize() shifts by (lineWidth, lineWidth).
        ls.x = kLineWidth;
        ls.y = kLineWidth;

        outIdx = static_cast<int>(symbols.size());
        symIndex.insert(key, outIdx);
        symbols.append(std::move(ls));
        return true;
    };

    // Iterative DFS traversal to populate symbols & links (exact flowchart.js drawSVG order).
    struct BuildEdge {
        QString key;
        int parentIdx = -1;
        QString branch;
    };
    QList<BuildEdge> buildStack;
    buildStack.append({startKey, -1, {}});
    QSet<int> expanded;

    while (!buildStack.isEmpty()) {
        const auto cur = buildStack.takeLast();
        int idx = -1;
        if (!ensureSymbol(cur.key, idx)) return out;
        if (cur.parentIdx >= 0) {
            auto &parent = symbols[cur.parentIdx];
            if (!parent.pathOk) {
                if (parent.symbolType == QLatin1String("condition")) {
                    if (cur.branch == QLatin1String("yes")) parent.yesIdx = idx;
                    else if (cur.branch == QLatin1String("no")) parent.noIdx = idx;
                    if (parent.yesIdx >= 0 && parent.noIdx >= 0) parent.pathOk = true;
                } else if (parent.symbolType == QLatin1String("parallel")) {
                    if (cur.branch == QLatin1String("path1")) parent.path1Idx = idx;
                    else if (cur.branch == QLatin1String("path2")) parent.path2Idx = idx;
                    else if (cur.branch == QLatin1String("path3")) parent.path3Idx = idx;
                    if (parent.path1Idx >= 0 && parent.path2Idx >= 0 && parent.path3Idx >= 0) parent.pathOk = true;
                } else {
                    parent.nextIdx = idx;
                    parent.pathOk = true;
                }
            }
        }
        if (expanded.contains(idx)) continue;
        expanded.insert(idx);
        const auto &pn = parsedMap.constFind(cur.key).value();
        // Push in reverse so stack pops in exact flowchart.js order (yes -> no, path1 -> path2 -> path3).
        if (pn.symbolType == QLatin1String("condition")) {
            if (!pn.noKey.isEmpty()) buildStack.append({pn.noKey, idx, QStringLiteral("no")});
            if (!pn.yesKey.isEmpty()) buildStack.append({pn.yesKey, idx, QStringLiteral("yes")});
        } else if (pn.symbolType == QLatin1String("parallel")) {
            if (!pn.path3Key.isEmpty()) buildStack.append({pn.path3Key, idx, QStringLiteral("path3")});
            if (!pn.path2Key.isEmpty()) buildStack.append({pn.path2Key, idx, QStringLiteral("path2")});
            if (!pn.path1Key.isEmpty()) buildStack.append({pn.path1Key, idx, QStringLiteral("path1")});
        } else {
            if (!pn.nextKey.isEmpty()) buildStack.append({pn.nextKey, idx, QStringLiteral("next")});
        }
    }

    // Center all symbols initially (exact Chart.render initial shift).
    qreal maxW = 0.0;
    qreal maxH = 0.0;
    for (const auto &sym : symbols) {
        maxW = qMax(maxW, sym.width);
        maxH = qMax(maxH, sym.height);
    }
    for (auto &sym : symbols) {
        sym.x += (maxW - sym.width) / 2.0 + kLineWidth;
        sym.y += (maxH - sym.height) / 2.0 + kLineWidth;
    }

    // Helper: collision avoidance shift (exact flowchart.js right/left check loop).
    auto avoidCollisions = [&](int ownerIdx, int targetIdx) {
        const auto &owner = symbols.at(ownerIdx);
        if (owner.params.value(QStringLiteral("align-next")) == QLatin1String("no")) return;
        auto &target = symbols[targetIdx];
        if (target.symbolType == QLatin1String("end")) return;
        for (int guard = 0; guard < 64; ++guard) {
            int blocker = -1;
            for (int k = 0; k < symbols.size(); ++k) {
                const auto &s = symbols.at(k);
                const qreal dx = std::fabs(s.center().x() - target.center().x());
                if (s.center().y() > target.center().y() && dx <= target.width / 2.0) {
                    blocker = k;
                    break;
                }
            }
            if (blocker < 0) break;
            target.x = symbols.at(blocker).x + symbols.at(blocker).width + kLineLength;
        }
    };

    // Iterative DFS layout positioning matching exact flowchart.js recursion order:
    // each child subtree finishes positioning before sibling directions run collision checks.
    struct LayoutFrame {
        int idx = 0;
        int stage = 0; // 0: bottom, 1: top (parallel), 2: left/right
        int bottomChild = -1;
        int topChild = -1;
        int leftChild = -1;
        int rightChild = -1;
    };
    auto makeFrame = [&](int idx) {
        LayoutFrame f;
        f.idx = idx;
        const auto &sym = symbols.at(idx);
        auto assignDir = [&](int childIdx, const QString &dir) {
            if (childIdx < 0) return;
            if (dir == QLatin1String("right")) f.rightChild = childIdx;
            else if (dir == QLatin1String("left")) f.leftChild = childIdx;
            else if (dir == QLatin1String("top")) f.topChild = childIdx;
            else f.bottomChild = childIdx;
        };
        if (sym.symbolType == QLatin1String("condition")) {
            assignDir(sym.yesIdx, sym.yesDir);
            assignDir(sym.noIdx, sym.noDir);
        } else if (sym.symbolType == QLatin1String("parallel")) {
            assignDir(sym.path1Idx, sym.path1Dir);
            assignDir(sym.path2Idx, sym.path2Dir);
            assignDir(sym.path3Idx, sym.path3Dir);
        } else if (sym.nextIdx >= 0) {
            assignDir(sym.nextIdx, sym.nextDir);
        }
        return f;
    };

    QList<LayoutFrame> layoutStack;
    QSet<int> renderedLayout;
    renderedLayout.insert(0);
    layoutStack.append(makeFrame(0));

    while (!layoutStack.isEmpty()) {
        auto &frame = layoutStack.last();
        const int idx = frame.idx;
        const bool isParallel = (symbols.at(idx).symbolType == QLatin1String("parallel"));
        const int stage = frame.stage++;

        // flowchart.js order:
        // Condition: bottom -> right -> left
        // Parallel:  bottom -> top -> left -> right
        // Others:    only one of bottom/right/left
        int nextChild = -1;
        if (stage == 0 && frame.bottomChild >= 0 && !symbols.at(frame.bottomChild).positioned) {
            const auto &sym = symbols.at(idx);
            const QPointF b = sym.bottom();
            const qreal deltaY = sym.y + sym.height + kLineLength;
            auto &c = symbols[frame.bottomChild];
            c.y += deltaY;
            c.x = b.x() - c.width / 2.0;
            c.positioned = true;
            nextChild = frame.bottomChild;
        } else if (stage == 1 && isParallel && frame.topChild >= 0 && !symbols.at(frame.topChild).positioned) {
            const auto &sym = symbols.at(idx);
            const QPointF t = sym.top();
            const qreal symY = sym.y;
            auto &c = symbols[frame.topChild];
            c.y += symY - c.height - kLineLength;
            c.x = t.x() + c.width;
            c.positioned = true;
            nextChild = frame.topChild;
        } else if (stage == 2 && frame.leftChild >= 0 && !symbols.at(frame.leftChild).positioned) {
            const auto &sym = symbols.at(idx);
            const QPointF l = sym.left();
            const qreal deltaX = sym.x + sym.width + kLineLength;
            auto &c = symbols[frame.leftChild];
            c.y = l.y() - c.height / 2.0;
            c.x -= deltaX;
            avoidCollisions(idx, frame.leftChild);
            c.positioned = true;
            nextChild = frame.leftChild;
        } else if (((isParallel && stage == 3) || (!isParallel && stage == 1))
                   && frame.rightChild >= 0 && !symbols.at(frame.rightChild).positioned) {
            const auto &sym = symbols.at(idx);
            const QPointF r = sym.right();
            const qreal deltaX = sym.x + sym.width + kLineLength;
            auto &c = symbols[frame.rightChild];
            c.y = r.y() - c.height / 2.0;
            c.x += deltaX;
            avoidCollisions(idx, frame.rightChild);
            c.positioned = true;
            nextChild = frame.rightChild;
        } else if (stage >= 4) {
            layoutStack.removeLast();
            continue;
        }

        if (nextChild >= 0 && !renderedLayout.contains(nextChild)) {
            renderedLayout.insert(nextChild);
            layoutStack.append(makeFrame(nextChild));
        }
    }

    // Route all lines (exact 14-branch drawLineTo + jump arcs).
    QList<RenderedLine> linesOut;
    bool hasMinXFromSymbols = false;
    qreal minXFromSymbols = 0.0;
    qreal maxXFromLine = 0.0;

    auto addRoutedLine = [&](int fromIdx, int toIdx, const QString &label, const QString &dir) {
        auto &from = symbols[fromIdx];
        auto &to = symbols[toIdx];

        const qreal ox = from.center().x();
        const qreal oy = from.center().y();
        const QPointF fr = from.right();
        const QPointF fb = from.bottom();
        const QPointF ft = from.top();
        const QPointF fl = from.left();

        const qreal tx = to.center().x();
        const qreal ty = to.center().y();
        const QPointF tt = to.top();
        const QPointF tr = to.right();
        const QPointF tl = to.left();

        const bool sameX = std::fabs(ox - tx) < 1e-6;
        const bool sameY = std::fabs(oy - ty) < 1e-6;
        const bool isBelow = oy < ty;
        const bool isAbove = oy > ty || fromIdx == toIdx;
        const bool isLeftOf = ox > tx;
        const bool isRightOf = ox < tx;

        QPointF startPt;
        QList<QPointF> pts;
        qreal maxLineX = 0.0;

        if ((dir.isEmpty() || dir == QLatin1String("bottom")) && sameX && isBelow) {
            startPt = fb;
            if (to.topLines == 0 && from.bottomLines == 0) {
                pts = {tt};
            } else {
                const qreal n = 10.0 * qMax(to.topLines, from.bottomLines);
                pts = {{tt.x(), tt.y() - n}, tt};
            }
            ++from.bottomLines;
            ++to.topLines;
            maxLineX = fb.x();
        } else if ((dir.isEmpty() || dir == QLatin1String("right")) && sameY && isRightOf) {
            startPt = fr;
            if (to.leftLines == 0 && from.rightLines == 0) {
                pts = {tl};
            } else {
                const qreal n = 10.0 * qMax(to.leftLines, from.rightLines);
                pts = {{fr.x(), fr.y() - n}, {fr.x(), tl.y() - n}, {tl.x(), tl.y() - n}, tl};
            }
            ++from.rightLines;
            ++to.leftLines;
            to.leftEnd = true;
            maxLineX = tl.x();
        } else if ((dir.isEmpty() || dir == QLatin1String("left")) && sameY && isLeftOf) {
            if (to.rightLines == 0 && from.leftLines == 0) {
                startPt = fl;
                pts = {tr};
            } else {
                const qreal n = 10.0 * qMax(to.rightLines, from.leftLines);
                startPt = fr;
                pts = {{fr.x(), fr.y() - n}, {fr.x(), tr.y() - n}, {tr.x(), tr.y() - n}, tr};
            }
            ++from.leftLines;
            ++to.rightLines;
            maxLineX = tr.x();
        } else if ((dir.isEmpty() || dir == QLatin1String("right")) && sameX && isAbove) {
            const qreal n = 10.0 * qMax(to.topLines, from.rightLines);
            startPt = fr;
            pts = {{fr.x() + kLineLength / 2.0, fr.y() - n},
                   {fr.x() + kLineLength / 2.0, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.rightLines;
            ++to.topLines;
            maxLineX = fr.x() + kLineLength / 2.0;
        } else if ((dir.isEmpty() || dir == QLatin1String("right")) && sameX && isBelow) {
            const qreal n = 10.0 * qMax(to.topLines, from.rightLines);
            startPt = fr;
            pts = {{fr.x() + kLineLength / 2.0, fr.y() - n},
                   {fr.x() + kLineLength / 2.0, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.rightLines;
            ++to.topLines;
            maxLineX = fr.x() + kLineLength / 2.0;
        } else if ((dir.isEmpty() || dir == QLatin1String("bottom")) && isLeftOf) {
            const qreal n = 10.0 * qMax(to.topLines, from.bottomLines);
            startPt = fb;
            if (from.leftEnd && isAbove) {
                pts = {{fb.x(), fb.y() + kLineLength / 2.0 - n},
                       {fb.x() + (fb.x() - tt.x()) / 2.0, fb.y() + kLineLength / 2.0 - n},
                       {fb.x() + (fb.x() - tt.x()) / 2.0, tt.y() - kLineLength / 2.0 - n},
                       {tt.x(), tt.y() - kLineLength / 2.0 - n},
                       tt};
            } else {
                pts = {{fb.x(), tt.y() - kLineLength / 2.0 - n},
                       {tt.x(), tt.y() - kLineLength / 2.0 - n},
                       tt};
            }
            ++from.bottomLines;
            ++to.topLines;
            maxLineX = fb.x() + (fb.x() - tt.x()) / 2.0;
        } else if ((dir.isEmpty() || dir == QLatin1String("bottom")) && isRightOf && isBelow) {
            const qreal n = 10.0 * qMax(to.topLines, from.bottomLines);
            startPt = fb;
            pts = {{fb.x(), tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.bottomLines;
            ++to.topLines;
            maxLineX = qMax(fb.x(), tt.x());
        } else if ((dir.isEmpty() || dir == QLatin1String("bottom")) && isRightOf) {
            const qreal n = 10.0 * qMax(to.topLines, from.bottomLines);
            startPt = fb;
            pts = {{fb.x(), fb.y() + kLineLength / 2.0 - n},
                   {fb.x() + (fb.x() - tt.x()) / 2.0, fb.y() + kLineLength / 2.0 - n},
                   {fb.x() + (fb.x() - tt.x()) / 2.0, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.bottomLines;
            ++to.topLines;
            maxLineX = fb.x() + (fb.x() - tt.x()) / 2.0;
        } else if (dir == QLatin1String("right") && isLeftOf) {
            const qreal n = 10.0 * qMax(to.topLines, from.rightLines);
            startPt = fr;
            pts = {{fr.x() + kLineLength / 2.0, fr.y()},
                   {fr.x() + kLineLength / 2.0, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.rightLines;
            ++to.topLines;
            maxLineX = fr.x() + kLineLength / 2.0;
        } else if (dir == QLatin1String("right") && isRightOf) {
            const qreal n = 10.0 * qMax(to.topLines, from.rightLines);
            startPt = fr;
            pts = {{tt.x(), fr.y() - n}, {tt.x(), tt.y() - n}};
            ++from.rightLines;
            ++to.topLines;
            maxLineX = fr.x() + kLineLength / 2.0;
        } else if (dir == QLatin1String("bottom") && sameX && isAbove) {
            const qreal n = 10.0 * qMax(to.topLines, from.bottomLines);
            startPt = fb;
            pts = {{fb.x(), fb.y() + kLineLength / 2.0 - n},
                   {fr.x() + kLineLength / 2.0, fb.y() + kLineLength / 2.0 - n},
                   {fr.x() + kLineLength / 2.0, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.bottomLines;
            ++to.topLines;
            maxLineX = fb.x() + kLineLength / 2.0;
        } else if (dir == QLatin1String("left") && sameX && isAbove) {
            const qreal lx = qMin(fl.x(), tl.x()) - kLineLength / 2.0;
            const qreal n = 10.0 * qMax(to.topLines, from.leftLines);
            startPt = fl;
            pts = {{lx, fl.y() - n},
                   {lx, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.leftLines;
            ++to.topLines;
            maxLineX = fl.x();
        } else if (dir == QLatin1String("left")) {
            const qreal n = 10.0 * qMax(to.topLines, from.leftLines);
            const qreal midX = tt.x() + (fl.x() - tt.x()) / 2.0;
            startPt = fl;
            pts = {{midX, fl.y()},
                   {midX, tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.leftLines;
            ++to.topLines;
            maxLineX = fl.x();
        } else if (dir == QLatin1String("top")) {
            const qreal n = 10.0 * qMax(to.topLines, from.topLines);
            startPt = ft;
            pts = {{ft.x(), tt.y() - kLineLength / 2.0 - n},
                   {tt.x(), tt.y() - kLineLength / 2.0 - n},
                   tt};
            ++from.topLines;
            ++to.topLines;
            maxLineX = ft.x();
        }

        if (pts.isEmpty()) return;

        RenderedLine rl;
        rl.cmds.append({'M', startPt.x(), startPt.y(), 0, 0, 0, 0});
        for (const auto &p : pts) rl.cmds.append({'L', p.x(), p.y(), 0, 0, 0, 0});

        // Apply lineStyle (@>) overrides.
        const auto stIt = from.lineStyle.constFind(to.key);
        if (stIt != from.lineStyle.cend()) {
            const auto &obj = stIt.value();
            if (obj.contains(QLatin1String("stroke"))) {
                const QColor c(obj.value(QLatin1String("stroke")).toString());
                if (c.isValid()) rl.stroke = c;
            }
            if (obj.contains(QLatin1String("stroke-width"))) {
                const double w = obj.value(QLatin1String("stroke-width")).toDouble(kLineWidth);
                if (w > 0.0) rl.strokeWidth = w;
            }
        }

        // Edge label positioning (exact port of drawLine in flowchart.js).
        if (!label.isEmpty()) {
            rl.label = label;
            const QPointF firstSeg = pts.first();
            const bool horiz = std::fabs(startPt.y() - firstSeg.y()) < 1e-6;
            qreal lx = startPt.x();
            qreal ly = startPt.y();
            if (horiz) {
                if (startPt.x() > firstSeg.x()) {
                    lx -= kTextMargin / 2.0;
                    rl.labelRightAlign = true;
                } else {
                    lx += kTextMargin / 2.0;
                }
                ly -= kTextMargin;
            } else {
                lx += kTextMargin / 2.0;
                ly += kTextMargin;
                if (startPt.y() > firstSeg.y()) ly -= 2.0 * kTextMargin;
            }
            rl.labelPos = {lx, ly};
        }

        // Splice Bezier bridge hops where this line intersects previously drawn lines.
        const qreal m = kLineWidth;
        for (const auto &existing : linesOut) {
            for (qsizetype a = 0; a + 1 < existing.cmds.size(); ++a) {
                if (existing.cmds.at(a).op == 'C' || existing.cmds.at(a + 1).op == 'C') continue;
                const qreal e1x = existing.cmds.at(a).x;
                const qreal e1y = existing.cmds.at(a).y;
                const qreal e2x = existing.cmds.at(a + 1).x;
                const qreal e2y = existing.cmds.at(a + 1).y;
                for (qsizetype b = 0; b + 1 < rl.cmds.size(); ++b) {
                    if (rl.cmds.at(b).op == 'C' || rl.cmds.at(b + 1).op == 'C') continue;
                    const qreal c1x = rl.cmds.at(b).x;
                    const qreal c1y = rl.cmds.at(b).y;
                    const qreal c2x = rl.cmds.at(b + 1).x;
                    const qreal c2y = rl.cmds.at(b + 1).y;
                    const auto hit = checkLineIntersection(e1x, e1y, e2x, e2y, c1x, c1y, c2x, c2y);
                    if (hit.onLine1 && hit.onLine2) {
                        PathCmd lead;
                        PathCmd curve;
                        if (std::fabs(c1y - c2y) < 1e-6) {
                            if (c1x > c2x) {
                                lead = {'L', hit.x + 2.0 * m, c1y, 0, 0, 0, 0};
                                curve = {'C', hit.x - 2.0 * m, c1y, hit.x + 2.0 * m, c1y, hit.x, c1y - 4.0 * m};
                            } else {
                                lead = {'L', hit.x - 2.0 * m, c1y, 0, 0, 0, 0};
                                curve = {'C', hit.x + 2.0 * m, c1y, hit.x - 2.0 * m, c1y, hit.x, c1y - 4.0 * m};
                            }
                        } else {
                            if (c1y > c2y) {
                                lead = {'L', c1x, hit.y + 2.0 * m, 0, 0, 0, 0};
                                curve = {'C', c1x, hit.y - 2.0 * m, c1x, hit.y + 2.0 * m, c1x + 4.0 * m, hit.y};
                            } else {
                                lead = {'L', c1x, hit.y - 2.0 * m, 0, 0, 0, 0};
                                curve = {'C', c1x, hit.y + 2.0 * m, c1x, hit.y - 2.0 * m, c1x + 4.0 * m, hit.y};
                            }
                        }
                        rl.cmds.insert(b + 1, lead);
                        rl.cmds.insert(b + 2, curve);
                        b += 2;
                    }
                }
            }
        }

        linesOut.append(std::move(rl));
        if (!hasMinXFromSymbols || fl.x() < minXFromSymbols) {
            minXFromSymbols = fl.x();
            hasMinXFromSymbols = true;
        }
        if (maxLineX > maxXFromLine) maxXFromLine = maxLineX;
    };

    for (int i = 0; i < symbols.size(); ++i) {
        const auto &sym = symbols.at(i);
        if (sym.symbolType == QLatin1String("condition")) {
            if (sym.yesIdx >= 0) addRoutedLine(i, sym.yesIdx, sym.yesAnn.isEmpty() ? QStringLiteral("yes") : sym.yesAnn, sym.yesDir);
            if (sym.noIdx >= 0) addRoutedLine(i, sym.noIdx, sym.noAnn.isEmpty() ? QStringLiteral("no") : sym.noAnn, sym.noDir);
        } else if (sym.symbolType == QLatin1String("parallel")) {
            if (sym.path1Idx >= 0) addRoutedLine(i, sym.path1Idx, sym.path1Ann, sym.path1Dir);
            if (sym.path2Idx >= 0) addRoutedLine(i, sym.path2Idx, sym.path2Ann, sym.path2Dir);
            if (sym.path3Idx >= 0) addRoutedLine(i, sym.path3Idx, sym.path3Ann, sym.path3Dir);
        } else if (sym.nextIdx >= 0) {
            addRoutedLine(i, sym.nextIdx, {}, sym.nextDir);
        }
    }

    // Compute exact viewBox matching Chart.render().
    qreal minX = 0.0;
    qreal minY = 0.0;
    qreal maxX = maxXFromLine;
    qreal maxY = 0.0;
    for (const auto &sym : symbols) {
        minX = qMin(minX, sym.x);
        maxX = qMax(maxX, sym.x + sym.width);
        maxY = qMax(maxY, sym.y + sym.height);
    }
    for (const auto &rl : linesOut) {
        const QRectF b = rl.bbox();
        minX = qMin(minX, b.left());
        minY = qMin(minY, b.top());
        maxX = qMax(maxX, b.right());
        maxY = qMax(maxY, b.bottom());
    }
    if (hasMinXFromSymbols && minXFromSymbols < minX) minX = minXFromSymbols;
    constexpr qreal pad = 6.0;
    minX -= pad;
    minY -= pad;
    const qreal viewW = qMax<qreal>(1.0, maxX + pad - minX);
    const qreal viewH = qMax<qreal>(1.0, maxY + pad - minY);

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
    painter.translate(-minX, -minY);

    const QColor textInk("#1e293b");
    const QColor defaultEdgeColor("#475569");

    // 1. Draw symbols (soft shadows, rounded shapes, subtle gradients, centered multiline text).
    painter.setFont(font);
    for (const auto &sym : symbols) {
        const QRectF box(sym.x, sym.y, sym.width, sym.height);
        QColor borderColor("#64748b");
        QColor topFill("#ffffff");
        QColor bottomFill("#f1f5f9");
        if (sym.symbolType == QLatin1String("start") || sym.symbolType == QLatin1String("end")) {
            borderColor = QColor("#6366f1");
            topFill = QColor("#f5f7ff");
            bottomFill = QColor("#e6ebff");
        } else if (sym.symbolType == QLatin1String("condition")) {
            borderColor = QColor("#d97706");
            topFill = QColor("#fffdf2");
            bottomFill = QColor("#fef3c7");
        }

        QPainterPath shape;
        if (sym.symbolType == QLatin1String("start") || sym.symbolType == QLatin1String("end")) {
            const qreal r = qMin<qreal>(20.0, qMin(sym.width, sym.height) / 2.0);
            shape.addRoundedRect(box, r, r);
        } else if (sym.symbolType == QLatin1String("operation") || sym.symbolType == QLatin1String("parallel")
                   || sym.symbolType == QLatin1String("subroutine")) {
            shape.addRoundedRect(box, 6.0, 6.0);
        } else if (sym.symbolType == QLatin1String("condition")) {
            shape = roundedFlowPolygon({
                {sym.x, sym.y + sym.height / 2.0},
                {sym.x + sym.width / 2.0, sym.y + sym.height},
                {sym.x + sym.width, sym.y + sym.height / 2.0},
                {sym.x + sym.width / 2.0, sym.y}
            }, 4.5);
        } else if (sym.symbolType == QLatin1String("inputoutput")) {
            const qreal e = sym.width - 2.0 * kTextMargin;
            shape = roundedFlowPolygon({
                {sym.x, sym.y + sym.height},
                {sym.x + e, sym.y + sym.height},
                {sym.x + sym.width, sym.y},
                {sym.x + 2.0 * kTextMargin, sym.y}
            }, 4.0);
        } else if (sym.symbolType == QLatin1String("input")) {
            const qreal e = sym.width - 2.0 * kTextMargin;
            shape = roundedFlowPolygon({
                {sym.x + 2.0 * kTextMargin, sym.y + sym.height},
                {sym.x + e, sym.y + sym.height},
                {sym.x + sym.width, sym.y},
                {sym.x, sym.y}
            }, 4.0);
        } else if (sym.symbolType == QLatin1String("output")) {
            const qreal e = sym.width - 2.0 * kTextMargin;
            shape = roundedFlowPolygon({
                {sym.x, sym.y + sym.height},
                {sym.x + sym.width, sym.y + sym.height},
                {sym.x + e, sym.y},
                {sym.x + 2.0 * kTextMargin, sym.y}
            }, 4.0);
        }

        paintFlowShadow(painter, shape);
        QLinearGradient grad(box.topLeft(), box.bottomLeft());
        grad.setColorAt(0.0, topFill);
        grad.setColorAt(1.0, bottomFill);
        painter.setPen(QPen(borderColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(grad);
        painter.drawPath(shape);
        if (sym.symbolType == QLatin1String("subroutine")) {
            painter.drawLine(QPointF(sym.x + kTextMargin, sym.y), QPointF(sym.x + kTextMargin, sym.y + sym.height));
            painter.drawLine(QPointF(sym.x + sym.width - kTextMargin, sym.y), QPointF(sym.x + sym.width - kTextMargin, sym.y + sym.height));
        }

        // Draw multiline text left-aligned at sym.x + sym.textX, vertically centered in box.
        painter.setPen(textInk);
        const QStringList textLines = sym.text.split(QLatin1Char('\n'));
        const qreal firstBaseline = sym.y + (sym.height - sym.textH) / 2.0 + fm.ascent();
        for (qsizetype li = 0; li < textLines.size(); ++li) {
            painter.drawText(QPointF(sym.x + sym.textX, firstBaseline + static_cast<qreal>(li) * sym.lineH), textLines.at(li));
        }
    }

    // 2. Draw routed lines with smoothly rounded 90-degree bends, arrowheads, and pill edge labels.
    for (const auto &rl : linesOut) {
        if (rl.cmds.size() < 2) continue;
        const QColor lineColor = (rl.stroke == Qt::black) ? defaultEdgeColor : rl.stroke;
        const qreal penWidth = qFuzzyCompare(rl.strokeWidth, kLineWidth) ? 1.6 : rl.strokeWidth;
        const auto &last = rl.cmds.last();
        const auto &prev = rl.cmds.at(rl.cmds.size() - 2);
        const QPointF tip(last.x, last.y);
        const QPointF prevPt(prev.x, prev.y);
        const qreal dx = tip.x() - prevPt.x();
        const qreal dy = tip.y() - prevPt.y();
        const qreal segLen = std::hypot(dx, dy);
        const qreal trim = qMin(segLen, 7.5);
        const QPointF trimmedEnd = segLen > 1e-6 ? QPointF(tip.x() - dx / segLen * trim, tip.y() - dy / segLen * trim) : tip;

        QPainterPath path;
        for (qsizetype k = 0; k < rl.cmds.size(); ++k) {
            const auto &c = rl.cmds.at(k);
            const bool isLast = (k + 1 == rl.cmds.size());
            const QPointF pt = isLast ? trimmedEnd : QPointF(c.x, c.y);
            if (c.op == 'M') {
                path.moveTo(pt);
            } else if (c.op == 'L') {
                if (!isLast && k > 0 && rl.cmds.at(k + 1).op == 'L') {
                    const QPointF prevP(rl.cmds.at(k - 1).x, rl.cmds.at(k - 1).y);
                    const QPointF nextP = (k + 2 == rl.cmds.size())
                        ? trimmedEnd : QPointF(rl.cmds.at(k + 1).x, rl.cmds.at(k + 1).y);
                    const QPointF v1 = prevP - pt;
                    const QPointF v2 = nextP - pt;
                    const qreal l1 = std::hypot(v1.x(), v1.y());
                    const qreal l2 = std::hypot(v2.x(), v2.y());
                    const qreal r = qMin<qreal>(6.0, qMin(l1, l2) * 0.4);
                    if (r > 1.0) {
                        path.lineTo(pt + v1 * (r / l1));
                        path.quadTo(pt, pt + v2 * (r / l2));
                        continue;
                    }
                }
                path.lineTo(pt);
            } else if (c.op == 'C') {
                path.cubicTo(c.c1x, c.c1y, c.c2x, c.c2y, pt.x(), pt.y());
            }
        }
        painter.setPen(QPen(lineColor, penWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
        drawArrowBlock(painter, prevPt, tip, lineColor, penWidth);

        if (!rl.label.isEmpty()) {
            const qreal lw = fm.horizontalAdvance(rl.label);
            const qreal lx = rl.labelRightAlign ? (rl.labelPos.x() - lw) : rl.labelPos.x();
            const qreal ly = rl.labelPos.y() + (fm.ascent() - fm.descent()) / 2.0;
            const QRectF pill(lx - 5.0, rl.labelPos.y() - fm.height() / 2.0 - 1.5, lw + 10.0, fm.height() + 3.0);
            painter.save();
            painter.setPen(QPen(QColor(203, 213, 225, 190), 1.0));
            painter.setBrush(QColor(255, 255, 255, 238));
            painter.drawRoundedRect(pill, 5.0, 5.0);
            painter.restore();
            painter.setPen(QColor("#334155"));
            painter.drawText(QPointF(lx, ly), rl.label);
        }
    }

    painter.end();

    if (encodePng) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) {
            out.error = QStringLiteral("Failed to encode flowchart PNG");
            return out;
        }
        out.png = png;
    }
    out.image = image;
    out.logicalSize = logical;
    out.naturalSize = QSizeF(viewW, viewH);
    return out;
}
