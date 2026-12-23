#include "core/ArticleParser.h"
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

static QJsonArray indices(const QList<int> &values) {
    QJsonArray result;
    for (int value : values) result.append(value);
    return result;
}

static QJsonObject parsed(const QString &source) {
    const auto article = parseArticleMarkdown(source);
    QJsonArray nodes;
    for (const auto &node : article.nodes) {
        QJsonObject item{{"type", int(node.type)}, {"range", QJsonArray{node.start, node.end}},
                         {"children", indices(node.children)}};
        if (!node.text.isEmpty()) item["text"] = node.text;
        if (!node.url.isEmpty()) item["url"] = node.url;
        if (!node.title.isEmpty()) item["title"] = node.title;
        if (!node.id.isEmpty()) item["id"] = node.id;
        if (node.type == CMARK_NODE_IMAGE) {
            const auto image = article.images.value(nodes.size());
            item["image"] = QJsonObject{{"label", image.label}, {"figure", image.figure},
                                        {"width", image.width}, {"height", image.height}};
        }
        if (node.level) item["level"] = node.level;
        if (node.checked) item["checked"] = *node.checked;
        if (node.type == CMARK_NODE_MARK) item["marked"] = true;
        if (node.type == CMARK_NODE_CUSTOM_INLINE && node.script == ArticleNode::Script::Normal) item["emoji"] = true;
        if (node.script != ArticleNode::Script::Normal) item["script"] = node.script == ArticleNode::Script::Subscript ? "sub" : "sup";
        if (!node.language.isEmpty()) item["language"] = node.language;
        if (node.type == CMARK_NODE_LIST) {
            item["start"] = node.listStart;
            item["tight"] = node.tight;
        }
        nodes.append(item);
    }
    QJsonArray containers;
    for (const auto &container : article.containers) {
        containers.append(QJsonObject{{"kind", container.kind}, {"title", container.title}, {"start", container.start},
                                      {"end", container.end}, {"blocks", indices(container.blocks)}});
    }
    return {{"containers", containers}, {"keySteps", indices(article.keySteps)}, {"nodes", nodes}, {"headings", indices(article.headings)}, {"contents", indices(article.contents)},
            {"metadata", article.metadata}, {"markers", indices(article.markers)}, {"excerpt", article.excerptEnd >= 0},
            {"resources", indices(article.resources)}, {"footnotes", indices(article.footnotes)}};
}

int probeArticles(bool filters) {
    ArticleRenderer renderer(QDir::currentPath(), "probe");
    QJsonObject result;
    for (const auto &name : QDir().entryList({"*.md"}, QDir::Files)) {
        QFile file(name);
        if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot open sample");
        const auto bytes = file.readAll();
        const auto source = QString::fromUtf8(bytes);
        QDomDocument document;
        QString error;
        if (filters) {
            QJsonObject sample;
            sample["eligible"] = canRenderArticle(source, parseArticleMarkdown(source));
            for (const auto strict : {true, false}) {
                renderer.setStrict(strict);
                const QString mode = strict ? "strict" : "loose";
                document.clear();
                error.clear();
                const bool ok = renderer.render(source, mode + name, QDir::currentPath(), document, &error);
                sample[mode] = QJsonObject{{"ok", ok}, {"output", ok ? document.toString(-1) : error}};
            }
            result[name] = sample;
            continue;
        }
        if (!renderer.render(source, name, QDir::currentPath(), document, &error)) qFatal("%s", qPrintable(error));
        result[name] = QJsonObject{{"cmark", inspect(bytes, source)}, {"web", document.toString(-1)}, {"parsed", parsed(source)}};
    }
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}
