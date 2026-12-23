#include "core/ArticleParser.h"
#include "ui/MarkdownPreview.h"
#include "ui/Theme.h"
#include "ui/UiStyle.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSettings>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextDocumentFragment>
#include <QTextFrame>
#include <QWebEngineView>

QString readFixture(const QString &fileName);
QWebEngineView &webView(MarkdownPreview &preview);
QVariant evaluate(QWebEngineView &view, const QString &code);
double render(MarkdownPreview &view, const QString &text, const QString &id);
void waitForEvents(int ms);

// Keep padding out of the selected text. Letter spacing adds space after the grapheme.
static void padAfter(QTextCursor cursor) {
    if (!cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor)) return;
    QTextCharFormat padding;
    padding.setFontLetterSpacingType(QFont::AbsoluteSpacing);
    padding.setFontLetterSpacing(4);
    cursor.mergeCharFormat(padding);
}

enum BlockProperty { ListNumber = QTextFormat::UserProperty, QuoteBorder, FigureImage, FigureRect, TableGrid, TableHeader, CodeLanguage, CodeHeight, CodeControl, CodeLine };

static void paintCodePanel(QPainter &painter, const QRectF &rect, qreal header, const QString &language, QFont font) {
    const bool dark = Theme::isDark();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    // Approximate the two CSS shadow layers with translucent rounded contours.
    for (int i = -15; i <= 15; ++i) {
        const auto spread = i * 2;
        painter.setBrush(QColor(0, 0, 0, qRound(3.2 * qExp(-i * i / 128.))));
        painter.drawRoundedRect(rect.translated(0, 14).adjusted(-spread, -spread, spread, spread), qMax(0, 8 + spread), qMax(0, 8 + spread));
        painter.setBrush(QColor(0, 0, 0, qRound(2.2 * qExp(-i * i / 50.))));
        painter.drawRoundedRect(rect.translated(0, 4).adjusted(-i, -i, i, i), qMax(0, 8 + i), qMax(0, 8 + i));
    }
    QPainterPath path;
    path.addRoundedRect(rect, 8, 8);
    painter.setClipPath(path);
    painter.fillRect(rect, QColor(dark ? "#282c34" : "#fafafa"));
    painter.fillRect(QRectF(rect.topLeft(), QSizeF(rect.width(), header)), QColor(dark ? "#21252b" : "#ececee"));
    const int size = font.pixelSize();
    int x = 14;
    for (const auto *color : {"#fc625d", "#fdbc40", "#35cd4b"}) {
        painter.setBrush(QColor(color));
        painter.drawEllipse(QRectF(rect.x() + x, rect.y() + size, 12, 12));
        x += 20;
    }
    font.setPixelSize(qRound(size * .75));
    if (!language.isEmpty()) {
        auto label = font;
        label.setFamily("Liberation Mono");
        label.setLetterSpacing(QFont::AbsoluteSpacing, label.pixelSize() * .05);
        painter.setFont(label);
        painter.setPen(QColor(dark ? "#9da4b1" : "#8b8f99"));
        painter.drawText(QRectF(rect.x(), rect.y() + label.pixelSize() * 1.05, rect.width(), label.pixelSize()), Qt::AlignCenter, language.toUpper());
    }
    for (bool toolbar : {false, true}) {
        if (toolbar && language.isEmpty()) break;
        const auto copy = toolbar ? QStringLiteral("Copy") : QCoreApplication::translate("Web", "复制");
        if (toolbar) {
            font.setFamily("Arial");
            font.setPixelSize(13);
        }
        painter.setFont(font);
        const auto width = QFontMetricsF(font).horizontalAdvance(copy) + (toolbar ? 18 : font.pixelSize() * 1.1 + 2);
        const QRectF button(rect.right() - width - (toolbar ? 8 : 10), rect.y() + (toolbar ? 10 : .75 * font.pixelSize()),
                            width, toolbar ? 21 : font.pixelSize() * 1.8 + 2);
        painter.setPen(QColor(dark ? (toolbar ? "#485463" : "#3b4048") : "#d8dce2"));
        painter.setBrush(QColor(dark ? (toolbar ? "#242c36" : "#21252b") : "#ffffff"));
        painter.drawRoundedRect(button.adjusted(.5, .5, -.5, -.5), 4, 4);
        painter.setPen(QColor(toolbar ? (dark ? "#e6edf3" : "#000000") : (dark ? "#9da4b1" : "#656d76")));
        painter.drawText(button, Qt::AlignCenter, copy);
    }
    painter.restore();
}

