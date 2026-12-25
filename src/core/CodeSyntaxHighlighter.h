#pragma once

#include <QColor>
#include <QList>
#include <QString>

class CodeSyntaxHighlighter {
public:
    struct Token {
        int start = 0;
        int length = 0;
        QString cssClass;
        QColor color;
        bool bold = false;
        bool italic = false;
    };

    [[nodiscard]] static bool isPlainLanguage(const QString &language);
    [[nodiscard]] static bool supportsLanguage(const QString &language);
    [[nodiscard]] static QList<QList<Token>> highlightLines(const QString &code, const QString &language, bool dark);
};
