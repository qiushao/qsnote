#include "EbookExporter.h"
#include <QAbstractTextDocumentLayout>
#include <QCoreApplication>
#include "ArticleRenderer.h"
#include "ui/Theme.h"
#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QtMath>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <cstring>
#include <miniz.h>

namespace {
// 电子书沿用阅读区样式表，配色与预览保持一致：主题底色、正文色以及深色模式下的代码块、
// 表格、链接配色都来自同一份资源。
QString bookStyle() {
    QString style = ArticleRenderer::stylesheet();
    QFile preview(":/web/preview.css");
    if (preview.open(QIODevice::ReadOnly)) {
        style += QString::fromUtf8(preview.readAll()).replace("@import url(\"article.css\");", QString());
    }
    // 预览由 setReaderStyle 注入这些变量，导出时在样式表末尾覆盖其缺省值。
    style += QStringLiteral(":root{--qsnote-surface:%1;--qsnote-foreground:%2;--qsnote-scrollbar:%3;--qsnote-scrollbar-hover:%4;}")
                     .arg(Theme::color("window").name(), Theme::color("text").name(),
                          Theme::color("scrollbar").name(), Theme::color("scrollbarHover").name());
    style += QStringLiteral(
        ".qsnote-article.qsnote-article.qsnote-article.qsnote-article.qsnote-article.qsnote-article{color:inherit;background:transparent;}"
        "body{margin:32px auto;padding:0 24px;max-width:900px;color:var(--qsnote-foreground);background:var(--qsnote-surface);}"
        ".chapter{page-break-before:always;}h1,h2,h3{page-break-after:avoid;}"
        // 目录链接跟随正文色，深浅模式下都清晰
        "nav ol{list-style:none;}nav a{color:inherit;}"
        "@media print{body{margin:0;max-width:none;padding:0;}pre,table,.diagram{break-inside:avoid;}}");
    return style;
}

QString page(const QString &title, const QString &body) {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
           "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" data-theme=\""
           + QString(Theme::isDark() ? "dark" : "light") + "\" lang=\"zh-CN\" xml:lang=\"zh-CN\">"
           "<head><meta charset=\"utf-8\"/><title>" + title.toHtmlEscaped() + "</title><style>" + bookStyle() + "</style></head><body>" + body + "</body></html>";
}

bool writeFile(const QString &path, const QByteArray &data, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush()) {
        *error = QCoreApplication::translate("EbookExporter", "无法写入 %1：%2").arg(path, file.errorString());
        return false;
    }
    return true;
}

struct Chapter {
    const Note *note;
    int depth;
    QString anchor;
    QString title;
};

QString contents(const QList<Chapter> &chapters, bool chm) {
    QString result;
    int depth = -1;
    for (const auto &chapter: chapters) {
        const bool child = depth < chapter.depth;
        while (depth < chapter.depth) {
            result += chm ? "<ul>" : "<ol>";
            ++depth;
        }
        while (depth > chapter.depth) {
            result += chm ? "</li></ul>" : "</li></ol>";
            --depth;
        }
        if (!child) result += "</li>";
        const auto target = "book.html#" + chapter.anchor;
        if (chm) {
            result += R"(<li><object type="text/sitemap"><param name="Name" value=")" + chapter.title.toHtmlEscaped()
                    + R"("><param name="Local" value=")" + target + "\"></object>";
        } else {
            result += "<li><a href=\"" + target + "\">" + chapter.title.toHtmlEscaped() + "</a>";
        }
    }
    while (depth-- >= 0) result += chm ? "</li></ul>" : "</li></ol>";
    return result;
}

// EPUB 2 NCX：xreader/Evince 等阅读器的侧边索引只认它。
QString ncx(const QString &title, const QString &uid, const QList<Chapter> &chapters) {
    int maxDepth = 0;
    for (const auto &chapter: chapters) maxDepth = qMax(maxDepth, chapter.depth + 1);
    QString result = R"(<?xml version="1.0" encoding="utf-8"?><ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1"><head><meta name="dtb:uid" content=")"
            + uid + R"("/><meta name="dtb:depth" content=")" + QString::number(maxDepth)
            + R"("/><meta name="dtb:totalPageCount" content="0"/><meta name="dtb:maxPageNumber" content="0"/></head><docTitle><text>)"
            + title.toHtmlEscaped() + "</text></docTitle><navMap>";
    int depth = -1;
    for (int i = 0; i < chapters.size(); ++i) {
        const auto &chapter = chapters[i];
        const bool child = depth < chapter.depth;
        while (depth < chapter.depth) ++depth;
        while (depth > chapter.depth) { result += "</navPoint>"; --depth; }
        if (!child) result += "</navPoint>";
        result += "<navPoint id=\"" + chapter.anchor + "\" playOrder=\"" + QString::number(i + 1) + "\"><navLabel><text>"
                + chapter.title.toHtmlEscaped() + "</text></navLabel><content src=\"book.xhtml#" + chapter.anchor + "\"/>";
    }
    while (depth-- >= 0) result += "</navPoint>";
    return result + "</navMap></ncx>";
}

QByteArray imageData(const QUrl &url, QString *error) {
    if (url.scheme() == "data") {
        const auto encoded = url.toString(QUrl::FullyEncoded).toLatin1();
        const auto comma = encoded.indexOf(',');
        return encoded.left(comma).endsWith(";base64") ? QByteArray::fromBase64(encoded.mid(comma + 1))
                                                       : QByteArray::fromPercentEncoding(encoded.mid(comma + 1));
    }
    if (url.isLocalFile()) {
        QFile file(url.toLocalFile());
        if (file.open(QIODevice::ReadOnly)) return file.readAll();
        *error = file.errorString();
        return {};
    }
    if (url.scheme() != "https" && url.scheme() != "http") {
        *error = QCoreApplication::translate("EbookExporter", "不支持的图片地址");
        return {};
    }
    QNetworkAccessManager network;
    QNetworkRequest request(url);
    request.setTransferTimeout(30000);
    auto *reply = network.get(request);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (reply->error() != QNetworkReply::NoError) {
        *error = reply->errorString();
        return {};
    }
    return reply->readAll();
}

