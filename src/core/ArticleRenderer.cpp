#include "ArticleRenderer.h"
#include "ArticleParser.h"
#include "DiagramRuntime.h"
#include "GraphvizRenderer.h"
#include "LayerArchRenderer.h"
#include "PlotRenderer.h"
#include "FunctionPlotRenderer.h"
#include "FlowchartRenderer.h"
#include "WaveDromRenderer.h"
#include "MarkmapRenderer.h"
#include "MermaidFlowRenderer.h"
#include "MermaidSequenceRenderer.h"
#include "MermaidClassRenderer.h"
#include "MermaidGanttRenderer.h"
#include "MermaidPieRenderer.h"
#include "MermaidXYChartRenderer.h"
#include "MathRenderer.h"
#include "MathStylesheet.h"
#include "PlantUmlRenderer.h"
#include "PyplotRenderer.h"
#include "WebTranslations.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QWebEnginePage>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInterceptor>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <utility>
#include <variant>

namespace {
void writeRenderLog(QFile &file, const QString &message) {
    if (!file.isOpen()) return;
    file.write((QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) + " " + message + '\n').toUtf8());
    file.flush();
}

class ExportPage : public QWebEnginePage {
public:
    explicit ExportPage(QFile &logFile) : logFile_(logFile) {}

protected:
    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level, const QString &message, int line, const QString &source) override {
        writeRenderLog(logFile_, QString("JavaScript level=%1 %2:%3 %4").arg(static_cast<int>(level)).arg(source).arg(line).arg(message));
    }

private:
    QFile &logFile_;
};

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
    for (auto element: ArticleRenderer::elements(document)) {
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
    // Include bundled scripts, styles and fonts so application upgrades invalidate old renders.
    static const auto resources = [] {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(qVersion());
        QStringList paths;
        QDirIterator files(":/web", QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) paths.append(files.next());
        paths.append(":/emoji.json");
        paths.sort();
        for (const auto &path: paths) {
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                hash.addData(path.toUtf8());
                hash.addData(file.readAll());
            }
        }
        return hash.result();
    }();
    return resources + QCoreApplication::translate("Web", "zh-CN").toUtf8();
}

class ExportRequests : public QWebEngineUrlRequestInterceptor {
public:
    using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;
    void interceptRequest(QWebEngineUrlRequestInfo &info) override {
        // Authored images are packaged by the caller, not fetched by the renderer.
        if (info.resourceType() == QWebEngineUrlRequestInfo::ResourceTypeImage && info.requestUrl().scheme() != "data") info.block(true);
    }
};
QString json(const QJsonObject &object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}
QVariant evaluate(QWebEnginePage &page, const QString &script) {
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    auto result = std::make_shared<QVariant>();
    const QPointer<QEventLoop> guard(&loop);
    page.runJavaScript(script, [result, guard](const QVariant &value) {
        *result = value;
        if (guard) guard->quit();
    });
    timeout.start(60000);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return *result;
}
}

ArticleRenderer::ArticleRenderer(const QString &notebookPath, const QString &cacheGroup, QString foreground)
    : notebookRoot_(notebookPath), foreground_(std::move(foreground)) {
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
    static const QRegularExpression emptyTag(R"(<(div|article|span|a|p|section|aside|figure|figcaption|nav|ol|ul|li|pre|code|table|thead|tbody|tr|td|th)(\s[^<>]*?)?/>)");
    markup.replace(emptyTag, R"(<\1\2></\1>)");
    return markup;
}

