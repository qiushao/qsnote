#include "ArticleRenderer.h"
#include "ArticleParser.h"
#include "DiagramRuntime.h"
#include "FlowchartRenderer.h"
#include "FunctionPlotRenderer.h"
#include "GraphvizRenderer.h"
#include "LayerArchRenderer.h"
#include "MarkmapRenderer.h"
#include "MathRenderer.h"
#include "MermaidClassRenderer.h"
#include "MermaidFlowRenderer.h"
#include "MermaidGanttRenderer.h"
#include "MermaidPieRenderer.h"
#include "MermaidSequenceRenderer.h"
#include "MermaidXYChartRenderer.h"
#include "PlantUmlRenderer.h"
#include "PlotRenderer.h"
#include "PyplotRenderer.h"
#include "WaveDromRenderer.h"

#include <QBuffer>
#include <QCache>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QStandardPaths>
#include <QTimer>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <utility>
#include <variant>

namespace {
void writeRenderLog(QFile &file, const QString &message) {
    if (!file.isOpen()) return;
    file.write((QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) + " " + message + '\n').toUtf8());
    file.flush();
}

bool parseArticle(const QString &markup, QDomDocument &document) {
    // Qt 6.4 drops spacing-only text nodes, including newlines between highlighted tokens.
    // Protect them as CDATA during parsing, then restore text nodes for HTML output.
    QXmlStreamReader reader(markup);
    reader.setNamespaceProcessing(false);
    QString protectedMarkup;
    QXmlStreamWriter writer(&protectedMarkup);
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartDocument() || reader.isEndDocument()) continue;
        if (reader.isWhitespace()) writer.writeCDATA(reader.text().toString());
        else writer.writeCurrentToken(reader);
    }
    if (reader.hasError() || !document.setContent(protectedMarkup, false)) return false;
    for (auto element : ArticleRenderer::elements(document)) {
        auto node = element.firstChild();
        while (!node.isNull()) {
            const auto next = node.nextSibling();
            if (node.isCDATASection()) element.replaceChild(document.createTextNode(node.nodeValue()), node);
            node = next;
        }
    }
    return true;
}

QByteArray rendererFingerprint() {
    static const auto resources = [] {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(qVersion());
        for (const auto *path : {":/web/article.css", ":/web/highlight.css", ":/emoji.json"}) {
            QFile file(QString::fromLatin1(path));
            if (file.open(QIODevice::ReadOnly)) {
                hash.addData(path);
                hash.addData(file.readAll());
            }
        }
        return hash.result();
    }();
    return resources + QCoreApplication::translate("Web", "zh-CN").toUtf8();
}
} // namespace

ArticleRenderer::ArticleRenderer(const QString &notebookPath, const QString &cacheGroup, QString foreground, int fontSize)
    : notebookRoot_(notebookPath), foreground_(std::move(foreground)), fontSize_(fontSize), site_(cacheGroup == "sites") {
    const auto notebookKey = QCryptographicHash::hash(QDir(notebookPath).absolutePath().toUtf8(), QCryptographicHash::Sha256).toHex();
    cacheDirectory_ = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
        + '/' + cacheGroup + '/' + QString::fromLatin1(notebookKey) + "/articles";
    const auto logDirectory = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/render-logs";
    QDir().mkpath(logDirectory);
    logFile_.setFileName(logDirectory + '/' + cacheGroup + '-' + QString::fromLatin1(notebookKey) + ".log");
    logFile_.open(QIODevice::WriteOnly | QIODevice::Append);
    writeRenderLog(logFile_, "Renderer started: notebook=" + notebookPath + " group=" + cacheGroup + " Qt=" + qVersion());
}

ArticleRenderer::~ArticleRenderer() = default;

QString ArticleRenderer::cachePath(const QString &documentId) const {
    return cacheDirectory_ + "/" + QString::fromLatin1(QCryptographicHash::hash(documentId.toUtf8(), QCryptographicHash::Sha256).toHex());
}