QString qtPdfStyle(bool dark) {
    const QString bg = Theme::color("window").name();
    const QString fg = Theme::color("text").name();
    const QString linkColor = dark ? "#8cb4ff" : "#3567c7";
    const QString borderColor = dark ? "#485463" : "#d8dce2";
    const QString thBg = dark ? "#242c36" : "#f6f7f9";
    const QString quoteColor = dark ? "#aab6c4" : "#656d76";
    const QString codeBg = dark ? "#282c34" : "#fafafa";
    const QString codeFg = dark ? "#abb2bf" : "#383a42";
    const QString inlineCodeBg = dark ? "#282c34" : "#fcfaf2";
    const QString inlineCodeFg = dark ? "#d05a6e" : "#cb1b45";

    // Place TrueType Latin and CJK fonts ahead of CFF Noto Sans CJK so Qt 6.4 QFontSubset
    // writes standard CJK Unified Ideograph & ASCII digit ToUnicode CMaps.
    QString css = QStringLiteral(
        "body { font-family: \"Noto Sans\", \"Liberation Sans\", \"WenQuanYi Micro Hei\", \"WenQuanYi Zen Hei\", \"PingFang SC\", \"Microsoft YaHei UI\", \"Noto Sans CJK SC\", sans-serif; font-size: 16px; color: %1; background-color: %2; margin: 0; }"
        "h1 { font-size: 24px; font-weight: bold; margin-top: 20px; margin-bottom: 10px; page-break-after: avoid; }"
        "h2 { font-size: 20px; font-weight: bold; margin-top: 18px; margin-bottom: 8px; page-break-after: avoid; }"
        "h3 { font-size: 18px; font-weight: bold; margin-top: 16px; margin-bottom: 6px; page-break-after: avoid; }"
        "p { margin-top: 8px; margin-bottom: 8px; }"
        "a { color: %3; text-decoration: underline; }"
        ".toc a { color: %1; text-decoration: none; }"
        ".chapter { page-break-before: always; }"
        "pre { font-family: \"Liberation Mono\", Consolas, Menlo, \"WenQuanYi Zen Hei Mono\", monospace; font-size: 13px; background-color: %4; color: %5; margin: 0; white-space: pre-wrap; }"
        "code { font-family: \"Liberation Mono\", Consolas, Menlo, \"WenQuanYi Zen Hei Mono\", monospace; font-size: 14px; background-color: %6; color: %7; }"
        "pre code { background-color: %4; color: %5; font-size: 13px; }"
        "blockquote { margin-left: 16px; padding-left: 12px; color: %8; }"
        "table.data { border-collapse: collapse; margin-top: 10px; margin-bottom: 10px; border: 1px solid %9; }"
        "table.data th { background-color: %10; color: %1; font-weight: bold; border: 1px solid %9; padding: 6px 10px; }"
        "table.data td { border: 1px solid %9; padding: 6px 10px; }"
        "table.panel { border-collapse: collapse; margin-top: 10px; margin-bottom: 10px; border: none; }"
        "table.panel td { border: none; }"
        ".diagram { text-align: center; margin-top: 12px; margin-bottom: 12px; }"
        ".caption { text-align: center; color: %8; font-size: 14px; margin-top: 4px; margin-bottom: 12px; }"
        ".alert-title { font-weight: bold; margin-top: 0; margin-bottom: 4px; }"
        ".render-error { color: #b42318; white-space: pre-wrap; }")
                      .arg(fg, bg, linkColor, codeBg, codeFg, inlineCodeBg, inlineCodeFg, quoteColor, borderColor, thBg);

    if (dark) {
        css += QStringLiteral(
            ".comment,.prolog,.doctype,.cdata { color: #7f8794; }"
            ".punctuation { color: #abb2bf; }"
            ".property,.tag,.boolean,.number,.constant,.symbol,.deleted { color: #d19a66; }"
            ".selector,.attr-name,.string,.char,.builtin,.inserted { color: #98c379; }"
            ".operator,.entity,.url { color: #56b6c2; }"
            ".atrule,.attr-value,.keyword { color: #c678dd; }"
            ".function,.class-name { color: #61aeee; }"
            ".regex,.important,.variable { color: #e06c75; }");
    } else {
        css += QStringLiteral(
            ".comment,.prolog,.doctype,.cdata { color: #708090; }"
            ".punctuation { color: #999999; }"
            ".property,.tag,.boolean,.number,.constant,.symbol,.deleted { color: #990055; }"
            ".selector,.attr-name,.string,.char,.builtin,.inserted { color: #669900; }"
            ".operator,.entity,.url { color: #9a6e3a; }"
            ".atrule,.attr-value,.keyword { color: #0077aa; }"
            ".function,.class-name { color: #dd4a68; }"
            ".regex,.important,.variable { color: #ee9900; }");
    }
    return css;
}