class ReadingView : public QTextEdit {
public:
    struct Decoration {
        int start;
        int end;
        QColor underline;
    };
    QList<Decoration> decorations;
    void setSource(const QString &source) {
        source_ = source;
        reflow();
    }

protected:
    void resizeEvent(QResizeEvent *event) override {
        QTextEdit::resizeEvent(event);
        if (!source_.isEmpty() && !layingOut_ && viewport()->width() != layoutWidth_) reflow();
    }

    void paintEvent(QPaintEvent *event) override {
        QPainter painter(viewport());
        painter.translate(0, -verticalScrollBar()->value());
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor code(Theme::isDark() ? "#282c34" : "#fcfaf2");
        const qreal scale = devicePixelRatioF();
        auto snap = [scale](qreal value) { return qRound(value * scale) / scale; };
        for (auto [start, end, underline] : decorations) {
            const auto block = document()->findBlock(start);
            const auto origin = document()->documentLayout()->blockBoundingRect(block).topLeft();
            start -= block.position();
            end -= block.position();
            auto *layout = block.layout();
            const int last = layout->lineForTextPosition(end - 1).lineNumber();
            for (int i = layout->lineForTextPosition(start).lineNumber(); i <= last; ++i) {
                const auto line = layout->lineAt(i);
                const int from = qMax(start, line.textStart());
                int to = qMin(end, line.textStart() + line.textLength());
                while (to > from && block.text().at(to - 1).isSpace()) --to;
                if (underline.isValid()) {
                    const auto left = line.cursorToX(from);
                    const auto baseline = line.y() + line.ascent();
                    painter.fillRect(QRectF(origin + QPointF(left, qRound(baseline) + 1), QSizeF(line.cursorToX(to) - left, 1)), underline);
                    continue;
                }
                const auto runs = line.glyphRuns(from, to - from);
                if (runs.isEmpty()) continue;
                const auto face = runs.first().rawFont();
                const auto left = line.cursorToX(from) - (start == from ? 4 : 0);
                const auto right = line.cursorToX(to);
                const auto top = line.y() + line.ascent() - face.ascent() - 2;
                const QRectF rect(QPointF(snap(origin.x() + left), snap(origin.y() + top)),
                                  QPointF(snap(origin.x() + right), snap(origin.y() + top + face.ascent() + face.descent() + 4)));
                // Round only the outer ends of a wrapped inline box.
                QPainterPath path;
                path.addRoundedRect(rect.adjusted(from == start ? 0 : -3, 0, to == end ? 0 : 3, 0), 3, 3);
                painter.setClipRect(rect);
                painter.fillPath(path, code);
                painter.setClipping(false);
            }
        }
        painter.setRenderHint(QPainter::Antialiasing, false);
        const QColor border(Theme::isDark() ? "#485463" : "#e3e5e8");
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            const auto rect = document()->documentLayout()->blockBoundingRect(block);
            const auto height = block.layout()->lineCount() * style.lineHeight();
            if (style.hasProperty(CodeHeight)) {
                paintCodePanel(painter, QRectF(rect.topLeft(), QSizeF(rect.width(), style.doubleProperty(CodeHeight))),
                               style.lineHeight(), style.stringProperty(CodeLanguage), font());
            }
            if (style.hasProperty(TableGrid)) {
                const auto grid = style.property(TableGrid).toList();
                const auto width = grid.last().toDouble() + 1;
                const QColor rule(Theme::isDark() ? "#485463" : "#d8dce2");
                if (style.boolProperty(TableHeader)) {
                    painter.fillRect(QRectF(rect.topLeft(), QSizeF(width, height)), QColor(Theme::isDark() ? "#242c36" : "#f6f7f9"));
                }
                for (auto x : grid) painter.fillRect(QRectF(rect.x() + x.toDouble(), rect.y(), 1, height), rule);
                painter.fillRect(QRectF(rect.x(), rect.y(), width, 1), rule);
                painter.fillRect(QRectF(rect.x(), rect.y() + height, width, 1), rule);
            }
            if (style.hasProperty(FigureImage)) {
                const auto box = style.property(FigureRect).toRectF().translated(rect.topLeft());
                painter.drawImage(box, style.property(FigureImage).value<QImage>());
            }
            if (style.hasProperty(QuoteBorder)) {
                painter.fillRect(QRectF(rect.x() + style.leftMargin() - 20, rect.y(), 4, height), QColor(Theme::isDark() ? "#485463" : "#d8dce2"));
            }
            if (style.hasProperty(ListNumber)) {
                const int number = style.intProperty(ListNumber);
                const auto line = block.layout()->lineAt(0);
                const QPointF baseline(rect.x() + style.leftMargin(), rect.y() + line.y() + line.ascent());
                const auto color = palette().color(QPalette::Text);
                painter.setPen(color);
                if (number >= 0) {
                    const auto label = QString::number(number) + ". ";
                    painter.drawText(baseline - QPointF(QFontMetricsF(font()).horizontalAdvance(label), 0), label);
                } else {
                    painter.setRenderHint(QPainter::Antialiasing);
                    painter.setBrush(number == -1 ? QBrush(color) : Qt::NoBrush);
                    painter.setPen(number == -1 ? QPen(Qt::NoPen) : QPen(color, 1 / scale));
                    // Chromium leaves a seven-device-pixel gap in addition to the marker width.
                    const auto radius = font().pixelSize() * 3. / 16;
                    painter.drawEllipse(baseline - QPointF(3 * radius + 7 / scale, 2 * radius), radius, radius);
                    painter.setRenderHint(QPainter::Antialiasing, false);
                }
            }
            if (style.headingLevel() != 1 && style.headingLevel() != 2) continue;
            const auto bottom = rect.top() + height;
            painter.fillRect(QRectF(rect.x(), bottom + .25 * font().pixelSize() * 1.5, rect.width(), 1), border);
        }
        painter.end();
        QTextEdit::paintEvent(event);
    }

