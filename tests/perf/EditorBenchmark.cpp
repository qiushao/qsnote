#include "core/BookArchive.h"
#include "ui/EditorWorkspace.h"
#include "ui/MainWindow.h"
#include "ui/SourceHighlighter.h"
#include "ui/TodoWorkspace.h"
#include <QComboBox>
#include "ui/MarkdownEditor.h"
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/vtextedit.h>
#include <QApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QUrl>
#include <chrono>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QRandomGenerator>
#include <QSettings>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QTreeWidget>
#include <cstdio>
#include <sys/resource.h>

// The Python runner groups samples from separate launches and computes percentiles.
static void sample(const char *name, const QElapsedTimer &timer) {
    const auto ns = timer.nsecsElapsed();
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    printf("%s %.6f %ld\n", name, ns / 1e6, usage.ru_maxrss);
}

class PaintWatch : public QObject {
public:
    bool painted = false;

protected:
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Paint) painted = true;
        return false;
    }
};

static void settle(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

static void replay(EditorWorkspace *workspace, QTextDocument *document, const QString &path) {
    QTextCursor cursor(document);
    if (path.endsWith(".txt")) {
        cursor.insertText("lead\n");
        document->undo();
        document->redo();
        if (!workspace->saveExternalFilesAndSync()) qFatal("Failed to save text");
        return;
    }

    QRandomGenerator random(42);
    QString expected = document->toPlainText();
    const QStringList fragments{"a", "文字", "\n", "## title\n", "**x**", ""};
    for (int i = 0; i < 300; ++i) {
        const auto before = expected;
        const int start = random.bounded(static_cast<int>(expected.size()) + 1);
        const int count = random.bounded(qMin(5, static_cast<int>(expected.size()) - start) + 1);
        auto text = fragments.at(random.bounded(static_cast<int>(fragments.size())));
        if (expected.mid(start, count) == text) text += "x";
        cursor.setPosition(start);
        cursor.setPosition(start + count, QTextCursor::KeepAnchor);
        cursor.beginEditBlock();
        cursor.insertText(text);
        cursor.endEditBlock();
        expected.replace(start, count, text);
        if (document->toPlainText() != expected) qFatal("Edit mismatch at %d", i);
        document->undo();
        if (document->toPlainText() != before) qFatal("Undo mismatch at %d", i);
        document->redo();
        if (document->toPlainText() != expected) qFatal("Redo mismatch at %d", i);
    }
    QFile file(path);
    if (!workspace->saveExternalFilesAndSync() || !file.open(QIODevice::ReadOnly) || file.readAll() != expected.toUtf8()) {
        qFatal("Saved Markdown differs from reference");
    }

    const auto id = workspace->currentNoteId();
    auto *highlighter = workspace->activeEditor()->getHighlighter();
    QString heading;
    const auto connection = QObject::connect(highlighter, &vte::MarkdownHighlighter::headingsUpdated,
                                              [&](const QVector<vte::md::HeadingInfo> &headings) {
        heading = headings.isEmpty() ? QString() : headings.first().m_title;
    });
    for (int i = 0; i < 6; ++i) {
        cursor.select(QTextCursor::Document);
        cursor.insertText(QString("# Revision %1\n").arg(i));
        highlighter->updateHighlight();
        highlighter->updateHighlight();
    }
    const auto other = path + ".md";
    if (!QFile::copy(path, other)) qFatal("Cannot create second document");
    workspace->openExternalFile(other);
    const auto otherId = workspace->currentNoteId();
    workspace->openNote(id, true);
    workspace->removeDocuments({otherId});
    for (int i = 0; i < 100 && heading != "Revision 5"; ++i) settle(20);
    QObject::disconnect(connection);
    if (heading != "Revision 5") qFatal("Outdated heading after switching editors");

    auto *editor = workspace->activeEditor();
    const auto source = editor->getText();
    const auto position = editor->getTextEdit()->textCursor().position();
    editor->zoom(1);
    settle(100);
    editor->zoom(-1);
    settle(100);
    if (editor->getText() != source || editor->getTextEdit()->textCursor().position() != position) {
        qFatal("Zoom moved the cursor or changed the source");
    }

    QImage image(12, 12, QImage::Format_RGB32);
    image.fill(Qt::green);
    if (!image.save(path + ".png")) qFatal("Cannot write preview fixture");
    const auto sampleText = QString("# Heading\n\n[link](local.md) $x^2$\n\n![picture](%1.png)\n\n"
                                    "| a | b |\n|---|---|\n| 1 | 2 |\n\n").arg(QFileInfo(path).fileName());
    editor->setText(sampleText);
    settle(500);
    int publications = 0;
    const auto counter = QObject::connect(highlighter, &vte::MarkdownHighlighter::previewElementsUpdated,
                                           [&] { ++publications; });
    auto *edit = editor->getTextEdit();
    edit->moveCursor(QTextCursor::End);
    edit->insertPlainText("tail");
    for (bool live : {true, false}) {
        editor->setLivePreviewMode(live);
        settle(750);
        if (editor->getText() != sampleText + "tail" || !document->isUndoAvailable()) {
            qFatal("Mode switch modified Markdown or lost undo history");
        }
    }
    QObject::disconnect(counter);
    if (!publications) qFatal("Preview was not refreshed");
    qInfo("Preview publications %d", publications);
    edit->undo();
    if (editor->getText() != sampleText) qFatal("Undo after preview switch failed");
}

static void checkSource(EditorWorkspace *workspace, QTextDocument *document, const QString &path) {
    auto *highlighter = document->findChild<SourceHighlighter *>();
    auto *outline = workspace->outlinePanel()->findChild<QTreeWidget *>("outline");
    if (!highlighter || !highlighter->providesOutline(path) || !outline) qFatal("Source editor is not using a shared tree");
    QTextCursor cursor = document->find("sample");
    cursor.insertText("updated");
    QTextDocument reference(document->toPlainText());
    SourceHighlighter fresh(&reference, path, false);
    for (int i = 0; i < 100; ++i) {
        if (highlighter->outline().supported && fresh.outline().supported && outline->topLevelItemCount() &&
            outline->topLevelItem(0)->text(0) == "updated") break;
        settle(20);
    }
    const auto &symbols = highlighter->outline().symbols;
    const auto full = SourceOutline::parse(path, reference.toPlainText());
    if (symbols.isEmpty() || symbols.first().name != "updated" || symbols.first().line != 1 ||
        symbols.size() != full.symbols.size() || !outline->topLevelItemCount() ||
        outline->topLevelItem(0)->text(0) != "updated") qFatal("Incorrect source outline");
    for (int i = 0; i < symbols.size(); ++i) {
        const auto &a = symbols.at(i);
        const auto &b = full.symbols.at(i);
        if (a.name != b.name || a.kind != b.kind || a.line != b.line || a.parent != b.parent) qFatal("Outline mismatch");
    }
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const auto other = reference.findBlockByNumber(block.blockNumber());
        if (block.layout()->formats() != other.layout()->formats()) qFatal("Highlight mismatch in %s", qPrintable(path));
    }

    const auto id = workspace->currentNoteId();
    const auto other = path + ".cpp";
    QFile large(other);
    if (!large.open(QIODevice::WriteOnly)) qFatal("Cannot create pending source document");
    large.write(QByteArray("int waiting() { return 1; }\n").repeated(5000));
    large.close();
    workspace->openExternalFile(other);
    const auto otherId = workspace->currentNoteId();
    settle(110);
    workspace->openNote(id);
    workspace->removeDocuments({otherId});
    highlighter->setDark(true);
    highlighter->setDark(false);
    highlighter->setDark(true);
    cursor.movePosition(QTextCursor::Start);
    cursor.insertText("\n");
    QTextDocument darkReference(document->toPlainText());
    SourceHighlighter dark(&darkReference, path, true);
    for (int i = 0; i < 100 && (!highlighter->outline().supported || !dark.outline().supported); ++i) settle(20);
    if (highlighter->outline().symbols.isEmpty() || highlighter->outline().symbols.first().line != 2) qFatal("Stale source version");
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const auto otherBlock = darkReference.findBlockByNumber(block.blockNumber());
        if (block.layout()->formats() != otherBlock.layout()->formats()) qFatal("Stale theme in %s", qPrintable(path));
    }
}