QString prepareQtPdfHtml(const QString &title, const QString &body, qreal contentW, qreal contentH,
                         const QMap<QString, QImage> &images, bool dark) {
    // Protect <pre> blocks before QDomDocument parsing so Qt 6.4 QDomDocument does not strip
    // whitespace-only text nodes between highlighted <span class="token ..."> spans.
    QStringList preBlocks;
    QString protectedBody = body;
    static const QRegularExpression preRe(QStringLiteral("<pre\\b[^>]*>.*?</pre>"), QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression tokenRe(QStringLiteral("class=\"token ([^\"]+)\""));
    const QString codeBg = dark ? "#282c34" : "#fafafa";
    const QString codeFg = dark ? "#abb2bf" : "#383a42";
    const QString codeBorder = dark ? "#3b4048" : "#e5e7eb";
    qsizetype searchFrom = 0;
    while (true) {
        const auto m = preRe.match(protectedBody, searchFrom);
        if (!m.hasMatch()) break;
        QString block = m.captured(0);
        block.replace(tokenRe, QStringLiteral("class=\"\\1\""));
        // Wrap in a solid single-cell table so QTextDocument draws a continuous panel background.
        const QString wrapped = QStringLiteral(
            "<table class=\"panel\" width=\"100%\" cellspacing=\"0\" cellpadding=\"10\" style=\"border:1px solid %1;background-color:%2;\">"
            "<tr><td style=\"background-color:%2;color:%3;\">%4</td></tr></table>")
            .arg(codeBorder, codeBg, codeFg, block);
        const QString token = QStringLiteral("<div data-pre-slot=\"%1\"></div>").arg(preBlocks.size());
        preBlocks.append(wrapped);
        protectedBody.replace(m.capturedStart(), m.capturedLength(), token);
        searchFrom = m.capturedStart() + token.size();
    }

    QDomDocument doc;
    if (!doc.setContent("<div id=\"root\">" + protectedBody + "</div>", false)) return {};

    const QString borderColor = dark ? "#485463" : "#d8dce2";
    const QString thBg = dark ? "#242c36" : "#f6f7f9";
    const QString asideBg = dark ? "#25364e" : "#eef4ff";
    const QString asideAccent = dark ? "#5b8def" : "#3b6fd4";

    QList<QDomElement> queue{doc.documentElement()};
    for (qsizetype i = 0; i < queue.size(); ++i) {
        auto el = queue[i];
        for (auto child = el.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
            queue.append(child);
        }
    }

    for (auto &el : queue) {
        const auto tag = el.tagName();
        if (tag == "button" && el.attribute("class").contains("code-copy")) {
            el.parentNode().removeChild(el);
            continue;
        }
        if (tag == "article" || tag == "section" || tag == "header" || tag == "footer" || tag == "main") {
            el.setTagName("div");
        }
        if (tag == "figure") {
            el.setTagName("div");
            if (!el.attribute("class").contains("code-block")) el.setAttribute("align", "center");
        }
        if (tag == "figcaption") {
            el.setTagName("p");
            el.setAttribute("class", "caption");
            el.setAttribute("align", "center");
        }
        if (tag == "nav") {
            el.setTagName("div");
            el.setAttribute("class", "toc");
        }
        if (tag == "div" && el.attribute("class").contains("diagram")) {
            el.setTagName("p");
            el.setAttribute("class", "diagram");
            el.setAttribute("align", "center");
        }
        if (tag == "aside") {
            const auto cls = el.attribute("class");
            QString bg = asideBg;
            QString accent = asideAccent;
            if (!dark) {
                if (cls.contains("alert-note")) { bg = "#ddf4ff"; accent = "#0969da"; }
                else if (cls.contains("alert-tip")) { bg = "#dafbe1"; accent = "#1a7f37"; }
                else if (cls.contains("alert-important")) { bg = "#fbefff"; accent = "#8250df"; }
                else if (cls.contains("alert-warning")) { bg = "#fff8c5"; accent = "#9a6700"; }
                else if (cls.contains("alert-caution")) { bg = "#ffebe9"; accent = "#cf222e"; }
            }
            // Render callout as a continuous 2-column accent-bar table so QTextDocument fills seamlessly.
            auto tbl = doc.createElement("table");
            tbl.setAttribute("class", "panel");
            tbl.setAttribute("width", "100%");
            tbl.setAttribute("cellspacing", "0");
            tbl.setAttribute("cellpadding", "0");
            auto tr = doc.createElement("tr");
            auto bar = doc.createElement("td");
            bar.setAttribute("width", "4");
            bar.setAttribute("style", QStringLiteral("background-color:%1;").arg(accent));
            auto content = doc.createElement("td");
            content.setAttribute("style", QStringLiteral("background-color:%1;padding:10px 12px;").arg(bg));
            while (!el.firstChild().isNull()) content.appendChild(el.firstChild());
            tr.appendChild(bar);
            tr.appendChild(content);
            tbl.appendChild(tr);
            el.parentNode().replaceChild(tbl, el);
            continue;
        }
        if (tag == "table" && !el.attribute("class").contains("panel")) {
            el.setAttribute("class", "data");
            el.setAttribute("border", "1");
            el.setAttribute("cellspacing", "0");
            el.setAttribute("cellpadding", "6");
            el.setAttribute("style", QStringLiteral("border-collapse:collapse;border:1px solid %1;").arg(borderColor));
        }
        if (tag == "th") {
            el.setAttribute("style", QStringLiteral("background-color:%1;border:1px solid %2;padding:6px 10px;font-weight:bold;").arg(thBg, borderColor));
        }
        if (tag == "td" && el.parentNode().parentNode().toElement().attribute("class") != "panel") {
            el.setAttribute("style", QStringLiteral("border:1px solid %1;padding:6px 10px;").arg(borderColor));
        }
        if (tag == "img") {
            const auto src = el.attribute("src");
            qreal w = el.attribute("width").toDouble();
            qreal h = el.attribute("height").toDouble();
            if ((w <= 0 || h <= 0) && images.contains(src)) {
                const auto img = images.value(src);
                w = img.width();
                h = img.height();
            }
            if (w > 0 && h > 0) {
                const qreal maxW = contentW - 4.0;
                const qreal maxH = contentH - 40.0;
                qreal scale = 1.0;
                if (w > maxW) scale = qMin(scale, maxW / w);
                if (h > maxH) scale = qMin(scale, maxH / h);
                el.setAttribute("width", QString::number(qRound(w * scale)));
                el.setAttribute("height", QString::number(qRound(h * scale)));
                el.removeAttribute("style");
            }
            if (el.attribute("class").contains("math-display")) {
                auto p = doc.createElement("p");
                p.setAttribute("align", "center");
                el.parentNode().replaceChild(p, el);
                p.appendChild(el);
            }
        }
        // Convert id attributes into explicit <a name="..."> anchors recognized by QTextDocument.
        const auto id = el.attribute("id");
        if (!id.isEmpty() && id != "root") {
            if (tag == "a") {
                el.setAttribute("name", id);
                if (el.firstChild().isNull()) el.appendChild(doc.createTextNode(QString(QChar(0x200B))));
            } else {
                auto anchor = doc.createElement("a");
                anchor.setAttribute("name", id);
                anchor.appendChild(doc.createTextNode(QString(QChar(0x200B))));
                if (tag == "div" && el.attribute("class").contains("chapter")) {
                    auto h1 = el.firstChildElement("h1");
                    if (!h1.isNull()) h1.insertBefore(anchor, h1.firstChild());
                    else el.insertBefore(anchor, el.firstChild());
                } else {
                    el.insertBefore(anchor, el.firstChild());
                }
            }
        }
    }

    QString inner;
    for (auto child = doc.documentElement().firstChild(); !child.isNull(); child = child.nextSibling()) {
        QTextStream stream(&inner);
        child.save(stream, -1);
    }
    for (int i = 0; i < preBlocks.size(); ++i) {
        inner.replace(QStringLiteral("<div data-pre-slot=\"%1\"/>").arg(i), preBlocks.at(i));
        inner.replace(QStringLiteral("<div data-pre-slot=\"%1\"></div>").arg(i), preBlocks.at(i));
    }
    return "<!DOCTYPE html><html><head><meta charset=\"utf-8\"/><title>"
        + title.toHtmlEscaped() + "</title><style>" + qtPdfStyle(dark)
        + "</style></head><body>" + inner + "</body></html>";
}

struct PdfAnchorPos {
    int page = 0;
    double xPt = 0.0;
    double yPt = 0.0;
};

QHash<QString, PdfAnchorPos> collectAnchors(const QTextDocument &doc, qreal marginPx, qreal contentH,
                                            qreal pageH, qreal resolution) {
    QHash<QString, PdfAnchorPos> anchors;
    const double pxToPt = 72.0 / resolution;
    const double pageHeightPt = pageH * pxToPt;
    const auto *layout = doc.documentLayout();
    for (auto block = doc.begin(); block.isValid(); block = block.next()) {
        const QRectF br = layout->blockBoundingRect(block);
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto frag = it.fragment();
            if (!frag.isValid()) continue;
            const auto names = frag.charFormat().anchorNames();
            if (names.isEmpty()) continue;
            qreal yDoc = br.top();
            if (const auto *bl = block.layout()) {
                const auto line = bl->lineForTextPosition(frag.position() - block.position());
                if (line.isValid()) yDoc = br.top() + line.y();
            }
            const int pageIdx = qMax(0, static_cast<int>(std::floor(yDoc / contentH)));
            const double yOnPagePx = marginPx + (yDoc - pageIdx * contentH);
            const double xPt = (marginPx + br.left()) * pxToPt;
            const double yPt = qBound(0.0, pageHeightPt - yOnPagePx * pxToPt, pageHeightPt);
            for (const auto &name : names) {
                if (!anchors.contains(name)) anchors.insert(name, {pageIdx, xPt, yPt});
            }
        }
    }
    return anchors;
}