private:
    void reflow();
    QString source_;
    int layoutWidth_ = 0;
    bool layingOut_ = false;
};

// One selectable block per row preserves WebEngine's plain-text column and row separators.
static void layoutTable(QTextBlock first, const ParsedArticle &article, const ArticleNode &table) {
    const auto &markers = article.nodes.at(table.children.at(1)).children;
    QList<qreal> widths(markers.size(), 0);
    QList<QList<qreal>> rows;
    auto block = first;
    for (int i = 0; i < table.children.size() - 1; ++i, block = block.next()) {
        QList<qreal> row(markers.size(), 0);
        int column = 0;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            const QFontMetricsF metrics(fragment.charFormat().font());
            const auto parts = fragment.text().split('\t');
            for (int j = 0; j < parts.size(); ++j) {
                if (j) ++column;
                if (column >= markers.size()) qFatal("Tabs inside table cells are unsupported");
                row[column] += metrics.horizontalAdvance(parts.at(j));
                widths[column] = qMax(widths[column], row[column]);
            }
        }
        rows.append(row);
    }
    QVariantList grid{0};
    for (auto width : widths) grid.append(grid.last().toDouble() + width + 25);
    block = first;
    for (int i = 0; i < rows.size(); ++i, block = block.next()) {
        auto style = block.blockFormat();
        style.setProperty(TableGrid, grid);
        style.setProperty(TableHeader, i == 0);
        QList<QTextOption::Tab> tabs;
        for (int j = 0; j < markers.size(); ++j) {
            const auto marker = article.nodes.at(markers.at(j)).text.trimmed();
            const bool left = marker.startsWith(':');
            const bool right = marker.endsWith(':');
            const bool centered = (left && right) || (!left && !right && i == 0);
            const auto align = centered ? .5 : (right ? 1. : 0.);
            const auto x = grid.at(j).toDouble() + 13 + align * (widths[j] - rows[i][j]);
            if (!j) style.setLeftMargin(x);
            else tabs.append(QTextOption::Tab(x - style.leftMargin(), QTextOption::LeftTab));
        }
        style.setTabPositions(tabs);
        QTextCursor(block).setBlockFormat(style);
    }
}

