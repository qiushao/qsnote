#include "LargeTextBuffer.h"
#include <utility>

namespace {
constexpr qsizetype spanSize = 65536;
constexpr qint64 unit = sizeof(QChar);
}

LargeTextBuffer::LargeTextBuffer() {
    file_.open();
}

bool LargeTextBuffer::store(QStringView text, QList<Span> &spans) {
    if (!file_.isOpen()) return false;
    if (text.isEmpty()) return true;
    auto offset = file_.size();
    if (!file_.seek(offset)) return false;
    while (!text.isEmpty()) {
        const auto part = text.first(qMin(spanSize, text.size()));
        const auto bytes = part.size() * unit;
        if (file_.write(reinterpret_cast<const char *>(part.data()), bytes) != bytes) return false;
        spans.append({offset, part.size(), part.count('\n')});
        text = text.sliced(part.size());
        offset += bytes;
    }
    return file_.flush();
}

bool LargeTextBuffer::appendInitial(QStringView text) {
    Q_ASSERT(!canUndo() && !canRedo());
    QList<Span> added;
    if (!store(text, added)) return false;
    for (const auto &span : added) breaks_ += span.breaks;
    spans_.append(added);
    size_ += text.size();
    return true;
}

QString LargeTextBuffer::text(qsizetype position, qsizetype length) const {
    Q_ASSERT(position >= 0 && length >= 0 && position + length <= size_);
    QString result(length, Qt::Uninitialized);
    qsizetype written = 0;
    for (const auto &span : spans_) {
        if (written == length) break;
        if (position >= span.length) {
            position -= span.length;
            continue;
        }
        const auto count = qMin(length - written, span.length - position);
        if (!file_.seek(span.offset + position * unit) ||
            file_.read(reinterpret_cast<char *>(result.data() + written), count * unit) != count * unit) return {};
        written += count;
        position = 0;
    }
    return result;
}

qsizetype LargeTextBuffer::lineAt(qsizetype position) const {
    qsizetype line = 0;
    qsizetype offset = 0;
    for (const auto &span : spans_) {
        if (position < offset + span.length) {
            const auto prefix = text(offset, position - offset);
            if (prefix.size() != position - offset) return -1;
            return line + prefix.count('\n');
        }
        offset += span.length;
        line += span.breaks;
    }
    return line;
}

qsizetype LargeTextBuffer::lineStart(qsizetype line) const {
    if (!line) return 0;
    qsizetype offset = 0;
    for (const auto &span : spans_) {
        if (line <= span.breaks) {
            const auto part = text(offset, span.length);
            if (part.size() != span.length) return -1;
            qsizetype pos = 0;
            while (line-- > 0) pos = part.indexOf('\n', pos) + 1;
            return offset + pos;
        }
        line -= span.breaks;
        offset += span.length;
    }
    return size_;
}

qsizetype LargeTextBuffer::split(qsizetype position) {
    qsizetype offset = 0;
    for (qsizetype i = 0; i < spans_.size(); ++i) {
        if (position == offset) return i;
        const auto span = spans_.at(i);
        if (position < offset + span.length) {
            const auto length = position - offset;
            const auto prefix = text(offset, length);
            if (prefix.size() != length) return -1;
            const auto lines = prefix.count('\n');
            spans_[i] = {span.offset, length, lines};
            spans_.insert(i + 1, {span.offset + length * unit, span.length - length, span.breaks - lines});
            return i + 1;
        }
        offset += span.length;
    }
    return spans_.size();
}

void LargeTextBuffer::merge(qsizetype index) {
    if (index <= 0 || index >= spans_.size()) return;
    auto &left = spans_[index - 1];
    const auto right = spans_.at(index);
    if (left.offset + left.length * unit != right.offset || left.length + right.length > spanSize) return;
    left.length += right.length;
    left.breaks += right.breaks;
    spans_.removeAt(index);
}

bool LargeTextBuffer::splice(qsizetype position, qsizetype length, const QList<Span> &insertion, QList<Span> *removed) {
    const auto first = split(position);
    if (first < 0) return false;
    const auto end = split(position + length);
    if (end < 0) return false;
    if (removed) *removed = spans_.mid(first, end - first);
    for (auto i = first; i < end; ++i) breaks_ -= spans_.at(i).breaks;
    size_ -= length;
    spans_.remove(first, end - first);
    spans_.insert(first, insertion.size(), Span{});
    for (qsizetype i = 0; i < insertion.size(); ++i) {
        const auto &span = insertion.at(i);
        spans_[first + i] = span;
        breaks_ += span.breaks;
        size_ += span.length;
    }
    merge(first + insertion.size());
    if (!insertion.isEmpty()) merge(first);
    return true;
}

bool LargeTextBuffer::replace(qsizetype position, qsizetype length, QStringView insertion) {
    Q_ASSERT(position >= 0 && length >= 0 && position + length <= size_);
    if (!length && insertion.isEmpty()) return true;
    Edit edit{position, {}, {}};
    if (!store(insertion, edit.added) || !splice(position, length, edit.added, &edit.removed)) return false;
    undo_.append(std::move(edit));
    redo_.clear();
    return true;
}

qsizetype LargeTextBuffer::replay(QList<Edit> &from, QList<Edit> &to, bool undo) {
    if (from.isEmpty()) return -1;
    const auto &edit = from.constLast();
    qsizetype length = 0;
    for (const auto &span : undo ? edit.added : edit.removed) length += span.length;
    const auto oldSize = size_;
    if (!splice(edit.position, length, undo ? edit.removed : edit.added, nullptr)) return -1;
    const auto caret = edit.position + size_ - oldSize + length;
    to.append(from.takeLast());
    return caret;
}

qsizetype LargeTextBuffer::undo() {
    return replay(undo_, redo_, true);
}

qsizetype LargeTextBuffer::redo() {
    return replay(redo_, undo_, false);
}