static void checkDirectory(MainWindow &window, EditorWorkspace *workspace) {
    auto *tree = window.findChild<QTreeWidget *>("noteTree");
    auto *editor = workspace->activeEditor();
    if (!editor || !tree) qFatal("No restored editor");
    int rebuilds = 0;
    const auto connection = QObject::connect(tree->model(), &QAbstractItemModel::modelReset, [&] { ++rebuilds; });
    auto *edit = editor->getTextEdit();
    const auto path = QUrl(workspace->currentNoteId()).toLocalFile();
    auto write = [&](const QByteArray &data) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) qFatal("Cannot update file");
    };
    auto read = [&] {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read file");
        return file.readAll();
    };
    auto waitForWatcher = [&](const char *operation) {
        QTimer heartbeat;
        QElapsedTimer clock;
        qint64 longest = 0;
        clock.start();
        QObject::connect(&heartbeat, &QTimer::timeout, [&] {
            longest = qMax(longest, clock.nsecsElapsed());
            clock.restart();
        });
        heartbeat.start(5);
        settle(650);
        qInfo("watch %s resets %d", operation, rebuilds);
        printf("%s %.6f 0\n", operation, longest / 1e6);
        rebuilds = 0;
    };
    edit->insertPlainText("autosaved");
    auto timers = window.findChildren<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
    const auto it = std::find_if(timers.begin(), timers.end(), [](QTimer *timer) {
        return timer->isActive() && timer->isSingleShot() && timer->interval() == 5000;
    });
    if (it == timers.end()) qFatal("No pending autosave");
    (*it)->stop();
    QElapsedTimer save;
    save.start();
    QMetaObject::invokeMethod(*it, "timeout");
    sample("autosave", save);
    if (!read().contains("autosaved")) qFatal("Autosave failed");
    waitForWatcher("afterSave");
    write("external");
    waitForWatcher("external");
    if (editor->getText() != "external") qFatal("Missed external update");
    NotebookStore store;
    QString error;
    if (!store.load(&error)) qFatal("Cannot load scan reference");
    auto &book = *store.notebook("sample");
    book.fileOrder = {{"d1/n9.md", 0}, {"d2/n8.md", 0}, {"d1/n7.md", 1}};
    if (!NotebookStore::scanDirectory(book, &error)) qFatal("Cannot order notebook");
    auto reference = book;
    edit->insertPlainText("unsaved");
    const auto unsaved = editor->getText();
    for (int i = 1; i <= 20; ++i) {
        if (!QFile::rename(QString("book/d0/n%1.md").arg(i), QString("book/d1/moved%1.md").arg(i))) qFatal("Move failed");
    }
    if (!QFile::rename(path, path + ".moved")) qFatal("Rename failed");
    waitForWatcher("move");
    if (workspace->activeEditor() != editor || editor->getText() != unsaved ||
        tree->findItems("moved1.md", Qt::MatchExactly | Qt::MatchRecursive).size() != 1 ||
        tree->findItems("n0.md.moved", Qt::MatchExactly | Qt::MatchRecursive).size() != 1)
        qFatal("Move lost documents or edits");
    const QDir root(book.path);
    if (!NotebookStore::scanDirectory(book, &error, false, {root.filePath("d0"), root.filePath("d1")}) ||
        !NotebookStore::scanDirectory(reference, &error) || book.notes.size() != reference.notes.size() ||
        book.fileOrder != reference.fileOrder || book.loadedDirectories != reference.loadedDirectories)
        qFatal("Partial scan metadata differs");
    for (int i = 0; i < book.notes.size(); ++i) {
        const auto &a = book.notes.at(i);
        const auto &b = reference.notes.at(i);
        if (a.id != b.id || a.path != b.path || a.parentId != b.parentId || a.metadata != b.metadata)
            qFatal("Scan order differs at %d", i);
    }
    book.type = reference.type = "ebook";
    book.config["autoNumberChapters"] = reference.config["autoNumberChapters"] = true;
    if (NotebookStore::chapterTitles(book) != NotebookStore::chapterTitles(reference)) qFatal("Chapter order differs");
    QObject::disconnect(connection);
}

