#include "core/ApplicationLanguage.h"
#include "core/DesktopSession.h"
#include "ui/MainWindow.h"
#include "core/BookArchive.h"
#include <QFileInfo>
#include <QCommandLineParser>
#include <QDoubleSpinBox>
#include <QFileOpenEvent>
#include <QIcon>
#include <QPointer>
#include <QSpinBox>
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
            {"QSNote.Markdown/.", "Markdown Document"},
            {"QSNote.Markdown/DefaultIcon/.", QStringLiteral("\"%1\",0").arg(executable)},
            {"QSNote.Markdown/shell/open/command/.", command},
            {".md/OpenWithProgids/QSNote.Markdown", QString()},
            {"Applications/qsnote.exe/FriendlyAppName", "QSNote"},
            {"Applications/qsnote.exe/SupportedTypes/.md", QString()},
            {"Applications/qsnote.exe/shell/open/command/.", command}};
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
}// namespace

int main(int argc, char *argv[]) {
    // Normalize before Qt initializes D-Bus or starts external applications.
    DesktopSession::normalizeBusAddress();
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QCoreApplication::setApplicationName("qsnote");
    QCoreApplication::setOrganizationName("qiushao");
    BookArchive::registerScheme();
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
        app.sendMessage(paths.join(QLatin1Char('\n')).toUtf8());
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
