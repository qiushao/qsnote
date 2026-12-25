#include "ArticleRenderer.h"
#include "ArticleParser.h"
#include "CodeSyntaxHighlighter.h"
#include "GraphvizRenderer.h"
#include "MathRenderer.h"

#include <QCoreApplication>

namespace {
QDomElement add(QDomNode parent, const QString &tag, const QString &style = {}) {
    auto element = parent.ownerDocument().createElement(tag);
    if (!style.isEmpty()) element.setAttribute("class", style);
    parent.appendChild(element);
    return element;
}

void text(QDomNode parent, const QString &value) {
    if (!value.isEmpty()) parent.appendChild(parent.ownerDocument().createTextNode(value));
}

void codeBlock(QDomElement parent, const ArticleNode &node) {
    const auto language = node.language;
    if (!language.isEmpty()) parent = add(parent, "div", "code-toolbar");
    auto figure = add(parent, "figure", "code-block");
    auto copy = add(figure, "button", "code-copy");
    copy.setAttribute("type", "button");
    text(copy, QCoreApplication::translate("Web", "复制"));
    auto pre = add(figure, "pre");
    auto code = add(pre, "code");
    if (!language.isEmpty()) {
        figure.setAttribute("data-language", language);
        pre.setAttribute("tabindex", "0");
        pre.setAttribute("class", "language-" + language);
        code.setAttribute("class", "language-" + language);
    }
    if (CodeSyntaxHighlighter::isPlainLanguage(language) || !CodeSyntaxHighlighter::supportsLanguage(language)) {
        text(code, node.text);
        return;
    }
    const auto lines = node.text.split('\n');
    const auto lineTokens = CodeSyntaxHighlighter::highlightLines(node.text, language, false);
    for (int row = 0; row < lines.size(); ++row) {
        const auto &line = lines.at(row);
        if (row >= lineTokens.size() || lineTokens.at(row).isEmpty()) {
            text(code, line);
        } else {
            int pos = 0;
            for (const auto &tok : lineTokens.at(row)) {
                const int start = qBound(pos, tok.start, static_cast<int>(line.size()));
                const int end = qBound(start, tok.start + tok.length, static_cast<int>(line.size()));
                if (start > pos) text(code, line.mid(pos, start - pos));
                if (end > start) {
                    QString cls = QStringLiteral("token ") + tok.cssClass;
                    if (tok.bold) cls += QStringLiteral(" bold");
                    if (tok.italic) cls += QStringLiteral(" italic");
                    text(add(code, "span", cls), line.mid(start, end - start));
                }
                pos = end;
            }
            if (pos < line.size()) text(code, line.mid(pos));
        }
        if (row + 1 < lines.size()) text(code, "\n");
    }
}

void imageElement(const QDomElement &parent, const ArticleNode &node, const ArticleImage &image) {
    auto element = add(parent, "img");
    element.setAttribute("src", node.url);
    element.setAttribute("alt", image.figure ? QString() : image.label);
    if (!node.title.isEmpty()) element.setAttribute("title", node.title);
    QStringList styles;
    auto dimension = [&](const QString &name, const QString &value) {
        if (value.isEmpty()) return;
        element.setAttribute(name, value);
        styles.append(name + ": " + value + (value.endsWith('%') ? ";" : "px;"));
    };
    dimension("width", image.width);
    dimension("height", image.height);
    if (!styles.isEmpty()) element.setAttribute("style", styles.join(' '));
    if (image.figure && !image.label.isEmpty()) text(add(parent, "figcaption"), image.label);
}

void tableCells(const ParsedArticle &article, const ArticleNode &table, const QDomElement &element,
                QList<QDomElement> &parents) {
    const auto &nodes = article.nodes;
    const auto &divider = nodes.at(table.children.at(1));
    text(element, "\n");
    QDomElement group;
    for (int i = 0; i < table.children.size(); ++i) {
        if (i == 1) continue;
        if (i == 0 || i == 2) {
            group = add(element, i == 0 ? "thead" : "tbody");
            text(element, "\n");
            text(group, "\n");
        }
        auto row = add(group, "tr");
        text(group, "\n");
        text(row, "\n");
        const auto &cells = nodes.at(table.children.at(i)).children;
        for (int j = 0; j < divider.children.size(); ++j) {
            auto cell = add(row, i == 0 ? "th" : "td");
            text(row, "\n");
            const auto marker = nodes.at(divider.children.at(j)).text.trimmed();
            const bool left = marker.startsWith(':');
            const bool right = marker.endsWith(':');
            if (left || right) cell.setAttribute("style", left && right ? "text-align:center" : left ? "text-align:left" : "text-align:right");
            if (j < cells.size()) {
                for (int child : nodes.at(cells.at(j)).children) parents[child] = cell;
            }
        }
    }
}
}