bool finalizeQtPdf(const QString &path, const QHash<QString, PdfAnchorPos> &anchors,
                   const QList<Chapter> &chapters, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) { *error = file.errorString(); return false; }
    const auto pdf = file.readAll();
    const QString unsupportedError = QCoreApplication::translate("EbookExporter", "无法为 PDF 添加书签：生成的 PDF 结构不受支持。");
    const auto start = QRegularExpression(R"(startxref\s+(\d+)\s+%%EOF\s*$)").match(QString::fromLatin1(pdf.right(120)));
    if (!start.hasMatch()) { *error = unsupportedError; return false; }
    const auto previousXref = start.captured(1).toLongLong();
    if (previousXref < 0 || previousXref >= pdf.size()) { *error = unsupportedError; return false; }
    const auto xref = QString::fromLatin1(pdf.mid(previousXref));
    const auto header = QRegularExpression(R"(^xref\s+0 (\d+)\s*\n)").match(xref);
    const auto trailer = QRegularExpression(R"(trailer\s*<<(.*?)>>\s*startxref)", QRegularExpression::DotMatchesEverythingOption).match(xref);
    if (!header.hasMatch() || !trailer.hasMatch()) { *error = unsupportedError; return false; }
    auto trailerFields = trailer.captured(1);
    const QRegularExpression sizePattern(R"(/Size\s+(\d+)\b)");
    const QRegularExpression rootPattern(R"(/Root\s+(\d+)\s+0\s+R\b)");
    const auto sizeMatch = sizePattern.match(trailerFields);
    const auto rootMatch = rootPattern.match(trailerFields);
    if (!sizeMatch.hasMatch() || !rootMatch.hasMatch() || trailerFields.contains("/Encrypt")) {
        *error = unsupportedError;
        return false;
    }
    const int firstId = sizeMatch.captured(1).toInt();
    const int rootId = rootMatch.captured(1).toInt();
    const auto entries = xref.mid(header.capturedEnd(), trailer.capturedStart() - header.capturedEnd()).trimmed().split('\n');
    if (firstId != header.captured(1).toInt() || entries.size() != firstId || rootId <= 0 || rootId >= firstId) {
        *error = unsupportedError;
        return false;
    }
    const auto rootEntry = QRegularExpression(R"(^(\d{10}) 00000 n\s*$)").match(entries[rootId]);
    if (!rootEntry.hasMatch()) { *error = unsupportedError; return false; }
    const auto rootOffset = rootEntry.captured(1).toLongLong();
    if (rootOffset < 0 || rootOffset >= previousXref) { *error = unsupportedError; return false; }
    const auto rootEnd = pdf.indexOf("endobj", rootOffset);
    if (rootEnd < 0 || rootEnd >= previousXref) { *error = unsupportedError; return false; }
    const auto catalogObject = pdf.mid(rootOffset, rootEnd - rootOffset).trimmed();
    if (!catalogObject.startsWith(QByteArray::number(rootId) + " 0 obj") || !catalogObject.endsWith(">>")) {
        *error = unsupportedError;
        return false;
    }
    auto catalog = catalogObject.mid(catalogObject.indexOf("<<"));
    if (!catalog.contains("/Type /Catalog") || catalog.contains("/Outlines") || catalog.contains("/PageMode")) {
        *error = unsupportedError;
        return false;
    }

    // Parse page object IDs from /Pages /Kids [...] array.
    QList<int> pageObjIds;
    const auto latinPdf = QString::fromLatin1(pdf);
    const auto pagesMatch = QRegularExpression(R"(/Type\s*/Pages\b.*?/Kids\s*\[(.*?)\])", QRegularExpression::DotMatchesEverythingOption)
                                .match(latinPdf);
    if (!pagesMatch.hasMatch()) { *error = unsupportedError; return false; }
    auto kidIt = QRegularExpression(R"((\d+)\s+0\s+R)").globalMatch(pagesMatch.captured(1));
    while (kidIt.hasNext()) pageObjIds.append(kidIt.next().captured(1).toInt());
    if (pageObjIds.isEmpty()) { *error = unsupportedError; return false; }

    auto destArrayFor = [&](const QString &anchorName) -> QByteArray {
        const auto it = anchors.constFind(anchorName);
        if (it != anchors.cend() && it->page >= 0 && it->page < pageObjIds.size()) {
            return QStringLiteral("[%1 0 R /XYZ %2 %3 null]")
                .arg(pageObjIds.at(it->page))
                .arg(it->xPt, 0, 'f', 2)
                .arg(it->yPt, 0, 'f', 2)
                .toLatin1();
        }
        return QStringLiteral("[%1 0 R /XYZ 42.52 799.37 null]").arg(pageObjIds.first()).toLatin1();
    };

    // 1. Rewrite internal /Subtype /Link annotations (/URI (#anchor)) to real PDF /GoTo actions.
    static const QRegularExpression linkRe(
        R"((\d+)\s+0\s+obj\s*<<\s*/Type\s*/Annot\s*/Subtype\s*/Link\s*/Rect\s*\[([^\]]+)\]\s*/Border\s*\[([^\]]+)\]\s*/A\s*<<\s*/Type\s*/Action\s*/S\s*/URI\s*/URI\s*\(#([^)]+)\)\s*>>\s*>>\s*endobj)",
        QRegularExpression::DotMatchesEverythingOption);
    QList<QPair<int, QByteArray>> modified;
    auto matchIt = linkRe.globalMatch(latinPdf);
    while (matchIt.hasNext()) {
        const auto m = matchIt.next();
        const int objId = m.captured(1).toInt();
        const QString anchorName = m.captured(4);
        if (!anchors.contains(anchorName)) continue;
        const QByteArray dict = "<<\n/Type /Annot\n/Subtype /Link\n/Rect [" + m.captured(2).toLatin1()
            + "]\n/Border [" + m.captured(3).toLatin1()
            + "]\n/A <<\n/Type /Action\n/S /GoTo\n/D " + destArrayFor(anchorName) + "\n>>\n>>";
        modified.append({objId, dict});
    }

    // 2. Build multi-level /Outlines tree pointing directly to actual page + XYZ coordinates.
    QList<QByteArray> appended;
    if (!chapters.isEmpty()) {
        const int outlineId = firstId;
        auto ref = [](int id) { return QByteArray::number(id) + " 0 R"; };
        QList<QList<int>> children(chapters.size() + 1);
        QList<int> parents{0};
        for (int i = 0; i < chapters.size(); ++i) {
            while (parents.size() > chapters[i].depth + 1) parents.removeLast();
            children[parents.last()].append(i + 1);
            parents.append(i + 1);
        }
        catalog.chop(2);
        modified.append({rootId, catalog + "\n/Outlines " + ref(outlineId) + "\n/PageMode /UseOutlines\n>>"});
        appended.append("<< /Type /Outlines\n/Count " + QByteArray::number(chapters.size())
                        + "\n/First " + ref(outlineId + children[0].first())
                        + "\n/Last " + ref(outlineId + children[0].last()) + "\n>>");
        for (const auto &chapter : chapters) {
            QByteArray title = QByteArray::fromHex("feff");
            for (const auto character : chapter.title) {
                title.append(char(character.unicode() >> 8));
                title.append(char(character.unicode() & 0xff));
            }
            appended.append("<< /Title <" + title.toHex() + ">\n/Dest " + destArrayFor(chapter.anchor));
        }
        for (int parent = 0; parent < children.size(); ++parent) {
            const auto &siblings = children[parent];
            for (int i = 0; i < siblings.size(); ++i) {
                const int child = siblings[i];
                auto &object = appended[child];
                object += "\n/Parent " + ref(outlineId + parent);
                if (i > 0) object += "\n/Prev " + ref(outlineId + siblings[i - 1]);
                if (i + 1 < siblings.size()) object += "\n/Next " + ref(outlineId + siblings[i + 1]);
                if (!children[child].isEmpty()) {
                    int end = child;
                    while (end < chapters.size() && chapters[end].depth > chapters[child - 1].depth) ++end;
                    object += "\n/First " + ref(outlineId + children[child].first())
                            + "\n/Last " + ref(outlineId + children[child].last())
                            + "\n/Count " + QByteArray::number(end - child);
                }
                object += "\n>>";
            }
        }
    }

    if (modified.isEmpty() && appended.isEmpty()) return true;

    std::sort(modified.begin(), modified.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });

    QByteArray update = "\n";
    QByteArray xrefSections = "xref\n0 1\n0000000000 65535 f \n";
    for (const auto &[objId, dict] : modified) {
        const auto offset = pdf.size() + update.size();
        xrefSections += QByteArray::number(objId) + " 1\n"
            + QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
        update += QByteArray::number(objId) + " 0 obj\n" + dict + "\nendobj\n";
    }
    if (!appended.isEmpty()) {
        QByteArray offsets;
        for (int i = 0; i < appended.size(); ++i) {
            const auto offset = pdf.size() + update.size();
            offsets += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
            update += QByteArray::number(firstId + i) + " 0 obj\n" + appended[i] + "\nendobj\n";
        }
        xrefSections += QByteArray::number(firstId) + " " + QByteArray::number(appended.size()) + "\n" + offsets;
    }

    const auto newXref = pdf.size() + update.size();
    trailerFields.replace(sizePattern, "/Size " + QString::number(firstId + appended.size()));
    update += xrefSections + "trailer\n<<" + trailerFields.toLatin1()
        + "\n/Prev " + QByteArray::number(previousXref)
        + "\n>>\nstartxref\n" + QByteArray::number(newXref) + "\n%%EOF\n";
    file.seek(pdf.size());
    if (file.write(update) != update.size() || !file.flush()) {
        *error = QCoreApplication::translate("EbookExporter", "无法写入 PDF 书签：") + file.errorString();
        return false;
    }
    error->clear();
    return true;
}