static void insertCode(QTextCursor &cursor, const ArticleNode &node, int size, qreal scale) {
    if (!node.language.isEmpty() && node.language != "text") qFatal("Unverified code language");
    const auto header = 2.4 * size;
    // At 16 px Chromium combines the monospace pre and Liberation Mono baselines.
    const auto lineHeight = 1.6 * size + 2 / scale;
    auto code = node.text;
    if (code.endsWith('\n')) code.chop(1);
    auto block = cursor.blockFormat();
    block.setLineHeight(header, QTextBlockFormat::FixedHeight);
    block.setProperty(CodeLanguage, node.language);
    block.setProperty(CodeHeight, header + 32 + (1 + code.count('\n')) * lineHeight);
    block.setProperty(CodeControl, true);
    cursor.setBlockFormat(block);
    // The Web selection contains both controls, even when Prism covers the first button.
    QTextCharFormat control;
    control.setForeground(Qt::transparent);
    cursor.insertText(QCoreApplication::translate("Web", "复制"), control);
    QTextCharFormat format;
    format.setFontFamilies({"Liberation Mono", "Noto Sans CJK SC", "monospace"});
    format.setForeground(QColor(Theme::isDark() ? "#abb2bf" : "#383a42"));
    QTextBlockFormat line;
    line.setProperty(CodeLine, true);
    line.setTopMargin(16);
    line.setLeftMargin(16);
    line.setRightMargin(16);
    line.setLineHeight(lineHeight, QTextBlockFormat::FixedHeight);
    for (const auto &text : code.split('\n')) {
        cursor.insertBlock(line, format);
        cursor.insertText(text, format);
        line.setTopMargin(0);
    }
    if (!node.language.isEmpty()) {
        QTextBlockFormat footer;
        footer.setProperty(CodeControl, true);
        footer.setLineHeight(16, QTextBlockFormat::FixedHeight);
        cursor.insertBlock(footer, control);
        cursor.insertText("Copy", control);
    }
}

