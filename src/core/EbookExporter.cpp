#include "EbookExporter.h"
#include <QAbstractTextDocumentLayout>
#include <QCoreApplication>
#include "ArticleRenderer.h"
#include "ui/ReadingView.h"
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
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextTable>
#include <QTextTableCell>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <cstring>
#include <miniz.h>

namespace {
QString bookStyle() {
    auto css = ArticleRenderer::stylesheet();
    // The extra specificity is only needed when embedding in site themes.
    css.replace(QStringLiteral(".qsnote-article").repeated(5), ".qsnote-article");
    const auto settings = ReadingView::readerSettings();
    css += QStringLiteral(R"(
        html { background: %3; }
        body { margin: 16px auto; padding: 0 20px; %1 color: %2; background: %3; }
        .qsnote-article { font: inherit; color: inherit; background: transparent; }
        .chapter { page-break-before: always; }
        .chapter > h1, .qsnote-article h2 { font-size: 1.5em; }
        h1,h2,h3 { page-break-after: avoid; }
        nav ol { list-style: none; }
        nav a { color: inherit; }
        .qsnote-article .task-check { color: var(--qsnote-task-accent); font-size: 1.15em; margin-right: .35em; vertical-align: -0.05em; }
        .qsnote-article table { display: table; width: auto; }
        .qsnote-article figure.code-block { padding-top: 0; }
        .qsnote-article figure.code-block::before, .qsnote-article figure.code-block[data-language]::after { content: none; }
        .qsnote-article .code-header { height: 2.4em; line-height: 2.4; text-align: center; position: relative; }
        .qsnote-article .code-label { font: bold .72em "Liberation Mono", monospace; color: var(--qsnote-code-label); letter-spacing: .06em; }
        .qsnote-article .code-dots { position: absolute; left: 14px; font: 16px/2.4 sans-serif; }
        @media print { body { margin: 0; padding: 0; } pre,table,.diagram { break-inside: avoid; } }
    )").arg(settings.css(), Theme::color("text").name(), Theme::color("window").name());
    if (Theme::isDark()) css += ArticleRenderer::darkStylesheet();
    return css;
}

QString page(const QString &title, const QString &body) {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
           "<html class=\"qsnote-book\" xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" data-theme=\""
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
    QString markdown;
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

struct PdfAnchorPos {
    int page = 0;
    double xPt = 0.0;
    double yPt = 0.0;
};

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

bool printPdfQt(const QString &title, const QString &tocBody, const QString &root, const QMap<QString, QString> &chapterPaths,
                const QList<Chapter> &chapters, const QList<Chapter> &navigation, const QString &pdfPath, QString *error) {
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

    const auto settings = ReadingView::readerSettings(true);
    QFont font(settings.fontFamily);
    font.setPixelSize(settings.fontSize);
    QPainter painter(&writer);
    const auto failure = QCoreApplication::translate("EbookExporter", "PDF 生成失败或超时。");
    if (!painter.isActive()) { *error = failure; return false; }
    int page = -1;
    auto startPage = [&] {
        if (++page > 0 && !writer.newPage()) { *error = failure; return false; }
        painter.fillRect(QRectF(0, 0, pageW, pageH), Theme::color("window"));
        return true;
    };

    QTextDocument toc;
    toc.setDefaultFont(font);
    toc.setDocumentMargin(0);
    toc.setDefaultStyleSheet(QStringLiteral("a { color: %1; text-decoration: none; } p { line-height: %2%; }")
                             .arg(Theme::color("text").name(), QString::number(settings.lineHeight * 100)));
    toc.setHtml(tocBody);
    toc.setPageSize(QSizeF(contentW, contentH));
    for (int i = 0; i < toc.pageCount(); ++i) {
        if (!startPage()) return false;
        painter.save();
        painter.translate(marginPx, marginPx - i * contentH);
        QAbstractTextDocumentLayout::PaintContext ctx;
        ctx.palette.setColor(QPalette::Text, Theme::color("text"));
        ctx.clip = QRectF(0, i * contentH, contentW, contentH);
        painter.setClipRect(ctx.clip);
        toc.documentLayout()->draw(&painter, ctx);
        painter.restore();
    }

    QHash<QString, PdfAnchorPos> anchors;
    QHash<QUrl, QString> embeddedImages;
    const qreal pxToPt = 72.0 / writer.resolution();
    const int viewWidth = qFloor(contentW) + 40; // ReadingView adds 20 px on either side.
    const qreal left = (pageW - viewWidth) / 2;
    QFont heading(font);
    heading.setBold(true);
    heading.setPixelSize(qRound(settings.fontSize * 1.5));
    for (const auto &chapter : chapters) {
        const auto source = QDir(root).absoluteFilePath(chapter.note->path.isEmpty() ? "document.md" : chapter.note->path);
        auto article = parseArticleMarkdown(chapter.markdown);
        article.metadata.clear();
        const auto base = QUrl::fromLocalFile(source);
        for (int index : std::as_const(article.resources)) {
            auto &node = article.nodes[index];
            const QUrl original(node.url);
            const auto resolved = base.resolved(original);
            if (node.type == CMARK_NODE_IMAGE) {
                if (resolved.isLocalFile()) node.url = QString::fromLatin1(QUrl::toPercentEncoding(resolved.toLocalFile()));
                else if (!node.url.startsWith("data:image/") || !node.url.contains(";base64,")) {
                    if (!embeddedImages.contains(resolved)) {
                        QString imageError;
                        const auto data = imageData(resolved, &imageError);
                        if (data.isEmpty()) qWarning().noquote() << QCoreApplication::translate("EbookExporter", "无法读取图片 %1（%2）：%3").arg(node.url, chapter.title, imageError);
                        embeddedImages.insert(resolved, "data:image/png;base64," + QString::fromLatin1(data.toBase64()));
                    }
                    node.url = embeddedImages.value(resolved);
                }
            } else if (resolved.isLocalFile()) {
                const auto target = original.path().isEmpty() ? chapter.anchor : chapterPaths.value(QDir::cleanPath(resolved.toLocalFile()));
                node.url = target.isEmpty() ? QString() : "#" + target + (original.hasFragment() ? "-" + original.fragment(QUrl::FullyEncoded) : QString());
            }
        }
        for (int index : std::as_const(article.headings)) {
            auto &id = article.nodes[index].id;
            id = chapter.anchor + "-" + QString::fromLatin1(QUrl::toPercentEncoding(id));
        }
        ReadingView view;
        if (!view.preparePrint(chapter.markdown, QFileInfo(source).absolutePath(), root, article, chapter.anchor + "-", viewWidth, error)) {
            *error = QCoreApplication::translate("EbookExporter", "无法渲染章节（%1）：%2").arg(chapter.title, *error);
            return false;
        }
        if (!startPage()) return false;
        anchors.insert(chapter.anchor, {page, marginPx * pxToPt, (pageH - marginPx) * pxToPt});
        painter.setFont(heading);
        painter.setPen(Theme::color("text"));
        QRectF titleBox;
        const qreal titleWidth = settings.contentWidth > 0 ? qMin(contentW, qreal(settings.contentWidth)) : contentW;
        painter.drawText(QRectF((pageW - titleWidth) / 2, marginPx, titleWidth, contentH), Qt::TextWordWrap, chapter.title, &titleBox);

        // Keep the preview layout intact. Break between visual lines, fitting
        // an oversized figure on a page without rasterizing the surrounding text.
        const auto *doc = view.document();
        const auto *layout = doc->documentLayout();
        qreal top = 0;
        qreal bottom = 0;
        qreal offset = titleBox.height();
        QList<QPair<QTextLine, QPointF>> pageLines;
        int outline = 0;
        auto drawPage = [&] {
            const qreal height = bottom - top;
            if (height <= 0) return;
            const qreal scale = qMin(1.0, (contentH - offset) / height);
            painter.save();
            painter.translate(left + viewWidth * (1 - scale) / 2, marginPx + offset - top * scale);
            painter.scale(scale, scale);
            view.drawPrintPage(painter, QRectF(0, top, viewWidth, height), pageLines);
            pageLines.clear();
            painter.restore();
        };
        for (auto block = doc->begin(); block.isValid(); block = block.next()) {
            const auto style = block.blockFormat();
            if (style.hasProperty(TableRowIndex)) {
                if (auto *table = QTextCursor(block).currentTable()) {
                    const int row = style.intProperty(TableRowIndex);
                    const int cols = table->columns();
                    qreal rowTop = 1e12;
                    qreal rowBottom = -1e12;
                    qreal tableLeft = 1e12;
                    QList<QPair<QTextLine, QPointF>> rowLines;
                    QStringList rowAnchors;
                    for (int c = 0; c < cols; ++c) {
                        const auto cell = table->cellAt(row, c);
                        const auto cellFmt = cell.format().toTableCellFormat();
                        const auto cBlock = cell.firstCursorPosition().block();
                        const auto cRect = layout->blockBoundingRect(cBlock);
                        rowTop = qMin(rowTop, cRect.top() - cellFmt.topPadding());
                        rowBottom = qMax(rowBottom, cRect.bottom() + cellFmt.bottomPadding());
                        tableLeft = qMin(tableLeft, cRect.left() - cellFmt.leftPadding());
                        const auto *cLines = cBlock.layout();
                        for (int i = 0; i < cLines->lineCount(); ++i) {
                            rowLines.append({cLines->lineAt(i), cRect.topLeft()});
                        }
                        rowAnchors.append(cBlock.blockFormat().property(AnchorTarget).toStringList());
                    }
                    if (rowBottom > top + contentH - offset && bottom > top) {
                        drawPage();
                        if (!startPage()) return false;
                        offset = 0;
                        top = rowTop;
                    }
                    pageLines.append(rowLines);
                    bottom = qMax(bottom, rowBottom);
                    const PdfAnchorPos pos{page, (left + tableLeft) * pxToPt, (pageH - marginPx - offset - rowTop + top) * pxToPt};
                    for (const auto &name : std::as_const(rowAnchors)) anchors.insert(chapter.anchor + "-" + name, pos);
                    block = table->cellAt(row, cols - 1).firstCursorPosition().block();
                    continue;
                }
            }
            const auto rect = layout->blockBoundingRect(block);
            const auto *lines = block.layout();
            for (int i = 0; i < lines->lineCount(); ++i) {
                const auto line = lines->lineAt(i);
                const qreal y = rect.top() + (i == 0 ? 0 : qMax(i * style.lineHeight(), line.y()));
                const qreal end = qMax(rect.top() + (i + 1) * style.lineHeight(), rect.top() + line.y() + line.ascent() + line.descent());
                qreal needed = end;
                if (style.headingLevel() || style.hasProperty(CodeText)) needed += settings.fontSize * 3;
                if (needed > top + contentH - offset && bottom > top) {
                    drawPage();
                    if (!startPage()) return false;
                    offset = 0;
                    top = y;
                }
                pageLines.append({line, rect.topLeft()});
                bottom = end;
                if (i != 0) continue;
                const PdfAnchorPos pos{page, (left + rect.left()) * pxToPt, (pageH - marginPx - offset - y + top) * pxToPt};
                if (style.headingLevel()) {
                    anchors.insert(style.stringProperty(HeadingId), pos);
                    anchors.insert("outline-" + QString::number(++outline), pos);
                }
                for (const auto &name : style.property(AnchorTarget).toStringList()) anchors.insert(chapter.anchor + "-" + name, pos);
            }
        }
        drawPage();
    }
    painter.end();
    return finalizeQtPdf(pdfPath, anchors, navigation, error);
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
    ArticleRenderer renderer(book.path, "notebooks", Theme::color("text").name(), ReadingView::readerSettings().fontSize);
    QList<Chapter> navigation;
    QString body;
    const int total = int(chapters.size()) + 1;
    int completed = 0;
    for (auto &chapter: chapters) {
        auto note = *chapter.note;
        if (progress) progress(completed, total, QCoreApplication::translate("EbookExporter", "正在处理章节（%1/%2）…\n%3").arg(completed + 1).arg(chapters.size()).arg(note.path.isEmpty() ? note.title : note.path));
        const auto source = QDir(book.path).absoluteFilePath(note.path.isEmpty() ? "document.md" : note.path);
        if (!note.folder && !note.contentLoaded && book.type == "ebook" && !NotebookStore::readIndexedFile(note, source, error)) return {};
        QList<int> headingLevels;
        const auto addHeading = [&](int level, const QString &text) {
            while (!headingLevels.isEmpty() && headingLevels.last() >= level) headingLevels.removeLast();
            const auto anchor = "outline-" + QString::number(navigation.size() + 1);
            navigation.append({chapter.note, int(headingLevels.size()), anchor, text.trimmed()});
            headingLevels.append(level);
            return anchor;
        };
        if (format == Format::Pdf) {
            if (!note.folder) chapter.markdown = note.content;
            if (!noteId.isEmpty()) {
                const auto article = parseArticleMarkdown(chapter.markdown);
                for (int index : article.headings) {
                    const auto &heading = article.nodes.at(index);
                    addHeading(heading.level, heading.text);
                }
            }
            ++completed;
            continue;
        }
        const auto base = QUrl::fromLocalFile(source);
        QDomDocument document;
        if (!renderer.render(note.folder ? QString() : note.content, note.id, QFileInfo(source).absolutePath(), document, error)) {
            *error = QCoreApplication::translate("EbookExporter", "无法渲染章节（%1）：%2").arg(note.title, *error);
            return {};
        }
        const auto elements = ArticleRenderer::elements(document);
        for (auto node: elements) {
            if (node.hasAttribute("id")) node.setAttribute("id", chapter.anchor + "-" + node.attribute("id"));
            const auto tag = node.tagName();
            if (!noteId.isEmpty() && tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6') {
                const auto anchor = addHeading(tag[1].digitValue(), node.text());
                auto target = document.createElement("a");
                target.setAttribute("id", anchor);
                node.insertBefore(target, node.firstChild());
            }
            if (tag == "button" && node.attribute("class") == "code-copy") {
                auto header = document.createElement("div");
                header.setAttribute("class", "code-header");
                auto dots = document.createElement("span");
                dots.setAttribute("class", "code-dots");
                for (const auto *color : {"#fc625d", "#fdbc40", "#35cd4b"}) {
                    auto dot = document.createElement("span");
                    dot.setAttribute("style", QStringLiteral("color: %1; margin-right: 8px;").arg(color));
                    dot.appendChild(document.createTextNode("●"));
                    dots.appendChild(dot);
                }
                header.appendChild(dots);
                auto label = document.createElement("span");
                label.setAttribute("class", "code-label");
                label.appendChild(document.createTextNode(node.parentNode().toElement().attribute("data-language").toUpper()));
                header.appendChild(label);
                node.parentNode().replaceChild(header, node);
                continue;
            }
            if (tag == "input" && node.attribute("class") == "task-list-item-checkbox") {
                auto check = document.createElement("span");
                check.setAttribute("class", "task-check");
                check.appendChild(document.createTextNode(node.hasAttribute("checked") ? "☑" : "☐"));
                node.parentNode().replaceChild(check, node);
                continue;
            }
            if (tag == "code" && node.parentNode().toElement().tagName() == "pre") {
                node.setAttribute("style", "background: transparent; color: inherit; padding: 0; border: 0;");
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
    auto html = format == Format::Pdf ? QString() : page(title, body);
    QString extension;
    switch (format) {
    case Format::Epub: extension = "epub"; break;
    case Format::Pdf: extension = "pdf"; break;
    case Format::Chm: extension = "chm"; break;
    case Format::Html: extension = "html"; break;
    }
    if (progress) progress(completed, total, QCoreApplication::translate("EbookExporter", "正在生成 %1 文件…").arg(extension.toUpper()));
    const auto output = staging.filePath("output." + extension);
    if (format == Format::Pdf) {
        if (!printPdfQt(title, body, book.path, chapterPaths, chapters, navigation, output, error)) return {};
    } else if (format == Format::Html) {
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
    if (progress) progress(completed, total, QCoreApplication::translate("EbookExporter", "正在保存电子书…"));
    const auto baseName = NotebookStore::sanitized(title);
    auto destination = QDir(directory).filePath(baseName + "." + extension);
    for (int suffix = 2; QFileInfo::exists(destination); ++suffix) destination = QDir(directory).filePath(baseName + "-" + QString::number(suffix) + "." + extension);
    QFile generated(output);
    if (!generated.copy(destination)) { *error = QCoreApplication::translate("EbookExporter", "无法保存导出文件：") + generated.errorString(); return {}; }
    if (progress) progress(total, total, QCoreApplication::translate("EbookExporter", "导出完成"));
    return destination;
}
