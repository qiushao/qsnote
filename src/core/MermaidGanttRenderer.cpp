#include "MermaidGanttRenderer.h"

#include <QDate>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QRegularExpression>
#include <QTime>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr qreal titleTopMargin = 25;
constexpr qreal barHeight = 20;
constexpr qreal barGap = 4;
constexpr qreal rowHeight = barHeight + barGap;
constexpr qreal topPadding = 50;
constexpr qreal leftPadding = 75;
constexpr qreal rightPadding = 75;
constexpr qreal gridLineStartPadding = 35;
constexpr int taskFontSize = 11;
constexpr int sectionFontSize = 11;
constexpr int tickFontSize = 10;
constexpr int titleFontSize = 18;

QFont ganttFont(bool card, int pixelSize, bool italic = false) {
    QFont font("Arial");
    if (!card) font.setFamilies({QFontInfo(font).family(), "Noto Sans CJK SC"});
    font.setPixelSize(pixelSize);
    font.setItalic(italic);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

bool parseDateStrict(const QString &text, bool slashFormat, QDateTime &out) {
    static const QRegularExpression dashRe(R"(^(\d{4})-(\d{2})-(\d{2})$)");
    static const QRegularExpression slashRe(R"(^(\d{4})/(\d{2})/(\d{2})$)");
    const auto m = (slashFormat ? slashRe : dashRe).match(text);
    if (!m.hasMatch()) return false;
    const QDate date(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
    if (!date.isValid()) return false;
    out = QDateTime(date, QTime(0, 0, 0));
    return true;
}

bool applyDuration(const QDateTime &base, const QString &token, QDateTime &out) {
    static const QRegularExpression durRe(R"(^(\d+(?:\.\d+)?)([Mdhmswy]|ms)$)");
    const auto m = durRe.match(token);
    if (!m.hasMatch()) return false;
    const double val = m.captured(1).toDouble();
    const QString unit = m.captured(2);
    const bool whole = std::floor(val) == val;
    const auto wholeVal = static_cast<qint64>(val);
    if (whole) {
        if (unit == "d") { out = base.addDays(wholeVal); return out.isValid(); }
        if (unit == "w") { out = base.addDays(wholeVal * 7); return out.isValid(); }
        if (unit == "M") { out = base.addMonths(static_cast<int>(wholeVal)); return out.isValid(); }
        if (unit == "y") { out = base.addYears(static_cast<int>(wholeVal)); return out.isValid(); }
    }
    double msPerUnit = 1.0;
    if (unit == "ms") msPerUnit = 1.0;
    else if (unit == "s") msPerUnit = 1e3;
    else if (unit == "m") msPerUnit = 6e4;
    else if (unit == "h") msPerUnit = 36e5;
    else if (unit == "d") msPerUnit = 864e5;
    else if (unit == "w") msPerUnit = 6048e5;
    else return false;
    out = base.addMSecs(static_cast<qint64>(std::llround(val * msPerUnit)));
    return out.isValid();
}

bool validateAxisFormat(const QString &fmt) {
    for (int i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') continue;
        if (i + 1 >= fmt.size()) return false;
        const QChar c = fmt[++i];
        static const QString allowed = QStringLiteral("YymdeHMSbBaA%");
        if (!allowed.contains(c)) return false;
    }
    return true;
}

QString formatTickDate(const QDateTime &dt, const QString &fmt) {
    static const std::array<const char *, 12> shortMonths = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static const std::array<const char *, 12> fullMonths = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    static const std::array<const char *, 7> shortDays = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    static const std::array<const char *, 7> fullDays = {
        "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"
    };
    const QDate d = dt.date();
    const QTime t = dt.time();
    QString out;
    out.reserve(fmt.size() + 8);
    for (int i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%' || i + 1 >= fmt.size()) {
            out += fmt[i];
            continue;
        }
        const QChar c = fmt[++i];
        switch (c.toLatin1()) {
        case '%': out += '%'; break;
        case 'Y': out += QString::number(d.year()).rightJustified(4, '0'); break;
        case 'y': out += QString::number(d.year() % 100).rightJustified(2, '0'); break;
        case 'm': out += QString::number(d.month()).rightJustified(2, '0'); break;
        case 'd': out += QString::number(d.day()).rightJustified(2, '0'); break;
        case 'e': out += QString::number(d.day()).rightJustified(2, ' '); break;
        case 'H': out += QString::number(t.hour()).rightJustified(2, '0'); break;
        case 'M': out += QString::number(t.minute()).rightJustified(2, '0'); break;
        case 'S': out += QString::number(t.second()).rightJustified(2, '0'); break;
        case 'b': out += QLatin1String(shortMonths.at(d.month() - 1)); break;
        case 'B': out += QLatin1String(fullMonths.at(d.month() - 1)); break;
        case 'a': out += QLatin1String(shortDays.at(d.dayOfWeek() - 1)); break;
        case 'A': out += QLatin1String(fullDays.at(d.dayOfWeek() - 1)); break;
        default: break;
        }
    }
    return out;
}

double d3TickStep(double start, double stop, int count) {
    const double step0 = std::abs(stop - start) / std::max(1, count);
    double step1 = std::pow(10.0, std::floor(std::log10(step0)));
    const double error = step0 / step1;
    if (error >= std::sqrt(50.0)) step1 *= 10.0;
    else if (error >= std::sqrt(10.0)) step1 *= 5.0;
    else if (error >= std::sqrt(2.0)) step1 *= 2.0;
    return step1;
}

enum class Unit { Millisecond, Second, Minute, Hour, Day, Week, Month, Year };

QDateTime floorUnit(const QDateTime &dt, Unit unit) {
    const QDate d = dt.date();
    const QTime t = dt.time();
    switch (unit) {
    case Unit::Millisecond: return dt;
    case Unit::Second: return {d, QTime(t.hour(), t.minute(), t.second(), 0)};
    case Unit::Minute: return {d, QTime(t.hour(), t.minute(), 0, 0)};
    case Unit::Hour: return {d, QTime(t.hour(), 0, 0, 0)};
    case Unit::Day: return {d, QTime(0, 0, 0, 0)};
    case Unit::Week: {
        const int sunOffset = d.dayOfWeek() % 7;
        return {d.addDays(-sunOffset), QTime(0, 0, 0, 0)};
    }
    case Unit::Month: return {QDate(d.year(), d.month(), 1), QTime(0, 0, 0, 0)};
    case Unit::Year: return {QDate(d.year(), 1, 1), QTime(0, 0, 0, 0)};
    }
    return dt;
}

QDateTime offsetUnit(const QDateTime &dt, Unit unit, int step) {
    switch (unit) {
    case Unit::Millisecond: return dt.addMSecs(step);
    case Unit::Second: return dt.addSecs(step);
    case Unit::Minute: return dt.addSecs(static_cast<qint64>(step) * 60);
    case Unit::Hour: return dt.addSecs(static_cast<qint64>(step) * 3600);
    case Unit::Day: return dt.addDays(step);
    case Unit::Week: return dt.addDays(static_cast<qint64>(step) * 7);
    case Unit::Month: return dt.addMonths(step);
    case Unit::Year: return dt.addYears(step);
    }
    return dt;
}

bool matchesStep(const QDateTime &dt, Unit unit, int step) {
    if (step <= 1) return true;
    switch (unit) {
    case Unit::Millisecond: return (dt.toMSecsSinceEpoch() % step) == 0;
    case Unit::Second: return (dt.time().second() % step) == 0;
    case Unit::Minute: return (dt.time().minute() % step) == 0;
    case Unit::Hour: return (dt.time().hour() % step) == 0;
    case Unit::Day: return ((dt.date().day() - 1) % step) == 0;
    case Unit::Week: return true;
    case Unit::Month: return ((dt.date().month() - 1) % step) == 0;
    case Unit::Year: return (dt.date().year() % step) == 0;
    }
    return true;
}

QList<QDateTime> generateD3TimeTicks(const QDateTime &start, const QDateTime &stop) {
    struct Entry {
        Unit unit;
        int step;
        double durationMs;
    };
    static const std::array<Entry, 18> intervals = {{
        {Unit::Second, 1, 1e3},
        {Unit::Second, 5, 5e3},
        {Unit::Second, 15, 15e3},
        {Unit::Second, 30, 30e3},
        {Unit::Minute, 1, 6e4},
        {Unit::Minute, 5, 3e5},
        {Unit::Minute, 15, 9e5},
        {Unit::Minute, 30, 18e5},
        {Unit::Hour, 1, 36e5},
        {Unit::Hour, 3, 108e5},
        {Unit::Hour, 6, 216e5},
        {Unit::Hour, 12, 432e5},
        {Unit::Day, 1, 864e5},
        {Unit::Day, 2, 1728e5},
        {Unit::Week, 1, 6048e5},
        {Unit::Month, 1, 2592e6},
        {Unit::Month, 3, 7776e6},
        {Unit::Year, 1, 31536e6},
    }};
    const auto startMs = static_cast<double>(start.toMSecsSinceEpoch());
    const auto stopMs = static_cast<double>(stop.toMSecsSinceEpoch());
    const double target = std::abs(stopMs - startMs) / 10.0;
    size_t idx = 0;
    while (idx < intervals.size() && intervals.at(idx).durationMs <= target) ++idx;

    Unit unit = Unit::Day;
    int step = 1;
    if (idx == intervals.size()) {
        unit = Unit::Year;
        step = std::max(1, static_cast<int>(d3TickStep(startMs / 31536e6, stopMs / 31536e6, 10)));
    } else if (idx == 0) {
        unit = Unit::Millisecond;
        step = std::max(1, static_cast<int>(d3TickStep(startMs, stopMs, 10)));
    } else {
        const size_t chosen = (target / intervals.at(idx - 1).durationMs < intervals.at(idx).durationMs / target)
            ? idx - 1 : idx;
        unit = intervals.at(chosen).unit;
        step = intervals.at(chosen).step;
    }

    // Replicate d3-time's interval.every(step).range(start, stop + 1).
    const qint64 stopExclusive = stop.toMSecsSinceEpoch() + 1;
    QList<QDateTime> ticks;
    if (unit == Unit::Year && step > 1) {
        QDateTime cur = start.addMSecs(-1);
        int yr = (cur.date().year() / step) * step;
        cur = QDateTime(QDate(yr + step, 1, 1), QTime(0, 0, 0, 0));
        while (cur.toMSecsSinceEpoch() < stopExclusive && ticks.size() < 200) {
            ticks.append(cur);
            cur = cur.addYears(step);
        }
        return ticks;
    }
    if (unit == Unit::Millisecond && step > 1) {
        const qint64 first = ((start.toMSecsSinceEpoch() - 1) / step + 1) * step;
        for (qint64 ms = first; ms < stopExclusive && ticks.size() < 200; ms += step) {
            ticks.append(QDateTime::fromMSecsSinceEpoch(ms));
        }
        return ticks;
    }

    // Filtered interval ceil(start): step from floor(start - 1) forward until matching.
    QDateTime cur = floorUnit(start.addMSecs(-1), unit);
    int guard = 0;
    do {
        cur = floorUnit(offsetUnit(cur, unit, 1), unit);
        ++guard;
    } while (!matchesStep(cur, unit, step) && guard < 100);

    while (cur.toMSecsSinceEpoch() < stopExclusive && ticks.size() < 200) {
        const qint64 prevMs = cur.toMSecsSinceEpoch();
        ticks.append(cur);
        int inner = 0;
        do {
            cur = floorUnit(offsetUnit(cur, unit, 1), unit);
            ++inner;
        } while (!matchesStep(cur, unit, step) && inner < 100);
        if (cur.toMSecsSinceEpoch() <= prevMs) break;
    }
    return ticks;
}

qreal roundHalfUp(qreal value) {
    return static_cast<qreal>(qFloor(value + 0.5));
}
}