bool printPdfQt(const QString &title, const QString &body, const QMap<QString, QByteArray> &assets,
                const QList<Chapter> &chapters, const QString &pdfPath, QString *error) {
    QPdfWriter writer(pdfPath);
    writer.setTitle(title);
    writer.setCreator("QSNote");
    writer.setResolution(96);
    QPageLayout layout(QPageSize(QPageSize::A4), QPageLayout::Portrait, QMarginsF(15, 15, 15, 15), QPageLayout::Millimeter);
    layout.setMode(QPageLayout::FullPageMode);
    if (!writer.setPageLayout(layout)) {
        *error = QCoreApplication::translate("EbookExporter", "PDF 生成失败或超时。");
        return false;
    }

    const qreal marginPx = 15.0 * writer.resolution() / 25.4;
    const qreal pageW = writer.width();
    const qreal pageH = writer.height();
    const qreal contentW = pageW - 2.0 * marginPx;
    const qreal contentH = pageH - 2.0 * marginPx;

    auto decodeAssetImage = [](const QByteArray &bytes) -> QImage {
        const auto prefix = bytes.left(256).trimmed();
        if (prefix.startsWith("<svg") || (prefix.startsWith("<?xml") && prefix.contains("<svg"))) {
            QSvgRenderer renderer(bytes);
            if (renderer.isValid()) {
                const QSize def = renderer.defaultSize();
                const QSizeF vb = renderer.viewBoxF().size();
                const QSizeF nat = (def.width() > 0 && def.height() > 0) ? QSizeF(def) : vb;
                if (nat.width() > 0 && nat.height() > 0) {
                    const QSize px(qMax(1, qCeil(nat.width() * 2.0)), qMax(1, qCeil(nat.height() * 2.0)));
                    QImage img(px, QImage::Format_ARGB32_Premultiplied);
                    img.fill(Qt::transparent);
                    QPainter p(&img);
                    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
                    renderer.render(&p, QRectF(QPointF(0, 0), QSizeF(px)));
                    p.end();
                    img.setDevicePixelRatio(2.0);
                    return img;
                }
            }
        }
        return QImage::fromData(bytes);
    };

    QMap<QString, QImage> decodedImages;
    for (auto it = assets.cbegin(); it != assets.cend(); ++it) {
        const auto img = decodeAssetImage(it.value());
        if (!img.isNull()) decodedImages.insert(it.key(), img);
    }

    const bool dark = Theme::isDark();
    const QString qtHtml = prepareQtPdfHtml(title, body, contentW, contentH, decodedImages, dark);
    if (qtHtml.isEmpty()) {
        *error = QCoreApplication::translate("EbookExporter", "PDF 生成失败或超时。");
        return false;
    }

    QTextDocument doc;
    QFont defaultFont("Noto Sans");
    defaultFont.setFamilies({"Noto Sans", "Liberation Sans", "WenQuanYi Micro Hei", "WenQuanYi Zen Hei", "PingFang SC", "Microsoft YaHei UI", "Noto Sans CJK SC"});
    defaultFont.setPixelSize(16);
    doc.setDefaultFont(defaultFont);
    doc.setDocumentMargin(0);
    for (auto it = decodedImages.cbegin(); it != decodedImages.cend(); ++it) {
        doc.addResource(QTextDocument::ImageResource, QUrl(it.key()), it.value());
    }
    doc.setHtml(qtHtml);
    doc.setPageSize(QSizeF(contentW, contentH));

    const auto anchors = collectAnchors(doc, marginPx, contentH, pageH, writer.resolution());

    QPainter painter(&writer);
    if (!painter.isActive()) {
        *error = QCoreApplication::translate("EbookExporter", "PDF 生成失败或超时。");
        return false;
    }
    const QColor surface = Theme::color("window");
    const QColor foreground = Theme::color("text");
    const int pages = qMax(1, doc.pageCount());
    for (int p = 0; p < pages; ++p) {
        if (p > 0 && !writer.newPage()) {
            *error = QCoreApplication::translate("EbookExporter", "PDF 生成失败或超时。");
            return false;
        }
        painter.fillRect(QRectF(0, 0, pageW, pageH), surface);
        painter.save();
        painter.translate(marginPx, marginPx - p * contentH);
        const QRectF clip(0, p * contentH, contentW, contentH);
        painter.setClipRect(clip);
        QAbstractTextDocumentLayout::PaintContext ctx;
        ctx.palette.setColor(QPalette::Text, foreground);
        ctx.clip = clip;
        doc.documentLayout()->draw(&painter, ctx);
        painter.restore();
    }
    painter.end();
    return finalizeQtPdf(pdfPath, anchors, chapters, error);
}
}// namespace

