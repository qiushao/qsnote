#include "InplacePreview.h"
#include "core/ArticleParser.h"

#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QTextLayout>
#include <QtMath>

namespace {
struct PillSpan {
    int start = 0;
    int end = 0;
    bool isMark = false;
    bool isKbd = false;
};

struct BlockRun {
    QString text;
    QList<QTextLayout::FormatRange> formats;
    QList<PillSpan> pills;
    QColor baseColor;
    QString prefixLabel;
    QColor prefixColor;
    qreal x = 0.0;
    qreal y = 0.0;
    qreal maxWidth = 0.0;
    qreal pixels = 16.0;
    qreal lineHeight = 28.0;
    bool bold = false;
    bool underlineLink = false;
    QSharedPointer<QTextLayout> layout;
    qreal height = 0.0;
};

struct AlertStyle {
    QColor background;
    QColor border;
};

AlertStyle alertStyle(const QString &kind, bool dark) {
    if (kind == "alert-note") return {QColor(dark ? "#1b2e44" : "#ddf4ff"), QColor("#0969da")};
    if (kind == "alert-tip") return {QColor(dark ? "#183226" : "#dafbe1"), QColor("#1a7f37")};
    if (kind == "alert-important") return {QColor(dark ? "#2b2042" : "#fbefff"), QColor("#8250df")};
    if (kind == "alert-warning") return {QColor(dark ? "#362c16" : "#fff8c5"), QColor("#9a6700")};
    if (kind == "alert-caution") return {QColor(dark ? "#3a1f24" : "#ffebe9"), QColor("#cf222e")};
    return {QColor(dark ? "#25364e" : "#eef4ff"), QColor("#3b6fd4")};
}

void appendInlineNode(const ParsedArticle &article, BlockRun &run, int rootIndex, const QTextCharFormat &initialFmt,
                      bool dark, bool &stripAlertTag, bool &stripStepStar, bool accentStepTitle) {
    struct Entry {
        int index = -1;
        QTextCharFormat fmt;
        bool accent = false;
        int markStart = -1;
    };
    QList<Entry> stack{{rootIndex, initialFmt, accentStepTitle, -1}};
    while (!stack.isEmpty()) {
        auto item = stack.takeLast();
        if (item.index < 0) {
            if (item.markStart >= 0) {
                const int end = static_cast<int>(run.text.size());
                if (end > item.markStart) run.pills.append({item.markStart, end, true, false});
            }
            continue;
        }
        const auto &node = article.nodes.at(item.index);
        QTextCharFormat fmt = item.fmt;
        bool nextAccent = item.accent;
        switch (node.type) {
        case CMARK_NODE_TEXT: {
            QString chunk = node.text;
            if (stripAlertTag) {
                static const QRegularExpression alertTagRe(R"(^\[!(?:NOTE|TIP|IMPORTANT|WARNING|CAUTION)\][ \t]*)",
                                                           QRegularExpression::CaseInsensitiveOption);
                if (const auto m = alertTagRe.match(chunk); m.hasMatch()) {
                    chunk.remove(0, m.capturedLength());
                    stripAlertTag = false;
                    if (chunk.isEmpty()) continue;
                }
            }
            if (stripStepStar && chunk.startsWith(u'★')) {
                chunk.remove(0, 1);
                stripStepStar = false;
                if (chunk.isEmpty()) continue;
            }
            const int start = static_cast<int>(run.text.size());
            run.text += chunk;
            if (!chunk.isEmpty()) run.formats.append({start, static_cast<int>(chunk.size()), fmt});
            continue;
        }
        case CMARK_NODE_SOFTBREAK:
            if (stripAlertTag) {
                stripAlertTag = false;
                continue;
            }
            run.text += QLatin1Char(' ');
            continue;
        case CMARK_NODE_LINEBREAK:
            run.text += QChar::LineSeparator;
            continue;
        case CMARK_NODE_CODE: {
            QTextCharFormat codeFmt = fmt;
            codeFmt.setFontFamilies({QStringLiteral("Liberation Mono"), QStringLiteral("monospace")});
            codeFmt.setForeground(QColor(dark ? "#f472b6" : "#be123c"));
            const int start = static_cast<int>(run.text.size());
            run.text += node.text;
            const int len = static_cast<int>(node.text.size());
            if (len > 0) {
                run.formats.append({start, len, codeFmt});
                run.pills.append({start, start + len, false, false});
            }
            continue;
        }
        case CMARK_NODE_STRONG:
            fmt.setFontWeight(QFont::Bold);
            if (nextAccent) fmt.setForeground(QColor(dark ? "#58a6ff" : "#2563eb"));
            break;
        case CMARK_NODE_EMPH:
            fmt.setFontItalic(true);
            break;
        case CMARK_NODE_STRIKETHROUGH:
            fmt.setFontStrikeOut(true);
            break;
        case CMARK_NODE_MARK: {
            const int markStart = static_cast<int>(run.text.size());
            stack.append({-1, {}, false, markStart});
            nextAccent = false;
            break;
        }
        case CMARK_NODE_LINK:
            fmt.setForeground(QColor(dark ? "#8cb4ff" : "#3567c7"));
            fmt.setFontUnderline(true);
            break;
        case CMARK_NODE_CUSTOM_INLINE:
            if (node.script == ArticleNode::Script::Subscript) fmt.setVerticalAlignment(QTextCharFormat::AlignSubScript);
            else if (node.script == ArticleNode::Script::Superscript) fmt.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
            if (node.children.isEmpty() && !node.text.isEmpty()) {
                const int start = static_cast<int>(run.text.size());
                run.text += node.text;
                run.formats.append({start, static_cast<int>(node.text.size()), fmt});
                continue;
            }
            break;
        case CMARK_NODE_HTML_INLINE: {
            const QString raw = node.text.trimmed();
            static const QRegularExpression brRe(R"(^<br\s*/?>$)", QRegularExpression::CaseInsensitiveOption);
            if (brRe.match(raw).hasMatch()) run.text += QChar::LineSeparator;
            continue;
        }
        default:
            break;
        }
        for (auto it = node.children.crbegin(); it != node.children.crend(); ++it) {
            stack.append({*it, fmt, nextAccent, -1});
        }
    }
}

void layoutRun(BlockRun &run, const QString &fontFamily) {
    QFont font(fontFamily);
    font.setPixelSize(qMax(11, qRound(run.pixels)));
    if (run.bold) font.setWeight(QFont::Bold);
    auto tl = QSharedPointer<QTextLayout>::create(run.text, font);
    QTextOption opt;
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    tl->setTextOption(opt);
    QList<QTextLayout::FormatRange> formats;
    QTextCharFormat baseFmt;
    baseFmt.setForeground(run.baseColor);
    if (run.underlineLink) baseFmt.setFontUnderline(true);
    if (!run.text.isEmpty()) formats.append({0, static_cast<int>(run.text.size()), baseFmt});
    formats.append(run.formats);
    tl->setFormats(formats);
    tl->beginLayout();
    const qreal avail = qMax(40.0, run.maxWidth);
    qreal y = 0.0;
    while (true) {
        auto line = tl->createLine();
        if (!line.isValid()) break;
        line.setLineWidth(avail);
        const qreal lineTop = y + (run.lineHeight + line.ascent() - line.descent()) / 2.0 - line.ascent();
        line.setPosition(QPointF(0.0, lineTop));
        y += run.lineHeight;
    }
    tl->endLayout();
    run.layout = std::move(tl);
    run.height = qMax(run.lineHeight, y);
}

void paintRunPills(QPainter &painter, const BlockRun &run, bool dark) {
    if (run.pills.isEmpty() || !run.layout || run.layout->lineCount() == 0) return;
    const QColor codeBg(dark ? "#2b313a" : "#f1f5f9");
    const QColor codeBorder(dark ? "#3f4854" : "#e2e8f0");
    const QColor markBg(dark ? QColor(180, 130, 10, 120) : QColor(254, 240, 138, 200));
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (const auto &pill : run.pills) {
        const int start = qBound(0, pill.start, static_cast<int>(run.text.size()));
        const int end = qBound(start, pill.end, static_cast<int>(run.text.size()));
        if (end <= start) continue;
        const auto firstLine = run.layout->lineForTextPosition(start);
        const auto lastLine = run.layout->lineForTextPosition(end - 1);
        if (!firstLine.isValid() || !lastLine.isValid()) continue;
        for (int li = firstLine.lineNumber(); li <= lastLine.lineNumber(); ++li) {
            const auto line = run.layout->lineAt(li);
            const int from = qMax(start, line.textStart());
            int to = qMin(end, line.textStart() + line.textLength());
            while (to > from && run.text.at(to - 1).isSpace()) --to;
            if (to <= from) continue;
            const qreal x1 = line.cursorToX(from);
            const qreal x2 = line.cursorToX(to);
            if (x2 <= x1) continue;
            const qreal baseline = run.y + line.y() + line.ascent();
            qreal ascent = line.ascent();
            qreal descent = line.descent();
            const auto runs = line.glyphRuns(from, to - from);
            if (!runs.isEmpty()) {
                const auto face = runs.first().rawFont();
                ascent = face.ascent();
                descent = face.descent();
            }
            if (pill.isMark) {
                const QRectF rect(QPointF(run.x + x1 - (from == start ? 2.0 : 0.0), baseline - ascent - 1.0),
                                  QPointF(run.x + x2 + (to == end ? 2.0 : 0.0), baseline + descent + 1.0));
                QPainterPath path;
                path.addRoundedRect(rect, 3.5, 3.5);
                painter.fillPath(path, markBg);
            } else {
                const QRectF rect(QPointF(run.x + x1 - (from == start ? 2.5 : 0.0), baseline - ascent - 1.5),
                                  QPointF(run.x + x2 + (to == end ? 2.5 : 0.0), baseline + descent + 1.5));
                QPainterPath path;
                path.addRoundedRect(rect.adjusted(from == start ? 0.5 : -4.0, 0.5, to == end ? -0.5 : 4.0, -0.5),
                                    4.0, 4.0);
                painter.save();
                painter.setClipRect(rect, Qt::IntersectClip);
                painter.setBrush(codeBg);
                painter.setPen(QPen(codeBorder, 0.9));
                painter.drawPath(path);
                painter.restore();
            }
        }
    }
    painter.restore();
}
}// namespace

