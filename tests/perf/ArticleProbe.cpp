#include "core/ArticleRenderer.h"
#include "../../third_party/vtextedit/src/markdowneditor/cmarkadapter.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

static QJsonArray inspect(const QByteArray &bytes, const QString &source) {
    const LineOffsetTable offsets(bytes);
    auto *root = cmark_parse_document(bytes.constData(), bytes.size(), CMARK_OPT_DEFAULT);
    auto *it = cmark_iter_new(root);
    QJsonArray result;
    for (auto event = cmark_iter_next(it); event != CMARK_EVENT_DONE; event = cmark_iter_next(it)) {
        if (event != CMARK_EVENT_ENTER) continue;
        auto *node = cmark_iter_get_node(it);
        QJsonObject item{{"type", cmark_node_get_type_string(node)},
                         {"position", QJsonArray{cmark_node_get_start_line(node), cmark_node_get_start_column(node),
                                                 cmark_node_get_end_line(node), cmark_node_get_end_column(node)}}};
        int start = 0, end = 0;
        if (cmarkNodeSpan(node, offsets, start, end)) {
            item["range"] = QJsonArray{start, end};
            item["slice"] = source.mid(start, end - start);
        }
        if (const auto *text = cmark_node_get_literal(node)) item["literal"] = text;
        if (const auto *url = cmark_node_get_url(node)) item["url"] = url;
        if (cmarkNodeUrlSpan(node, offsets, start, end)) item["destination"] = source.mid(start, end - start);
        result.append(item);
    }
    cmark_iter_free(it);
    cmark_node_free(root);
    return result;
}

int probeArticles() {
    ArticleRenderer renderer(QDir::currentPath(), "probe");
    QJsonObject result;
    for (const auto &name : QDir().entryList({"*.md"}, QDir::Files)) {
        QFile file(name);
        if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot open sample");
        const auto bytes = file.readAll();
        const auto source = QString::fromUtf8(bytes);
        QDomDocument document;
        QString error;
        if (!renderer.render(source, name, QDir::currentPath(), document, &error)) qFatal("%s", qPrintable(error));
        result[name] = QJsonObject{{"cmark", inspect(bytes, source)}, {"web", document.toString(-1)}};
    }
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}
