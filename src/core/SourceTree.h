#ifndef QSNOTE_SOURCETREE_H
#define QSNOTE_SOURCETREE_H

#include <QString>
#include <memory>
#include <tree_sitter/api.h>

// One document, used by one worker at a time. Positions are UTF-16 byte offsets.
class SourceTree {
public:
    explicit SourceTree(const TSLanguage *grammar) : grammar_(grammar) {}
    const TSTree *parse(const QString &source);

private:
    const TSLanguage *grammar_;
    QString previous_;
    std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree_{nullptr, ts_tree_delete};
};

#endif