static void setArticle(ReadingView &view, const QString &source, int viewportWidth) {
    view.clear();
    view.decorations.clear();
    view.setFrameShape(QFrame::NoFrame);
    view.setReadOnly(true);
    auto palette = view.palette();
    palette.setColor(QPalette::Base, Theme::color("window"));
    palette.setColor(QPalette::Text, Theme::color("text"));
    view.setPalette(palette);
    QSettings settings;
    settings.beginGroup("reader");
    QFont font;
    font.setFamilies({settings.value("fontFamily", defaultUiFontFamily()).toString(), "Noto Color Emoji"});
    font.setPixelSize(settings.value("fontSize", 16).toInt());
    const auto spacing = settings.value("lineHeight", 1.75).toDouble();
    const int maxWidth = settings.value("contentWidth", 0).toInt();
    view.setFont(font);
    int padding = view.width() <= 500 ? 16 : 20;
    if (maxWidth > 0) padding = qMax(padding, (viewportWidth - maxWidth) / 2);
    view.document()->setDocumentMargin(0);
    auto cursor = view.textCursor();
    QTextFrameFormat frame;
    frame.setLeftMargin(padding);
    frame.setRightMargin(padding);
    frame.setBottomMargin(font.pixelSize() + (view.width() <= 500 ? 16 : 60));
    qreal previousMargin = 0;
    bool previousHeading = false;
    bool singleBreak = false;
    int previousList = -1;
    const auto article = parseArticleMarkdown(source);
    QHash<int, QTextBlock> tables;
    // The Linux WebEngine sample advances Noto Color Emoji by 20 px at 16 px body size.
    static const QRegularExpression pictograph(R"((?=\p{Extended_Pictographic})\X)");
    QList<QTextCharFormat> formats(article.nodes.size());
    QList<int> parents(article.nodes.size(), -1);
    for (int i = 0; i < article.nodes.size(); ++i) {
        const auto &node = article.nodes.at(i);
        auto format = formats.at(i);
        switch (node.type) {
        case CMARK_NODE_DOCUMENT:
        case CMARK_NODE_BLOCK_QUOTE:
        case CMARK_NODE_LIST:
        case CMARK_NODE_ITEM: break;
        case CMARK_NODE_LINK:
            format.setAnchor(true);
            format.setAnchorHref(node.url);
            format.setForeground(QColor(Theme::isDark() ? "#8cb4ff" : "#3567c7"));
            break;
        case CMARK_NODE_TABLE_ROW: {
            const auto &table = article.nodes.at(parents[i]);
            if (table.children.at(1) == i) {
                // The delimiter row supplies alignment only.
                while (!article.nodes.at(i).children.isEmpty()) i = article.nodes.at(i).children.last();
                continue;
            }
            if (node.children.size() != article.nodes.at(table.children.at(1)).children.size()) qFatal("Uneven table rows");
            if (table.children.first() == i) {
                format.setFontWeight(QFont::Bold);
                if (Theme::isDark()) format.setForeground(QColor("#e6edf3"));
            } else {
                QTextBlockFormat row;
                row.setLineHeight(cursor.blockFormat().lineHeight(), QTextBlockFormat::FixedHeight);
                cursor.insertBlock(row, format);
            }
            break;
        }
        case CMARK_NODE_TABLE_CELL:
            if (article.nodes.at(parents[i]).children.first() != i) cursor.insertText("\t", format);
            break;
        case CMARK_NODE_CODE_BLOCK:
        case CMARK_NODE_TABLE:
        case CMARK_NODE_HEADING:
        case CMARK_NODE_PARAGRAPH: {
            const bool heading = node.type == CMARK_NODE_HEADING;
            if (heading && node.level > 2) qFatal("Unsupported heading level");
            const auto size = font.pixelSize() * (heading ? 1.5 : 1.);
            QTextBlockFormat block;
            int list = -1;
            int depth = 0;
            for (int j = parents[i]; j >= 0; j = parents[j]) {
                const auto &ancestor = article.nodes.at(j);
                if (ancestor.type == CMARK_NODE_BLOCK_QUOTE) {
                    block.setProperty(QuoteBorder, true);
                    block.setLeftMargin(20);
                    block.setRightMargin(40);
                    format.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#656d76"));
                }
                if (ancestor.type == CMARK_NODE_ITEM) {
                    list = parents[j];
                    const auto &items = article.nodes.at(list);
                    if (!depth && ancestor.children.first() == i) {
                        const int index = items.children.indexOf(j);
                        block.setProperty(ListNumber, items.listStart < 0 ? -1 : items.listStart + index);
                    }
                    ++depth;
                }
            }
            if (depth && block.intProperty(ListNumber) < 0) block.setProperty(ListNumber, -depth);
            block.setLeftMargin(block.leftMargin() + depth * 40);
            const auto gap = list >= 0 && list == previousList ? 0 : qMax(previousMargin, size * (heading ? 1.2 : 1.));
            block.setLineHeight(size * (heading ? 1.35 : spacing), QTextBlockFormat::FixedHeight);
            if (heading) {
                block.setHeadingLevel(node.level);
                format.setProperty(QTextFormat::FontPixelSize, size);
                format.setFontWeight(QFont::Bold);
            }
            if (cursor.atStart()) {
                frame.setTopMargin(16 + gap);
                view.document()->rootFrame()->setFrameFormat(frame);
                cursor.setBlockFormat(block);
            } else {
                if (previousHeading) {
                    block.setTopMargin(gap + .25 * font.pixelSize() * 1.5 + 1);
                } else if (previousList >= 0 || singleBreak) {
                    block.setTopMargin(gap);
                } else {
                    // Paragraphs contribute a blank line to WebEngine plain-text selections.
                    QTextBlockFormat separator;
                    separator.setLineHeight(gap, QTextBlockFormat::FixedHeight);
                    cursor.insertBlock(separator);
                }
                cursor.insertBlock(block, format);
            }
            previousMargin = size * (heading ? .6 : 1.);
            previousHeading = heading;
            singleBreak = node.type == CMARK_NODE_TABLE;
            if (singleBreak) {
                block.setLineHeight(size * spacing + 13, QTextBlockFormat::FixedHeight);
                cursor.setBlockFormat(block);
                tables.insert(i, cursor.block());
                previousMargin += 1;
            } else if (node.type == CMARK_NODE_CODE_BLOCK) {
                insertCode(cursor, node, font.pixelSize(), view.devicePixelRatioF());
                singleBreak = true;
                if (node.language.isEmpty()) previousMargin += 16;
            }
            previousList = list;
            break;
        }
        case CMARK_NODE_IMAGE: {
            const auto &info = article.images.value(i);
            const QImage image(QUrl::fromPercentEncoding(node.url.toUtf8()));
            if (!info.figure || image.isNull()) qFatal("Expected a local figure");
            const qreal available = viewportWidth - 2 * padding;
            const qreal ratio = qreal(image.width()) / image.height();
            qreal width = info.width.toDouble();
            if (info.width.endsWith('%')) width = info.width.chopped(1).toDouble() * available / 100;
            if (info.width.isEmpty()) width = info.height.isEmpty() ? image.width() : info.height.toDouble() * ratio;
            width = qMin(width, available);
            const auto height = info.height.isEmpty() ? width / ratio : info.height.toDouble();
            // The Web selection includes the caption and a line break, without an object replacement character.
            auto block = cursor.blockFormat();
            block.setProperty(FigureImage, image);
            const auto lineHeight = font.pixelSize() * spacing;
            const QFontMetricsF metrics(font);
            // Inline images sit on the baseline. Reserve the descent in device pixels.
            const auto scale = view.devicePixelRatioF();
            const auto baseline = qFloor((lineHeight * scale + qRound(metrics.ascent() * scale)
                                          - qCeil(metrics.descent() * scale)) / 2) / scale;
            const auto offset = qMax(0., baseline - height);
            block.setProperty(FigureRect, QRectF(0, offset, width, height));
            block.setLineHeight(offset + height + lineHeight - baseline, QTextBlockFormat::FixedHeight);
            cursor.setBlockFormat(block);
            if (!info.label.isEmpty()) {
                QTextBlockFormat caption;
                caption.setLineHeight(font.pixelSize() * spacing, QTextBlockFormat::FixedHeight);
                caption.setAlignment(Qt::AlignHCenter);
                format.setForeground(QColor(Theme::isDark() ? "#aab6c4" : "#656d76"));
                cursor.insertBlock(caption, format);
                if (node.children.isEmpty()) cursor.insertText(info.label, format);
            }
            singleBreak = true;
            break;
        }
        case CMARK_NODE_STRONG: format.setFontWeight(QFont::Bold); break;
        case CMARK_NODE_CODE:
            padAfter(cursor);
            format.setFontFamilies({"Liberation Mono", "monospace"});
            format.setForeground(QColor(Theme::isDark() ? "#d05a6e" : "#cb1b45"));
            view.decorations.append({cursor.position(), cursor.position() + int(node.text.size()), {}});
            cursor.insertText(node.text, format);
            padAfter(cursor);
            break;
        case CMARK_NODE_TEXT: {
            if (format.isAnchor()) {
                view.decorations.append({cursor.position(), cursor.position() + int(node.text.size()), format.foreground().color()});
            }
            auto matches = pictograph.globalMatch(node.text);
            qsizetype start = 0;
            while (matches.hasNext()) {
                const auto match = matches.next();
                cursor.insertText(node.text.mid(start, match.capturedStart() - start), format);
                auto emoji = format;
                auto bitmap = font;
                bitmap.setPixelSize(qRound(font.pixelSize() * 1.25));
                emoji.setProperty(QTextFormat::FontPixelSize, bitmap.pixelSize());
                emoji.setFontLetterSpacingType(QFont::AbsoluteSpacing);
                emoji.setFontLetterSpacing(bitmap.pixelSize() - QFontMetricsF(bitmap).horizontalAdvance(match.captured()));
                cursor.insertText(match.captured(), emoji);
                start = match.capturedEnd();
            }
            cursor.insertText(node.text.mid(start), format);
            break;
        }
        default: qFatal("Unsupported reading node %d", node.type);
        }
        for (int child : node.children) {
            parents[child] = i;
            formats[child] = format;
        }
    }
    for (auto it = tables.cbegin(); it != tables.cend(); ++it) layoutTable(it.value(), article, article.nodes.at(it.key()));
}

