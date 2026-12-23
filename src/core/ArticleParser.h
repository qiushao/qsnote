#pragma once

#include <QList>
#include <QString>
#include <cmark.h>
#include <optional>

struct ArticleNode {
    enum class Script { Normal, Subscript, Superscript };
    Script script = Script::Normal;
    cmark_node_type type = CMARK_NODE_NONE;
    int start = -1;
    int end = -1;
    QList<int> children;
    QString text;
    QString url;
    QString title;
    QString id;
    QString language;
    int level = 0;
    int listStart = -1;
    bool tight = false;
    std::optional<bool> checked;
};

struct ParsedArticle {
    // Depth-first order. All indices refer to nodes. Ranges are UTF-16 [start, end).
    QList<ArticleNode> nodes;
    QList<int> headings;
    QList<int> contents;
    QList<int> resources;
    QList<int> footnotes;
};

ParsedArticle parseArticleMarkdown(const QString &source);
