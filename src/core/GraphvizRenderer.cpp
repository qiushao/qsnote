#include "GraphvizRenderer.h"
#include "DiagramRuntime.h"
#include <QBuffer>
#include <QCache>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QtMath>

namespace {
QMutex &graphvizCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QCache<QString, QByteArray> &graphvizSvgCache() {
    static QCache<QString, QByteArray> cache(2048);
    return cache;
}
QString resolveFontFamily(const QString &value) {
    if (!value.contains(',')) return value;
    QString fallback;
    for (const auto &raw : value.split(',', Qt::SkipEmptyParts)) {
        const auto part = raw.trimmed();
        const auto lower = part.toLower();
        if (lower == "serif" || lower == "sans-serif" || lower == "monospace") {
            if (fallback.isEmpty()) fallback = lower;
            continue;
        }
        if (QFontDatabase::hasFamily(part)) return part;
    }
    return fallback.isEmpty() ? value.section(',', 0, 0).trimmed() : fallback;
}

QString defaultGraphvizFont() {
    for (const auto *name : {"Noto Sans CJK SC", "PingFang SC", "Microsoft YaHei", "Liberation Sans", "Arial", "DejaVu Sans"}) {
        if (QFontDatabase::hasFamily(QLatin1String(name))) return QLatin1String(name);
    }
    return QStringLiteral("Sans");
}

qreal parseSvgLength(const QString &value, qreal fallback) {
    static const QRegularExpression pattern(R"(^\s*([0-9]+(?:\.[0-9]+)?)\s*(pt|px)?\s*$)");
    const auto match = pattern.match(value);
    if (!match.hasMatch()) return fallback;
    const qreal number = match.captured(1).toDouble();
    return match.captured(2) == "pt" ? number * (4.0 / 3.0) : number;
}
}

GraphvizRenderer::GraphvizRenderer(QObject *parent) : QObject(parent) {
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] { process_.kill(); });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        timeout_.stop();
        emit finished({}, QCoreApplication::translate("InplacePreview", "无法启动 Graphviz：") + process_.errorString());
    });
    connect(&process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        const bool timedOut = !timeout_.isActive();
        timeout_.stop();
        const auto svg = process_.readAllStandardOutput();
        if (timedOut) {
            emit finished({}, QCoreApplication::translate("GraphvizRenderer", "Graphviz 渲染超时。"));
        } else if (status != QProcess::NormalExit || exitCode != 0 || !svg.contains("<svg")) {
            const auto details = QString::fromUtf8(process_.readAllStandardError()).trimmed().right(2000);
            emit finished({}, QCoreApplication::translate("InplacePreview", "Graphviz 渲染失败：")
                              + (details.isEmpty() ? QCoreApplication::translate("GraphvizRenderer", "未生成有效 SVG 图像。") : details));
        } else {
            if (!cacheKey_.isEmpty()) {
                const QMutexLocker lock(&graphvizCacheMutex());
                graphvizSvgCache().insert(cacheKey_, new QByteArray(svg), qMax(1, static_cast<int>(svg.size() / 1024)));
            }
            emit finished(svg, {});
        }
    });
}

bool GraphvizRenderer::isGraphvizLanguage(const QString &language) {
    const auto lower = language.toLower();
    return lower == "dot" || lower == "graphviz" || lower == "neato" || lower == "twopi"
        || lower == "circo" || lower == "fdp" || lower == "sfdp" || lower == "osage" || lower == "patchwork";
}

QString GraphvizRenderer::engineForLanguage(const QString &language) {
    const auto lower = language.toLower();
    return lower == "graphviz" ? QStringLiteral("dot") : lower;
}

QByteArray GraphvizRenderer::cachedSvg(const QString &source, const QString &language) {
    const QString key = engineForLanguage(language) + '\n' + source;
    const QMutexLocker lock(&graphvizCacheMutex());
    const auto *cached = graphvizSvgCache().object(key);
    return cached ? *cached : QByteArray();
}

