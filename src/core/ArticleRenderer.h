#pragma once

#include <QDomDocument>
#include <QFile>
#include <QJsonObject>
#include <QString>

struct ParsedArticle;

// Pure-native Markdown, syntax highlighting, math and diagram renderer for export and docs.
class ArticleRenderer {
public:
    // foreground 为导出正文的前景色，用于栅格化的公式；同一条笔记按不同前景色分别缓存。
    ArticleRenderer(const QString &notebookPath, const QString &cacheGroup, QString foreground = {});
    ~ArticleRenderer();
    void setStrict(bool strict) { strict_ = strict; }
    bool render(const QString &markdown, const QString &documentId, const QString &directory, QDomDocument &document, QString *error);
    void removeCache(const QString &documentId);
    void clearCache();
    static QString stylesheet();
    static QList<QDomElement> elements(const QDomDocument &document);
    static QString html(const QDomDocument &document);

private:
#ifdef QSNOTE_BUILD_PERF
    friend int probeArticleCache();
    friend int probeArticles(bool filters, bool forceWeb);
    friend int probePyplotExport(bool forceWeb);
#endif
    [[nodiscard]] QByteArray cacheKey(const QString &markdown) const;
    [[nodiscard]] QString cachePath(const QString &documentId) const;
    bool renderPlantUml(const QVariantList &sources, QJsonObject &plantUml, QString *error);
    bool renderPyplot(const QVariantList &blocks, const QString &directory, QJsonObject &pyplot, QString *error);
    bool renderGraphviz(const QVariantList &blocks, QJsonObject &graphviz, QString *error);
    bool renderLayerArch(const QVariantList &blocks, QJsonObject &diagrams, QString *error);
    bool renderSimplePlot(const QVariantList &blocks, QJsonObject &diagrams, QString *error);
    bool renderFunctionPlot(const QVariantList &blocks, QJsonObject &diagrams, QString *error);
    bool renderFlowchart(const QVariantList &blocks, QJsonObject &diagrams, QString *error);
    bool renderWaveDrom(const QVariantList &blocks, QJsonObject &diagrams, QString *error);
    bool renderMath(const QList<QPair<bool, QString>> &formulas, QJsonObject &math, QString *error);
    QDomDocument renderNative(const ParsedArticle &article, const QJsonObject &plantUml, const QJsonObject &pyplot = {}, const QJsonObject &graphviz = {}, const QJsonObject &math = {});
    int diagramId_ = 0;
    QFile logFile_;
    QString notebookRoot_;
    QString cacheDirectory_;
    QString foreground_;
    bool strict_ = true;
};