// CSS centers the extra line spacing separately for each font on a shared baseline.
static qreal positionLines(const QTextBlock &block) {
    auto *layout = block.layout();
    const auto height = block.blockFormat().lineHeight();
    if (block.blockFormat().boolProperty(CodeLine)) {
        // Inline fallback glyphs share the primary monospace baseline.
        const QFontMetricsF metrics(block.charFormat().font());
        auto line = layout->lineAt(0);
        line.setPosition({line.x(), (height + metrics.ascent() - metrics.descent()) / 2 - line.ascent()});
        return 0;
    }
    // Collapsed table borders are centered on the cell edges.
    const qreal offset = block.blockFormat().hasProperty(TableGrid) ? .5 : 0;
    qreal y = offset;
    for (int i = 0; i < layout->lineCount(); ++i) {
        auto line = layout->lineAt(i);
        qreal above = 0;
        qreal below = 0;
        for (const auto &run : line.glyphRuns()) {
            const auto font = run.rawFont();
            const auto leading = (height - font.ascent() - font.descent()) / 2;
            above = qMax(above, font.ascent() + leading);
            below = qMax(below, font.descent() + leading);
        }
        line.setPosition({line.x(), y + above - line.ascent()});
        y += above + below;
    }
    return y - offset - layout->lineCount() * height;
}