InplacePreview::Image InplacePreview::articleCard(const Request &request) const {
    const bool toc = request.language == "toc";
    const bool steps = request.language == "steps";
    const bool alert = request.language == "alert";
    const bool dark = renderStyle_.value("dark").toBool();
    const QColor fg(renderStyle_.value("color").toString());
    const QString fontFamily = renderStyle_.value("fontFamily").toString();
    const qreal pixels = qMax(11.0, renderStyle_.value("fontSize").toDouble(16.0));
    const qreal lineHeight = pixels * 1.75;
    const qreal scale = renderStyle_.value("scale").toDouble(1.0) * 2.0;
    const int width = graphWidth();
    if (width <= 60) return {};

    const auto article = parseArticleMarkdown(request.text);
    const auto &nodes = article.nodes;
    QList<BlockRun> runs;
    struct StepBadge {
        qreal top = 0.0;
        bool key = false;
    };
    QList<StepBadge> badges;
    AlertStyle style;
    qreal y = 0.0;

    if (alert) {
        if (article.containers.isEmpty()) return {};
        const auto &box = article.containers.first();
        if (box.blocks.isEmpty() || box.kind == "steps") return {};
        style = alertStyle(box.kind, dark);
        y = 14.0;
        const qreal textX = 18.0;
        const qreal textW = width - textX - 16.0;
        bool stripTag = false;
        if (!box.title.isEmpty()) {
            BlockRun titleRun;
            titleRun.text = box.title;
            titleRun.baseColor = style.border;
            titleRun.x = textX;
            titleRun.y = y;
            titleRun.maxWidth = textW;
            titleRun.pixels = pixels;
            titleRun.lineHeight = lineHeight;
            titleRun.bold = true;
            layoutRun(titleRun, fontFamily);
            y += titleRun.height + 2.0;
            runs.append(std::move(titleRun));
            stripTag = true;
        }
        auto appendBlock = [&](int blkIdx, qreal indentX, const QString &prefix) {
            const auto &blk = nodes.at(blkIdx);
            BlockRun run;
            run.baseColor = fg;
            run.prefixLabel = prefix;
            run.prefixColor = fg;
            run.x = textX + indentX;
            run.y = y;
            run.maxWidth = qMax(40.0, textW - indentX);
            run.pixels = pixels;
            run.lineHeight = lineHeight;
            bool dummyStar = false;
            QTextCharFormat baseFmt;
            for (int child : blk.children) {
                appendInlineNode(article, run, child, baseFmt, dark, stripTag, dummyStar, false);
            }
            if (!run.text.isEmpty()) {
                layoutRun(run, fontFamily);
                y += run.height;
                runs.append(std::move(run));
            }
        };
        for (int bi = 0; bi < box.blocks.size(); ++bi) {
            const int blkIdx = box.blocks.at(bi);
            const auto &blk = nodes.at(blkIdx);
            if (bi > 0) y += 6.0;
            if (blk.type == CMARK_NODE_PARAGRAPH) {
                appendBlock(blkIdx, 0.0, {});
            } else if (blk.type == CMARK_NODE_LIST) {
                int ord = blk.listStart >= 0 ? blk.listStart : 1;
                for (int itemIdx : blk.children) {
                    const auto &item = nodes.at(itemIdx);
                    const QString prefix = blk.listStart >= 0 ? (QString::number(ord++) + QStringLiteral(". "))
                                                              : QStringLiteral("• ");
                    for (int pi = 0; pi < item.children.size(); ++pi) {
                        const int childIdx = item.children.at(pi);
                        if (nodes.at(childIdx).type == CMARK_NODE_PARAGRAPH) {
                            appendBlock(childIdx, 20.0, pi == 0 ? prefix : QString());
                        }
                    }
                }
            }
        }
        y += 14.0;
    } else if (steps) {
        if (article.containers.isEmpty() || article.containers.first().blocks.isEmpty()) return {};
        const auto &list = nodes.at(article.containers.first().blocks.first());
        if (list.listStart < 0) return {};
        y = 4.0;
        const qreal textX = 42.0;
        const qreal textW = width - textX - 8.0;
        for (int itemIdx : list.children) {
            const auto &item = nodes.at(itemIdx);
            if (item.children.isEmpty()) continue;
            if (!badges.isEmpty()) y += 14.0;
            const bool key = article.keySteps.contains(itemIdx);
            badges.append({y + 1.0, key});
            for (int pi = 0; pi < item.children.size(); ++pi) {
                const int paraIdx = item.children.at(pi);
                if (nodes.at(paraIdx).type != CMARK_NODE_PARAGRAPH) continue;
                const bool isTitle = (pi == 0);
                BlockRun run;
                run.baseColor = (isTitle && key) ? QColor(dark ? "#58a6ff" : "#2563eb") : fg;
                run.x = textX;
                run.y = y;
                run.maxWidth = textW;
                run.pixels = pixels;
                run.lineHeight = pixels * 1.75;
                run.bold = isTitle;
                bool dummyAlert = false;
                bool stripStar = isTitle && key;
                QTextCharFormat baseFmt;
                for (int child : nodes.at(paraIdx).children) {
                    appendInlineNode(article, run, child, baseFmt, dark, dummyAlert, stripStar, isTitle && key);
                }
                if (!run.text.isEmpty()) {
                    layoutRun(run, fontFamily);
                    y += run.height + (isTitle && item.children.size() > 1 ? 4.0 : 0.0);
                    runs.append(std::move(run));
                }
            }
        }
        y += 6.0;
    } else if (toc) {
        // Match ReadingView's numbered, underlined clickable TOC heading links.
        const QColor linkColor(dark ? "#8cb4ff" : "#3567c7");
        const auto lines = request.text.split('\n');
        QList<int> levelCounts(7, 0);
        int prevLevel = 0;
        y = 4.0;
        for (const auto &rawLine : lines) {
            int spaces = 0;
            while (spaces < rawLine.size() && rawLine.at(spaces) == QLatin1Char(' ')) ++spaces;
            QString title = rawLine.mid(spaces);
            if (title.startsWith(QLatin1String("- "))) title.remove(0, 2);
            title = title.trimmed();
            if (title.isEmpty()) continue;
            const int rel = qBound(0, spaces / 2, 5);
            if (rel < prevLevel) {
                for (int lv = rel + 1; lv < levelCounts.size(); ++lv) levelCounts[lv] = 0;
            }
            prevLevel = rel;
            const int ord = ++levelCounts[rel];
            if (!runs.isEmpty()) y += 2.0;
            BlockRun run;
            run.text = title;
            run.baseColor = linkColor;
            run.prefixLabel = QString::number(ord) + QStringLiteral(". ");
            run.prefixColor = fg;
            run.x = rel * 24.0 + 36.0;
            run.y = y;
            run.maxWidth = qMax(40.0, width - run.x - 4.0);
            run.pixels = pixels;
            run.lineHeight = lineHeight;
            run.underlineLink = true;
            layoutRun(run, fontFamily);
            y += run.height;
            runs.append(std::move(run));
        }
        y += 4.0;
    }

    if (runs.isEmpty() || y * scale > 12000.0) return {};
    const QSize size(width, qCeil(y));
    QPixmap pixmap(QSize(qCeil(size.width() * scale), qCeil(size.height() * scale)));
    if (pixmap.isNull()) return {};
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    painter.scale(scale, scale);

    if (alert) {
        const QRectF alertRect(0.5, 2.0, width - 1.0, qMax(10.0, y - 4.0));
        QPainterPath path;
        path.addRoundedRect(alertRect, 8.0, 8.0);
        painter.fillPath(path, style.background);
        painter.save();
        painter.setClipPath(path, Qt::IntersectClip);
        painter.fillRect(QRectF(alertRect.left(), alertRect.top(), 4.0, alertRect.height()), style.border);
        painter.restore();
        QColor outline = style.border;
        outline.setAlpha(dark ? 70 : 48);
        painter.setPen(QPen(outline, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
    }

    if (steps) {
        const QColor lineColor(dark ? "#485463" : "#d0d7de");
        const QColor accent(dark ? "#58a6ff" : "#2563eb");
        const QColor normalBg(dark ? "#1f2a38" : "#eff6ff");
        constexpr qreal cx = 14.0;
        if (badges.size() > 1) {
            painter.fillRect(QRectF(cx - 1.0, badges.first().top + 13.0, 2.0,
                                    badges.last().top - badges.first().top), lineColor);
        }
        QFont badgeFont(fontFamily);
        badgeFont.setPixelSize(12);
        badgeFont.setBold(true);
        painter.setFont(badgeFont);
        for (int i = 0; i < badges.size(); ++i) {
            const auto &b = badges.at(i);
            const QRectF circle(cx - 13.0, b.top, 26.0, 26.0);
            painter.setBrush(b.key ? accent : normalBg);
            painter.setPen(QPen(accent, 1.5));
            painter.drawEllipse(circle);
            painter.setPen(b.key ? QColor(Qt::white) : accent);
            painter.drawText(circle, Qt::AlignCenter, QString::number(i + 1).rightJustified(2, QLatin1Char('0')));
        }
    }

    for (const auto &run : std::as_const(runs)) {
        if (!run.layout) continue;
        paintRunPills(painter, run, dark);
        if (!run.prefixLabel.isEmpty() && run.layout->lineCount() > 0) {
            QFont pFont(fontFamily);
            pFont.setPixelSize(qMax(11, qRound(run.pixels)));
            painter.setFont(pFont);
            painter.setPen(run.prefixColor);
            const auto firstLine = run.layout->lineAt(0);
            const qreal baseline = run.y + firstLine.y() + firstLine.ascent();
            const qreal pWidth = QFontMetricsF(pFont).horizontalAdvance(run.prefixLabel);
            painter.drawText(QPointF(run.x - pWidth, baseline), run.prefixLabel);
        }
        run.layout->draw(&painter, QPointF(run.x, run.y));
    }

    painter.end();
    return {pixmap, size};
}
