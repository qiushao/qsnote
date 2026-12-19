#include "ui/EbookReader.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QQuickItem>
#include <QQuickWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QWebEngineScript>
#include <QWebEngineView>
#include <sys/resource.h>

static void waitEvents(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

int benchmarkReader(const QString &format) {
    const auto path = QFileInfo("test." + format).absoluteFilePath();
    QElapsedTimer timer;
    auto sample = [&](const char *name) {
        const auto ns = timer.nsecsElapsed();
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        printf("%s-%s %.6f %ld\n", qPrintable(format), name, ns / 1e6, usage.ru_maxrss);
    };
    const bool pdf = format == "pdf";
    int position = 0;
    double zoom = 0;
    double offset = 0;
    for (bool restore : {false, true}) {
        timer.start();
        EbookReader reader(path, nullptr);
        auto *view = reader.findChild<QWebEngineView *>();
        auto *quick = reader.findChild<QQuickWidget *>();
        if (pdf ? (!quick || !quick->rootObject()) : !view) qFatal("Cannot load %s reader", qPrintable(format));
        bool loaded = false;
        if (view) QObject::connect(view, &QWebEngineView::loadFinished, &reader, [&](bool ok) { loaded = ok; });
        reader.resize(900, 640);
        reader.show();
        auto wait = [&] {
            while (timer.elapsed() < 10000) {
                waitEvents(1);
                if ((pdf ? quick->rootObject()->property("restored").toBool() : loaded) && reader.outlinePosition() == position) return;
            }
            qFatal("%s stuck at %d instead of %d", qPrintable(format), reader.outlinePosition(), position);
        };
        wait();
        sample(restore ? "restore" : "open");
        if (restore) {
            waitEvents(150);
            if (reader.outlinePosition() != position || qAbs(zoom - reader.zoomFactor()) > 0.02)
                qFatal("Reading position or zoom lost");
            if (view && qAbs(view->page()->scrollPosition().y() - offset) > 3) qFatal("Lost chapter offset");
            break;
        }
        QTreeWidget tree;
        timer.restart();
        reader.populateOutline(&tree);
        sample("outline");
        if (tree.topLevelItemCount() != 1000) qFatal("Outline has %d entries", tree.topLevelItemCount());
        for (int i = 0; i < 30; ++i) {
            position = 999 - i * 31;
            loaded = false;
            const auto target = tree.topLevelItem(position)->data(0, Qt::UserRole + 2);
            timer.restart();
            if (pdf && i % 2) reader.goToPage(position);
            else reader.openOutlineTarget(target);
            wait();
            sample(pdf && i % 2 ? "goToPage" : "navigate");
            timer.restart();
            for (int j = 0; j < 100; ++j) {
                if (reader.outlinePosition() != position) qFatal("Unstable reading position");
            }
            sample("lookup100");
        }
        timer.restart();
        waitEvents(500);
        sample("settle");
        if (view) {
            QEventLoop loop;
            view->page()->runJavaScript("document.images[0].naturalWidth", QWebEngineScript::ApplicationWorld, [&](const QVariant &width) {
                if (width.toInt() <= 0) qFatal("Missing chapter image");
                loop.quit();
            });
            loop.exec();
        }
        reader.changeZoom(true);
        zoom = reader.zoomFactor();
        if (view) view->page()->runJavaScript("scrollTo(0,400)", QWebEngineScript::ApplicationWorld);
        waitEvents(250);
        if (view) {
            offset = view->page()->scrollPosition().y();
            if (offset < 300) qFatal("Failed to scroll chapter");
        }
    }

    return 0;
}