QByteArray ArticleRenderer::cacheKey(const QString &markdown, bool native) const {
    QByteArray style;
    QDataStream stream(&style, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << QByteArrayLiteral("article-v7") << QByteArray(APP_VERSION) << native << rendererFingerprint()
           << QGuiApplication::font() << foreground_ << strict_;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(style);
    hash.addData(markdown.toUtf8());
    return hash.result().toHex() + '\n';
}

bool ArticleRenderer::render(const QString &markdown, const QString &documentId, const QString &directory, QDomDocument &document, QString *error) {
    writeRenderLog(logFile_, "Article begin: " + documentId + " characters=" + QString::number(markdown.size()));
    // Cache before callers resolve links, number chapters or package authored images.
    // PlantUML and Python can read external files, so those articles must be rendered again.
    bool cacheable = !markdown.contains("plantuml", Qt::CaseInsensitive) && !markdown.contains("puml", Qt::CaseInsensitive) && !markdown.contains("pyplot", Qt::CaseInsensitive);
    const auto path = cachePath(documentId);
    const auto article = parseArticleMarkdown(markdown);
    bool native = canRenderArticle(markdown, article, true, true, !DiagramRuntime::graphviz().isEmpty(), true, true, true, true, true, true, true, true);
#ifdef QSNOTE_BUILD_PERF
    if (forceWeb_) native = false;
#endif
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
    if (native) {
        int pyplotIndex = 0;
        for (const auto &node : article.nodes) {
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
                if (snapshots.contains(id)) continue;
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
                    native = false;
                    break;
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
        if (!sources.isEmpty() || !pyplotBlocks.isEmpty()) cacheable = false;
        // Disabled or out-of-notebook pyplot in loose mode needs Prism Python highlighting.
        if (!pyplotBlocks.isEmpty() && !strict_ && !PyplotEnvironment::executionError(notebookRoot_, directory).isEmpty()) {
            native = false;
        }
    }
    const auto key = cacheKey(markdown, native);
    QFile cache(path);
    if (cacheable && cache.open(QIODevice::ReadOnly)) {
        const auto data = cache.readAll();
        const bool cached = data.startsWith(key) && parseArticle(QString::fromUtf8(data.mid(key.size())), document)
            && document.documentElement().tagName() == "article";
        cache.close();
        if (cached) { writeRenderLog(logFile_, "Cache hit: " + documentId); return true; }
    }
    writeRenderLog(logFile_, "Cache miss; rendering article");
    bool rendered = false;
    if (native) {
        writeRenderLog(logFile_, "Rendering native article");
        QJsonObject plantUml;
        QJsonObject pyplot;
        QJsonObject graphviz;
        QJsonObject math;
        for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it) {
            const auto image = std::visit([](const auto &renderer) { return renderer.snapshot(); }, it.value());
            QBuffer buffer;
            if (!image.save(&buffer, "PNG")) {
                *error = QCoreApplication::translate("Web", "图片转换失败。");
                return false;
            }
            graphviz[it.key()] = QJsonObject{{"png", QString::fromLatin1(buffer.data().toBase64())},
                                             {"width", image.width() / 2}, {"height", image.height() / 2}};
        }
        bool pyplotError = false;
        rendered = renderPlantUml(sources, plantUml, error)
            && renderPyplot(pyplotBlocks, directory, pyplot, error, &pyplotError)
            && renderGraphviz(graphvizBlocks, graphviz, error)
            && renderLayerArch(layerArchBlocks, graphviz, error)
            && renderSimplePlot(simplePlotBlocks, graphviz, error)
            && renderFunctionPlot(functionPlotBlocks, graphviz, error)
            && renderFlowchart(flowchartBlocks, graphviz, error)
            && renderWaveDrom(waveDromBlocks, graphviz, error)
            && renderMath(mathFormulas, math, error);
        if (rendered) {
            if (pyplotError) {
                // Reuse already-computed graphics so fallback does not re-execute Python or PlantUML.
                rendered = renderUncached(markdown, directory, document, error, cacheable, &plantUml, &pyplot);
            } else {
                document = renderNative(article, plantUml, pyplot, graphviz, math);
            }
        }
    } else {
        rendered = renderUncached(markdown, directory, document, error, cacheable);
    }
    if (!rendered) {
        writeRenderLog(logFile_, "Article failed: " + documentId + " error=" + *error);
        if (logFile_.isOpen() && logFile_.error() == QFileDevice::NoError) {
            *error += '\n' + QCoreApplication::translate("ArticleRenderer", "渲染日志：%1").arg(logFile_.fileName());
        } else {
            *error += '\n' + QCoreApplication::translate("ArticleRenderer", "无法写入渲染日志：%1（%2）").arg(logFile_.fileName(), logFile_.errorString());
        }
        return false;
    }
    writeRenderLog(logFile_, "Article completed: " + documentId);
    // Cache failures must not prevent preview or export.
    if (cacheable && QDir().mkpath(cacheDirectory_)) {
        QSaveFile output(path);
        const auto data = key + document.toByteArray(-1);
        if (output.open(QIODevice::WriteOnly) && output.write(data) == data.size()) output.commit();
    }
    return true;
}

bool ArticleRenderer::renderPlantUml(const QVariantList &sources, QJsonObject &plantUml, QString *error) {
    for (const auto &value: sources) {
        const auto source = value.toString();
        if (plantUml.contains(source)) continue;
        writeRenderLog(logFile_, "PlantUML begin: " + source);
        PlantUmlRenderer renderer;
        QEventLoop loop;
        QByteArray png;
        QString message;
        QObject::connect(&renderer, &PlantUmlRenderer::finished, &loop, [&](const QByteArray &data, const QString &failure) {
            png = data; message = failure; loop.quit();
        });
        QTimer::singleShot(0, &renderer, [&] { renderer.render(source); });
        loop.exec(QEventLoop::ExcludeUserInputEvents);
        if (!message.isEmpty()) {
            if (strict_) { *error = "PlantUML：" + message; return false; }
            writeRenderLog(logFile_, "PlantUML fallback: " + message);
            plantUml[source] = QJsonObject{{"error", message}};
            continue;
        }
        writeRenderLog(logFile_, "PlantUML completed: bytes=" + QString::number(png.size()));
        plantUml[source] = QString::fromLatin1(png.toBase64());
    }
    return true;
}

bool ArticleRenderer::renderPyplot(const QVariantList &blocks, const QString &directory, QJsonObject &pyplot, QString *error, bool *hadError) {
    if (hadError) *hadError = false;
    for (const auto &value: blocks) {
        const auto block = value.toMap();
        const auto source = block.value("source").toString();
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
            if (hadError) *hadError = true;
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
        // Match article-export.js: body 1024 px with 16 px horizontal padding -> 992 px.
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
        const auto result = MathRenderer::render(tex, display, 16.0, fg, 2.0);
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

bool ArticleRenderer::renderUncached(const QString &markdown, const QString &directory, QDomDocument &document, QString *error, bool &cacheable,
                                     const QJsonObject *precomputedPlantUml, const QJsonObject *precomputedPyplot) {
    if (!browser_) {
        writeRenderLog(logFile_, "Loading renderer resources");
        browser_ = std::make_unique<ExportPage>(logFile_);
        installWebTranslations(browser_.get());
        browser_->setUrlRequestInterceptor(new ExportRequests(browser_.get()));
        browser_->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
        browser_->settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        bool loaded = false;
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(browser_.get(), &QWebEnginePage::loadFinished, &loop, [&](bool ok) { loaded = ok; loop.quit(); });
        timeout.start(60000);
        QFile preview(":/web/preview.html");
        if (!preview.open(QIODevice::ReadOnly)) { *error = QCoreApplication::translate("ArticleRenderer", "无法读取预览资源。"); return false; }
        auto html = QString::fromUtf8(preview.readAll());
        html.remove("<script src=\"qrc:///qtwebchannel/qwebchannel.js\"></script>");
        html.replace("<script src=\"preview.js\"></script>", "<script src=\"article-export.js\"></script>");
        browser_->setHtml(html, QUrl("qrc:/web/"));
        loop.exec(QEventLoop::ExcludeUserInputEvents);
        if (!loaded) { *error = QCoreApplication::translate("ArticleRenderer", "无法加载正文渲染器。"); return false; }
    }
    writeRenderLog(logFile_, "Preparing Markdown");
    const auto prepared = evaluate(*browser_, "(function(input){try{return qsnoteExport.prepare(input.text)}catch(error){return {error:qsnoteTranslations.mathError+error.message}}})("
                                   + json({{"text", markdown}}) + ")").toMap();
    if (prepared.isEmpty() || prepared.contains("error")) {
        *error = prepared.value("error", QCoreApplication::translate("ArticleRenderer", "正文渲染超时。")).toString();
        return false;
    }
    if (prepared.contains("html")) {
        if (parseArticle(prepared.value("html").toString(), document)) return true;
        *error = QCoreApplication::translate("ArticleRenderer", "无法读取正文渲染结果。");
        return false;
    }
    // HTML code elements may spell the language using character entities.
    if (!prepared.value("pyplot").toList().isEmpty() || !prepared.value("plantUml").toList().isEmpty()) cacheable = false;
    QJsonObject mindmaps;
    for (const auto &entry : prepared.value("mindmaps").toList()) {
        const auto source = entry.toString();
        mindmaps.insert(source, MarkmapRenderer::fromMermaid(source));
    }
    QJsonObject plantUml;
    if (precomputedPlantUml) plantUml = *precomputedPlantUml;
    else if (!renderPlantUml(prepared.value("plantUml").toList(), plantUml, error)) return false;
    QJsonObject pyplot;
    if (precomputedPyplot) pyplot = *precomputedPyplot;
    else if (!renderPyplot(prepared.value("pyplot").toList(), directory, pyplot, error)) return false;
    QString mathCss;
    if (prepared.value("math").toBool()) {
        writeRenderLog(logFile_, "Loading math styles and fonts");
        mathCss = embeddedMathStylesheet(error);
        if (mathCss.isEmpty()) { *error = QCoreApplication::translate("ArticleRenderer", "无法读取公式字体和样式。") + "\n" + *error; return false; }
    }
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    bool finished = false;
    QObject::connect(browser_.get(), &QWebEnginePage::titleChanged, &loop, [&](const QString &title) {
        if (title == "article-export-ready") { finished = true; loop.quit(); }
    });
    timeout.start(60000);
    // Rasterised formulas keep the article foreground so exported books stay readable in dark mode.
    const auto mathColor = foreground_.isEmpty() ? QStringLiteral("#24292f") : foreground_;
    browser_->runJavaScript("document.title='rendering';qsnoteExport.finish(" + json(plantUml) + "," + json(pyplot) + ","
                            + json({{"css", mathCss}}) + ".css," + json({{"color", mathColor}}) + ".color,"
                            + (strict_ ? QStringLiteral("true") : QStringLiteral("false")) + "," + json(mindmaps) + ")");
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!finished) { *error = QCoreApplication::translate("ArticleRenderer", "正文渲染超时：") + evaluate(*browser_, "window.exportStage").toString(); return false; }
    const auto result = evaluate(*browser_, "window.exportResult").toMap();
    if (result.contains("error")) { *error = result.value("error").toString(); return false; }
    if (!parseArticle(result.value("html").toString(), document)) { *error = QCoreApplication::translate("ArticleRenderer", "无法读取正文渲染结果。"); return false; }
    return true;
}
