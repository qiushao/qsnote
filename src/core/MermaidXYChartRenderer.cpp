#include "MermaidXYChartRenderer.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {
constexpr qreal chartWidth = 700;
constexpr qreal chartHeight = 500;
constexpr int plotReservedPercent = 50;
constexpr int titleFontSize = 20;
constexpr qreal titlePadding = 10;
constexpr int legendFontSize = 14;
constexpr qreal legendPadding = 10;
constexpr qreal legendMarkerSize = legendFontSize * 0.75;
constexpr qreal legendMarkerSpacing = legendFontSize * 0.35;
constexpr qreal legendItemSpacing = legendFontSize * 0.5;
constexpr int axisLabelFontSize = 14;
constexpr qreal axisLabelPadding = 5;
constexpr int axisTitleFontSize = 16;
constexpr qreal axisTitlePadding = 5;
constexpr qreal axisTickLength = 5;
constexpr qreal axisTickWidth = 2;
constexpr qreal axisLineWidth = 2;

const std::array<QColor, 10> &xyPalette() {
    static const std::array<QColor, 10> palette = {{
        QColor("#6366f1"),
        QColor("#f59e0b"),
        QColor("#10b981"),
        QColor("#ec4899"),
        QColor("#38bdf8"),
        QColor("#8b5cf6"),
        QColor("#f97316"),
        QColor("#14b8a6"),
        QColor("#ef4444"),
        QColor("#64748b"),
    }};
    return palette;
}

QFont xyFont(bool card, int pixelSize, bool bold = false) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(pixelSize);
    font.setBold(bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QPainterPath roundedBarPath(const QRectF &r, qreal radius, bool horizontal) {
    QPainterPath path;
    const qreal rad = qMin(radius, qMin(r.width(), r.height()) / 2.0);
    if (rad <= 0.5) {
        path.addRect(r);
        return path;
    }
    if (horizontal) {
        path.moveTo(r.left(), r.top());
        path.lineTo(r.right() - rad, r.top());
        path.quadTo(r.right(), r.top(), r.right(), r.top() + rad);
        path.lineTo(r.right(), r.bottom() - rad);
        path.quadTo(r.right(), r.bottom(), r.right() - rad, r.bottom());
        path.lineTo(r.left(), r.bottom());
        path.closeSubpath();
    } else {
        path.moveTo(r.left(), r.bottom());
        path.lineTo(r.left(), r.top() + rad);
        path.quadTo(r.left(), r.top(), r.left() + rad, r.top());
        path.lineTo(r.right() - rad, r.top());
        path.quadTo(r.right(), r.top(), r.right(), r.top() + rad);
        path.lineTo(r.right(), r.bottom());
        path.closeSubpath();
    }
    return path;
}

qreal chromiumTextHeight(int pixelSize) {
    // Match Chromium's SVG getBBox() height for "trebuchet ms", verdana, arial, sans-serif.
    if (pixelSize == 20) return 22.0;
    if (pixelSize == 16) return 17.0;
    if (pixelSize == 14) return 16.0;
    return static_cast<qreal>(pixelSize) + 2.0;
}

QString formatJsNumber(double value) {
    if (std::abs(value) < 1e-12) value = 0.0;
    if (std::floor(value) == value && std::abs(value) < 1e15) {
        return QString::number(static_cast<qint64>(value));
    }
    return QString::number(value, 'g', 12);
}

QList<double> d3LinearTicks(double start, double stop, int count = 10) {
    if (count <= 0) return {};
    if (start == stop) return {start};
    const bool reverse = stop < start;
    const double lo = reverse ? stop : start;
    const double hi = reverse ? start : stop;

    auto effCount = static_cast<double>(count);
    double d = 0;
    double m = 0;
    double step = 0;
    for (int iter = 0; iter < 4; ++iter) {
        const double raw = (hi - lo) / std::max(0.0, effCount);
        const double power = std::floor(std::log10(raw));
        const double err = raw / std::pow(10.0, power);
        const double factor = err >= std::sqrt(50.0) ? 10.0
            : err >= std::sqrt(10.0) ? 5.0
            : err >= std::sqrt(2.0) ? 2.0 : 1.0;
        if (power < 0.0) {
            step = std::pow(10.0, -power) / factor;
            d = std::round(lo * step);
            m = std::round(hi * step);
            if (d / step < lo) ++d;
            if (m / step > hi) --m;
            step = -step;
        } else {
            step = std::pow(10.0, power) * factor;
            d = std::round(lo / step);
            m = std::round(hi / step);
            if (d * step < lo) ++d;
            if (m * step > hi) --m;
        }
        if (m < d && effCount >= 0.5 && effCount < 2.0) {
            effCount *= 2.0;
            continue;
        }
        break;
    }
    if (!(m >= d)) return {};
    const auto n = static_cast<int>(m - d) + 1;
    QList<double> out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        const double idx = reverse ? (m - static_cast<double>(i)) : (d + static_cast<double>(i));
        out.append(step < 0.0 ? idx / (-step) : idx * step);
    }
    return out;
}

