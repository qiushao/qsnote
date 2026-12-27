#include "core/ApplicationLanguage.h"
#include "core/ArticleRenderer.h"
#include "core/AtomicFile.h"
#include "ui/EbookReader.h"
#include "core/DesktopSession.h"
#include "core/PyplotRenderer.h"
#include "ui/MainWindow.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QQuickWindow>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <cstdio>
#include <cstring>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <singleapplication.h>

#ifdef Q_OS_WIN
#include <QDir>
#include <QSettings>
#include <qt_windows.h>
#include <shlobj.h>
#endif

namespace {
class SpinBoxWheelFilter : public QObject {
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Wheel &&
            (qobject_cast<QSpinBox *>(watched) || qobject_cast<QDoubleSpinBox *>(watched))) {
            event->ignore();
            return true;
        }
        return false;
    }
};

class Application : public SingleApplication {
public:
    using SingleApplication::SingleApplication;

    void setMainWindow(MainWindow *window) {
        window_ = window;
        for (const auto &path: pendingFiles_) window_->openFile(path);
        pendingFiles_.clear();
    }

    void openFiles(const QStringList &paths) {
        if (!window_) {
            pendingFiles_.append(paths);
            return;
        }
        for (const auto &path: paths) window_->openFile(path);
        window_->raise();
        window_->activateWindow();
    }

protected:
    bool event(QEvent *event) override {
        if (event->type() == QEvent::FileOpen) {
            const auto *openEvent = dynamic_cast<QFileOpenEvent *>(event);
            if (!openEvent->url().isLocalFile()) return false;
            openFiles({openEvent->url().toLocalFile()});
            return true;
        }
        return SingleApplication::event(event);
    }

private:
    QPointer<MainWindow> window_;
    QStringList pendingFiles_;
};

#ifdef Q_OS_WIN
void registerMarkdownFiles() {
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    const auto command = QStringLiteral("\"%1\" -- \"%2\"").arg(executable, QStringLiteral("%1"));
    QSettings classes(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"), QSettings::NativeFormat);
    QHash<QString, QString> entries = {
            {"Applications/qsnote.exe/FriendlyAppName", "QSNote"},
            {"Applications/qsnote.exe/shell/open/command/.", command}};
    // MSI owns the optional Markdown association. Only portable copies register it at startup.
    const QSettings installation(QStringLiteral("HKEY_LOCAL_MACHINE\\Software\\qiushao\\QSNote"), QSettings::NativeFormat);
    if (installation.value("InstalledExe").toString().compare(executable, Qt::CaseInsensitive) != 0) {
        entries.insert("QSNote.Markdown/.", "Markdown Document");
        entries.insert("QSNote.Markdown/DefaultIcon/.", QStringLiteral("\"%1\",0").arg(executable));
        entries.insert("QSNote.Markdown/shell/open/command/.", command);
        entries.insert(".md/OpenWithProgids/QSNote.Markdown", {});
        entries.insert("Applications/qsnote.exe/SupportedTypes/.md", {});
    }
    entries.insert("QSNote.Ebook/.", "Ebook");
    entries.insert("QSNote.Ebook/shell/open/command/.", command);
    for (const auto *extension: {".pdf", ".epub", ".chm"}) {
        entries.insert(QString(extension) + "/OpenWithProgids/QSNote.Ebook", {});
        entries.insert(QStringLiteral("Applications/qsnote.exe/SupportedTypes/") + extension, {});
    }
    bool changed = false;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        if (classes.contains(it.key()) && classes.value(it.key()).toString() == it.value()) continue;
        classes.setValue(it.key(), it.value());
        changed = true;
    }
    classes.sync();
    if (changed && classes.status() == QSettings::NoError) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
#endif
int renderDocsFromManifest(int argc, char *argv[], const QString &manifestPath) {
    QApplication app(argc, argv);
    QCoreApplication::setApplicationVersion(APP_VERSION);
    QTemporaryDir configDir;
    if (configDir.isValid()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configDir.path());
    }
    QSettings settings;
    settings.setValue("General/language", "zh_CN");
    ApplicationLanguage language;

    QFile manifestFile(manifestPath);
    if (!manifestFile.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "Failed to open manifest: %s\n", qPrintable(manifestPath));
        return 1;
    }
    const auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    if (manifest.value("enablePyplot").toBool()) {
        settings.setValue("pyplot/enabled", true);
        settings.sync();
    }
    const auto notebookRoot = manifest.value("notebookRoot").toString();
    const auto stylesheetOut = manifest.value("stylesheetOut").toString();
    if (!stylesheetOut.isEmpty()) {
        QString writeError;
        if (!AtomicFile::write(stylesheetOut, ArticleRenderer::stylesheet().toUtf8(), &writeError)) {
            std::fprintf(stderr, "Failed to write stylesheet: %s\n", qPrintable(writeError));
            return 1;
        }
    }

    ArticleRenderer renderer(notebookRoot, QStringLiteral("docs"));
    renderer.setStrict(false);
    const auto items = manifest.value("items").toArray();
    for (const auto &entry: items) {
        const auto item = entry.toObject();
        const auto id = item.value("id").toString();
        const auto inputPath = item.value("input").toString();
        const auto outputPath = item.value("output").toString();
        QFile input(inputPath);
        if (!input.open(QIODevice::ReadOnly)) {
            std::fprintf(stderr, "Failed to open input: %s\n", qPrintable(inputPath));
            return 1;
        }
        const auto markdown = QString::fromUtf8(input.readAll());
        QDomDocument document;
        QString error;
        if (!renderer.render(markdown, id, QFileInfo(inputPath).absolutePath(), document, &error)) {
            std::fprintf(stderr, "Failed to render %s: %s\n", qPrintable(inputPath), qPrintable(error));
            return 1;
        }
        if (!AtomicFile::write(outputPath, ArticleRenderer::html(document).toUtf8(), &error)) {
            std::fprintf(stderr, "Failed to write output %s: %s\n", qPrintable(outputPath), qPrintable(error));
            return 1;
        }
    }
    return 0;
}

}// namespace

