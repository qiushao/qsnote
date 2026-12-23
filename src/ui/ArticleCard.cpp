#include "InplacePreview.h"
#include "core/ArticleParser.h"

#include <QPainter>
#include <QPainterPath>
#include <QTextLayout>

namespace {
struct Row {
    QString text;
    QList<QTextLayout::FormatRange> formats;
    QColor color;
    qreal x;
    qreal y;
    qreal pixels;
    qreal height;
    bool bold;
};

bool appendText(const ParsedArticle &article, Row &row, int index) {
    QList<QPair<int, QTextCharFormat>> pending{{index, {}}};
    while (!pending.isEmpty()) {
        auto [current, format] = pending.takeLast();
        const auto &node = article.nodes.at(current);
        if (node.type == CMARK_NODE_TEXT) {
            if (node.text.contains("www.")) return false;
            row.formats.append({int(row.text.size()), int(node.text.size()), format});
            row.text += node.text;
            continue;
        }
        if (node.type == CMARK_NODE_STRONG) format.setFontWeight(QFont::Bold);
        else if (node.type == CMARK_NODE_EMPH) format.setFontItalic(true);
        else return false;
        for (auto it = node.children.crbegin(); it != node.children.crend(); ++it) pending.append({*it, format});
    }
    return true;
}

struct AlertStyle {
    QColor background;
    QColor border;
    QColor title;
};

AlertStyle alertStyle(const QString &kind, bool dark) {
    if (kind == "alert-note") return {dark ? "#1b2e44" : "#ddf4ff", "#0969da", dark ? "#58a6ff" : "#0969da"};
    if (kind == "alert-tip") return {dark ? "#183226" : "#dafbe1", "#1a7f37", dark ? "#3fb950" : "#1a7f37"};
    if (kind == "alert-important") return {dark ? "#2b2042" : "#fbefff", "#8250df", dark ? "#bc8cff" : "#8250df"};
    if (kind == "alert-warning") return {dark ? "#362c16" : "#fff8c5", "#9a6700", dark ? "#d29922" : "#9a6700"};
    if (kind == "alert-caution") return {dark ? "#3a1f24" : "#ffebe9", "#cf222e", dark ? "#f85149" : "#cf222e"};
    return {dark ? "#25364e" : "#eef4ff", "#3b6fd4", {}};
}
}