QByteArray GraphvizRenderer::normalizeSvg(const QByteArray &svg) {
    auto text = QString::fromUtf8(svg);
    // Keep plaintext/plain/none nodes transparent even when default -Nstyle=filled,rounded is active.
    text.replace(QStringLiteral(R"(fill="#f4f2ff" stroke="transparent")"), QStringLiteral(R"(fill="none" stroke="none")"));

    static const QRegularExpression familyRe(R"re(font-family="([^"]*,[^"]*)")re");
    QString out;
    out.reserve(text.size());
    qsizetype cursor = 0;
    auto it = familyRe.globalMatch(text);
    while (it.hasNext()) {
        const auto match = it.next();
        out += QStringView(text).mid(cursor, match.capturedStart(1) - cursor);
        out += resolveFontFamily(match.captured(1));
        cursor = match.capturedEnd(1);
    }
    if (!cursor) return text.toUtf8();
    out += QStringView(text).mid(cursor);
    return out.toUtf8();
}

GraphvizRenderer::Rasterized GraphvizRenderer::rasterizeSvg(const QByteArray &svg, qreal scale, qreal zoom, bool encodePng) {
    const auto normalized = normalizeSvg(svg);
    QSvgRenderer renderer(normalized);
    if (!renderer.isValid()) return {};
    const QRectF vb = renderer.viewBoxF();
    const QSize def = renderer.defaultSize();
    const qreal width = vb.width() > 0 ? vb.width() : def.width();
    const qreal height = vb.height() > 0 ? vb.height() : def.height();
    if (!(width > 0 && height > 0)) return {};

    // Read <svg width="..." height="..."> for CSS pt->px interactive reading size.
    QSizeF display(width * (4.0 / 3.0), height * (4.0 / 3.0));
    static const QRegularExpression svgTag(R"re(<svg\b[^>]*>)re");
    static const QRegularExpression widthAttr(R"re(\bwidth="([^"]+)")re");
    static const QRegularExpression heightAttr(R"re(\bheight="([^"]+)")re");
    const auto header = svgTag.match(QString::fromUtf8(normalized.left(1024))).captured(0);
    if (!header.isEmpty()) {
        const auto wMatch = widthAttr.match(header);
        const auto hMatch = heightAttr.match(header);
        if (wMatch.hasMatch() && hMatch.hasMatch()) {
            display = QSizeF(parseSvgLength(wMatch.captured(1), display.width()),
                             parseSvgLength(hMatch.captured(1), display.height()));
        }
    }

    const QSize logical(qMax(1, qCeil(width * zoom)), qMax(1, qCeil(height * zoom)));
    const QSize pixels(qMax(1, qCeil(logical.width() * scale)), qMax(1, qCeil(logical.height() * scale)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    renderer.render(&painter, QRectF(QPointF(0, 0), QSizeF(pixels)));
    painter.end();

    QByteArray png;
    if (encodePng) {
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG")) return {};
    }
    return {png, image, logical, display};
}

void GraphvizRenderer::render(const QString &source, const QString &language, bool allowDownload) {
    cancelled_ = false;
    cacheKey_ = engineForLanguage(language) + '\n' + source;
    if (const auto cached = cachedSvg(source, language); !cached.isEmpty()) {
        QTimer::singleShot(0, this, [this, cached] {
            if (!cancelled_) emit finished(cached, {});
        });
        return;
    }
#ifdef Q_OS_WIN
    if (allowDownload && DiagramRuntime::graphviz().isEmpty()) {
        DiagramRuntime::ensureAvailable(false, true, this, [this, source, language](const QString &error) {
            if (cancelled_) return;
            if (!error.isEmpty()) {
                emit finished({}, error);
                return;
            }
            startProcess(source, language);
        });
        return;
    }
#else
    Q_UNUSED(allowDownload);
#endif
    startProcess(source, language);
}

void GraphvizRenderer::startProcess(const QString &source, const QString &language) {
    const auto executable = DiagramRuntime::graphviz();
    if (executable.isEmpty()) {
        emit finished({}, QCoreApplication::translate("InplacePreview", "未找到 Graphviz，请允许自动下载图表运行时，或手动安装 Graphviz。"));
        return;
    }
    connect(&process_, &QProcess::started, this, [this, source] {
        process_.write(source.toUtf8());
        process_.closeWriteChannel();
    });
    timeout_.start(30000);
    process_.setProcessEnvironment(DiagramRuntime::environment());
    const QString fontName = defaultGraphvizFont();
    const QStringList args{
        QStringLiteral("-K") + engineForLanguage(language),
        QStringLiteral("-Tsvg"),
        QStringLiteral("-Gbgcolor=transparent"),
        QStringLiteral("-Gpad=0.2"),
        QStringLiteral("-Gcolor=#cbd5e1"),
        QStringLiteral("-Gstyle=rounded"),
        QStringLiteral("-Gfontname=") + fontName,
        QStringLiteral("-Gfontcolor=#1e293b"),
        QStringLiteral("-Nfontname=") + fontName,
        QStringLiteral("-Nfontsize=13"),
        QStringLiteral("-Nfontcolor=#1e293b"),
        QStringLiteral("-Ncolor=#8b7ad8"),
        QStringLiteral("-Nfillcolor=#f4f2ff"),
        QStringLiteral("-Nstyle=filled,rounded"),
        QStringLiteral("-Npenwidth=1.35"),
        QStringLiteral("-Efontname=") + fontName,
        QStringLiteral("-Efontsize=11"),
        QStringLiteral("-Efontcolor=#475569"),
        QStringLiteral("-Ecolor=#64748b"),
        QStringLiteral("-Epenwidth=1.35"),
        QStringLiteral("-Earrowsize=0.75")
    };
    process_.start(executable, args);
}
