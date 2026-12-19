#include "SourceTree.h"

namespace {
uint32_t byteOffset(qsizetype position) {
    return static_cast<uint32_t>(position * sizeof(char16_t));
}

TSPoint point(QStringView text, qsizetype end) {
    const auto prefix = text.first(end);
    return {static_cast<uint32_t>(prefix.count('\n')), byteOffset(end - prefix.lastIndexOf('\n') - 1)};
}

// Coalesce a burst of edits into the smallest replacement between snapshots.
// Never split a supplementary character at a common surrogate.
TSInputEdit difference(QStringView before, QStringView after) {
    qsizetype start = 0;
    while (start < qMin(before.size(), after.size()) && before[start] == after[start]) ++start;
    if (start && before[start - 1].isHighSurrogate()) --start;
    auto oldEnd = before.size();
    auto newEnd = after.size();
    while (oldEnd > start && newEnd > start && before[oldEnd - 1] == after[newEnd - 1]) {
        --oldEnd;
        --newEnd;
    }
    if (oldEnd < before.size() && before[oldEnd].isLowSurrogate()) {
        ++oldEnd;
        ++newEnd;
    }
    return {byteOffset(start), byteOffset(oldEnd), byteOffset(newEnd),
            point(before, start), point(before, oldEnd), point(after, newEnd)};
}
}// namespace

const TSTree *SourceTree::parse(const QString &source) {
    if (tree_ && previous_ == source) return tree_.get();
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(), ts_parser_delete);
    if (!ts_parser_set_language(parser.get(), grammar_)) return nullptr;
    if (tree_) {
        const auto edit = difference(previous_, source);
        ts_tree_edit(tree_.get(), &edit);
    }
    const auto encoding = Q_BYTE_ORDER == Q_LITTLE_ENDIAN ? TSInputEncodingUTF16LE : TSInputEncodingUTF16BE;
    tree_.reset(ts_parser_parse_string_encoding(parser.get(), tree_.get(), reinterpret_cast<const char *>(source.utf16()),
                                               byteOffset(source.size()), encoding));
    previous_ = source;
    return tree_.get();
}