QDomDocument ArticleRenderer::renderNative(const ParsedArticle &article, const QJsonObject &plantUml, const QJsonObject &pyplot, const QJsonObject &graphviz, const QJsonObject &math) {
    QDomDocument document;
    auto root = document.createElement("article");
    root.setAttribute("xmlns", "http://www.w3.org/1999/xhtml");
    root.setAttribute("class", "qsnote-article");
    document.appendChild(root);

    // The flat tree is in source order. Assign each child its output parent
    // before visiting it, including cells and tight-list paragraphs without wrappers.
    const auto &nodes = article.nodes;
    QList<QDomElement> parents(nodes.size());
    QList<int> owners(nodes.size(), 0);
    int pyplotIndex = 0;
    for (int child : nodes.first().children) parents[child] = root;
    for (int i = 1; i < nodes.size(); ++i) {
        auto parent = parents.at(i);
        if (parent.isNull()) continue;
        const auto &node = nodes.at(i);
        const auto &owner = nodes.at(owners.at(i));
        QDomElement element;
        bool newline = node.type < CMARK_NODE_FIRST_INLINE;
        if (owner.type == CMARK_NODE_ITEM && node.type != CMARK_NODE_PARAGRAPH
            && !parent.lastChild().nodeValue().endsWith('\n')) text(parent, "\n");
        switch (node.type) {
        case CMARK_NODE_HEADING:
            element = add(parent, "h" + QString::number(node.level));
            element.setAttribute("id", node.id);
            break;
        case CMARK_NODE_BLOCK_QUOTE:
            element = add(parent, "blockquote");
            text(element, "\n");
            break;
        case CMARK_NODE_LIST:
            element = add(parent, node.listStart < 0 ? "ul" : "ol");
            if (node.listStart >= 0 && node.listStart != 1) element.setAttribute("start", node.listStart);
            text(element, "\n");
            break;
        case CMARK_NODE_ITEM:
            element = add(parent, "li");
            if (!owner.tight) text(element, "\n");
            if (node.checked) {
                parent.setAttribute("class", "contains-task-list");
                element.setAttribute("class", "task-list-item enabled");
            }
            break;
        case CMARK_NODE_PARAGRAPH:
            if (owner.type == CMARK_NODE_ITEM && nodes.at(owners.at(owners.at(i))).tight) {
                element = parent;
                newline = false;
            } else {
                const bool figure = node.children.size() == 1 && article.images.value(node.children.first()).figure;
                const bool standaloneMath = node.children.size() == 1
                    && nodes.at(node.children.first()).math == ArticleNode::MathKind::Display;
                element = add(parent, figure ? "figure" : (standaloneMath ? "div" : "p"));
            }
            if (owner.checked && owner.children.first() == i) {
                auto box = add(element, "input", "task-list-item-checkbox");
                box.setAttribute("type", "checkbox");
                box.setAttribute("disabled", "");
                if (*owner.checked) box.setAttribute("checked", "");
            }
            break;
        case CMARK_NODE_TABLE: tableCells(article, node, add(parent, "table"), parents); break;
        case CMARK_NODE_THEMATIC_BREAK: add(parent, "hr"); break;
        case CMARK_NODE_FORMULA_BLOCK: {
            const auto result = math.value(QStringLiteral("d\n") + node.text).toObject();
            auto wrap = add(parent, "div");
            auto image = add(wrap, "img", "math-display");
            const int width = result.value("width").toInt();
            const int height = result.value("height").toInt();
            image.setAttribute("width", width);
            image.setAttribute("height", height);
            image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
            image.setAttribute("alt", node.text);
            image.setAttribute("src", "data:image/png;base64," + result.value("png").toString());
            break;
        }
        case CMARK_NODE_CODE_BLOCK: {
            // article.js allocates an ID for every fence, including plain code.
            ++diagramId_;
            if (node.isPyplot()) {
                auto diagram = add(parent, "div", "diagram");
                diagram.setAttribute("id", "diagram-" + QString::number(diagramId_));
                auto image = add(diagram, "img");
                image.setAttribute("alt", "Python / matplotlib");
                image.setAttribute("src", "data:image/png;base64," + pyplot.value(QString::number(pyplotIndex++)).toString());
                break;
            }
            if (node.isGraphviz() || node.isLayerArch() || node.isSimplePlot() || node.isFunctionPlot() || node.isFlowchart() || node.isWaveDrom() || node.isMarkmap() || node.isMermaid()) {
                const auto prefix = node.isLayerArch() || node.isMarkmap() || node.isMermaid() ? node.language
                    : (node.isSimplePlot() ? QStringLiteral("plot")
                       : (node.isFunctionPlot() ? QStringLiteral("function-plot")
                          : (node.isFlowchart() ? QStringLiteral("flowchart")
                             : (node.isWaveDrom() ? QStringLiteral("wavedrom") : GraphvizRenderer::engineForLanguage(node.language)))));
                const auto result = graphviz.value(prefix + '\n' + node.text).toObject();
                if (result.contains("error")) {
                    text(add(add(parent, "pre"), "code", "language-" + node.language), node.text);
                    text(add(parent, "p", "render-error"), QCoreApplication::translate("Web", "图表渲染失败：")
                         + result.value("error").toString());
                } else {
                    auto diagram = add(parent, "div", "diagram");
                    diagram.setAttribute("id", "diagram-" + QString::number(diagramId_));
                    auto image = add(diagram, "img");
                    const int width = result.value("width").toInt();
                    const int height = result.value("height").toInt();
                    image.setAttribute("width", width);
                    image.setAttribute("height", height);
                    image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
                    const auto label = QCoreApplication::translate("Web", "图表");
                    image.setAttribute("alt", (node.isMermaid() ? QStringLiteral("Mermaid") : label) + ' ' + label);
                    image.setAttribute("src", "data:image/png;base64," + result.value("png").toString());
                }
                break;
            }
            if (node.isMathJax()) {
                const auto tex = MathRenderer::stripDelimiters(node.text);
                const auto result = math.value(QStringLiteral("d\n") + tex).toObject();
                auto wrap = add(parent, "div");
                auto image = add(wrap, "img", "math-display");
                const int width = result.value("width").toInt();
                const int height = result.value("height").toInt();
                image.setAttribute("width", width);
                image.setAttribute("height", height);
                image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
                image.setAttribute("alt", tex);
                image.setAttribute("src", "data:image/png;base64," + result.value("png").toString());
                break;
            }
            if (!node.isPlantUml()) {
                codeBlock(parent, node);
                break;
            }
            const auto result = plantUml.value(node.text);
            if (result.isObject()) {
                text(add(add(parent, "pre"), "code", "language-" + node.language), node.text);
                text(add(parent, "p", "render-error"), QCoreApplication::translate("Web", "图表渲染失败：")
                     + result.toObject().value("error").toString());
            } else {
                auto diagram = add(parent, "div", "diagram");
                diagram.setAttribute("id", "diagram-" + QString::number(diagramId_));
                auto image = add(diagram, "img");
                image.setAttribute("alt", QCoreApplication::translate("Web", "PlantUML 图表"));
                image.setAttribute("src", "data:image/png;base64," + result.toString());
            }
            break;
        }
        case CMARK_NODE_HTML_INLINE:
        case CMARK_NODE_HTML_BLOCK:
            // The only author comment admitted by canRenderArticle().
            parent.appendChild(document.createComment(" more "));
            newline = false;
            break;
        case CMARK_NODE_TEXT: text(parent, node.text); break;
        case CMARK_NODE_SOFTBREAK: text(parent, "\n"); break;
        case CMARK_NODE_LINEBREAK: add(parent, "br"); text(parent, "\n"); break;
        case CMARK_NODE_CODE: text(add(parent, "code"), node.text); break;
        case CMARK_NODE_STRONG: element = add(parent, "strong"); break;
        case CMARK_NODE_EMPH: element = add(parent, "em"); break;
        case CMARK_NODE_STRIKETHROUGH: element = add(parent, "s"); break;
        case CMARK_NODE_MARK: element = add(parent, "mark"); break;
        case CMARK_NODE_FORMULA_INLINE:
        case CMARK_NODE_CUSTOM_INLINE:
            if (node.math != ArticleNode::MathKind::None) {
                const bool display = node.math == ArticleNode::MathKind::Display;
                const auto result = math.value((display ? QStringLiteral("d\n") : QStringLiteral("i\n")) + node.text).toObject();
                const bool standalone = display && owner.type == CMARK_NODE_PARAGRAPH && owner.children.size() == 1;
                auto image = add(parent, "img", standalone ? "math-display" : "math-inline");
                const int width = result.value("width").toInt();
                const int height = result.value("height").toInt();
                image.setAttribute("width", width);
                image.setAttribute("height", height);
                if (standalone) {
                    image.setAttribute("style", QStringLiteral("width: %1px;").arg(width));
                } else {
                    const int descent = result.value("descent").toInt();
                    image.setAttribute("style", QStringLiteral("width: %1px; vertical-align: -%2px;").arg(width).arg(descent));
                }
                image.setAttribute("alt", node.text);
                image.setAttribute("src", "data:image/png;base64," + result.value("png").toString());
            } else if (node.script == ArticleNode::Script::Normal) {
                text(parent, node.text);
            } else {
                text(add(parent, node.script == ArticleNode::Script::Superscript ? "sup" : "sub"), node.text);
            }
            break;
        case CMARK_NODE_LINK:
            element = add(parent, "a");
            element.setAttribute("href", node.url);
            if (!node.title.isEmpty()) element.setAttribute("title", node.title);
            break;
        case CMARK_NODE_IMAGE: imageElement(parent, node, article.images.value(i)); break;
        default: Q_UNREACHABLE();
        }
        if (newline) text(parent, "\n");
        if (!element.isNull()) {
            for (int child : node.children) {
                parents[child] = element;
                owners[child] = i;
            }
        }
    }
    return document;
}