QString EbookExporter::chmCompiler() {
    auto compiler = QStandardPaths::findExecutable("chmcmd");
#ifdef Q_OS_WIN
    if (compiler.isEmpty()) compiler = QStandardPaths::findExecutable("hhc");
#endif
    return compiler;
}

QString EbookExporter::exportBook(const Notebook &book, const QString &noteId, Format format,
                                  const QString &directory, QString *error, const ProgressCallback &progress) {
    error->clear();
    if (!QFileInfo(directory).isDir()) {
        *error = QCoreApplication::translate("EbookExporter", "请选择已有的保存目录。");
        return {};
    }
    if (format == Format::Chm && EbookExporter::chmCompiler().isEmpty()) {
        *error = QCoreApplication::translate("EbookExporter", "CHM 导出需要 chmcmd（Free Pascal 的 fp-utils）；Windows 也可安装 HTML Help Workshop 并将 hhc 加入 PATH。");
        return {};
    }
    QList<Chapter> chapters;
    if (!noteId.isEmpty()) {
        for (const auto &note: book.notes) {
            if (note.id == noteId && !note.folder && note.kind == Note::Kind::Markdown) chapters.append({&note, 0, "chapter-1"});
        }
    } else {
        QHash<QString, QList<const Note *>> children;
        for (const auto &note: book.notes) children[note.parentId].append(&note);
        QList<QPair<const Note *, int>> pending{{nullptr, -1}};
        QSet<QString> visited;
        while (!pending.isEmpty()) {
            const auto entry = pending.takeLast();
            const auto *note = entry.first;
            if (note) {
                if (note->id.isEmpty() || visited.contains(note->id)) continue;
                visited.insert(note->id);
                if (note->folder || note->kind == Note::Kind::Markdown) chapters.append({note, entry.second, "chapter-" + QString::number(chapters.size() + 1)});
            }
            const auto siblings = children.value(note ? note->id : QString());
            for (auto it = siblings.crbegin(); it != siblings.crend(); ++it) pending.append({*it, entry.second + 1});
        }
        if (visited.size() != book.notes.size()) {
            *error = QCoreApplication::translate("EbookExporter", "章节目录包含无效的父章节或循环，请先修复目录。");
            return {};
        }
    }
    if (book.type == "normal") {
        QSet<QString> included;
        // Children precede their parents in reverse traversal, so keep only
        // Markdown documents and the directories needed to reach them.
        for (auto it = chapters.crbegin(); it != chapters.crend(); ++it) {
            if (it->note->folder && !included.contains(it->note->id)) continue;
            included.insert(it->note->id);
            included.insert(it->note->parentId);
        }
        chapters.removeIf([&](const Chapter &chapter) { return !included.contains(chapter.note->id); });
    }
    if (chapters.isEmpty()) {
        *error = noteId.isEmpty() ? QCoreApplication::translate("EbookExporter", "电子书中没有可导出的章节。") : QCoreApplication::translate("EbookExporter", "请选择当前电子书中的文档。");
        return {};
    }
    const auto titles = NotebookStore::chapterTitles(book);
    for (auto &chapter: chapters) chapter.title = titles.value(chapter.note->id);
    const auto title = noteId.isEmpty() ? book.name : chapters.first().note->title;
    QTemporaryDir staging;
    if (!staging.isValid()) { *error = QCoreApplication::translate("EbookExporter", "无法创建导出临时目录。"); return {}; }
    QMap<QString, QString> chapterPaths;
    for (const auto &chapter: chapters) {
        if (!chapter.note->path.isEmpty()) chapterPaths[QDir::cleanPath(QDir(book.path).absoluteFilePath(chapter.note->path))] = chapter.anchor;
    }
    QMap<QString, QByteArray> assets;
    QMap<QString, QString> imagePaths;
    ArticleRenderer renderer(book.path, "notebooks", Theme::color("text").name());
    QList<Chapter> navigation;
    QString body;
    const int total = int(chapters.size()) + 1;
    int completed = 0;
    for (const auto &chapter: chapters) {
        auto note = *chapter.note;
        if (progress) progress(completed, total, QCoreApplication::translate("EbookExporter", "正在处理章节（%1/%2）…\n%3").arg(completed + 1).arg(chapters.size()).arg(note.path.isEmpty() ? note.title : note.path));
        const auto source = QDir(book.path).absoluteFilePath(note.path.isEmpty() ? "document.md" : note.path);
        if (!note.folder && !note.contentLoaded && book.type == "ebook" && !NotebookStore::readIndexedFile(note, source, error)) return {};
        const auto base = QUrl::fromLocalFile(source);
        QDomDocument document;
        if (!renderer.render(note.folder ? QString() : note.content, note.id, QFileInfo(source).absolutePath(), document, error)) {
            *error = QCoreApplication::translate("EbookExporter", "无法渲染章节（%1）：%2").arg(note.title, *error);
            return {};
        }
        const auto elements = ArticleRenderer::elements(document);
        QList<int> headingLevels;
        for (auto node: elements) {
            if (node.hasAttribute("id")) node.setAttribute("id", chapter.anchor + "-" + node.attribute("id"));
            const auto tag = node.tagName();
            if (!noteId.isEmpty() && tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6') {
                const int level = tag[1].digitValue();
                while (!headingLevels.isEmpty() && headingLevels.last() >= level) headingLevels.removeLast();
                const auto anchor = "outline-" + QString::number(navigation.size() + 1);
                navigation.append({chapter.note, int(headingLevels.size()), anchor, node.text().trimmed()});
                headingLevels.append(level);
                // ASCII aliases also work as PDF destinations; keep existing heading links intact.
                auto target = document.createElement("a");
                target.setAttribute("id", anchor);
                node.insertBefore(target, node.firstChild());
            }
            const bool imageNode = node.tagName() == "img";
            if (!imageNode && node.tagName() != "a") continue;
            const auto attribute = imageNode ? "src" : "href";
            if (!node.hasAttribute(attribute)) continue;
            const QUrl original(node.attribute(attribute));
            const auto resolved = base.resolved(original);
            QString replacement;
            if (imageNode) {
                const auto key = resolved.toString();
                if (!imagePaths.contains(key)) {
                    QString imageError;
                    const auto bytes = imageData(resolved, &imageError);
                    QImage image;
                    const auto prefix = bytes.left(256).trimmed();
                    if (prefix.startsWith("<svg") || (prefix.startsWith("<?xml") && prefix.contains("<svg"))) {
                        QSvgRenderer renderer(bytes);
                        if (renderer.isValid()) {
                            const QSize def = renderer.defaultSize();
                            const QSizeF vb = renderer.viewBoxF().size();
                            const QSizeF nat = (def.width() > 0 && def.height() > 0) ? QSizeF(def) : vb;
                            if (nat.width() > 0 && nat.height() > 0) {
                                const QSize px(qMax(1, qCeil(nat.width() * 2.0)), qMax(1, qCeil(nat.height() * 2.0)));
                                image = QImage(px, QImage::Format_ARGB32_Premultiplied);
                                image.fill(Qt::transparent);
                                QPainter p(&image);
                                p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
                                renderer.render(&p, QRectF(QPointF(0, 0), QSizeF(px)));
                                p.end();
                            }
                        }
                    }
                    if (image.isNull()) image = QImage::fromData(bytes);
                    if (image.isNull()) {
                        qWarning().noquote() << QCoreApplication::translate("EbookExporter", "无法读取图片 %1（%2）：%3").arg(original.toString(), note.title, imageError);
                        imagePaths[key] = QString();
                    } else {
                        QByteArray png;
                        QBuffer buffer(&png);
                        buffer.open(QIODevice::WriteOnly);
                        image.save(&buffer, "PNG");
                        const auto name = "image-" + QString::number(assets.size() + 1) + ".png";
                        assets[name] = png;
                        imagePaths[key] = name;
                    }
                }
                replacement = imagePaths[key];
                if (replacement.isEmpty()) {
                    node.parentNode().replaceChild(document.createTextNode(node.attribute("alt")), node);
                    continue;
                }
            } else if (resolved.isLocalFile()) {
                const auto target = chapterPaths.value(QDir::cleanPath(resolved.toLocalFile()));
                if (original.path().isEmpty() && original.hasFragment()) replacement = "#" + chapter.anchor + "-" + original.fragment(QUrl::FullyEncoded);
                else if (!target.isEmpty()) replacement = "#" + target + (original.hasFragment() ? "-" + original.fragment(QUrl::FullyEncoded) : QString());
                else node.removeAttribute("href");
            }
            if (!replacement.isEmpty()) node.setAttribute(attribute, replacement);
        }
        body += R"(<div class="chapter" id=")" + chapter.anchor + "\"><h1>" + chapter.title.toHtmlEscaped() + "</h1>" + ArticleRenderer::html(document) + "</div>";
        ++completed;
    }
    const bool numberedPdf = format == Format::Pdf && navigation.isEmpty() && book.type == "ebook" && book.config["autoNumberChapters"].toBool();
    if (navigation.isEmpty()) navigation = chapters;
    QString tocBody;
    if (numberedPdf) {
        // Qt adds its own list markers even when the chapter titles already include numbers.
        for (const auto &chapter: navigation) {
            tocBody += QStringLiteral("<p style=\"margin-left:%1px\"><a href=\"#%2\">%3</a></p>")
                           .arg(chapter.depth * 24).arg(chapter.anchor, chapter.title.toHtmlEscaped());
        }
    } else {
        tocBody = contents(navigation, false);
        tocBody.replace("book.html#", "#");
    }
    body.prepend("<nav epub:type=\"toc\"><h2>目录</h2>" + tocBody + "</nav>");
    auto html = page(title, body);
    QString extension;
    switch (format) {
    case Format::Epub: extension = "epub"; break;
    case Format::Pdf: extension = "pdf"; break;
    case Format::Chm: extension = "chm"; break;
    case Format::Html: extension = "html"; break;
    }
    if (progress) progress(completed, total, QCoreApplication::translate("EbookExporter", "正在生成 %1 文件…").arg(extension.toUpper()));
    const auto output = staging.filePath("output." + extension);
    if (format == Format::Html) {
        for (auto it = assets.cbegin(); it != assets.cend(); ++it) html.replace("src=\"" + it.key() + "\"", "src=\"data:image/png;base64," + QString::fromLatin1(it.value().toBase64()) + "\"");
        if (!writeFile(output, html.toUtf8(), error)) return {};
    } else if (format == Format::Epub) {
        QFile file(output);
        mz_zip_archive zip{};
        zip.m_pIO_opaque = &file;
        zip.m_pWrite = [](void *opaque, mz_uint64 offset, const void *buffer, size_t size) -> size_t {
            auto *out = static_cast<QFile *>(opaque);
            const auto pos = static_cast<qint64>(offset);
            if (out->pos() != pos && !out->seek(pos)) return 0;
            const auto length = static_cast<qint64>(size);
            return out->write(static_cast<const char *>(buffer), length) == length ? size : 0;
        };
        bool ok = file.open(QIODevice::WriteOnly) && mz_zip_writer_init(&zip, 0);
        // Backfill local sizes and CRC, including for readers that inspect only the first header.
        const auto addFile = [&](const QByteArray &name, QByteArray bytes, mz_uint level = MZ_DEFAULT_LEVEL) {
            if (!ok) return;
            const auto read = [](void *opaque, mz_uint64 offset, void *buffer, size_t size) -> size_t {
                const auto *data = static_cast<const QByteArray *>(opaque);
                const auto length = std::min(size, static_cast<size_t>(data->size()) - static_cast<size_t>(offset));
                std::memcpy(buffer, data->constData() + offset, length);
                return length;
            };
            ok = mz_zip_writer_add_read_buf_callback(&zip, name.constData(), read, &bytes, bytes.size(),
                                                     nullptr, nullptr, 0, level | MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE,
                                                     nullptr, 0, nullptr, 0);
        };
        addFile("mimetype", "application/epub+zip", MZ_NO_COMPRESSION);
        addFile("META-INF/container.xml", QByteArray(R"(<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)"));
        addFile("book.xhtml", html.toUtf8());
        auto toc = contents(navigation, false);
        toc.replace("book.html#", "book.xhtml#");
        addFile("nav.xhtml", page(title, "<nav epub:type=\"toc\" id=\"toc\"><h1>目录</h1>" + toc + "</nav>").toUtf8());
        const auto uid = "urn:uuid:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        addFile("toc.ncx", ncx(title, uid, navigation).toUtf8());
        QString manifest = R"(<item id="book" href="book.xhtml" media-type="application/xhtml+xml"/><item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/><item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>)";
        for (auto it = assets.cbegin(); it != assets.cend(); ++it) {
            addFile(it.key().toUtf8(), it.value());
            manifest += "<item id=\"" + it.key() + "\" href=\"" + it.key() + R"(" media-type="image/png"/>)";
        }
        const auto opf = R"(<?xml version="1.0" encoding="utf-8"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">)"
                + uid + "</dc:identifier><dc:title>" + title.toHtmlEscaped()
                + "</dc:title><dc:language>zh-CN</dc:language><meta property=\"dcterms:modified\">" + QDateTime::currentDateTimeUtc().toString("yyyy-MM-dd'T'HH:mm:ss'Z'")
                + "</meta></metadata><manifest>" + manifest + R"(</manifest><spine toc="ncx"><itemref idref="book"/></spine></package>)";
        addFile("content.opf", opf.toUtf8());
        if (ok) ok = mz_zip_writer_finalize_archive(&zip);
        if (zip.m_pState && !mz_zip_writer_end(&zip)) ok = false;
        if (ok) ok = file.flush();
        file.close();
        if (!ok || file.error() != QFileDevice::NoError) { *error = QCoreApplication::translate("EbookExporter", "无法写入 EPUB 文件。"); return {}; }
    } else {
        if (!writeFile(staging.filePath("book.html"), html.toUtf8(), error)) return {};
        for (auto it = assets.cbegin(); it != assets.cend(); ++it) {
            if (!writeFile(staging.filePath(it.key()), it.value(), error)) return {};
        }
        if (format == Format::Pdf) {
            if (!printPdfQt(title, body, assets, navigation, output, error)) return {};
        } else {
            const auto toc = "<!DOCTYPE HTML><html><head><meta charset=\"utf-8\"></head><body>" + contents(navigation, true) + "</body></html>";
            // Numeric entities keep Chinese TOC labels portable across compiler code pages.
            QString asciiToc;
            for (const auto character: toc.toUcs4()) asciiToc += character > 127 ? "&#" + QString::number(character) + ";" : QString(QChar(ushort(character)));
            const auto project = "[OPTIONS]\nCompatibility=1.1 or later\nCompiled file=output.chm\nContents file=contents.hhc\nDefault topic=book.html\nTitle=QSNote\nLanguage=0x804 Chinese (PRC)\n[FILES]\nbook.html\n" + assets.keys().join('\n') + "\n";
            if (!writeFile(staging.filePath("contents.hhc"), asciiToc.toUtf8(), error) || !writeFile(staging.filePath("book.hhp"), project.toUtf8(), error)) return {};
            QProcess compiler;
            compiler.setWorkingDirectory(staging.path());
            compiler.setProcessChannelMode(QProcess::MergedChannels);
            QEventLoop loop;
            QTimer timer;
            QObject::connect(&compiler, &QProcess::finished, &loop, &QEventLoop::quit);
            QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
            compiler.start(EbookExporter::chmCompiler(), {"book.hhp"});
            if (!compiler.waitForStarted()) { *error = compiler.errorString(); return {}; }
            timer.start(60000);
            loop.exec(QEventLoop::ExcludeUserInputEvents);
            if (compiler.state() != QProcess::NotRunning) { compiler.kill(); compiler.waitForFinished(); }
            QFile result(output);
            // hhc returns 1 on success; require a real CHM header as well as normal exit.
            const bool exitOk = compiler.exitCode() == 0 || (QFileInfo(compiler.program()).baseName().compare("hhc", Qt::CaseInsensitive) == 0 && compiler.exitCode() == 1);
            if (compiler.exitStatus() != QProcess::NormalExit || !exitOk || !result.open(QIODevice::ReadOnly) || result.read(4) != "ITSF") {
                *error = QCoreApplication::translate("EbookExporter", "CHM 编译失败：") + QString::fromLocal8Bit(compiler.readAll()).right(2000);
                return {};
            }
        }
    }
    if (progress) progress(completed, total, QCoreApplication::translate("EbookExporter", "正在保存电子书…"));
    const auto baseName = NotebookStore::sanitized(title);
    auto destination = QDir(directory).filePath(baseName + "." + extension);
    for (int suffix = 2; QFileInfo::exists(destination); ++suffix) destination = QDir(directory).filePath(baseName + "-" + QString::number(suffix) + "." + extension);
    QFile generated(output);
    if (!generated.copy(destination)) { *error = QCoreApplication::translate("EbookExporter", "无法保存导出文件：") + generated.errorString(); return {}; }
    if (progress) progress(total, total, QCoreApplication::translate("EbookExporter", "导出完成"));
    return destination;
}
