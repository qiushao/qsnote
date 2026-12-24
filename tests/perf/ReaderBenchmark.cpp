#include "ui/EbookReader.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QQmlExpression>
#include <QQmlEngine>
#include <QWheelEvent>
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

int probePdfReader() {
    if (!QFile::copy("reader.pdf", "position.pdf")) qFatal("Cannot create isolated restore fixture");
    bool pageMatches = true;
    bool bookmarkStable = true;
    double zoom = 0;
    double offset = 0;
    for (const QString &stage : {"position", "restore", "interaction"}) {
        const auto path = QFileInfo(stage == "interaction" ? "reader.pdf" : "position.pdf").absoluteFilePath();
        EbookReader reader(path, nullptr);
        reader.resize(900, 640);
        reader.show();
        auto *quick = reader.findChild<QQuickWidget *>();
        if (!quick || !quick->rootObject()) qFatal("Missing PDF view");
        auto *root = quick->rootObject();
        const auto qml = [root](const QString &code) {
            QQmlExpression expr(qmlContext(root), root, code);
            const auto value = expr.evaluate();
            if (expr.hasError()) qFatal("%s", qPrintable(expr.error().toString()));
            return value;
        };
        const auto await = [&](const QString &condition) {
            QElapsedTimer timer;
            timer.start();
            while (!qml(condition).toBool()) {
                if (timer.elapsed() > 7000) {
                    qInfo() << reader.size() << quick->size() << qml("pages.width") << qml("pages.topRow") << qml("currentPage");
                    qFatal("Timed out: %s", qPrintable(condition));
                }
                waitEvents(10);
            }
            waitEvents(150);
        };
        const auto capture = [&](const QString &name) {
            qInfo() << name << "page" << reader.outlinePosition() << "zoom" << reader.zoomFactor()
                    << "fit" << qml("fitWidth") << "top" << qml("pages.topRow") << "y" << qml("pages.contentY");
            if (!quick->grabFramebuffer().save(name + ".png")) qFatal("Missing screenshot");
        };
        const auto y = [&] { return qml("pages.contentY - pages.itemAtCell(0,pages.topRow).y").toDouble(); };
        await("restored && pages.topRow >= 0");
        const auto wheel = [&] {
            const auto pos = quick->rect().center();
            QWheelEvent event(pos, quick->mapToGlobal(pos), {}, {0, -120}, Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(quick, &event);
            waitEvents(30);
        };
        if (stage == "position") {
            reader.changeZoom(true);
            waitEvents(300);
            reader.goToPage(4);
            await("currentPage === 4 && pages.topRow === 4");
            wheel();
            wheel();
            waitEvents(300);
            zoom = reader.zoomFactor();
            offset = y();
            capture("position");
            if (offset <= 0 || reader.outlinePosition() != 4 || qml("fitWidth").toBool()) qFatal("Failed to zoom at page 5");
            continue;
        }
        if (stage == "restore") {
            capture("restored");
            qInfo() << "offset" << offset << y();
            if (reader.outlinePosition() != 4 || qAbs(zoom - reader.zoomFactor()) > 0.001
                || qml("fitWidth").toBool() || qAbs(y() - offset) > 2) qFatal("PDF position lost");
            continue;
        }
        capture("open");
        const auto initial = reader.zoomFactor();
        reader.resize(660, 640);
        await("view.width === 660");
        capture("narrow");
        if (reader.pageCount() != 12 || !qml("fitWidth").toBool() || reader.zoomFactor() >= initial
            || qAbs(qml("doc.pagePointSize(0).width").toDouble() * (initial - reader.zoomFactor()) - 240) > 1)
            qFatal("Broken fit width");
        for (int i = 0; i < 20; ++i) {
            const auto before = qml("pages.contentY").toDouble();
            wheel();
            const auto delta = qml("pages.contentY").toDouble() - before;
            qInfo() << "wheel" << i << delta;
            if (delta <= 0 || delta > 150) qFatal("Discontinuous scrolling");
        }
        capture("scrolled");
        if (qml("pages.topRow").toInt() < 1) qFatal("Did not cross page boundary");
        reader.showFind();
        qml("search.text = 'Needle'; search.accepted()");
        await("results.count === 1");
        qInfo() << "before selection" << qml("view.searchModel.currentResult") << reader.outlinePosition();
        qml("selectResult(0)");
        await("pages.topRow === 7");
        waitEvents(500);
        pageMatches = reader.outlinePosition() == 7;
        qInfo() << "selected" << qml("view.searchModel.currentResult") << "pageMatches" << pageMatches;
        capture("search");
        if (!qml("view.searchModel.currentResultLink.valid && view.searchModel.currentResultLink.page === 7").toBool())
            qFatal("Wrong search hit");
        QTreeWidget tree;
        reader.populateOutline(&tree);
        if (tree.topLevelItemCount() != 12 || tree.topLevelItem(4)->text(0) != "Section 5") qFatal("Wrong outline");
        reader.openOutlineTarget(tree.topLevelItem(4)->data(0, Qt::UserRole + 2));
        await("currentPage === 4 && pages.itemAtCell(0,4) !== null");
        const auto margin = qml("pages.itemAtCell(0,4).y - pages.contentY").toDouble();
        qInfo() << "bookmark margin" << margin;
        if (qAbs(margin - 10) > 1) qFatal("Wrong bookmark offset");
        capture("target");
        reader.resize(900, 640);
        await("view.width === 900");
        capture("widened");
        reader.changeZoom(true);
        waitEvents(200);
        wheel();
        wheel();
        capture("zoomed");
        bookmarkStable = reader.outlinePosition() == 4 && qml("pages.topRow").toInt() == 4;
    }
    qInfo() << "search page matches" << pageMatches << "stable bookmark on resize and zoom" << bookmarkStable;
    if (!pageMatches || !bookmarkStable) return 1;
    return 0;
}