bool parseQuotedOrWord(const QString &input, int &pos, QString &out) {
    while (pos < input.size() && input[pos].isSpace()) ++pos;
    if (pos >= input.size()) return false;
    if (input[pos] == '"') {
        ++pos;
        const int start = pos;
        while (pos < input.size() && input[pos] != '"') ++pos;
        if (pos >= input.size()) return false;
        out = input.mid(start, pos - start).trimmed();
        ++pos;
        return true;
    }
    const int start = pos;
    while (pos < input.size() && !input[pos].isSpace() && input[pos] != '[' && input[pos] != ']' && input[pos] != ',') {
        ++pos;
    }
    if (pos == start) return false;
    out = input.mid(start, pos - start).trimmed();
    return true;
}

bool parseNumberList(const QString &text, QList<double> &out) {
    const QString s = text.trimmed();
    if (!s.startsWith('[') || !s.endsWith(']')) return false;
    const QString inner = s.mid(1, s.size() - 2).trimmed();
    if (inner.isEmpty()) return false;
    const auto tokens = inner.split(',');
    QList<double> values;
    values.reserve(tokens.size());
    for (const auto &tok : tokens) {
        const QString item = tok.trimmed();
        if (item.isEmpty() || item.contains(':')) return false;
        bool ok = false;
        const double val = item.toDouble(&ok);
        if (!ok || !std::isfinite(val)) return false;
        values.append(val);
    }
    out = std::move(values);
    return true;
}

bool parseCategoryList(const QString &text, QStringList &out) {
    const QString s = text.trimmed();
    if (!s.startsWith('[') || !s.endsWith(']')) return false;
    const QString inner = s.mid(1, s.size() - 2);
    QStringList items;
    int pos = 0;
    while (pos < inner.size()) {
        while (pos < inner.size() && inner[pos].isSpace()) ++pos;
        if (pos >= inner.size()) break;
        QString item;
        if (!parseQuotedOrWord(inner, pos, item)) return false;
        items.append(item);
        while (pos < inner.size() && inner[pos].isSpace()) ++pos;
        if (pos < inner.size()) {
            if (inner[pos] != ',') return false;
            ++pos;
        }
    }
    if (items.isEmpty()) return false;
    out = std::move(items);
    return true;
}

bool parseRangeTail(const QString &text, double &minVal, double &maxVal) {
    static const QRegularExpression rangeRe(R"(^([+-]?(?:\d+(?:\.\d+)?|\.\d+))[ \t]*-->[ \t]*([+-]?(?:\d+(?:\.\d+)?|\.\d+))$)");
    const auto m = rangeRe.match(text.trimmed());
    if (!m.hasMatch()) return false;
    bool ok1 = false;
    bool ok2 = false;
    minVal = m.captured(1).toDouble(&ok1);
    maxVal = m.captured(2).toDouble(&ok2);
    return ok1 && ok2 && std::isfinite(minVal) && std::isfinite(maxVal) && minVal < maxVal;
}
}

qreal MermaidXYChartRenderer::Axis::tickDistance() const {
    const auto count = static_cast<qreal>(tickLabels.size());
    if (count <= 0) return 0;
    return std::abs(innerEnd() - innerStart()) / count;
}

qreal MermaidXYChartRenderer::Axis::scaleBand(int index) const {
    const int n = static_cast<int>(categories.size());
    if (n <= 0) return innerStart();
    if (n == 1) return 0.5 * (innerStart() + innerEnd());
    const qreal step = (innerEnd() - innerStart()) / static_cast<qreal>(n - 1);
    return innerStart() + static_cast<qreal>(index) * step;
}

qreal MermaidXYChartRenderer::Axis::scaleLinear(double value) const {
    if (maxVal == minVal) return innerStart();
    const double d0 = reverseLinear ? maxVal : minVal;
    const double d1 = reverseLinear ? minVal : maxVal;
    return innerStart() + (innerEnd() - innerStart()) * ((value - d0) / (d1 - d0));
}

