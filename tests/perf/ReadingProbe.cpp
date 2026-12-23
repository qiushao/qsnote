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
#include <QRegularExpression>
#include <QSettings>
#include <QTextBlock>
#include <QTextEdit>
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

static void setParagraph(QTextEdit &view, const QString &source) {
    view.setFrameShape(QFrame::NoFrame);
    view.setReadOnly(true);
    auto palette = view.palette();
    palette.setColor(QPalette::Base, Theme::color("window"));
    palette.setColor(QPalette::Text, Theme::color("text"));
    view.setPalette(palette);
    QFont font;
    font.setFamilies({defaultUiFontFamily(), "Noto Color Emoji"});
    font.setPixelSize(16);
    view.setFont(font);
    const int padding = view.width() <= 500 ? 16 : 20;
    view.document()->setDocumentMargin(0);
    auto cursor = view.textCursor();
    QTextFrameFormat frame;
    frame.setLeftMargin(padding);
    frame.setRightMargin(padding);
    frame.setTopMargin(16 + font.pixelSize());
    view.document()->rootFrame()->setFrameFormat(frame);
    QTextBlockFormat paragraph;
    paragraph.setLineHeight(1.75 * font.pixelSize(), QTextBlockFormat::FixedHeight);
    cursor.setBlockFormat(paragraph);
    const auto article = parseArticleMarkdown(source);
    // The Linux WebEngine sample advances Noto Color Emoji by 20 px at 16 px body size.
    static const QRegularExpression pictograph(R"((?=\p{Extended_Pictographic})\X)");
    QList<QTextCharFormat> formats(article.nodes.size());
    for (int i = 0; i < article.nodes.size(); ++i) {
        const auto &node = article.nodes.at(i);
        auto format = formats.at(i);
        switch (node.type) {
        case CMARK_NODE_DOCUMENT:
        case CMARK_NODE_PARAGRAPH: break;
        case CMARK_NODE_STRONG: format.setFontWeight(QFont::Bold); break;
        case CMARK_NODE_CODE:
            padAfter(cursor);
            format.setFontFamilies({"Liberation Mono", "monospace"});
            format.setForeground(QColor(Theme::isDark() ? "#d05a6e" : "#cb1b45"));
            format.setBackground(QColor(Theme::isDark() ? "#282c34" : "#fcfaf2"));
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
                emoji.setProperty(QTextFormat::FontPixelSize, qRound(font.pixelSize() * 1.25));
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
static void positionLines(QTextDocument *document) {
    document->documentLayout()->documentSize();
    const auto block = document->firstBlock();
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
    QTextEdit view;
    view.resize(width, 200);
    setParagraph(view, source);
    view.show();
    positionLines(view.document());
    if (!view.grab().save("reading.png")) qFatal("Cannot save native reading");
    const auto block = view.document()->firstBlock();
    QJsonArray lines;
    QStringList fonts;
    int missing = 0;
    for (int i = 0; i < block.layout()->lineCount(); ++i) {
        const auto line = block.layout()->lineAt(i);
        lines.append(block.text().mid(line.textStart(), line.textLength()).trimmed());
        for (const auto &run : line.glyphRuns()) {
            fonts.append(run.rawFont().familyName());
            missing += run.glyphIndexes().count(0);
        }
    }
    fonts.removeDuplicates();
    view.selectAll();
    view.copy();
    return {{"lines", lines}, {"fonts", QJsonArray::fromStringList(fonts)}, {"missing", missing}, {"selected", view.textCursor().selectedText()}};
}

static QJsonObject webParagraph(const QString &source, int width) {
    MarkdownPreview view;
    view.resize(width, 200);
    view.show();
    render(view, source, "paragraph");
    auto &web = webView(view);
    waitForEvents(200);
    if (!view.grab().save("reading.png")) qFatal("Cannot save WebEngine reading");
    const auto result = evaluate(web, R"JS((() => {
        const p = document.querySelector('#content p');
        const walker = document.createTreeWalker(p, NodeFilter.SHOW_TEXT);
        const range = new Range();
        const lines = [];
        const halfLine = parseFloat(getComputedStyle(p).lineHeight) / 2;
        let top;
        while (walker.nextNode()) {
            const node = walker.currentNode;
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

int probeReading(const QString &backend, const QString &theme, int width) {
    const auto source = readFixture("source.md");
    QSettings().setValue("Appearance/mode", theme);
    if (backend != "web" && backend != "native") qFatal("Unknown reading backend");
    auto result = backend == "web" ? webParagraph(source, width) : nativeParagraph(source, width);
    result["clipboard"] = QApplication::clipboard()->text();
    result["backend"] = backend;
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}
