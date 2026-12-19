#include "LargeTextBuffer.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QStringDecoder>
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
    Edit edit{};
    edit.position = position;
    if (mixed_) {
        edit.line = lineAt(position);
        const auto end = lineAt(position + length);
        if (edit.line < 0 || end < edit.line) return false;
        const auto added = insertion.count('\n');
        const auto removed = end - edit.line;
        edit.line += qMin(added, removed);
        if (removed > added) edit.removedEndings = endings_.mid(edit.line, removed - added);
        if (added > removed) edit.addedEndings.fill(defaultEnding_, added - removed);
    }
    if (!store(insertion, edit.added) || !splice(position, length, edit.added, &edit.removed)) return false;
    if (!edit.removedEndings.isEmpty()) endings_.remove(edit.line, edit.removedEndings.size());
    if (!edit.addedEndings.isEmpty()) endings_.insert(edit.line, edit.addedEndings.size(), defaultEnding_);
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
    const auto &remove = undo ? edit.addedEndings : edit.removedEndings;
    const auto &add = undo ? edit.removedEndings : edit.addedEndings;
    if (!remove.isEmpty()) endings_.remove(edit.line, remove.size());
    if (!add.isEmpty()) {
        endings_.insert(edit.line, add.size(), defaultEnding_);
        std::copy(add.cbegin(), add.cend(), endings_.begin() + edit.line);
    }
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

bool LargeTextBuffer::load(const QString &path, TextEncoding::Format &format, QString *error, const QByteArray &encoding) {
    Q_ASSERT(!size_ && !canUndo() && !canRedo());
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly)) {
        *error = source.errorString();
        return false;
    }
    QCryptographicHash hash(QCryptographicHash::Blake2b_256);
    const auto bom = QStringConverter::encodingForData(source.peek(4));
    format = {};
    format.bom = bom.has_value();
    bool decoded = false;
    if ((!bom || *bom == QStringConverter::Utf8) && (encoding.isEmpty() || encoding == "UTF-8")) {
        QStringDecoder decoder(QStringConverter::Utf8);
        bool pendingCR = false;
        while (!source.atEnd()) {
            const auto bytes = source.read(1024 * 1024);
            if (bytes.isEmpty()) break;
            hash.addData(bytes);
            QString chunk = decoder(bytes);
            if (source.atEnd()) {
                // Flush a possible incomplete UTF-8 sequence on Qt versions without finalize().
                chunk += decoder(QByteArrayView(" ", 1));
                chunk.chop(1);
            }
            if (decoder.hasError() || chunk.contains(QChar::Null)) break;
            if (pendingCR) chunk.prepend('\r');
            pendingCR = !source.atEnd() && chunk.endsWith('\r');
            if (pendingCR) chunk.chop(1);
            TextEncoding::Format part;
            QString normalized;
            TextEncoding::normalize(chunk, normalized, part);
            const auto count = normalized.count('\n');
            if (count) {
                if (!breaks_) format.lineEnding = part.lineEnding;
                if (!part.lineEndings.isEmpty() || part.lineEnding != format.lineEnding || !endings_.isEmpty()) {
                    if (endings_.isEmpty()) endings_.fill(format.lineEnding, breaks_);
                    if (part.lineEndings.isEmpty()) endings_.append(QList<TextEncoding::LineEnding>(count, part.lineEnding));
                    else endings_.append(part.lineEndings);
                }
            }
            if (!appendInitial(normalized)) {
                *error = errorString();
                return false;
            }
            decoded = source.atEnd();
        }
        format.lineEndings = endings_;
    }
    if (!decoded) {
        if (!source.seek(0)) {
            *error = source.errorString();
            return false;
        }
        // Reuse the normal editor's strict legacy codec and BOM checks.
        const auto bytes = source.readAll();
        QString text;
        if (!TextEncoding::decode(bytes, text, format, encoding)) {
            *error = QCoreApplication::translate("NotebookStore", "无法解码文本文件：%1").arg(path);
            return false;
        }
        hash.reset();
        hash.addData(bytes);
        spans_.clear();
        size_ = breaks_ = 0;
        endings_ = format.lineEndings;
        if (!appendInitial(text)) {
            *error = errorString();
            return false;
        }
    }
    if (source.error() != QFileDevice::NoError) {
        *error = source.errorString();
        return false;
    }
    mixed_ = !endings_.isEmpty();
    defaultEnding_ = format.lineEnding;
    originalHash_ = hash.result();
    return true;
}

bool LargeTextBuffer::encode(QIODevice *output, const TextEncoding::Format &format, QString *error, QByteArray *hash) const {
    QCryptographicHash digest(QCryptographicHash::Blake2b_256);
    qsizetype pos = 0;
    qsizetype line = 0;
    do {
        const auto length = qMin<qsizetype>(1024 * 1024, size_ - pos);
        auto chunk = text(pos, length);
        if (chunk.size() != length) {
            *error = errorString();
            return false;
        }
        if (pos + length < size_ && chunk.back().isHighSurrogate()) chunk.chop(1);
        TextEncoding::Format part{format.name, format.bom && !pos, format.lineEnding, {}};
        if (!format.lineEndings.isEmpty()) {
            const auto breaks = chunk.count('\n');
            part.lineEndings = endings_.mid(line, breaks);
            line += breaks;
        }
        QByteArray bytes;
        if (!TextEncoding::encode(chunk, part, bytes)) {
            *error = QCoreApplication::translate("NotebookStore", "无法使用 %1 编码保存 %2，部分字符无法表示。请切换保存编码为 UTF-8。")
                         .arg(QString::fromLatin1(format.name), output ? output->objectName() : QString());
            return false;
        }
        if (output && output->write(bytes) != bytes.size()) {
            *error = output->errorString();
            return false;
        }
        if (hash) digest.addData(bytes);
        pos += chunk.size();
    } while (pos < size_);
    if (hash) *hash = digest.result();
    return true;
}

bool LargeTextBuffer::save(const QString &path, const TextEncoding::Format &format, QString *error) {
    QSaveFile output(path);
    output.setObjectName(path);
    if (!output.open(QIODevice::WriteOnly)) {
        *error = output.errorString();
        return false;
    }
    QByteArray hash;
    if (!encode(&output, format, error, &hash)) return false;
    QFile original(path);
    QCryptographicHash digest(QCryptographicHash::Blake2b_256);
    if (!original.open(QIODevice::ReadOnly) || !digest.addData(&original) || original.error() != QFileDevice::NoError ||
        digest.result() != originalHash_) {
        *error = QCoreApplication::translate("NotebookStore", "文件已在外部修改，未覆盖原文件：%1").arg(path);
        return false;
    }
    original.close();
    if (!output.commit()) {
        *error = output.errorString();
        return false;
    }
    originalHash_ = hash;
    return true;
}
