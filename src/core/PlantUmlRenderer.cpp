#include "PlantUmlRenderer.h"
#include "DiagramRuntime.h"
#include <QBuffer>
#include <QCache>
#include <QCoreApplication>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QtMath>

namespace {
QMutex &plantUmlCacheMutex() {
    static QMutex mutex;
    return mutex;
}

QCache<QString, QByteArray> &plantUmlSvgCache() {
    static QCache<QString, QByteArray> cache(2048);
    return cache;
}
QString injectDefaultTheme(QString text) {
    static const QRegularExpression startAnyRe(R"(^\s*@start(\w+)\b[^\n]*)", QRegularExpression::MultilineOption);
    static const QRegularExpression customThemeRe(R"(^\s*(?:!theme\b|skinparam\b))", QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    const auto match = startAnyRe.match(text);
    if (!match.hasMatch()) {
        text = QStringLiteral("@startuml\n") + text + QStringLiteral("\n@enduml\n");
    }
    const auto startMatch = startAnyRe.match(text);
    if (!startMatch.hasMatch() || startMatch.captured(1).compare(QLatin1String("uml"), Qt::CaseInsensitive) != 0) {
        return text;
    }
    if (customThemeRe.match(text).hasMatch()) return text;
    static const QString themeHeader = QStringLiteral(
        "\nskinparam backgroundColor transparent\n"
        "skinparam shadowing false\n"
        "skinparam roundCorner 10\n"
        "skinparam defaultFontName SansSerif\n"
        "skinparam defaultFontColor #1e293b\n"
        "skinparam arrowColor #64748b\n"
        "skinparam arrowThickness 1.35\n"
        "skinparam sequenceLifeLineBorderColor #cbd5e1\n"
        "skinparam participantBackgroundColor #f4f2ff\n"
        "skinparam participantBorderColor #8b7ad8\n"
        "skinparam actorBackgroundColor #f4f2ff\n"
        "skinparam actorBorderColor #8b7ad8\n"
        "skinparam classBackgroundColor #ffffff\n"
        "skinparam classHeaderBackgroundColor #f4f2ff\n"
        "skinparam classBorderColor #8b7ad8\n"
        "skinparam activityBackgroundColor #f4f2ff\n"
        "skinparam activityBorderColor #8b7ad8\n"
        "skinparam stateBackgroundColor #f4f2ff\n"
        "skinparam stateBorderColor #8b7ad8\n"
        "skinparam componentBackgroundColor #f4f2ff\n"
        "skinparam componentBorderColor #8b7ad8\n"
        "skinparam noteBackgroundColor #fffbeb\n"
        "skinparam noteBorderColor #d9b85c");
    text.insert(startMatch.capturedEnd(), themeHeader);
    return text;
}
} // namespace

PlantUmlRenderer::PlantUmlRenderer(QObject *parent) : QObject(parent) {
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] { process_.kill(); });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        timeout_.stop();
        emit finished({}, QCoreApplication::translate("PlantUmlRenderer", "无法启动 PlantUML：") + process_.errorString());
    });
    connect(&process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        const bool timedOut = !timeout_.isActive();
        timeout_.stop();
        const auto svg = process_.readAllStandardOutput();
        if (timedOut) {
            emit finished({}, QCoreApplication::translate("PlantUmlRenderer", "PlantUML 渲染超时。"));
        } else if (status != QProcess::NormalExit || exitCode != 0 || !svg.contains("<svg")) {
            const auto details = QString::fromUtf8(process_.readAllStandardError()).trimmed().right(2000);
            emit finished({}, QCoreApplication::translate("PlantUmlRenderer", "PlantUML 渲染失败：") + (details.isEmpty() ? QCoreApplication::translate("PlantUmlRenderer", "未生成有效 SVG 图像。") : details));
        } else {
            if (!cacheKey_.isEmpty()) {
                const QMutexLocker lock(&plantUmlCacheMutex());
                plantUmlSvgCache().insert(cacheKey_, new QByteArray(svg), qMax(1, static_cast<int>(svg.size() / 1024)));
            }
            emit finished(svg, {});
        }
    });
}

QByteArray PlantUmlRenderer::cachedSvg(const QString &source) {
    const QMutexLocker lock(&plantUmlCacheMutex());
    const auto *cached = plantUmlSvgCache().object(source);
    return cached ? *cached : QByteArray();
}

PlantUmlRenderer::Rasterized PlantUmlRenderer::rasterizeSvg(const QByteArray &svg, qreal scale, qreal zoom, bool encodePng) {
    QSvgRenderer renderer(svg);
    if (!renderer.isValid()) return {};
    const QRectF vb = renderer.viewBoxF();
    const QSize def = renderer.defaultSize();
    const qreal width = vb.width() > 0 ? vb.width() : def.width();
    const qreal height = vb.height() > 0 ? vb.height() : def.height();
    if (!(width > 0 && height > 0)) return {};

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
    return {png, image, logical, QSizeF(width, height)};
}

void PlantUmlRenderer::render(const QString &source) {
    cancelled_ = false;
    cacheKey_ = source;
    if (const auto cached = cachedSvg(source); !cached.isEmpty()) {
        QTimer::singleShot(0, this, [this, cached] {
            if (!cancelled_) emit finished(cached, {});
        });
        return;
    }
#ifdef Q_OS_WIN
    const auto command = DiagramRuntime::plantUml();
    if ((command.executable.isEmpty() && command.error.isEmpty()) || DiagramRuntime::graphviz().isEmpty()) {
        DiagramRuntime::ensureAvailable(true, true, this, [this, source](const QString &error) {
            if (cancelled_) return;
            if (!error.isEmpty()) {
                emit finished({}, error);
                return;
            }
            startProcess(source);
        });
        return;
    }
#endif
    startProcess(source);
}

void PlantUmlRenderer::startProcess(const QString &source) {
    const auto command = DiagramRuntime::plantUml();
    auto executable = command.executable;
    if (executable.isEmpty()) {
        emit finished({}, command.error.isEmpty() ? QCoreApplication::translate("PlantUmlRenderer", "未找到 PlantUML，请允许自动下载图表运行时，或手动安装 PlantUML 和 Graphviz。") : command.error);
        return;
    }
    const QString text = injectDefaultTheme(source);
    connect(&process_, &QProcess::started, this, [this, text] {
        process_.write(text.toUtf8());
        process_.closeWriteChannel();
    });
    timeout_.start(30000);
    auto arguments = command.arguments;
    arguments.append({"-pipe", "-tsvg", "-charset", "UTF-8", "-failfast2"});
#ifdef Q_OS_WIN
    if (executable.endsWith(".bat", Qt::CaseInsensitive) || executable.endsWith(".cmd", Qt::CaseInsensitive)) {
        arguments.prepend(executable);
        arguments.prepend("/c");
        executable = qEnvironmentVariable("COMSPEC", "cmd.exe");
    }
#endif
    process_.setProcessEnvironment(DiagramRuntime::environment());
    process_.start(executable, arguments);
}
