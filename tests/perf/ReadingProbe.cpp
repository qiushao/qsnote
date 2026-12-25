#include "ui/MarkdownPreview.h"
#include "ui/ReadingView.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QTextBlock>
#include <QTextDocumentFragment>
#include <QWebEngineView>

QString readFixture(const QString &fileName);
QWebEngineView &webView(MarkdownPreview &preview);
QVariant evaluate(QWebEngineView &view, const QString &code);
double render(MarkdownPreview &view, const QString &text, const QString &id);
void waitForEvents(int ms);

static QJsonObject nativeParagraph(const QString &source, int width, bool reflow) {
    ReadingView view;
    view.resize(width, 500);
    view.show();
    view.setSource(source, QDir::currentPath());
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
    qApp->setProperty("nativeReading", false);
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