void ReadingView::reflow() {
    QScopedValueRollback guard(layingOut_, true);
    const int anchor = textCursor().anchor();
    const int position = textCursor().position();
    const auto scale = devicePixelRatioF();
    // A vertical scrollbar can change the available width after the first layout.
    for (int pass = 0; pass < 2; ++pass) {
        layoutWidth_ = viewport()->width();
        setArticle(*this, source_, layoutWidth_);
        document()->documentLayout()->documentSize();
        for (auto block = document()->begin(); block.isValid(); block = block.next()) {
            if (block.text().isEmpty()) continue;
            const auto extra = qRound(positionLines(block) * scale) / scale;
            if (extra > 0 && block.next().isValid()) {
                auto next = block.next().blockFormat();
                next.setTopMargin(next.topMargin() + extra);
                QTextCursor(block.next()).setBlockFormat(next);
            }
        }
        if (viewport()->width() == layoutWidth_) break;
    }
    auto cursor = textCursor();
    cursor.setPosition(anchor);
    cursor.setPosition(position, QTextCursor::KeepAnchor);
    setTextCursor(cursor);
}

static QJsonObject nativeParagraph(const QString &source, int width, bool reflow) {
    ReadingView view;
    view.resize(width, 500);
    view.verticalScrollBar()->setStyleSheet("QScrollBar:vertical { width: 8px; }");
    view.show();
    view.setSource(source);
    if (!view.grab().save("reading.png")) qFatal("Cannot save native reading");
    QJsonArray resized;
    if (reflow) {
        for (int target : {width == 460 ? 900 : 460, width}) {
            auto selection = view.document()->find("English");
            const int end = selection.position();
            selection.setPosition(selection.block().position());
            selection.setPosition(end, QTextCursor::KeepAnchor);
            view.setTextCursor(selection);
            view.resize(target, view.height());
            waitForEvents(50);
            view.copy();
            resized.append(QApplication::clipboard()->text());
            QApplication::clipboard()->clear();
            view.moveCursor(QTextCursor::Start);
            if (!view.grab().save(QString("resize-%1.png").arg(target))) qFatal("Cannot save native resize");
        }
    }
    auto *bar = view.verticalScrollBar();
    const auto scroll = bar->maximum();
    if (scroll) {
        bar->setValue(scroll);
        if (!view.grab().save("bottom.png")) qFatal("Cannot capture native scroll");
    }
    QJsonArray lines;
    QStringList fonts;
    int missing = 0;
    for (auto block = view.document()->begin(); block.isValid(); block = block.next()) {
        if (block.text().isEmpty()) continue;
        for (int i = 0; i < block.layout()->lineCount(); ++i) {
            const auto line = block.layout()->lineAt(i);
            if (!block.blockFormat().boolProperty(CodeControl)) lines.append(block.text().mid(line.textStart(), line.textLength()).trimmed());
            for (const auto &run : line.glyphRuns()) {
                fonts.append(run.rawFont().familyName());
                missing += run.glyphIndexes().count(0);
            }
        }
    }
    QString codeSelection;
    for (auto block = view.document()->begin(); block.isValid(); block = block.next()) {
        if (!block.blockFormat().boolProperty(CodeLine)) continue;
        QTextCursor selection(block);
        while (block.next().blockFormat().boolProperty(CodeLine)) block = block.next();
        selection.setPosition(block.position() + block.text().size(), QTextCursor::KeepAnchor);
        view.setTextCursor(selection);
        view.copy();
        codeSelection = QApplication::clipboard()->text();
        break;
    }
    fonts.removeDuplicates();
    view.selectAll();
    view.copy();
    return {{"resized", resized}, {"codeSelection", codeSelection}, {"scroll", scroll}, {"lines", lines}, {"fonts", QJsonArray::fromStringList(fonts)}, {"missing", missing}, {"selected", view.textCursor().selection().toPlainText()}};
}

