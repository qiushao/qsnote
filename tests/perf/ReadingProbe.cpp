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

class ReadingView : public QTextEdit {
public:
    QList<QPair<int, int>> inlineCode;

protected:
    void paintEvent(QPaintEvent *event) override {
        QPainter painter(viewport());
        painter.translate(0, -verticalScrollBar()->value());
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor code(Theme::isDark() ? "#282c34" : "#fcfaf2");
        const qreal scale = devicePixelRatioF();
        auto snap = [scale](qreal value) { return qRound(value * scale) / scale; };
        for (auto [start, end] : inlineCode) {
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
            const int level = block.blockFormat().headingLevel();
            if (level != 1 && level != 2) continue;
            const auto rect = document()->documentLayout()->blockBoundingRect(block);
            const auto bottom = rect.top() + block.lineCount() * block.blockFormat().lineHeight();
            painter.fillRect(QRectF(rect.x(), bottom + .25 * font().pixelSize() * 1.5, rect.width(), 1), border);
        }
        painter.end();
        QTextEdit::paintEvent(event);
    }
};

static void setArticle(ReadingView &view, const QString &source) {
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
    if (maxWidth > 0) padding = qMax(padding, (view.width() - maxWidth) / 2);
    view.document()->setDocumentMargin(0);
    auto cursor = view.textCursor();
    QTextFrameFormat frame;
    frame.setLeftMargin(padding);
    frame.setRightMargin(padding);
    qreal previousMargin = 0;
    bool previousHeading = false;
    const auto article = parseArticleMarkdown(source);
    // The Linux WebEngine sample advances Noto Color Emoji by 20 px at 16 px body size.
    static const QRegularExpression pictograph(R"((?=\p{Extended_Pictographic})\X)");
    QList<QTextCharFormat> formats(article.nodes.size());
    for (int i = 0; i < article.nodes.size(); ++i) {
        const auto &node = article.nodes.at(i);
        auto format = formats.at(i);
        switch (node.type) {
        case CMARK_NODE_DOCUMENT: break;
        case CMARK_NODE_HEADING:
        case CMARK_NODE_PARAGRAPH: {
            const bool heading = node.type == CMARK_NODE_HEADING;
            if (heading && node.level > 2) qFatal("Unsupported heading level");
            const auto size = font.pixelSize() * (heading ? 1.5 : 1.);
            const auto gap = qMax(previousMargin, size * (heading ? 1.2 : 1.));
            QTextBlockFormat block;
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
            break;
        }
        case CMARK_NODE_STRONG: format.setFontWeight(QFont::Bold); break;
        case CMARK_NODE_CODE:
            padAfter(cursor);
            format.setFontFamilies({"Liberation Mono", "monospace"});
            format.setForeground(QColor(Theme::isDark() ? "#d05a6e" : "#cb1b45"));
            view.inlineCode.append({cursor.position(), cursor.position() + int(node.text.size())});
            cursor.insertText(node.text, format);
            padAfter(cursor);
            break;
        case CMARK_NODE_TEXT: {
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
        for (int child : node.children) formats[child] = format;
    }
}

// CSS centers the extra line spacing separately for each font on a shared baseline.
static void positionLines(const QTextBlock &block) {
    auto *layout = block.layout();
    const auto height = block.blockFormat().lineHeight();
    qreal y = 0;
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
}

static QJsonObject nativeParagraph(const QString &source, int width) {
    ReadingView view;
    view.resize(width, 500);
    setArticle(view, source);
    view.show();
    view.document()->documentLayout()->documentSize();
    for (auto block = view.document()->begin(); block.isValid(); block = block.next()) {
        if (!block.text().isEmpty()) positionLines(block);
    }
    if (!view.grab().save("reading.png")) qFatal("Cannot save native reading");
    QJsonArray lines;
    QStringList fonts;
    int missing = 0;
    for (auto block = view.document()->begin(); block.isValid(); block = block.next()) {
        if (block.text().isEmpty()) continue;
        for (int i = 0; i < block.layout()->lineCount(); ++i) {
            const auto line = block.layout()->lineAt(i);
            lines.append(block.text().mid(line.textStart(), line.textLength()).trimmed());
            for (const auto &run : line.glyphRuns()) {
                fonts.append(run.rawFont().familyName());
                missing += run.glyphIndexes().count(0);
            }
        }
    }
    fonts.removeDuplicates();
    view.selectAll();
    view.copy();
    return {{"lines", lines}, {"fonts", QJsonArray::fromStringList(fonts)}, {"missing", missing}, {"selected", view.textCursor().selection().toPlainText()}};
}

static QJsonObject webParagraph(const QString &source, int width) {
    MarkdownPreview view;
    view.resize(width, 500);
    view.show();
    render(view, source, "paragraph");
    auto &web = webView(view);
    waitForEvents(200);
    if (!view.grab().save("reading.png")) qFatal("Cannot save WebEngine reading");
    const auto result = evaluate(web, R"JS((() => {
        const p = document.querySelector('#content article');
        const walker = document.createTreeWalker(p, NodeFilter.SHOW_TEXT);
        const range = new Range();
        const lines = [];
        const halfLine = parseFloat(getComputedStyle(p).lineHeight) / 2;
        let top;
        while (walker.nextNode()) {
            const node = walker.currentNode;
            if (node.parentNode === p) continue;
            for (let i = 0; i < node.length; ++i) {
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
        return {lines: lines.map(line => line.trim()), selected: getSelection().toString()};
    })())JS");
    web.page()->triggerAction(QWebEnginePage::Copy);
    for (int i = 0; i < 100 && QApplication::clipboard()->text().isEmpty(); ++i) waitForEvents(10);
    return QJsonObject::fromVariantMap(result.toMap());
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
    if (backend != "web" && backend != "native") qFatal("Unknown reading backend");
    auto result = backend == "web" ? webParagraph(source, width) : nativeParagraph(source, width);
    result["clipboard"] = QApplication::clipboard()->text();
    result["backend"] = backend;
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}
