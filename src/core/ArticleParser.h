#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <cmark.h>
#include <optional>

struct ArticleNode {
    enum class Script { Normal, Subscript, Superscript };
    enum class MathKind { None, Inline, Display };
    Script script = Script::Normal;
    MathKind math = MathKind::None;
    cmark_node_type type = CMARK_NODE_NONE;
    int start = -1;
    int end = -1;
    QList<int> children;
    QString text;
    QString url;
    QString title;
    QString id;
    QString language;
    QString mathTag;
    int level = 0;
    int listStart = -1;
    bool tight = false;
    std::optional<bool> checked;

    [[nodiscard]] bool isPlantUml() const {
        return type == CMARK_NODE_CODE_BLOCK && (language == "plantuml" || language == "puml");
    }
    [[nodiscard]] bool isPyplot() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "pyplot";
    }
    [[nodiscard]] bool isGraphviz() const {
        return type == CMARK_NODE_CODE_BLOCK
            && (language == "dot" || language == "graphviz" || language == "neato" || language == "twopi"
                || language == "circo" || language == "fdp" || language == "sfdp" || language == "osage" || language == "patchwork");
    }
    [[nodiscard]] bool isLayerArch() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "layer-arch";
    }
    [[nodiscard]] bool isSimplePlot() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "plot";
    }
    [[nodiscard]] bool isFunctionPlot() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "function-plot";
    }
    [[nodiscard]] bool isFlowchart() const {
        return type == CMARK_NODE_CODE_BLOCK && (language == "flow" || language == "flowchart");
    }
    [[nodiscard]] bool isMermaid() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "mermaid";
    }
    [[nodiscard]] bool isMarkmap() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "markmap";
    }
    [[nodiscard]] bool isWaveDrom() const {
        return type == CMARK_NODE_CODE_BLOCK && (language == "wave" || language == "wavedrom");
    }
    [[nodiscard]] bool isMathJax() const {
        return type == CMARK_NODE_CODE_BLOCK && language == "mathjax";
    }
};

struct ArticleImage {
    QString label;
    QString width;
    QString height;
    bool figure = false;
};

struct ArticleContainer {
    QString kind;
    QString title;
    int start;
    int end;
    QList<int> blocks;
};

struct ParsedArticle {
    // Depth-first order. All indices refer to nodes. Ranges are UTF-16 [start, end).
    QList<ArticleNode> nodes;
    QList<int> headings;
    QList<int> contents;
    QList<ArticleContainer> containers;
    QList<int> keySteps;
    QList<int> resources;
    QHash<int, ArticleImage> images;
    QList<int> footnotes;
    QString metadata;
    QList<int> markers;
    int excerptEnd = -1;
};

ParsedArticle parseArticleMarkdown(const QString &source);
bool canRenderArticle(const QString &source, const ParsedArticle &article, bool allowPlantUml = false, bool allowPyplot = false, bool allowGraphviz = false, bool allowLayerArch = false, bool allowSimplePlot = false, bool allowFunctionPlot = false, bool allowFlowchart = false, bool allowWaveDrom = false, bool allowMarkmap = false, bool allowMermaid = false, bool allowMath = false);