static QJsonObject webParagraph(const QString &source, int width, bool reflow) {
    MarkdownPreview view;
    view.resize(width, 500);
    view.show();
    render(view, source, "paragraph");
    auto &web = webView(view);
    waitForEvents(200);
    if (!view.grab().save("reading.png")) qFatal("Cannot save WebEngine reading");
    QJsonArray resized;
    if (reflow) {
        for (int target : {width == 460 ? 900 : 460, width}) {
            evaluate(web, R"JS((() => {
                const p = document.querySelector('#content article p');
                getSelection().setBaseAndExtent(p.firstChild, 0, p.querySelector('strong').firstChild, 7);
                return true;
            })())JS");
            view.resize(target, view.height());
            waitForEvents(200);
            web.page()->triggerAction(QWebEnginePage::Copy);
            for (int i = 0; i < 100 && QApplication::clipboard()->text().isEmpty(); ++i) waitForEvents(10);
            resized.append(QApplication::clipboard()->text());
            QApplication::clipboard()->clear();
            evaluate(web, "getSelection().removeAllRanges(); true");
            waitForEvents(100);
            if (!view.grab().save(QString("resize-%1.png").arg(target))) qFatal("Cannot save WebEngine resize");
        }
    }
    const auto code = evaluate(web, R"JS((() => {
        const code = document.querySelector('#content article pre code');
        if (!code) return false;
        getSelection().setBaseAndExtent(code.firstChild, 0, code.lastChild, code.lastChild.length - 1);
        return true;
    })())JS").toBool();
    QString codeSelection;
    if (code) {
        web.page()->triggerAction(QWebEnginePage::Copy);
        for (int i = 0; i < 100 && QApplication::clipboard()->text().isEmpty(); ++i) waitForEvents(10);
        codeSelection = QApplication::clipboard()->text();
        QApplication::clipboard()->clear();
    }
    const auto result = evaluate(web, R"JS((() => {
        const p = document.querySelector('#content article');
        const walker = document.createTreeWalker(p, NodeFilter.SHOW_TEXT);
        const range = new Range();
        const lines = [];
        const halfLine = parseFloat(getComputedStyle(p).lineHeight) / 2;
        let top, previousCell;
        while (walker.nextNode()) {
            const node = walker.currentNode;
            if (node.parentNode === p || node.parentElement.matches('table,thead,tbody,tr') || node.parentElement.closest('button')) continue;
            const cell = node.parentElement.closest('th,td');
            if (cell && cell.cellIndex && cell !== previousCell) lines[lines.length - 1] += '\t';
            previousCell = cell;
            for (let i = 0; i < node.length; ++i) {
                if (node.data[i] === '\n' && node.parentElement.closest('pre')) continue;
                range.setStart(node, i);
                range.setEnd(node, i + 1);
                const rect = range.getBoundingClientRect();
                if (!lines.length || rect.top > top + halfLine) {
                    lines.push('');
                    top = rect.top;
                }
                lines[lines.length - 1] += node.data[i];
            }
        }
        getSelection().selectAllChildren(p);
        return {blocks:[...p.querySelectorAll("p,figure,img,figcaption,th,td,button,pre")].map(el => {
            const r = el.getBoundingClientRect();
            return [el.tagName, r.x, r.y, r.width, r.height];
        }), lines: lines.map(line => line.trim()), selected: getSelection().toString()};
    })())JS");
    web.page()->triggerAction(QWebEnginePage::Copy);
    for (int i = 0; i < 100 && QApplication::clipboard()->text().isEmpty(); ++i) waitForEvents(10);
    auto data = QJsonObject::fromVariantMap(result.toMap());
    const auto scroll = evaluate(web, "getSelection().removeAllRanges(); window.scrollTo(0,document.documentElement.scrollHeight); window.scrollY").toDouble();
    data["resized"] = resized;
    data["codeSelection"] = codeSelection;
    data["scroll"] = scroll;
    if (scroll > 0) {
        waitForEvents(150);
        if (!view.grab().save("bottom.png")) qFatal("Cannot capture WebEngine scroll");
    }
    return data;
}

int probeReading(const QString &backend, const QString &theme, int width, const QString &sample) {
    const auto source = readFixture("source.md");
    QSettings settings;
    settings.setValue("Appearance/mode", theme);
    if (sample == "paragraphs") {
        settings.setValue("reader/fontFamily", "Noto Serif CJK SC");
        settings.setValue("reader/fontSize", 18);
        settings.setValue("reader/lineHeight", 1.6);
        settings.setValue("reader/contentWidth", 540);
    }
    if (sample == "images" || sample == "reading-article") {
        QImage image(640, 96, QImage::Format_RGB32);
        image.fill(QColor("#268754"));
        QPainter painter(&image);
        painter.fillRect(320, 0, 320, 96, QColor("#4658bb"));
        painter.end();
        if (!image.save("sample.png")) qFatal("Cannot save local image sample");
    }
    if (backend != "web" && backend != "native") qFatal("Unknown reading backend");
    const bool reflow = sample == "reading-article";
    auto result = backend == "web" ? webParagraph(source, width, reflow) : nativeParagraph(source, width, reflow);
    result["clipboard"] = QApplication::clipboard()->text();
    result["backend"] = backend;
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}