void ArticleRenderer::removeCache(const QString &documentId) {
    QFile::remove(cachePath(documentId));
}

void ArticleRenderer::clearCache() {
    QDir(QDir(cacheDirectory_).absoluteFilePath("..")).removeRecursively();
}

QString ArticleRenderer::stylesheet() {
    QFile file(":/web/article.css");
    QFile highlight(":/web/highlight.css");
    if (!file.open(QIODevice::ReadOnly) || !highlight.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(file.readAll()).replace("@import url(\"highlight.css\");", QString::fromUtf8(highlight.readAll()));
}

QString ArticleRenderer::darkStylesheet() {
    QFile file(":/web/article-dark.css");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(file.readAll());
}

QList<QDomElement> ArticleRenderer::elements(const QDomDocument &document) {
    QList<QDomElement> result;
    QDomNode node = document.documentElement();
    while (!node.isNull()) {
        if (node.isElement()) result.append(node.toElement());
        if (node.hasChildNodes()) { node = node.firstChild(); continue; }
        while (!node.isNull() && node.nextSibling().isNull()) node = node.parentNode();
        if (!node.isNull()) node = node.nextSibling();
    }
    return result;
}

QString ArticleRenderer::html(const QDomDocument &document) {
    auto markup = document.toString(-1);
    // XML empty non-void elements must also parse correctly as text/html.
    static const QRegularExpression emptyTag(
        R"(<(div|article|span|a|p|section|aside|figure|figcaption|nav|ol|ul|li|pre|code|table|thead|tbody|tfoot|tr|td|th|caption|kbd|font|b|i|u|s|del|ins|mark|strong|em|sub|sup|small|abbr|details|summary|dl|dt|dd)(\s[^<>]*?)?/>)");
    markup.replace(emptyTag, R"(<\1\2></\1>)");
    return markup;
}

QByteArray ArticleRenderer::cacheKey(const QString &markdown) const {
    QByteArray style;
    QDataStream stream(&style, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << QByteArrayLiteral("article-v15") << QByteArray(APP_VERSION) << rendererFingerprint()
           << QGuiApplication::font() << foreground_ << fontSize_ << strict_;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(style);
    hash.addData(markdown.toUtf8());
    return hash.result().toHex() + '\n';
}

bool ArticleRenderer::render(const QString &markdown, const QString &documentId, const QString &directory, QDomDocument &document, QString *error) {
    writeRenderLog(logFile_, "Article begin: " + documentId + " characters=" + QString::number(markdown.size()));
    // Only previously cacheable articles have a matching entry. Check before parsing Markdown.
    const auto path = cachePath(documentId);
    auto key = cacheKey(markdown);
    const auto load = [&] {
        QFile cache(path);
        if (!cache.open(QIODevice::ReadOnly)) return false;
        const auto data = cache.readAll();
        if (!data.startsWith(key) || !parseArticle(QString::fromUtf8(data.mid(key.size())), document)
            || document.documentElement().tagName() != "article") return false;
        writeRenderLog(logFile_, "Cache hit: " + documentId);
        return true;
    };
    if (load()) return true;
    const auto article = parseArticleMarkdown(markdown);

    QVariantList sources;
    QVariantList pyplotBlocks;
    QVariantList graphvizBlocks;
    QVariantList layerArchBlocks;
    QVariantList simplePlotBlocks;
    QVariantList functionPlotBlocks;
    QVariantList flowchartBlocks;
    QVariantList waveDromBlocks;
    QList<QPair<bool, QString>> mathFormulas;
    using Snapshot = std::variant<MarkmapRenderer, MermaidFlowRenderer, MermaidSequenceRenderer, MermaidClassRenderer, MermaidGanttRenderer, MermaidPieRenderer, MermaidXYChartRenderer>;
    QHash<QString, Snapshot> snapshots;
    QHash<QString, QString> diagramErrors;

    auto failRender = [&] {
        writeRenderLog(logFile_, "Article failed: " + documentId + " error=" + *error);
        if (logFile_.isOpen() && logFile_.error() == QFileDevice::NoError) {
            *error += '\n' + QCoreApplication::translate("ArticleRenderer", "渲染日志：%1").arg(logFile_.fileName());
        } else {
            *error += '\n' + QCoreApplication::translate("ArticleRenderer", "无法写入渲染日志：%1（%2）").arg(logFile_.fileName(), logFile_.errorString());
        }
        return false;
    };

    // Keep individual snapshots when only the surrounding prose changes.
    static thread_local QCache<QString, QJsonObject> diagrams(16 * 1024 * 1024);
    QJsonObject plantUml;
    QJsonObject graphviz;
    int pyplotIndex = 0;
    for (const auto &node : article.nodes) {
        if (site_ && node.type == CMARK_NODE_CODE_BLOCK && !node.isPyplot()) {
            auto language = node.language;
            if (node.isPlantUml()) language = "plantuml";
            else if (node.isGraphviz()) language = GraphvizRenderer::engineForLanguage(language);
            else if (node.isFlowchart()) language = "flowchart";
            else if (node.isWaveDrom()) language = "wavedrom";
            const auto id = language + '\n' + node.text;
            if (const auto *image = diagrams.object(id)) {
                if (node.isPlantUml()) plantUml[node.text] = *image;
                else graphviz[id] = *image;
                continue;
            }
        }
        if (node.isPlantUml()) {
            sources.append(node.text);
        } else if (node.isPyplot()) {
            const int line = node.start > 0 ? static_cast<int>(QStringView(markdown).left(node.start).count(QLatin1Char('\n'))) : 0;
            pyplotBlocks.append(QVariantMap{{"source", node.text}, {"line", line}, {"index", QString::number(pyplotIndex++)}});
        } else if (node.isGraphviz()) {
            graphvizBlocks.append(QVariantMap{{"language", node.language}, {"source", node.text}});
        } else if (node.isLayerArch()) {
            layerArchBlocks.append(node.text);
        } else if (node.isSimplePlot()) {
            simplePlotBlocks.append(node.text);
        } else if (node.isFunctionPlot()) {
            functionPlotBlocks.append(node.text);
        } else if (node.isFlowchart()) {
            flowchartBlocks.append(QVariantMap{{"language", node.language}, {"source", node.text}});
        } else if (node.isMarkmap() || node.isMermaid()) {
            const auto id = node.language + '\n' + node.text;
            if (snapshots.contains(id) || diagramErrors.contains(id)) continue;
            const Snapshot diagram = [&]() -> Snapshot {
                if (node.isMarkmap()) return MarkmapRenderer(node.text);
                if (MermaidFlowRenderer flow(node.text); flow.isValid()) return flow;
                if (MermaidSequenceRenderer seq(node.text); seq.isValid()) return seq;
                if (MermaidClassRenderer cls(node.text); cls.isValid()) return cls;
                if (MermaidGanttRenderer gantt(node.text); gantt.isValid()) return gantt;
                if (MermaidPieRenderer pie(node.text); pie.isValid()) return pie;
                return MermaidXYChartRenderer(node.text);
            }();
            if (!std::visit([](const auto &renderer) { return renderer.isValid(); }, diagram)) {
                const QString msg = QCoreApplication::translate("ArticleRenderer", "不支持或语法错误的 %1 图表。").arg(node.language);
                if (strict_) {
                    const QString label = node.isMermaid() ? QStringLiteral("Mermaid") : node.language;
                    *error = label + ' ' + QCoreApplication::translate("Web", "图表渲染失败：") + msg;
                    return failRender();
                }
                diagramErrors.insert(id, msg);
                continue;
            }
            snapshots.insert(id, diagram);
        } else if (node.isWaveDrom()) {
            waveDromBlocks.append(QVariantMap{{"language", node.language}, {"source", node.text}});
        } else if (node.isMathJax()) {
            mathFormulas.append({true, MathRenderer::stripDelimiters(node.text)});
        } else if (node.math != ArticleNode::MathKind::None) {
            mathFormulas.append({node.math == ArticleNode::MathKind::Display, node.text});
        }
    }
    bool cacheable = sources.isEmpty() && pyplotBlocks.isEmpty();
    QJsonObject pyplot;
    if (site_) {
        // Page IDs must not depend on which earlier pages missed their caches.
        diagramId_ = 0;
        cacheable = std::none_of(sources.cbegin(), sources.cend(), [](const QVariant &source) {
            return source.toString().contains('!');
        });
        if (!pyplotBlocks.isEmpty()) {
            // Plots can read external data. Re-run Python and reuse the DOM only for identical images.
            if (!renderPyplot(pyplotBlocks, directory, pyplot, error)) return failRender();
            const auto images = QJsonDocument(pyplot).toJson(QJsonDocument::Compact);
            key = QCryptographicHash::hash(key + images, QCryptographicHash::Sha256).toHex() + '\n';
            if (cacheable && load()) return true;
        }
    }

    writeRenderLog(logFile_, "Cache miss; rendering article");
    writeRenderLog(logFile_, "Rendering native article");
    QJsonObject math;

    for (auto it = diagramErrors.cbegin(); it != diagramErrors.cend(); ++it) {
        graphviz[it.key()] = QJsonObject{{"error", it.value()}};
    }
    for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it) {
        const auto image = std::visit([](const auto &renderer) { return renderer.snapshot(); }, it.value());
        QBuffer buffer;
        if (!image.save(&buffer, "PNG")) {
            *error = QCoreApplication::translate("Web", "图片转换失败。");
            return failRender();
        }
        graphviz[it.key()] = QJsonObject{{"png", QString::fromLatin1(buffer.data().toBase64())},
                                         {"width", image.width() / 2}, {"height", image.height() / 2}};
    }

    const bool rendered = renderPlantUml(sources, plantUml, error)
        && (site_ || renderPyplot(pyplotBlocks, directory, pyplot, error))
        && renderGraphviz(graphvizBlocks, graphviz, error)
        && renderLayerArch(layerArchBlocks, graphviz, error)
        && renderSimplePlot(simplePlotBlocks, graphviz, error)
        && renderFunctionPlot(functionPlotBlocks, graphviz, error)
        && renderFlowchart(flowchartBlocks, graphviz, error)
        && renderWaveDrom(waveDromBlocks, graphviz, error)
        && renderMath(mathFormulas, math, error);
    if (!rendered) return failRender();

    if (site_ && cacheable) {
        const auto remember = [](const QString &prefix, const QJsonObject &images) {
            for (auto it = images.begin(); it != images.end(); ++it) {
                const auto id = prefix + it.key();
                if (diagrams.contains(id)) continue;
                const auto image = it.value().toObject();
                const auto png = image.value("png").toString();
                if (!png.isEmpty()) diagrams.insert(id, new QJsonObject(image), 2 * (id.size() + png.size()));
            }
        };
        remember("plantuml\n", plantUml);
        remember({}, graphviz);
    }
    document = renderNative(article, plantUml, pyplot, graphviz, math);
    writeRenderLog(logFile_, "Article completed: " + documentId);
    if (cacheable && QDir().mkpath(cacheDirectory_)) {
        // Losing a disposable cache entry is harmless. Avoid a disk sync for every article.
        QTemporaryFile output(path + ".XXXXXX");
        const auto data = key + document.toByteArray(-1);
        if (output.open() && output.write(data) == data.size() && output.flush()) {
            output.close();
            QFile::remove(path);
            if (output.rename(path)) output.setAutoRemove(false);
        }
    }
    return true;
}

bool ArticleRenderer::renderPlantUml(const QVariantList &sources, QJsonObject &plantUml, QString *error) {
    for (const auto &value : sources) {
        const auto source = value.toString();
        if (plantUml.contains(source)) continue;
        writeRenderLog(logFile_, "PlantUML begin: " + source);
        PlantUmlRenderer renderer;
        QEventLoop loop;
        QByteArray svg;
        QString message;
        QObject::connect(&renderer, &PlantUmlRenderer::finished, &loop, [&](const QByteArray &data, const QString &failure) {
            svg = data; message = failure; loop.quit();
        });
        QTimer::singleShot(0, &renderer, [&] { renderer.render(source); });
        loop.exec(QEventLoop::ExcludeUserInputEvents);
        PlantUmlRenderer::Rasterized rasterized;
        if (message.isEmpty()) {
            rasterized = PlantUmlRenderer::rasterizeSvg(svg, 2.0, 1.0);
            if (rasterized.png.isEmpty()) message = QCoreApplication::translate("PlantUmlRenderer", "未生成有效 SVG 图像。");
        }
        if (!message.isEmpty()) {
            if (strict_) { *error = "PlantUML：" + message; return false; }
            writeRenderLog(logFile_, "PlantUML fallback: " + message);
            plantUml[source] = QJsonObject{{"error", message}};
            continue;
        }
        writeRenderLog(logFile_, "PlantUML completed: bytes=" + QString::number(rasterized.png.size()));
        plantUml[source] = QJsonObject{{"png", QString::fromLatin1(rasterized.png.toBase64())},
                                       {"width", rasterized.logicalSize.width()},
                                       {"height", rasterized.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderPyplot(const QVariantList &blocks, const QString &directory, QJsonObject &pyplot, QString *error) {
    for (const auto &value : blocks) {
        const auto block = value.toMap();
        const auto source = block.value("source").toString();
        if (!strict_ && !PyplotEnvironment::executionError(notebookRoot_, directory).isEmpty()) {
            // Disabled or out-of-notebook pyplot in loose mode renders as Python code block.
            pyplot[block.value("index").toString()] = QJsonObject{{"error", QString()}};
            continue;
        }
        PyplotRenderer renderer;
        QEventLoop loop;
        QByteArray png;
        QString message;
        QObject::connect(&renderer, &PyplotRenderer::finished, &loop, [&](const QByteArray &data, const QString &failure) {
            png = data; message = failure; loop.quit();
        });
        QTimer::singleShot(0, &renderer, [&] { renderer.render(source, notebookRoot_, directory, false); });
        loop.exec(QEventLoop::ExcludeUserInputEvents);
        if (!message.isEmpty()) {
            if (strict_) {
                *error = QCoreApplication::translate("ArticleRenderer", "pyplot 代码块（行 %1）：%2").arg(block.value("line").toInt() + 1).arg(message);
                return false;
            }
            writeRenderLog(logFile_, "Pyplot fallback: " + message);
            pyplot[block.value("index").toString()] = QJsonObject{{"error", message}};
            continue;
        }
        pyplot[block.value("index").toString()] = QString::fromLatin1(png.toBase64());
    }
    return true;
}

bool ArticleRenderer::renderGraphviz(const QVariantList &blocks, QJsonObject &graphviz, QString *error) {
    for (const auto &value : blocks) {
        const auto block = value.toMap();
        const auto language = block.value("language").toString();
        const auto source = block.value("source").toString();
        const auto key = GraphvizRenderer::engineForLanguage(language) + '\n' + source;
        if (graphviz.contains(key)) continue;
        writeRenderLog(logFile_, "Graphviz begin: " + language);
        GraphvizRenderer renderer;
        QEventLoop loop;
        QByteArray svg;
        QString message;
        QObject::connect(&renderer, &GraphvizRenderer::finished, &loop, [&](const QByteArray &data, const QString &failure) {
            svg = data; message = failure; loop.quit();
        });
        QTimer::singleShot(0, &renderer, [&] { renderer.render(source, language, false); });
        loop.exec(QEventLoop::ExcludeUserInputEvents);
        GraphvizRenderer::Rasterized rasterized;
        if (message.isEmpty()) {
            rasterized = GraphvizRenderer::rasterizeSvg(svg, 2.0, 1.0);
            if (rasterized.png.isEmpty()) message = QCoreApplication::translate("Web", "图片转换失败。");
        }
        if (!message.isEmpty()) {
            if (strict_) {
                *error = language + ' ' + QCoreApplication::translate("Web", "图表渲染失败：") + message;
                return false;
            }
            writeRenderLog(logFile_, "Graphviz fallback: " + message);
            graphviz[key] = QJsonObject{{"error", message}};
            continue;
        }
        writeRenderLog(logFile_, "Graphviz completed: bytes=" + QString::number(rasterized.png.size()));
        graphviz[key] = QJsonObject{{"png", QString::fromLatin1(rasterized.png.toBase64())},
                                    {"width", rasterized.logicalSize.width()},
                                    {"height", rasterized.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderLayerArch(const QVariantList &blocks, QJsonObject &diagrams, QString *error) {
    for (const auto &value : blocks) {
        const auto source = value.toString();
        const auto key = QStringLiteral("layer-arch\n") + source;
        if (diagrams.contains(key)) continue;
        writeRenderLog(logFile_, "LayerArch begin");
        const auto result = LayerArchRenderer::render(source, 992.0, 2.0, 1.0);
        if (!result.error.isEmpty()) {
            if (strict_) {
                *error = QStringLiteral("layer-arch ") + QCoreApplication::translate("Web", "图表渲染失败：") + result.error;
                return false;
            }
            writeRenderLog(logFile_, "LayerArch fallback: " + result.error);
            diagrams[key] = QJsonObject{{"error", result.error}};
            continue;
        }
        writeRenderLog(logFile_, "LayerArch completed: bytes=" + QString::number(result.png.size()));
        diagrams[key] = QJsonObject{{"png", QString::fromLatin1(result.png.toBase64())},
                                    {"width", result.logicalSize.width()},
                                    {"height", result.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderSimplePlot(const QVariantList &blocks, QJsonObject &diagrams, QString *error) {
    for (const auto &value : blocks) {
        const auto source = value.toString();
        const auto key = QStringLiteral("plot\n") + source;
        if (diagrams.contains(key)) continue;
        writeRenderLog(logFile_, "SimplePlot begin");
        const auto result = PlotRenderer::renderSimplePlot(source, 992.0, 2.0, 1.0);
        if (!result.error.isEmpty()) {
            if (strict_) {
                *error = QStringLiteral("plot ") + QCoreApplication::translate("Web", "图表渲染失败：") + result.error;
                return false;
            }
            writeRenderLog(logFile_, "SimplePlot fallback: " + result.error);
            diagrams[key] = QJsonObject{{"error", result.error}};
            continue;
        }
        writeRenderLog(logFile_, "SimplePlot completed: bytes=" + QString::number(result.png.size()));
        diagrams[key] = QJsonObject{{"png", QString::fromLatin1(result.png.toBase64())},
                                    {"width", result.logicalSize.width()},
                                    {"height", result.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderFunctionPlot(const QVariantList &blocks, QJsonObject &diagrams, QString *error) {
    for (const auto &value : blocks) {
        const auto source = value.toString();
        const auto key = QStringLiteral("function-plot\n") + source;
        if (diagrams.contains(key)) continue;
        writeRenderLog(logFile_, "FunctionPlot begin");
        const auto result = FunctionPlotRenderer::render(source, 992.0, false, 2.0, 1.0);
        if (!result.error.isEmpty()) {
            if (strict_) {
                *error = QStringLiteral("function-plot ") + QCoreApplication::translate("Web", "图表渲染失败：") + result.error;
                return false;
            }
            writeRenderLog(logFile_, "FunctionPlot fallback: " + result.error);
            diagrams[key] = QJsonObject{{"error", result.error}};
            continue;
        }
        writeRenderLog(logFile_, "FunctionPlot completed: bytes=" + QString::number(result.png.size()));
        diagrams[key] = QJsonObject{{"png", QString::fromLatin1(result.png.toBase64())},
                                    {"width", result.logicalSize.width()},
                                    {"height", result.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderFlowchart(const QVariantList &blocks, QJsonObject &diagrams, QString *error) {
    for (const auto &value : blocks) {
        const auto block = value.toMap();
        const auto language = block.value("language").toString();
        const auto source = block.value("source").toString();
        const auto key = QStringLiteral("flowchart\n") + source;
        if (diagrams.contains(key)) continue;
        writeRenderLog(logFile_, "Flowchart begin: " + language);
        const auto result = FlowchartRenderer::render(source, 2.0, 1.0);
        if (!result.error.isEmpty()) {
            if (strict_) {
                *error = language + ' ' + QCoreApplication::translate("Web", "图表渲染失败：") + result.error;
                return false;
            }
            writeRenderLog(logFile_, "Flowchart fallback: " + result.error);
            diagrams[key] = QJsonObject{{"error", result.error}};
            continue;
        }
        writeRenderLog(logFile_, "Flowchart completed: bytes=" + QString::number(result.png.size()));
        diagrams[key] = QJsonObject{{"png", QString::fromLatin1(result.png.toBase64())},
                                    {"width", result.logicalSize.width()},
                                    {"height", result.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderWaveDrom(const QVariantList &blocks, QJsonObject &diagrams, QString *error) {
    for (const auto &value : blocks) {
        const auto block = value.toMap();
        const auto language = block.value("language").toString();
        const auto source = block.value("source").toString();
        const auto key = QStringLiteral("wavedrom\n") + source;
        if (diagrams.contains(key)) continue;
        writeRenderLog(logFile_, "WaveDrom begin: " + language);
        const auto result = WaveDromRenderer::render(source, 2.0, 1.0);
        if (!result.error.isEmpty()) {
            if (strict_) {
                *error = language + ' ' + QCoreApplication::translate("Web", "图表渲染失败：") + result.error;
                return false;
            }
            writeRenderLog(logFile_, "WaveDrom fallback: " + result.error);
            diagrams[key] = QJsonObject{{"error", result.error}};
            continue;
        }
        writeRenderLog(logFile_, "WaveDrom completed: bytes=" + QString::number(result.png.size()));
        diagrams[key] = QJsonObject{{"png", QString::fromLatin1(result.png.toBase64())},
                                    {"width", result.logicalSize.width()},
                                    {"height", result.logicalSize.height()}};
    }
    return true;
}

bool ArticleRenderer::renderMath(const QList<QPair<bool, QString>> &formulas, QJsonObject &math, QString *error) {
    const QColor fg(foreground_.isEmpty() ? QStringLiteral("#24292f") : foreground_);
    for (const auto &[display, tex] : formulas) {
        const auto key = (display ? QStringLiteral("d\n") : QStringLiteral("i\n")) + tex;
        if (math.contains(key)) continue;
        const auto result = MathRenderer::render(tex, display, display ? fontSize_ * 1.15 : fontSize_, fg, 2.0);
        if (!result.isValid()) {
            *error = QCoreApplication::translate("Web", "公式渲染失败：") + result.error;
            return false;
        }
        math[key] = QJsonObject{
            {"png", QString::fromLatin1(result.png.toBase64())},
            {"width", qRound(result.logicalSize.width())},
            {"height", qRound(result.logicalSize.height())},
            {"descent", qRound(result.descent)},
        };
    }
    return true;
}