MermaidXYChartRenderer::MermaidXYChartRenderer(const QString &source, Target target,
                                               qreal viewportWidth, qreal readingScale)
    : target_(target), readingScale_(readingScale) {
    QString normalized = source;
    normalized.replace("\r\n", "\n");
    normalized.replace('\r', '\n');
    const auto lines = normalized.split('\n');

    int lineIdx = 0;
    while (lineIdx < lines.size() && lines[lineIdx].trimmed().isEmpty()) ++lineIdx;
    if (lineIdx >= lines.size()) return;

    const QString firstLine = lines[lineIdx].trimmed();
    if (firstLine.startsWith("%%") || firstLine == "---") return;

    static const QRegularExpression headerRe(R"(^xychart(?:-beta)?(?:[ \t]+(vertical|horizontal))?$)");
    const auto hm = headerRe.match(firstLine);
    if (!hm.hasMatch()) return;
    horizontal_ = hm.captured(1) == "horizontal";
    ++lineIdx;

    bool hasXAxis = false;
    bool hasYRange = false;
    Axis xAxis;
    xAxis.type = AxisType::Band;
    Axis yAxis;
    yAxis.type = AxisType::Linear;
    yAxis.minVal = std::numeric_limits<double>::infinity();
    yAxis.maxVal = -std::numeric_limits<double>::infinity();
    QString title;
    QList<Plot> plots;
    const auto &palette = xyPalette();

    static const QRegularExpression titleLineRe(R"(^title[ \t]+(.+)$)");
    static const QRegularExpression xAxisRe(R"(^x-axis[ \t]+(.+)$)");
    static const QRegularExpression yAxisRe(R"(^y-axis[ \t]+(.+)$)");
    static const QRegularExpression plotLineRe(R"(^(bar|line)[ \t]+(.+)$)");

    for (; lineIdx < lines.size(); ++lineIdx) {
        const QString line = lines[lineIdx].trimmed();
        if (line.isEmpty()) continue;
        if (line.startsWith("%%")) {
            if (line.startsWith("%%{")) return;
            continue;
        }
        if (const auto tm = titleLineRe.match(line); tm.hasMatch()) {
            QString rest = tm.captured(1).trimmed();
            if (rest.startsWith('"') && rest.endsWith('"') && rest.size() >= 2) {
                title = rest.mid(1, rest.size() - 2).trimmed();
            } else if (!rest.contains('"')) {
                title = rest;
            } else {
                return;
            }
            continue;
        }
        if (const auto xm = xAxisRe.match(line); xm.hasMatch()) {
            const QString rest = xm.captured(1).trimmed();
            int pos = 0;
            QString maybeTitle;
            if (rest.startsWith('[')) {
                QStringList cats;
                if (!parseCategoryList(rest, cats)) return;
                xAxis.type = AxisType::Band;
                xAxis.categories = std::move(cats);
                hasXAxis = true;
            } else if (double mn = 0, mx = 0; parseRangeTail(rest, mn, mx)) {
                xAxis.type = AxisType::Linear;
                xAxis.minVal = mn;
                xAxis.maxVal = mx;
                hasXAxis = true;
            } else if (parseQuotedOrWord(rest, pos, maybeTitle)) {
                const QString tail = rest.mid(pos).trimmed();
                if (tail.isEmpty()) {
                    xAxis.title = maybeTitle;
                } else if (tail.startsWith('[')) {
                    QStringList cats;
                    if (!parseCategoryList(tail, cats)) return;
                    xAxis.title = maybeTitle;
                    xAxis.type = AxisType::Band;
                    xAxis.categories = std::move(cats);
                    hasXAxis = true;
                } else if (double mn = 0, mx = 0; parseRangeTail(tail, mn, mx)) {
                    xAxis.title = maybeTitle;
                    xAxis.type = AxisType::Linear;
                    xAxis.minVal = mn;
                    xAxis.maxVal = mx;
                    hasXAxis = true;
                } else {
                    return;
                }
            } else {
                return;
            }
            continue;
        }
        if (const auto ym = yAxisRe.match(line); ym.hasMatch()) {
            const QString rest = ym.captured(1).trimmed();
            int pos = 0;
            QString maybeTitle;
            if (double mn = 0, mx = 0; parseRangeTail(rest, mn, mx)) {
                yAxis.minVal = mn;
                yAxis.maxVal = mx;
                hasYRange = true;
            } else if (parseQuotedOrWord(rest, pos, maybeTitle)) {
                const QString tail = rest.mid(pos).trimmed();
                if (tail.isEmpty()) {
                    yAxis.title = maybeTitle;
                } else if (double mn = 0, mx = 0; parseRangeTail(tail, mn, mx)) {
                    yAxis.title = maybeTitle;
                    yAxis.minVal = mn;
                    yAxis.maxVal = mx;
                    hasYRange = true;
                } else {
                    return;
                }
            } else {
                return;
            }
            continue;
        }
        if (const auto pm = plotLineRe.match(line); pm.hasMatch()) {
            const PlotType ptype = pm.captured(1) == "bar" ? PlotType::Bar : PlotType::Line;
            const QString rest = pm.captured(2).trimmed();
            QString seriesTitle;
            QString listPart = rest;
            if (!rest.startsWith('[')) {
                int pos = 0;
                if (!parseQuotedOrWord(rest, pos, seriesTitle)) return;
                listPart = rest.mid(pos).trimmed();
            }
            QList<double> values;
            if (!parseNumberList(listPart, values)) return;

            if (!hasXAxis) {
                const double prevMin = xAxis.type == AxisType::Linear ? xAxis.minVal : std::numeric_limits<double>::infinity();
                const double prevMax = xAxis.type == AxisType::Linear ? xAxis.maxVal : -std::numeric_limits<double>::infinity();
                xAxis.type = AxisType::Linear;
                xAxis.minVal = std::min(prevMin, 1.0);
                xAxis.maxVal = std::max(prevMax, static_cast<double>(values.size()));
                hasXAxis = true;
            }
            if (xAxis.type == AxisType::Band && values.size() > xAxis.categories.size()) {
                values = values.mid(0, xAxis.categories.size());
            }
            if (xAxis.type == AxisType::Band && values.size() < xAxis.categories.size()) return;
            if (!hasYRange) {
                for (const double v : values) {
                    yAxis.minVal = std::min(yAxis.minVal, v);
                    yAxis.maxVal = std::max(yAxis.maxVal, v);
                }
            }

            Plot plot;
            plot.type = ptype;
            plot.title = seriesTitle;
            plot.color = palette.at(static_cast<size_t>(plots.size()) % palette.size());
            if (xAxis.type == AxisType::Linear) {
                plot.linearX.reserve(values.size());
                if (values.size() == 1) {
                    plot.linearX.append(xAxis.minVal);
                } else {
                    const double step = (xAxis.maxVal - xAxis.minVal) / static_cast<double>(values.size() - 1);
                    for (int k = 0; k < values.size(); ++k) {
                        plot.linearX.append(xAxis.minVal + static_cast<double>(k) * step);
                    }
                }
            }
            plot.values = std::move(values);
            plots.append(std::move(plot));
            continue;
        }
        return;
    }

    if (plots.isEmpty() || !hasXAxis) return;
    if (!(yAxis.minVal < yAxis.maxVal)) return;
    if (xAxis.type == AxisType::Linear && !(xAxis.minVal < xAxis.maxVal)) return;

    // Populate axis tick values and labels.
    auto populateTicks = [](Axis &axis) {
        axis.tickLabels.clear();
        if (axis.type == AxisType::Band) {
            axis.tickLabels = axis.categories;
        } else {
            const double d0 = axis.reverseLinear ? axis.maxVal : axis.minVal;
            const double d1 = axis.reverseLinear ? axis.minVal : axis.maxVal;
            axis.linearTicks = d3LinearTicks(d0, d1, 10);
            axis.tickLabels.reserve(axis.linearTicks.size());
            for (const double v : axis.linearTicks) axis.tickLabels.append(formatJsNumber(v));
        }
    };

    const bool card = target == Target::Card;
    const qreal ctm = (target == Target::Reading && viewportWidth > 0.0 && viewportWidth < chartWidth)
        ? viewportWidth / chartWidth : 1.0;
    auto measureTextDim = [card, ctm, readingScale](const QStringList &texts, int pixelSize) -> QSizeF {
        QFont font = xyFont(card, pixelSize * 16);
        font.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF fm(font);
        qreal maxW = 0.0;
        bool hasCjk = false;
        for (const auto &t : texts) {
            if (t.isEmpty()) continue;
            if (std::any_of(t.cbegin(), t.cend(), [](QChar ch) { return ch.unicode() > 127; })) hasCjk = true;
            const QRectF tight = fm.tightBoundingRect(t);
            const qreal w = qMax(fm.horizontalAdvance(t), tight.right() + 0.5 * 16.0) / 16.0;
            maxW = qMax(maxW, w);
        }
        qreal h = chromiumTextHeight(pixelSize);
        if (ctm < 1.0) {
            const qreal screenScale = ctm * readingScale;
            const qreal devPx = static_cast<qreal>(pixelSize) * screenScale;
            QFont devFont = xyFont(false, pixelSize);
            devFont.setPointSizeF(devPx * 72.0 / 96.0);
            devFont.setHintingPreference(QFont::PreferDefaultHinting);
            // Include Liberation Sans hhea lineSpacing ((1854+434+67)/2048 em) omitted by QFontEngineFT.
            qreal devH = qMax(qRound(QFontMetricsF(devFont).lineSpacing()),
                              qRound(devPx * (2355.0 / 2048.0)));
            if (hasCjk) {
                QFont cjk("Noto Sans CJK SC");
                cjk.setPointSizeF(devPx * 72.0 / 96.0);
                cjk.setHintingPreference(QFont::PreferDefaultHinting);
                const QFontMetricsF cfm(cjk);
                qreal tightH = 0.0;
                for (const auto &t : texts) {
                    if (!t.isEmpty()) tightH = qMax(tightH, static_cast<qreal>(qCeil(cfm.tightBoundingRect(t).height())));
                }
                if (devPx < 7.5) devH = qMax(devH, tightH);
                else if (pixelSize >= titleFontSize && devPx > 12.5 && devPx < 14.5 && tightH > 0.0) devH = qMin(devH, tightH);
            }
            h = devH / screenScale;
        }
        return {maxW, h};
    };

    auto calcAxisHoriz = [&](Axis &axis, qreal availW, qreal availH) {
        qreal rem = availH;
        if (rem > axisLineWidth) { rem -= axisLineWidth; axis.showAxisLine = true; }
        const QSizeF dim = measureTextDim(axis.tickLabels, axisLabelFontSize);
        axis.outerPadding = qMin(dim.width() / 2.0, 0.2 * availW);
        axis.labelTextHeight = dim.height();
        const qreal labelNeed = dim.height() + axisLabelPadding * 2.0;
        if (labelNeed <= rem) { rem -= labelNeed; axis.showLabel = true; }
        if (rem >= axisTickLength) { rem -= axisTickLength; axis.showTick = true; }
        if (!axis.title.isEmpty()) {
            const QSizeF tdim = measureTextDim({axis.title}, axisTitleFontSize);
            axis.titleTextHeight = tdim.height();
            const qreal titleNeed = tdim.height() + axisTitlePadding * 2.0;
            if (titleNeed <= rem) { rem -= titleNeed; axis.showTitle = true; }
        }
        axis.rect.setSize({availW, availH - rem});
    };

    auto calcAxisVert = [&](Axis &axis, qreal availW, qreal availH) {
        qreal rem = availW;
        if (rem > axisLineWidth) { rem -= axisLineWidth; axis.showAxisLine = true; }
        const QSizeF dim = measureTextDim(axis.tickLabels, axisLabelFontSize);
        axis.outerPadding = qMin(dim.height() / 2.0, 0.2 * availH);
        axis.labelTextHeight = dim.height();
        const qreal labelNeed = dim.width() + axisLabelPadding * 2.0;
        if (labelNeed <= rem) { rem -= labelNeed; axis.showLabel = true; }
        if (rem >= axisTickLength) { rem -= axisTickLength; axis.showTick = true; }
        if (!axis.title.isEmpty()) {
            const QSizeF tdim = measureTextDim({axis.title}, axisTitleFontSize);
            axis.titleTextHeight = tdim.height();
            const qreal titleNeed = tdim.height() + axisTitlePadding * 2.0;
            if (titleNeed <= rem) { rem -= titleNeed; axis.showTitle = true; }
        }
        axis.rect.setSize({availW - rem, availH});
    };

    QList<int> legendPlots;
    QStringList legendTexts;
    for (int i = 0; i < plots.size(); ++i) {
        if (!plots[i].title.isEmpty()) {
            legendPlots.append(i);
            legendTexts.append(plots[i].title);
        }
    }

    auto calcLegend = [&](qreal availW, qreal availH) -> QSizeF {
        if (legendPlots.isEmpty()) return {0, 0};
        const QSizeF dim = measureTextDim(legendTexts, legendFontSize);
        const qreal w = legendPadding * 2.0 + legendMarkerSize + legendMarkerSpacing + dim.width();
        const qreal h = legendPadding * 2.0
            + static_cast<qreal>(legendPlots.size()) * legendFontSize
            + static_cast<qreal>(legendPlots.size() - 1) * legendItemSpacing;
        if (w <= availW && h <= availH) {
            legendRect_.setSize({w, h});
            return {w, h};
        }
        legendPlots.clear();
        return {0, 0};
    };

    // Replicate Mermaid's Orchestrator vertical/horizontal space calculation verbatim.
    qreal remW = chartWidth;
    qreal remH = chartHeight;
    qreal plotW = std::floor(chartWidth * plotReservedPercent / 100.0);
    qreal plotH = std::floor(chartHeight * plotReservedPercent / 100.0);
    remW -= plotW;
    remH -= plotH;

    qreal titleW = 0.0;
    qreal titleH = 0.0;
    if (!title.isEmpty()) {
        const QSizeF tdim = measureTextDim({title}, titleFontSize);
        const qreal needH = tdim.height() + 2.0 * titlePadding;
        if (needH <= remH) {
            titleW = tdim.width();
            titleH = needH;
            titleRect_ = QRectF(0, 0, qMax(tdim.width(), chartWidth), needH);
            showChartTitle_ = true;
            remH -= needH;
        }
    }

    const bool hasBar = std::any_of(plots.cbegin(), plots.cend(), [](const Plot &p) { return p.type == PlotType::Bar; });

    if (horizontal_) {
        xAxis.reverseLinear = true;
        yAxis.reverseLinear = false;
        populateTicks(xAxis);
        populateTicks(yAxis);

        calcAxisVert(xAxis, remW, remH);
        const qreal leftX = xAxis.rect.width();
        remW -= leftX;

        calcAxisHoriz(yAxis, remW, remH);
        const qreal topY = titleH + yAxis.rect.height();
        remH -= yAxis.rect.height();

        const QSizeF leg = calcLegend(remW, plotH);
        remW -= leg.width();

        if (remW > 0) plotW += remW;
        if (remH > 0) plotH += remH;

        plotRect_ = QRectF(leftX, topY, plotW, plotH);
        if (showChartTitle_) {
            const qreal half = qMin(titleW, chartWidth) / 2.0;
            const qreal cx = qBound(half, leftX + plotW / 2.0, chartWidth - half);
            titleRect_.setX(cx - half);
            titleRect_.setWidth(half * 2.0);
        }
        legendRect_.moveTopLeft({leftX + plotW, topY + qMax((plotH - leg.height()) / 2.0, 0.0)});
        yAxis.rangeStart = leftX;
        yAxis.rangeEnd = leftX + plotW;
        yAxis.rect.setWidth(plotW);
        yAxis.rect.moveTopLeft({leftX, titleH});
        xAxis.rangeStart = topY;
        xAxis.rangeEnd = topY + plotH;
        xAxis.rect.setHeight(plotH);
        xAxis.rect.moveTopLeft({0, topY});
    } else {
        xAxis.reverseLinear = false;
        yAxis.reverseLinear = true;
        populateTicks(xAxis);
        populateTicks(yAxis);

        calcAxisHoriz(xAxis, remW, remH);
        remH -= xAxis.rect.height();

        calcAxisVert(yAxis, remW, remH);
        const qreal leftX = yAxis.rect.width();
        remW -= leftX;

        const QSizeF leg = calcLegend(remW, plotH);
        remW -= leg.width();

        if (remW > 0) plotW += remW;
        if (remH > 0) plotH += remH;

        plotRect_ = QRectF(leftX, titleH, plotW, plotH);
        if (showChartTitle_) {
            const qreal half = qMin(titleW, chartWidth) / 2.0;
            const qreal cx = qBound(half, leftX + plotW / 2.0, chartWidth - half);
            titleRect_.setX(cx - half);
            titleRect_.setWidth(half * 2.0);
        }
        legendRect_.moveTopLeft({leftX + plotW, titleH + qMax((plotH - leg.height()) / 2.0, 0.0)});
        xAxis.rangeStart = leftX;
        xAxis.rangeEnd = leftX + plotW;
        xAxis.rect.setWidth(plotW);
        xAxis.rect.moveTopLeft({leftX, titleH + plotH});
        yAxis.rangeStart = titleH;
        yAxis.rangeEnd = titleH + plotH;
        yAxis.rect.setHeight(plotH);
        yAxis.rect.moveTopLeft({0, titleH});
    }

    if (hasBar) {
        const qreal dist = xAxis.tickDistance();
        if (0.7 * dist > xAxis.outerPadding * 2.0) {
            xAxis.outerPadding = std::floor(0.7 * dist / 2.0);
        }
    }

    size_ = QSizeF(chartWidth, chartHeight);
    title_ = std::move(title);
    legendPlots_ = std::move(legendPlots);
    xAxis_ = std::move(xAxis);
    yAxis_ = std::move(yAxis);
    plots_ = std::move(plots);
}

