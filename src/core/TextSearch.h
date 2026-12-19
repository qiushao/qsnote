#pragma once

#include <QRegularExpression>
#include <optional>

namespace TextSearch {
enum class Mode { Normal, Extended, Regex };
struct Match {
    int start;
    int end;
    std::optional<QRegularExpressionMatch> captures;
};
struct Options {
    Mode mode = Mode::Normal;
    bool caseSensitive = false;
    bool wholeWord = false;
    bool dotMatchesNewline = false;
};
QString decodeEscapes(const QString &text);
QRegularExpression expression(const QString &query, const Options &options);
QString replacement(const QString &text, Mode mode, const QRegularExpressionMatch &match);
}// namespace TextSearch
