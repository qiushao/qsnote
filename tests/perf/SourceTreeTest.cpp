#include "core/SourceLanguage.h"
#include "core/SourceTree.h"
#include "core/SourceOutline.h"
#include <QElapsedTimer>
#include <QList>
#include <sys/resource.h>

static void compare(TSNode actual, TSNode expected) {
    if (ts_node_symbol(actual) != ts_node_symbol(expected) || ts_node_child_count(actual) != ts_node_child_count(expected) ||
        ts_node_start_byte(actual) != ts_node_start_byte(expected) || ts_node_end_byte(actual) != ts_node_end_byte(expected) ||
        ts_node_is_missing(actual) != ts_node_is_missing(expected)) qFatal("Different syntax node");
    for (auto point : {ts_node_start_point, ts_node_end_point}) {
        const auto a = point(actual);
        const auto b = point(expected);
        if (a.row != b.row || a.column != b.column) qFatal("Different syntax position");
    }
    for (uint32_t i = 0; i < ts_node_child_count(actual); ++i) compare(ts_node_child(actual, i), ts_node_child(expected, i));
}

int main() {
    const auto *grammar = SourceLanguage::forFile("sample.cpp").grammar;
    SourceTree tree(grammar);
    const QString original = "int 中文() { return 1; } // 🔎\n";
    const QString changed = "int 中文() { return 1; } // 🔍\n";
    const QString paste = "// 文字\nint x;\n" + changed;
    for (const auto &source : QList<QString>{original, changed, paste, changed, original, "int ", "int x", "int x;", "", original}) {
        SourceTree full(grammar);
        compare(ts_tree_root_node(tree.parse(source)), ts_tree_root_node(full.parse(source)));
    }

    QString source = QStringLiteral("int foo(int x) { return x + 1; }\n").repeated(5000);
    tree.parse(source);
    QElapsedTimer timer;
    qint64 incrementalNs = 0;
    qint64 fullNs = 0;
    for (int i = 0; i < 30; ++i) {
        source[source.indexOf('1', source.size() / 2)] = '2';
        timer.start();
        const auto *result = tree.parse(source);
        incrementalNs += timer.nsecsElapsed();
        SourceTree full(grammar);
        timer.restart();
        const auto *reference = full.parse(source);
        fullNs += timer.nsecsElapsed();
        if (!result || !reference || ts_node_has_error(ts_tree_root_node(result))) qFatal("C++ parse failed");
        if (i == 29) compare(ts_tree_root_node(result), ts_tree_root_node(reference));
    }
    timer.restart();
    const auto separate = SourceOutline::parse("sample.cpp", source);
    const auto separateNs = timer.nsecsElapsed();
    timer.restart();
    const auto shared = SourceOutline::fromTree(tree.parse(source), source);
    const auto sharedNs = timer.nsecsElapsed();
    if (shared.symbols.size() != 5000 || shared.symbols.size() != separate.symbols.size()) qFatal("Missing functions");
    qInfo("5000 symbols: separate %.3f ms, shared %.3f ms", separateNs / 1e6, sharedNs / 1e6);
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    qInfo("5000 lines, 30 edits: full %.3f ms, incremental %.3f ms, combined peak %.1f MiB",
          fullNs / 30e6, incrementalNs / 30e6, usage.ru_maxrss / 1024.0);
}
