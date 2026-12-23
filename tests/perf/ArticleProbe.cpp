#include "core/ArticleParser.h"
#include "core/ArticleRenderer.h"
#include "core/PyplotRenderer.h"
#include "../../third_party/vtextedit/src/markdowneditor/cmarkadapter.h"

#include <QDir>
#include <QFont>
#include <QGuiApplication>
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

int probeArticles(bool filters, bool forceWeb) {
    ArticleRenderer renderer(QDir::currentPath(), "probe");
    renderer.forceWeb_ = forceWeb;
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
            sample["eligible"] = canRenderArticle(source, parseArticleMarkdown(source), true);
            for (const auto strict : {true, false}) {
                renderer.setStrict(strict);
                const QString mode = strict ? "strict" : "loose";
                document.clear();
                error.clear();
                const bool ok = renderer.render(source, mode + name, QDir::currentPath(), document, &error);
                sample[mode] = QJsonObject{{"page", bool(renderer.browser_)}, {"ok", ok}, {"output", ok ? document.toString(-1) : error}};
            }
            result[name] = sample;
            continue;
        }
        if (!renderer.render(source, name, QDir::currentPath(), document, &error)) qFatal("%s", qPrintable(error));
        QJsonObject sample{{"cmark", inspect(bytes, source)}, {"web", document.toString(-1)}, {"parsed", parsed(source)}};
        ArticleRenderer candidate(QDir::currentPath(), "candidate");
        if (!candidate.render(source, name, QDir::currentPath(), document, &error)) qFatal("%s", qPrintable(error));
        sample["page"] = bool(candidate.browser_);
        sample["actual"] = document.toString(-1);
        result[name] = sample;
    }
    printf("%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
    return 0;
}

int probeArticleCache() {
    const QString source = "```mermaid\nnot a diagram\n```";
    QJsonArray results;
    ArticleRenderer renderer(QDir::currentPath(), "cache-test");
    auto render = [&](ArticleRenderer &target, const QString &text, bool strict) {
        QDomDocument doc;
        QString error;
        target.setStrict(strict);
        const bool ok = target.render(text, "same", QDir::currentPath(), doc, &error);
        results.append(QJsonObject{{"source", text}, {"strict", strict}, {"ok", ok},
                                   {"output", ok ? doc.toString(-1) : error}});
    };
    const auto path = renderer.cachePath("same");
    QDir().mkpath(QFileInfo(path).path());
    if (!QFile::copy("legacy.bin", path)) qFatal("Missing article-v4 fixture");
    for (bool strict : {false, true, false, true}) render(renderer, source, strict);

    // A synthetic native entry must never satisfy a Web request with the same source.
    renderer.setStrict(false);
    QFile cache(path);
    if (!cache.open(QIODevice::WriteOnly)) qFatal("Cannot seed cache");
    cache.write(renderer.cacheKey(source, true) + "<article>native-marker</article>");
    cache.close();
    render(renderer, source, false);
    render(renderer, source, false);

    const QString body = "# Title\n\n**普通正文**";
    render(renderer, body, true);
    render(renderer, body, true);
    const auto original = QGuiApplication::font();
    auto changed = original;
    changed.setPixelSize(31);
    QGuiApplication::setFont(changed);
    render(renderer, body, true);
    QGuiApplication::setFont(original);
    render(renderer, body, true);
    ArticleRenderer dark(QDir::currentPath(), "cache-test", "#eee");
    render(dark, body, true);
    render(dark, body, true);
    render(renderer, body, true);
    for (const auto &text : {QString("plantuml"), QString("puml"), QString("pyplot")}) {
        render(renderer, text, true);
        render(renderer, text, true);
    }
    for (bool web : {true, false, true, false, false}) {
        renderer.forceWeb_ = web;
        render(renderer, body, true);
    }
    printf("%s\n", QJsonDocument(results).toJson(QJsonDocument::Compact).constData());
    return 0;
}

int probePyplotExport(bool forceWeb) {
    QFile specFile("spec.json");
    if (!specFile.open(QIODevice::ReadOnly)) qFatal("Cannot open spec.json");
    const auto cases = QJsonDocument::fromJson(specFile.readAll()).array();
    QJsonObject results;
    for (const auto &value : cases) {
        const auto item = value.toObject();
        const auto name = item["name"].toString();
        const auto notebook = item["notebook"].toString();
        const auto directory = item["directory"].toString();
        const auto source = item["source"].toString();
        PyplotEnvironment::instance().setEnabled(item["enabled"].toBool());
        PyplotEnvironment::instance().setInterpreter(item["interpreter"].toString());
        if (item.contains("writeFile")) {
            const auto update = item["writeFile"].toObject();
            QFile data(update["path"].toString());
            if (!data.open(QIODevice::WriteOnly)) qFatal("Cannot write fixture file");
            data.write(update["content"].toString().toUtf8());
        }
        const auto callLog = item["callLog"].toString();
        if (!callLog.isEmpty()) QFile::remove(callLog);
        const auto plantLog = item["plantLog"].toString();
        if (!plantLog.isEmpty()) QFile::remove(plantLog);
        ArticleRenderer renderer(notebook, "probe-" + name);
        renderer.forceWeb_ = forceWeb;
        renderer.setStrict(item["strict"].toBool(true));
        QDomDocument document;
        QString error;
        const bool ok = renderer.render(source, item["docId"].toString(name), directory, document, &error);
        auto countLines = [](const QString &path) {
            if (path.isEmpty()) return 0;
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) return 0;
            return int(f.readAll().split('\n').size()) - 1;
        };
        results[name] = QJsonObject{
            {"page", bool(renderer.browser_)},
            {"ok", ok},
            {"output", ok ? document.toString(-1) : error},
            {"pythonCalls", countLines(callLog)},
            {"plantCalls", countLines(plantLog)}
        };
    }
    printf("%s\n", QJsonDocument(results).toJson(QJsonDocument::Compact).constData());
    return 0;
}