int main(int argc, char *argv[]) {
#if defined(__GLIBC__)
    // Cap per-thread arenas and keep large image/diagram buffers on mmap so they return to the OS when freed.
    mallopt(M_ARENA_MAX, 2);
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif
    // Normalize before Qt initializes D-Bus or starts external applications.
    DesktopSession::normalizeBusAddress();
    // Keep Qt Quick on the software backend so the first PDF QQuickWidget does not
    // recreate the raster MainWindow native window for RHI compositing and flash the screen.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND") && qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND")) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    } else {
        QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    }
    QCoreApplication::setApplicationName("qsnote");
    QCoreApplication::setOrganizationName("qiushao");

    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--render-docs") == 0) {
            return renderDocsFromManifest(argc, argv, QString::fromLocal8Bit(argv[i + 1]));
        }
    }

    Application app(argc, argv, true, Application::Mode::User | Application::Mode::SecondaryNotification);
    QCoreApplication::setApplicationVersion(APP_VERSION);
    QGuiApplication::setDesktopFileName("qsnote");
    QApplication::setWindowIcon(QIcon(":/icons/qsnote.png"));

    QCommandLineParser parser;
    parser.setApplicationDescription("QSNote");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument("files", "Documents and ebooks to open.", "[files...]");
    parser.process(app);

#ifdef Q_OS_WIN
    registerMarkdownFiles();
#endif

    QStringList paths;
    for (const auto &arg: parser.positionalArguments()) paths.append(QFileInfo(arg).absoluteFilePath());
    if (app.isSecondary()) {
        // Even activation without files needs a nonempty frame for the acknowledgement.
        const auto message = paths.isEmpty() ? QByteArrayLiteral("\n") : paths.join(QLatin1Char('\n')).toUtf8();
        if (!app.sendMessage(message, 1000)) {
            std::fprintf(stderr, "QSNote could not forward the request to the running instance.\n");
            return 1;
        }
        return 0;
    }

    QObject::connect(&app, &SingleApplication::receivedMessage,
                     [&app](quint32, const QByteArray &message) {
                         app.openFiles(QString::fromUtf8(message).split(QLatin1Char('\n'), Qt::SkipEmptyParts));
                     });

    ApplicationLanguage language;
    SpinBoxWheelFilter spinBoxWheelFilter;
    app.installEventFilter(&spinBoxWheelFilter);

    MainWindow window;
#ifndef Q_OS_MACOS
    window.maximizeWindow();
#endif
    // macOS starts as a regular window; maximizing opens a full screen space on demand.
    window.show();
    app.setMainWindow(&window);
    for (const auto &path: paths) window.openFile(path);

    return QApplication::exec();
}