InplacePreview::Image InplacePreview::articleCard(const Request &request) const {
    const bool toc = request.language == "toc";
    const bool steps = request.language == "steps";
    const bool alert = request.language == "alert";
    const bool dark = renderStyle_.value("dark").toBool();
    const QColor fg(renderStyle_.value("color").toString());
    const qreal pixels = renderStyle_.value("fontSize").toDouble();
    const qreal scale = renderStyle_.value("scale").toDouble() * 2;
    const int width = graphWidth();
    const auto article = parseArticleMarkdown(request.text);
    const auto &nodes = article.nodes;
    QList<Row> rows;
    QList<QPair<qreal, bool>> badges;
    AlertStyle style;
    qreal y = 8;
    if (alert) {
        if (article.containers.size() != 1) return {};
        const auto &box = article.containers.first();
        if (box.blocks.size() != 1 || box.kind == "steps") return {};
        const auto &body = nodes.at(box.blocks.first());
        if (body.type != CMARK_NODE_PARAGRAPH) return {};
        style = alertStyle(box.kind, dark);
        y = 16;
        int first = 0;
        if (!box.title.isEmpty()) {
            if (body.children.size() < 3 || nodes.at(body.children.at(1)).type != CMARK_NODE_SOFTBREAK) return {};
            rows.append({box.title, {}, style.title, 20, y, pixels, pixels * 1.75, true});
            y += pixels * 2.15;
            first = 2;
        }
        auto &row = rows.emplaceBack(Row{{}, {}, fg, 20, y, pixels, pixels * 1.75, false});
        for (int child : body.children.mid(first)) {
            if (!appendText(article, row, child)) return {};
        }
        y += row.height + 18;
    } else if (steps) {
        if (article.containers.size() != 1 || article.containers.first().blocks.size() != 1) return {};
        const auto &list = nodes.at(article.containers.first().blocks.first());
        if (list.listStart < 0) return {};
        for (int index : list.children) {
            const auto &item = nodes.at(index);
            if (item.children.isEmpty() || item.children.size() > 2) return {};
            if (!badges.isEmpty()) y += 24;
            const bool key = article.keySteps.contains(index);
            badges.append({y, key});
            for (int paragraph : item.children) {
                if (nodes.at(paragraph).type != CMARK_NODE_PARAGRAPH) return {};
                const bool title = paragraph == item.children.first();
                const auto size = pixels * (title ? .95 : .88);
                const QColor color = title ? fg : QColor(dark ? "#aab6c4" : "#4d524c");
                auto &row = rows.emplaceBack(Row{{}, {}, color, 58, y, size, size * (title ? 1.6 : 1.8), title});
                for (int child : nodes.at(paragraph).children) {
                    if (!appendText(article, row, child)) return {};
                }
                if (key && title) {
                    if (!row.text.startsWith(u'★')) return {};
                    row.text.remove(0, 1);
                    --row.formats.first().length;
                    for (int i = 1; i < row.formats.size(); ++i) --row.formats[i].start;
                }
                y += row.height + (title && item.children.size() > 1 ? 4 : 0);
            }
        }
        y += 6;
    } else {
        // The editor has already converted its heading regions to a bullet list.
        const QColor color(dark ? "#8cb4ff" : "#3567c7");
        int depth = 0;
        int offset = 0;
        for (const auto &paragraph : nodes) {
            if (paragraph.type != CMARK_NODE_PARAGRAPH) continue;
            const int indent = paragraph.start - offset - 2;
            if (indent < 0 || indent > 4 || indent > depth + 2 || indent % 2
                || request.text.mid(paragraph.start - 2, 2) != "- ") return {};
            if (!rows.isEmpty()) y += indent == depth ? 2 : 4;
            depth = indent;
            auto &row = rows.emplaceBack(Row{{}, {}, color, 22.0 + depth * 10, y, pixels, pixels * 1.75, false});
            for (int child : paragraph.children) {
                if (!appendText(article, row, child)) return {};
            }
            offset = paragraph.end + 1;
            y += row.height;
        }
        if (offset != request.text.size() + 1 || rows.size() != request.text.count('\n') + 1) return {};
        y += 10;
    }
    if (rows.isEmpty() || y * scale > 8192) return {};
    const QSize size(width, qCeil(y));
    QPixmap pixmap(size * scale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(scale, scale);
    if (alert) {
        QPainterPath path;
        path.addRoundedRect(QRectF(2, 4, width - 4, qRound(y - 10)), 8, 8);
        painter.fillPath(path, style.background);
        painter.setClipPath(path);
        painter.fillRect(QRectF(2, 4, 4, y - 10), style.border);
        painter.setClipping(false);
    }
    if (steps) {
        painter.fillRect(QRectF(15, 8, 1, badges.last().first - 8), QColor(dark ? "#485463" : "#cfd1c7"));
        QFont font("Liberation Mono");
        font.setPixelSize(9);
        painter.setFont(font);
        const QColor keyColor(dark ? "#e06c75" : "#b93a1c");
        for (int i = 0; i < badges.size(); ++i) {
            const auto [top, key] = badges.at(i);
            painter.setPen(key ? keyColor : QColor(dark ? "#566070" : "#afb3a7"));
            painter.setBrush(QColor(renderStyle_.value("surface").toString()));
            painter.drawRect(QRectF(2.5, qRound(top) - .5, 27, 27));
            painter.setPen(key ? keyColor : QColor(dark ? "#9da4b1" : "#7c8078"));
            painter.drawText(QRectF(2, qRound(top) - 1, 28, 28), Qt::AlignCenter, QString::number(i + 1).rightJustified(2, '0'));
        }
    }
    painter.resetTransform();
    for (const auto &row : std::as_const(rows)) {
        if (row.text.isEmpty()) return {};
        QFont font(renderStyle_.value("fontFamily").toString());
        font.setPixelSize(qRound(row.pixels * scale));
        if (row.bold) font.setWeight(QFont::DemiBold);
        font.setLetterSpacing(QFont::PercentageSpacing, 100 * row.pixels * scale / font.pixelSize());
        QTextLayout layout(row.text, font);
        layout.setFormats(row.formats);
        layout.beginLayout();
        auto line = layout.createLine();
        line.setLineWidth((width - row.x - (alert ? 16 : 2)) * scale);
        layout.endLayout();
        if (line.textLength() != row.text.size() || line.naturalTextWidth() > line.width()) return {};
        for (const auto &run : line.glyphRuns()) {
            if (run.glyphIndexes().contains(0)) return {};
        }
        painter.setPen(row.color);
        const auto center = row.y + (row.height + (line.ascent() - line.descent()) / scale) / 2;
        const auto baseline = steps && !row.bold ? qFloor(center) : qRound(center);
        line.draw(&painter, QPointF(row.x * scale, baseline * scale - line.ascent()));
        if (toc) {
            painter.setBrush(row.x == 42 ? QBrush(Qt::NoBrush) : QBrush(row.color));
            painter.setPen(QPen(row.color, scale));
            const QRectF marker((row.x - 18.5) * scale, (row.y + row.height / 2 - 1.5) * scale, 5 * scale, 5 * scale);
            if (row.x == 62) painter.drawRect(marker);
            else painter.drawEllipse(marker);
        }
    }
    painter.end();
    return {pixmap, size};
}