MermaidGanttRenderer::MermaidGanttRenderer(const QString &source, Target target, qreal width, qreal readingScale)
    : target_(target), readingScale_(readingScale) {
    if (width <= leftPadding + rightPadding) return;

    QString normalized = source;
    normalized.replace("\r\n", "\n");
    normalized.replace('\r', '\n');
    const auto lines = normalized.split('\n');

    int lineIndex = 0;
    while (lineIndex < lines.size() && lines[lineIndex].trimmed().isEmpty()) ++lineIndex;
    if (lineIndex >= lines.size() || lines[lineIndex].trimmed() != "gantt") return;
    ++lineIndex;

    struct RawTask {
        QString id;
        QString name;
        QString section;
        int order = 0;
        bool active = false;
        bool done = false;
        bool crit = false;
        bool milestone = false;
        bool prevStart = false;
        QString prevId;
        QString startToken;
        QString endToken;
        bool processed = false;
        QDateTime start;
        QDateTime end;
    };

    bool slashFormat = false;
    QString axisFormat = QStringLiteral("%Y-%m-%d");
    QString currentSection;
    QList<RawTask> rawTasks;
    QHash<QString, int> indexById;
    int autoIdCounter = 0;
    QString lastTaskId;

    static const QRegularExpression directiveRe(
        R"(^(title|dateFormat|axisFormat|todayMarker|section|excludes|includes|tickInterval|topAxis|inclusiveEndDates|displayMode|weekday|weekend|click|accTitle|accDescr|linkStyle)(?:[ \t]+(.*))?$)");
    static const QRegularExpression idRe(R"(^[A-Za-z0-9_-]+$)");
    static const QRegularExpression afterRe(R"(^after[ \t]+([\w\- ]+)$)");
    static const QRegularExpression untilRe(R"(^until[ \t]+([\w\- ]+)$)");

    for (; lineIndex < lines.size(); ++lineIndex) {
        QString raw = lines[lineIndex];
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith("%%")) continue;

        if (const auto dm = directiveRe.match(trimmed); dm.hasMatch()) {
            const QString key = dm.captured(1);
            const QString val = dm.captured(2).trimmed();
            if (key == "title") {
                title_ = val;
                continue;
            }
            if (key == "dateFormat") {
                if (val == "YYYY-MM-DD") slashFormat = false;
                else if (val == "YYYY/MM/DD") slashFormat = true;
                else return;
                continue;
            }
            if (key == "axisFormat") {
                if (val.isEmpty() || !validateAxisFormat(val)) return;
                axisFormat = val;
                continue;
            }
            if (key == "todayMarker") {
                if (val == "off") todayMarkerOff_ = true;
                else return;
                continue;
            }
            if (key == "section") {
                if (val.contains("<br", Qt::CaseInsensitive)) return;
                currentSection = val;
                continue;
            }
            return;
        }

        // Strip leading whitespace only so trailing spaces before ':' match Mermaid's lexer.
        int lead = 0;
        while (lead < raw.size() && raw[lead].isSpace()) ++lead;
        const QString stripped = raw.mid(lead);
        const qsizetype colon = stripped.indexOf(':');
        if (colon <= 0) return;

        const QString taskName = stripped.left(colon).trimmed();
        if (taskName.isEmpty()) return;
        QStringList parts = stripped.mid(colon + 1).split(',');

        RawTask task;
        task.name = taskName;
        task.section = currentSection;
        task.order = static_cast<int>(rawTasks.size());

        bool foundTag = true;
        while (foundTag && !parts.isEmpty()) {
            foundTag = false;
            const QString first = parts.first().trimmed();
            if (first == "active") { task.active = true; parts.removeFirst(); foundTag = true; }
            else if (first == "done") { task.done = true; parts.removeFirst(); foundTag = true; }
            else if (first == "crit") { task.crit = true; parts.removeFirst(); foundTag = true; }
            else if (first == "milestone") { task.milestone = true; parts.removeFirst(); foundTag = true; }
            else if (first == "vert") return;
        }
        for (auto &part : parts) part = part.trimmed();

        if (parts.size() == 1) {
            if (lastTaskId.isEmpty() || parts[0].isEmpty()) return;
            task.id = QStringLiteral("task%1").arg(++autoIdCounter);
            task.prevStart = true;
            task.prevId = lastTaskId;
            task.endToken = parts[0];
        } else if (parts.size() == 2) {
            if (parts[0].isEmpty() || parts[1].isEmpty()) return;
            task.id = QStringLiteral("task%1").arg(++autoIdCounter);
            task.startToken = parts[0];
            task.endToken = parts[1];
        } else if (parts.size() == 3) {
            if (!idRe.match(parts[0]).hasMatch() || parts[1].isEmpty() || parts[2].isEmpty()) return;
            task.id = parts[0];
            task.startToken = parts[1];
            task.endToken = parts[2];
        } else {
            return;
        }

        if (indexById.contains(task.id)) return;
        indexById.insert(task.id, static_cast<int>(rawTasks.size()));
        lastTaskId = task.id;
        rawTasks.append(std::move(task));
    }

    if (rawTasks.isEmpty()) return;

    // Compile task start and end times (up to 10 passes matching Mermaid's getTasks).
    bool allDone = false;
    for (int pass = 0; pass < 10 && !allDone; ++pass) {
        allDone = true;
        for (auto &task : rawTasks) {
            if (task.processed) continue;
            if (!task.start.isValid()) {
                if (task.prevStart) {
                    const auto it = indexById.constFind(task.prevId);
                    if (it == indexById.cend()) return;
                    if (rawTasks[it.value()].end.isValid()) task.start = rawTasks[it.value()].end;
                } else if (const auto am = afterRe.match(task.startToken); am.hasMatch()) {
                    const auto ids = am.captured(1).split(' ', Qt::SkipEmptyParts);
                    if (ids.isEmpty()) return;
                    QDateTime latest;
                    bool ready = true;
                    for (const auto &refId : ids) {
                        const auto it = indexById.constFind(refId);
                        if (it == indexById.cend()) return;
                        if (!rawTasks[it.value()].end.isValid()) {
                            ready = false;
                            break;
                        }
                        if (!latest.isValid() || rawTasks[it.value()].end > latest)
                            latest = rawTasks[it.value()].end;
                    }
                    if (ready) task.start = latest;
                } else {
                    if (!parseDateStrict(task.startToken, slashFormat, task.start)) return;
                }
            }

            if (task.start.isValid()) {
                if (const auto um = untilRe.match(task.endToken); um.hasMatch()) {
                    const auto ids = um.captured(1).split(' ', Qt::SkipEmptyParts);
                    if (ids.isEmpty()) return;
                    QDateTime earliest;
                    bool ready = true;
                    for (const auto &refId : ids) {
                        const auto it = indexById.constFind(refId);
                        if (it == indexById.cend()) return;
                        if (!rawTasks[it.value()].start.isValid()) {
                            ready = false;
                            break;
                        }
                        if (!earliest.isValid() || rawTasks[it.value()].start < earliest)
                            earliest = rawTasks[it.value()].start;
                    }
                    if (ready) task.end = earliest;
                } else if (!parseDateStrict(task.endToken, slashFormat, task.end)) {
                    if (!applyDuration(task.start, task.endToken, task.end)) return;
                }
                if (task.end.isValid()) task.processed = true;
            }
            if (!task.processed) allDone = false;
        }
    }
    if (!allDone) return;

    // Collect sections in declaration order and reject non-contiguous duplicate section names.
    QHash<QString, int> sectionMap;
    QList<Section> sections;
    QString prevSection;
    for (int i = 0; i < rawTasks.size(); ++i) {
        const QString &sec = rawTasks[i].section;
        if (i == 0 || sec != prevSection) {
            if (sectionMap.contains(sec)) return;
            sectionMap.insert(sec, static_cast<int>(sections.size()));
            sections.append({sec, 1});
            prevSection = sec;
        } else {
            sections.last().count += 1;
        }
    }

    QDateTime minStart = rawTasks.first().start;
    QDateTime maxEnd = rawTasks.first().end;
    for (const auto &t : rawTasks) {
        if (t.start < minStart) minStart = t.start;
        if (t.end > maxEnd) maxEnd = t.end;
    }
    if (minStart >= maxEnd) return;

    minMs_ = static_cast<qreal>(minStart.toMSecsSinceEpoch());
    maxMs_ = static_cast<qreal>(maxEnd.toMSecsSinceEpoch());
    const qreal rangeWidth = width - leftPadding - rightPadding;
    auto scaleX = [&](qreal ms) -> qreal {
        return roundHalfUp(rangeWidth * (ms - minMs_) / (maxMs_ - minMs_));
    };

    const qreal totalHeight = 2.0 * topPadding + static_cast<qreal>(rawTasks.size()) * rowHeight;
    size_ = QSizeF(width, totalHeight);

    const bool card = target == Target::Card;
    QFont measureTaskFont = ganttFont(card, taskFontSize, false);
    QFont measureMilestoneFont = ganttFont(card, taskFontSize, true);
    if (!card) {
        measureTaskFont.setHintingPreference(QFont::PreferDefaultHinting);
        measureMilestoneFont.setHintingPreference(QFont::PreferDefaultHinting);
    }
    const QFontMetricsF taskMetrics(measureTaskFont);
    const QFontMetricsF milestoneMetrics(measureMilestoneFont);

    QList<Task> tasks;
    tasks.reserve(rawTasks.size());
    for (const auto &rt : rawTasks) {
        Task t;
        t.id = rt.id;
        t.name = rt.name;
        t.section = rt.section;
        t.sectionIndex = sectionMap.value(rt.section);
        t.order = rt.order;
        t.active = rt.active;
        t.done = rt.done;
        t.crit = rt.crit;
        t.milestone = rt.milestone;
        t.start = rt.start;
        t.end = rt.end;
        tasks.append(std::move(t));
    }

    std::stable_sort(tasks.begin(), tasks.end(), [](const Task &a, const Task &b) {
        return a.start < b.start;
    });

    for (auto &t : tasks) {
        const qreal sx = scaleX(static_cast<qreal>(t.start.toMSecsSinceEpoch()));
        const qreal ex = scaleX(static_cast<qreal>(t.end.toMSecsSinceEpoch()));
        const qreal y = static_cast<qreal>(t.order) * rowHeight + topPadding;
        if (t.milestone) {
            const qreal bx = sx + leftPadding + 0.5 * (ex - sx) - 0.5 * barHeight;
            t.barRect = QRectF(bx, y, barHeight, barHeight);
        } else {
            t.barRect = QRectF(sx + leftPadding, y, ex - sx, barHeight);
        }

        qreal ge = sx;
        qreal we = ex;
        if (t.milestone) {
            ge += 0.5 * (ex - sx) - 0.5 * barHeight;
            we = ge + barHeight;
        }
        const qreal textW = (t.milestone ? milestoneMetrics : taskMetrics).horizontalAdvance(t.name);
        if (textW > we - ge) {
            if (we + textW + 1.5 * leftPadding > width) {
                t.textPos = TextPos::OutsideLeft;
                t.textX = ge + leftPadding - 5.0;
            } else {
                t.textPos = TextPos::OutsideRight;
                t.textX = we + leftPadding + 5.0;
            }
        } else {
            t.textPos = TextPos::Inside;
            t.textX = (we - ge) / 2.0 + ge + leftPadding;
        }
        t.textY = static_cast<qreal>(t.order) * rowHeight + barHeight / 2.0 + (taskFontSize / 2.0 - 2.0) + topPadding;
    }

    const auto tickDates = generateD3TimeTicks(minStart, maxEnd);
    QList<Tick> ticks;
    ticks.reserve(tickDates.size());
    for (const auto &dt : tickDates) {
        ticks.append({leftPadding + scaleX(static_cast<qreal>(dt.toMSecsSinceEpoch())) + 0.5,
                      formatTickDate(dt, axisFormat)});
    }

    sections_ = std::move(sections);
    tasks_ = std::move(tasks);
    ticks_ = std::move(ticks);
}