static void prepareSession() {
    NotebookStore store;
    auto &todo = store.notebooks.emplaceBack();
    todo.type = "todo";
    todo.id = "todo";
    todo.name = "Todos";
    todo.path = QDir::current().absoluteFilePath("todo");
    auto &book = store.notebooks.emplaceBack();
    book.type = "normal";
    book.id = "sample";
    book.name = "Sample";
    book.path = QDir::current().absoluteFilePath("book");
    QString error;
    if (!NotebookStore::scanDirectory(book, &error) || book.notes.size() != 4100 || !store.save(&error))
        qFatal("Cannot prepare notebook: %s", qPrintable(error));
    QStringList ids;
    for (int i = 0; i < 8; ++i) ids << QUrl::fromLocalFile(book.path + QString("/d%1/n0.md").arg(i)).toString();
    QSettings settings;
    settings.setValue("session/notebookId", book.id);
    settings.setValue("session/openNotes", ids);
    settings.setValue("session/noteId", ids.first());
}

int benchmarkPreview();
int previewCycles();

int main(int argc, char **argv) {
    QElapsedTimer timer;
    timer.start();
    const auto launchNs = std::chrono::steady_clock::now().time_since_epoch();
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QCoreApplication::setApplicationName("qsnote-perf");
    QCoreApplication::setOrganizationName("qsnote-test");
    BookArchive::registerScheme();
    QApplication app(argc, argv);
    QSettings().setValue("General/checkUpdatesOnStartup", false);
    const auto mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    if (mode == "preview") return benchmarkPreview();
    if (mode == "cycles") return previewCycles();
    if (mode == "prepare") {
        prepareSession();
        return 0;
    }
    const bool startup = argc == 1 || mode == "session";
    if (startup) {
        sample("app", timer);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(launchNs).count()
            - qgetenv("QSNOTE_LAUNCH_NS").toLongLong();
        printf("launch %.6f 0\n", elapsed / 1e6);
    }
    QElapsedTimer phase;
    phase.start();
    MainWindow window;
    if (startup) sample("construct", phase);
    window.resize(1200, 760);
    window.show();
    phase.restart();
    app.processEvents();
    app.processEvents();

    if (startup) {
        sample("window", timer);
        sample("events", phase);
        if (mode == "session") {
            auto *workspace = window.findChild<EditorWorkspace *>();
            const auto ids = workspace->openDocuments();
            if (ids.size() != 8 || ids.first() != workspace->currentNoteId()) qFatal("Session not restored");
            phase.restart();
            for (int i = 1; i < 8; ++i) {
                workspace->openNote(ids.at(i));
                app.processEvents();
                if (!workspace->activeEditor() || workspace->currentNoteId() != ids.at(i)) qFatal("Failed to activate tab");
                if (i == 1) sample("firstSwitch", phase);
            }
            sample("activateRemaining", phase);
            sample("allActive", timer);
            auto *picker = window.findChild<QComboBox *>("notebooks");
            if (window.findChild<TodoWorkspace *>()) qFatal("Unexpected task panel at startup");
            for (int i = 0; i < 2; ++i) {
                picker->setCurrentIndex(picker->findData("todo"));
                app.processEvents();
                auto *todo = window.findChild<TodoWorkspace *>();
                if (!todo || !todo->isVisible() || !todo->categoryPanel()->isVisible() || !todo->detailsPanel()->isVisible())
                    qFatal("Missing task panel");
                picker->setCurrentIndex(picker->findData("sample"));
                app.processEvents();
                if (todo->isVisible() || !workspace->isVisible() || workspace->currentNoteId() != ids.last())
                    qFatal("Switching back lost the session");
            }
        }
        return 0;
    }
    auto *workspace = window.findChild<EditorWorkspace *>();
    if (mode == "directory") {
        checkDirectory(window, workspace);
        return 0;
    }
    if (!workspace || (argc != 2 && argc != 3)) qFatal("Run via tests/perf/run.py");
    const auto path = QString::fromLocal8Bit(argv[1]);
    timer.restart();
    workspace->openExternalFile(path);
    app.processEvents();
    sample("open", timer);
    settle(600);
    workspace->openNote(workspace->currentNoteId(), true);
    auto *plain = window.findChild<QPlainTextEdit *>("plainTextEditor");
    auto *markdown = window.findChild<QTextEdit *>("editor");
    if (!plain && !markdown) qFatal("Editor missing");
    auto *document = plain ? plain->document() : markdown->document();
    if (argc == 3 && QString::fromLocal8Bit(argv[2]) == "sources") {
        checkSource(workspace, document, path);
        return 0;
    }
    if (argc == 3 && QString::fromLocal8Bit(argv[2]) == "replay") {
        replay(workspace, document, path);
        return 0;
    }
    int middle = document->blockCount() / 2;
    QTextCursor cursor(document->findBlockByNumber(middle + (markdown ? 2 : 0)));
    cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::MoveAnchor, 9);
    if (plain) plain->setTextCursor(cursor);
    else markdown->setTextCursor(cursor);
    settle(800);

    QWidget *target = plain ? static_cast<QWidget *>(plain) : markdown;
    auto sendKey = [&](bool insert) {
        QKeyEvent event(QEvent::KeyPress, insert ? Qt::Key_Z : Qt::Key_Backspace, Qt::NoModifier, insert ? "z" : "\b");
        app.sendEvent(target, &event);
    };
    for (bool insert : {true, false}) {
        for (int i = 0; i <= 30; ++i) {
            timer.restart();
            sendKey(insert);
            if (!i) sample(insert ? "firstInsert" : "firstBackspace", timer);
            else sample(insert ? "insert" : "backspace", timer);
        }
        if (document->characterCount() != QFile(path).size() + 1 + (insert ? 31 : 0)) qFatal("Unexpected edit size");
    }
    settle(600);
    if (path.endsWith(".cpp")) {
        auto *highlighter = document->findChild<SourceHighlighter *>();
        if (!highlighter) qFatal("Missing C++ highlighter");
        for (int i = 0; i < 2; ++i) {
            QEventLoop loop;
            const auto connection = QObject::connect(highlighter, &SourceHighlighter::outlineReady, &loop, &QEventLoop::quit);
            QTimer::singleShot(10000, &loop, &QEventLoop::quit);
            timer.restart();
            sendKey(i == 0);
            loop.exec();
            QObject::disconnect(connection);
            if (!highlighter->outline().supported) qFatal("Timed out waiting for highlighting");
            sample(i == 0 ? "highlightReady" : "restoreReady", timer);
        }
    }
    PaintWatch watch;
    auto *viewport = plain ? plain->viewport() : markdown->viewport();
    viewport->installEventFilter(&watch);
    for (bool insert : {true, false}) {
        for (int i = 0; i < 30; ++i) {
            watch.painted = false;
            timer.restart();
            sendKey(insert);
            while (!watch.painted && timer.elapsed() < 5000) app.processEvents();
            if (!watch.painted) qFatal("No paint after edit");
            sample(insert ? "insertPaint" : "backspacePaint", timer);
        }
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.readAll() != document->toPlainText().toUtf8()) qFatal("Text did not round-trip");
    return 0;
}