QString MermaidXYChartRenderer::visibleText() const {
    QString text;
    if (showChartTitle_) text += title_;
    for (const int idx : legendPlots_) text += plots_[idx].title;
    auto appendAxis = [&text](const Axis &axis) {
        if (axis.showLabel) {
            for (const auto &lbl : axis.tickLabels) text += lbl;
        }
        if (axis.showTitle) text += axis.title;
    };
    appendAxis(xAxis_);
    appendAxis(yAxis_);
    return text;
}

void MermaidXYChartRenderer::paint(QPainter &painter, const QRectF &box, int start, int end) const {
    if (!isValid() || size_.width() <= 0 || size_.height() <= 0 || box.isEmpty()) return;
    const bool card = target_ == Target::Card;

    painter.save();
    painter.translate(box.topLeft());
    painter.scale(box.width() / size_.width(), box.height() / size_.height());
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QColor ink("#334155");
    const QColor axisColor("#64748b");
    const QColor titleInk("#1e293b");
    const QColor highlightColor(51, 143, 255);
    int offset = 0;

    auto drawSvgText = [&](const QString &text, int pixelSize, qreal x, qreal y,
                           const QString &hAlign, const QString &vAlign, qreal rotationDeg = 0.0,
                           bool bold = false, const QColor &color = QColor("#334155")) {
        const QFont font = xyFont(card, pixelSize, bold);
        const QFontMetricsF m(font);
        const qreal tw = m.horizontalAdvance(text);
        const qreal asc = m.ascent();
        const qreal desc = m.descent();

        qreal drawX = 0.0;
        if (hAlign == "center") drawX = -tw / 2.0;
        else if (hAlign == "right") drawX = -tw;

        const qreal baseline = (vAlign == "top") ? asc : (asc - desc) / 2.0 - 1.0;
        const int length = static_cast<int>(text.size());

        painter.save();
        painter.translate(x, y);
        if (rotationDeg != 0.0) painter.rotate(rotationDeg);
        if (start < end && start < offset + length && end > offset) {
            const qreal left = m.horizontalAdvance(text, qMax(0, start - offset));
            const qreal right = m.horizontalAdvance(text, qMin(length, end - offset));
            painter.fillRect(QRectF(drawX + left, baseline - asc, right - left, asc + desc), highlightColor);
        }
        offset += length;
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(QPointF(drawX, baseline), text);
        painter.restore();
    };

    // 0. Subtle dashed grid lines across the plot area.
    if (yAxis_.showTick && !yAxis_.linearTicks.isEmpty()) {
        painter.save();
        QPen gridPen(QColor("#e2e8f0"), 1.0, Qt::DashLine);
        gridPen.setDashPattern({4.0, 4.0});
        painter.setPen(gridPen);
        for (const double tv : yAxis_.linearTicks) {
            const qreal pos = yAxis_.scaleLinear(tv);
            if (horizontal_) {
                painter.drawLine(QPointF(pos, plotRect_.top()), QPointF(pos, plotRect_.bottom()));
            } else {
                painter.drawLine(QPointF(plotRect_.left(), pos), QPointF(plotRect_.right(), pos));
            }
        }
        painter.restore();
    }

    // 1. Chart title.
    if (showChartTitle_) {
        drawSvgText(title_, titleFontSize, titleRect_.center().x(), titleRect_.center().y(), "center", "middle", 0.0, true, titleInk);
    }

    // 2. Plots (bars and lines).
    const qreal barThickness = qMin(xAxis_.outerPadding * 2.0, xAxis_.tickDistance()) * 0.72;
    const qreal halfBar = barThickness / 2.0;
    auto xPosOf = [&](const Plot &plot, int idx) -> qreal {
        return xAxis_.type == AxisType::Band ? xAxis_.scaleBand(idx) : xAxis_.scaleLinear(plot.linearX[idx]);
    };

    for (const auto &plot : plots_) {
        if (plot.type == PlotType::Bar) {
            painter.setPen(Qt::NoPen);
            for (int i = 0; i < plot.values.size(); ++i) {
                const qreal xp = xPosOf(plot, i);
                const qreal yp = yAxis_.scaleLinear(plot.values[i]);
                const QRectF barRect = horizontal_
                    ? QRectF(plotRect_.left(), xp - halfBar, qMax(0.0, yp - plotRect_.left()), barThickness)
                    : QRectF(xp - halfBar, yp, barThickness, qMax(0.0, plotRect_.bottom() - yp));
                QLinearGradient grad(barRect.topLeft(), horizontal_ ? barRect.topRight() : barRect.bottomLeft());
                grad.setColorAt(0.0, plot.color.lighter(110));
                grad.setColorAt(1.0, plot.color);
                painter.setBrush(grad);
                painter.drawPath(roundedBarPath(barRect, 4.5, horizontal_));
            }
        } else if (!plot.values.isEmpty()) {
            QList<QPointF> pts;
            pts.reserve(plot.values.size());
            QPainterPath path;
            for (int i = 0; i < plot.values.size(); ++i) {
                const qreal xp = xPosOf(plot, i);
                const qreal yp = yAxis_.scaleLinear(plot.values[i]);
                const QPointF pt = horizontal_ ? QPointF(yp, xp) : QPointF(xp, yp);
                pts.append(pt);
                if (i == 0) path.moveTo(pt);
                else path.lineTo(pt);
            }
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(plot.color, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);
            // Clean white-ringed data points.
            painter.setPen(QPen(Qt::white, 1.8));
            painter.setBrush(plot.color);
            for (const auto &pt : pts) {
                painter.drawEllipse(pt, 4.0, 4.0);
            }
        }
    }

    // 3. Legend.
    if (!legendPlots_.isEmpty()) {
        const qreal itemStep = legendFontSize + legendItemSpacing;
        const qreal lx = legendRect_.x() + legendPadding;
        const qreal ly = legendRect_.y() + legendPadding;
        for (int i = 0; i < legendPlots_.size(); ++i) {
            const auto &plot = plots_[legendPlots_[i]];
            const qreal rowY = ly + static_cast<qreal>(i) * itemStep;
            if (plot.type == PlotType::Bar) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(plot.color);
                painter.drawRoundedRect(QRectF(lx, rowY, legendMarkerSize, legendMarkerSize), 3.0, 3.0);
            } else {
                const qreal cy = rowY + legendMarkerSize / 2.0;
                painter.setPen(QPen(plot.color, 2.4, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(lx, cy), QPointF(lx + legendMarkerSize, cy));
            }
        }
        for (int i = 0; i < legendPlots_.size(); ++i) {
            const auto &plot = plots_[legendPlots_[i]];
            const qreal rowY = ly + static_cast<qreal>(i) * itemStep;
            drawSvgText(plot.title, legendFontSize, lx + legendMarkerSize + legendMarkerSpacing,
                        rowY + legendMarkerSize / 2.0, "left", "middle", 0.0, false, ink);
        }
    }

    // 4. Axes.
    auto drawLeftAxis = [&](const Axis &axis) {
        if (axis.showAxisLine) {
            const qreal ax = axis.rect.right() - axisLineWidth / 2.0;
            painter.setPen(QPen(axisColor, 1.4, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(ax, axis.rect.top()), QPointF(ax, axis.rect.bottom()));
        }
        auto tickPos = [&](int i) -> qreal {
            return axis.type == AxisType::Band ? axis.scaleBand(i) : axis.scaleLinear(axis.linearTicks[i]);
        };
        if (axis.showLabel) {
            const qreal lx = axis.rect.right() - axisLabelPadding
                - (axis.showTick ? axisTickLength : 0.0)
                - (axis.showAxisLine ? axisLineWidth : 0.0);
            for (int i = 0; i < axis.tickLabels.size(); ++i) {
                drawSvgText(axis.tickLabels[i], axisLabelFontSize, lx, tickPos(i), "right", "middle", 0.0, false, ink);
            }
        }
        if (axis.showTick) {
            const qreal tx = axis.rect.right() - (axis.showAxisLine ? axisLineWidth : 0.0);
            painter.setPen(QPen(axisColor, 1.2, Qt::SolidLine, Qt::RoundCap));
            for (int i = 0; i < axis.tickLabels.size(); ++i) {
                const qreal ty = tickPos(i);
                painter.drawLine(QPointF(tx, ty), QPointF(tx - axisTickLength, ty));
            }
        }
        if (axis.showTitle) {
            drawSvgText(axis.title, axisTitleFontSize,
                        axis.rect.left() + axisTitlePadding, axis.rect.center().y(),
                        "center", "top", 270.0, true, titleInk);
        }
    };

    auto drawBottomAxis = [&](const Axis &axis) {
        if (axis.showAxisLine) {
            const qreal ay = axis.rect.top() + axisLineWidth / 2.0;
            painter.setPen(QPen(axisColor, 1.4, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(axis.rect.left(), ay), QPointF(axis.rect.right(), ay));
        }
        auto tickPos = [&](int i) -> qreal {
            return axis.type == AxisType::Band ? axis.scaleBand(i) : axis.scaleLinear(axis.linearTicks[i]);
        };
        if (axis.showLabel) {
            const qreal ly = axis.rect.top() + axisLabelPadding
                + (axis.showTick ? axisTickLength : 0.0)
                + (axis.showAxisLine ? axisLineWidth : 0.0);
            for (int i = 0; i < axis.tickLabels.size(); ++i) {
                drawSvgText(axis.tickLabels[i], axisLabelFontSize, tickPos(i), ly, "center", "top", 0.0, false, ink);
            }
        }
        if (axis.showTick) {
            const qreal ty = axis.rect.top() + (axis.showAxisLine ? axisLineWidth : 0.0);
            painter.setPen(QPen(axisColor, 1.2, Qt::SolidLine, Qt::RoundCap));
            for (int i = 0; i < axis.tickLabels.size(); ++i) {
                const qreal tx = tickPos(i);
                painter.drawLine(QPointF(tx, ty), QPointF(tx, ty + axisTickLength));
            }
        }
        if (axis.showTitle) {
            drawSvgText(axis.title, axisTitleFontSize,
                        axis.rangeStart + (axis.rangeEnd - axis.rangeStart) / 2.0,
                        axis.rect.bottom() - axisTitlePadding - axis.titleTextHeight,
                        "center", "top", 0.0, true, titleInk);
        }
    };

    auto drawTopAxis = [&](const Axis &axis) {
        if (axis.showAxisLine) {
            const qreal ay = axis.rect.bottom() - axisLineWidth / 2.0;
            painter.setPen(QPen(axisColor, 1.4, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(axis.rect.left(), ay), QPointF(axis.rect.right(), ay));
        }
        auto tickPos = [&](int i) -> qreal {
            return axis.type == AxisType::Band ? axis.scaleBand(i) : axis.scaleLinear(axis.linearTicks[i]);
        };
        if (axis.showLabel) {
            const qreal ly = axis.rect.top()
                + (axis.showTitle ? axis.titleTextHeight + axisTitlePadding * 2.0 : 0.0)
                + axisLabelPadding;
            for (int i = 0; i < axis.tickLabels.size(); ++i) {
                drawSvgText(axis.tickLabels[i], axisLabelFontSize, tickPos(i), ly, "center", "top", 0.0, false, ink);
            }
        }
        if (axis.showTick) {
            const qreal ty = axis.rect.bottom() - (axis.showAxisLine ? axisLineWidth : 0.0);
            painter.setPen(QPen(axisColor, 1.2, Qt::SolidLine, Qt::RoundCap));
            for (int i = 0; i < axis.tickLabels.size(); ++i) {
                const qreal tx = tickPos(i);
                painter.drawLine(QPointF(tx, ty), QPointF(tx, ty - axisTickLength));
            }
        }
        if (axis.showTitle) {
            drawSvgText(axis.title, axisTitleFontSize,
                        axis.rect.center().x(), axis.rect.top() + axisTitlePadding,
                        "center", "top", 0.0, true, titleInk);
        }
    };

    if (horizontal_) {
        drawLeftAxis(xAxis_);
        drawTopAxis(yAxis_);
    } else {
        drawBottomAxis(xAxis_);
        drawLeftAxis(yAxis_);
    }

    painter.restore();
}

QImage MermaidXYChartRenderer::snapshot(QSize pixels, int start, int end) const {
    if (!isValid()) return {};
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paint(painter, QRectF(QPointF(0, 0), QSizeF(image.size())), start, end);
    return image;
}