QString MermaidGanttRenderer::visibleText() const {
    QString text;
    for (const auto &tick : ticks_) text += tick.label;
    for (const auto &task : tasks_) text += task.name;
    for (const auto &sec : sections_) {
        if (!sec.name.isEmpty()) text += sec.name;
    }
    if (!title_.isEmpty()) text += title_;
    return text;
}

void MermaidGanttRenderer::paint(QPainter &painter, const QRectF &box, int start, int end) const {
    if (!isValid() || size_.width() <= 0 || size_.height() <= 0 || box.isEmpty()) return;
    const bool card = target_ == Target::Card;

    painter.save();
    painter.translate(box.topLeft());
    painter.scale(box.width() / size_.width(), box.height() / size_.height());
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);

    const QFont tickFont = ganttFont(card, tickFontSize);
    const QFont taskFont = ganttFont(card, taskFontSize, false);
    const QFont milestoneFont = ganttFont(card, taskFontSize, true);
    const QFont secFont = [&] { auto f = ganttFont(card, sectionFontSize); f.setBold(true); return f; }();
    const QFont ttlFont = [&] { auto f = ganttFont(card, titleFontSize); f.setBold(true); return f; }();
    const QFontMetricsF tickMetrics(tickFont);
    const QFontMetricsF taskMetrics(taskFont);
    const QFontMetricsF milestoneMetrics(milestoneFont);
    const QFontMetricsF secMetrics(secFont);
    const QFontMetricsF ttlMetrics(ttlFont);

    int offset = 0;
    auto drawTextWithHighlight = [&](const QString &text, const QFont &font, const QFontMetricsF &m,
                                     qreal x, qreal baseline, const QColor &color,
                                     const QColor &highlightColor = QColor(0, 115, 255, 204)) {
        const int length = static_cast<int>(text.size());
        if (start < end && start < offset + length && end > offset) {
            const qreal left = m.horizontalAdvance(text, qMax(0, start - offset));
            const qreal right = m.horizontalAdvance(text, qMin(length, end - offset));
            const qreal hlTop = baseline - m.ascent() + 0.6;
            const qreal hlHeight = m.ascent() + m.descent() - 0.3;
            painter.fillRect(QRectF(x + left, hlTop, right - left, hlHeight), highlightColor);
        }
        offset += length;
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(QPointF(x, baseline), text);
    };

    // 1. Section background stripes (drawn beneath grid lines).
    const qreal stripeWidth = size_.width() - rightPadding / 2.0;
    for (const auto &task : tasks_) {
        const int style = task.sectionIndex % 2;
        const QColor fill = (style == 0) ? QColor("#f8fafc") : QColor("#f1f5f9");
        const qreal rowY = static_cast<qreal>(task.order) * rowHeight + topPadding - 2.0;
        painter.fillRect(QRectF(0, rowY, stripeWidth, rowHeight), fill);
    }

    // 2. Subtle grid lines and bottom axis ticks.
    const qreal gridY = size_.height() - topPadding;
    const QColor gridLineColor("#e2e8f0");
    const QColor tickTextColor("#64748b");
    for (const auto &tick : ticks_) {
        painter.setPen(QPen(gridLineColor, 1.0));
        painter.drawLine(QPointF(tick.x, gridY), QPointF(tick.x, gridLineStartPadding));

        const qreal tw = tickMetrics.horizontalAdvance(tick.label);
        drawTextWithHighlight(tick.label, tickFont, tickMetrics,
                              tick.x - tw / 2.0, gridY + 4.0 + tickFontSize, tickTextColor);
    }
    painter.setPen(QPen(QColor("#cbd5e1"), 1.0));
    painter.drawLine(QPointF(leftPadding, gridY), QPointF(stripeWidth, gridY));

    // 3. Task bars with soft gradient & subtle border.
    for (const auto &task : tasks_) {
        QColor topColor("#818cf8");
        QColor bottomColor("#6366f1");
        QColor stroke("#4f46e5");
        if (task.active) {
            topColor = QColor("#c7d2fe");
            bottomColor = QColor("#a5b4fc");
            stroke = task.crit ? QColor("#ef4444") : QColor("#6366f1");
        } else if (task.done) {
            topColor = QColor("#e2e8f0");
            bottomColor = QColor("#cbd5e1");
            stroke = task.crit ? QColor("#ef4444") : QColor("#94a3b8");
        } else if (task.crit) {
            topColor = QColor("#f87171");
            bottomColor = QColor("#ef4444");
            stroke = QColor("#dc2626");
        }

        painter.save();
        if (task.milestone) {
            const QPointF center = task.barRect.center();
            painter.translate(center);
            painter.rotate(45.0);
            painter.scale(0.8, 0.8);
            painter.translate(-center);
        }
        QLinearGradient grad(task.barRect.topLeft(), task.barRect.bottomLeft());
        grad.setColorAt(0.0, topColor);
        grad.setColorAt(1.0, bottomColor);
        painter.setBrush(grad);
        painter.setPen(QPen(stroke, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawRoundedRect(task.barRect, 5.0, 5.0);
        painter.restore();
    }

    // 4. Task labels.
    const QColor darkInk("#1e293b");
    for (const auto &task : tasks_) {
        const QFont &font = task.milestone ? milestoneFont : taskFont;
        const QFontMetricsF &m = task.milestone ? milestoneMetrics : taskMetrics;
        const qreal tw = m.horizontalAdvance(task.name);
        qreal drawX = task.textX;
        if (task.textPos == TextPos::Inside) drawX -= tw / 2.0;
        else if (task.textPos == TextPos::OutsideLeft) drawX -= tw;

        QColor textColor = Qt::white;
        if (task.textPos != TextPos::Inside || task.active || task.done) textColor = darkInk;
        const QColor hlColor = (task.textPos == TextPos::Inside && !task.active && !task.done && !task.crit)
            ? QColor(27, 121, 248) : QColor(0, 115, 255, 204);
        drawTextWithHighlight(task.name, font, m, drawX, task.textY, textColor, hlColor);
    }

    // 5. Section labels.
    int cumRows = 0;
    for (const auto &sec : sections_) {
        const qreal cy = static_cast<qreal>(sec.count) * rowHeight / 2.0
            + static_cast<qreal>(cumRows) * rowHeight + topPadding;
        cumRows += sec.count;
        if (sec.name.isEmpty()) continue;
        const qreal baseline = cy + (secMetrics.ascent() - secMetrics.descent()) / 2.0;
        drawTextWithHighlight(sec.name, secFont, secMetrics, 10.0, baseline, QColor("#334155"));
    }

    // 6. Today marker line.
    if (!todayMarkerOff_) {
        const auto nowMs = static_cast<qreal>(QDateTime::currentMSecsSinceEpoch());
        const qreal rangeWidth = size_.width() - leftPadding - rightPadding;
        const qreal tx = roundHalfUp(rangeWidth * (nowMs - minMs_) / (maxMs_ - minMs_)) + leftPadding;
        if (tx >= -4.0 && tx <= size_.width() + 4.0) {
            QPen todayPen(QColor("#ef4444"), 1.6, Qt::DashLine, Qt::RoundCap);
            todayPen.setDashPattern({5.0, 3.0});
            painter.setPen(todayPen);
            painter.drawLine(QPointF(tx, titleTopMargin + 6.0), QPointF(tx, gridY));
        }
    }

    // 7. Title.
    if (!title_.isEmpty()) {
        const qreal tw = ttlMetrics.horizontalAdvance(title_);
        drawTextWithHighlight(title_, ttlFont, ttlMetrics,
                              size_.width() / 2.0 - tw / 2.0, titleTopMargin, darkInk);
    }

    painter.restore();
}

QImage MermaidGanttRenderer::snapshot(QSize pixels, int start, int end) const {
    if (!isValid()) return {};
    if (pixels.isEmpty()) pixels = QSize(qCeil(size_.width()), qCeil(size_.height())) * 2;
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    paint(painter, QRectF(QPointF(0, 0), QSizeF(image.size())), start, end);
    return image;
}
