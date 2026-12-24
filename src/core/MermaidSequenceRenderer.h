#pragma once

#include <QImage>
#include <QList>
#include <QString>

class MermaidSequenceRenderer {
public:
    enum class Target { Export, Card, Reading };
    explicit MermaidSequenceRenderer(const QString &source, Target target = Target::Export, qreal scale = 1);
    [[nodiscard]] bool isValid() const { return !messages_.isEmpty(); }
    [[nodiscard]] QSizeF viewSize() const { return size_; }
    [[nodiscard]] QString visibleText() const;
    [[nodiscard]] QImage snapshot(QSize pixels = {}, int start = 0, int end = 0) const;

private:
    struct Participant {
        QString id;
        QString label;
    };
    struct Message {
        int from = 0;
        int to = 0;
        bool dashed = false;
        bool arrow = true;
        QString text;
    };

    Target target_;
    int textHeight_ = 24;
    int actorHeight_ = 80;
    int bottomY_ = 0;
    QList<Participant> participants_;
    QList<Message> messages_;
    QSizeF size_;
};
