#include "ui/MarkdownPreview.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QTimer>
#include <chrono>

static int rssKiB(qint64 pid) {
    QFile file(QString("/proc/%1/status").arg(pid));
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto &line : file.readAll().split('\n')) {
            if (line.startsWith("VmRSS:")) return line.simplified().split(' ').at(1).toInt();
        }
    }
    qFatal("Cannot get process RSS");
}

static QVariant evaluate(MarkdownPreview &view, const QString &code) {
    QEventLoop loop;
    QVariant result;
    view.page()->runJavaScript(code, [&](const QVariant &v) {
        result = v;
        loop.quit();
    });
    loop.exec();
    if (!result.isValid()) qFatal("Preview script failed");
    return result;
}

static double render(MarkdownPreview &view, const QString &text, const QString &id) {
    QEventLoop loop;
    int completed = -1;
    QObject::connect(view.findChild<PreviewBridge *>(), &PreviewBridge::renderedReceived, &loop, [&](int revision) {
        completed = revision;
        loop.quit();
    });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    QElapsedTimer timer;
    timer.start();
    view.setMarkdown(text, id, QDir::currentPath());
    loop.exec();
    if (completed != view.revision()) qFatal("Unexpected preview revision %d", completed);
    return timer.nsecsElapsed() / 1e6;
}

int benchmarkPreview() {
    MarkdownPreview view;
    view.resize(1200, 760);
    view.show();
    printf("page startup %.2f ms\n", render(view, "", "blank"));
    QImage image(512, 512, QImage::Format_RGB32);
    image.fill(Qt::blue);
    if (!image.save("sample.png")) qFatal("Cannot create preview fixture");
    evaluate(view, R"JS((() => {
        const transport = qt.webChannelTransport;
        const receive = transport.onmessage;
        transport.onmessage = event => {
            const now = performance.now();
            if (window.stats) {
                if (!stats.received) stats.received = performance.timeOrigin + now;
                stats.bytes += new TextEncoder().encode(event.data).length;
                if (stats.imageStart) {
                    stats.imageMs = now - stats.imageStart;
                    delete stats.imageStart;
                }
            }
            receive.call(transport, event);
        };
        const send = transport.send.bind(transport);
        transport.send = data => {
            if (window.stats && data.includes('sample.png')) stats.imageStart = performance.now();
            send(data);
        };
        const {markdown, graphs} = qsnoteArticle;
        qsnoteArticle.markdown = text => {
            const start = performance.now();
            const root = markdown(text);
            stats.markdownMs = performance.now() - start;
            return root;
        };
        const content = document.getElementById('content');
        const replace = content.replaceChildren.bind(content);
        content.replaceChildren = root => {
            const start = performance.now();
            replace(root);
            stats.domMs = performance.now() - start;
        };
        qsnoteArticle.graphs = async (...args) => {
            const start = performance.now();
            await graphs(...args);
            stats.graphsMs = performance.now() - start;
        };
        return true;
    })())JS");
    const QString section = "## Heading\n\nParagraph with bold **text** for test.\n\n";
    auto text = section.repeated(1500) + "![local](sample.png)\n\n```mermaid\ngraph LR\nA-->B\n```\n";
    for (const auto *phase : {"first", "edit"}) {
        evaluate(view, "window.stats = {bytes: 0, imageMs: 0}");
        const auto start = std::chrono::system_clock::now().time_since_epoch();
        const double total = render(view, text, "note");
        auto stats = evaluate(view, R"JS((() => {
            if (!document.querySelector('#content .diagram svg') ||
                !document.querySelector('#content img[src^="data:image/png"]')) return null;
            return stats;
        })())JS").toMap();
        if (!stats.contains("received") || !stats.contains("graphsMs")) qFatal("Incomplete preview metrics");
        stats["deliveryMs"] = stats.take("received").toDouble() - std::chrono::duration<double, std::milli>(start).count();
        stats["totalMs"] = total;
        stats["mainKiB"] = rssKiB(QCoreApplication::applicationPid());
        stats["rendererKiB"] = rssKiB(view.page()->renderProcessPid());
        printf("%s %s\n", phase, QJsonDocument::fromVariant(stats).toJson(QJsonDocument::Compact).constData());
        text.insert(section.size() * 750 + 14, 'x');
    }
    return 0;
}
