#pragma once

#include <QPainter>
#include <QPainterPath>
#include <QStyleOption>
#include <QTreeWidget>

inline void setTreeBranchWidth(QTreeWidget *tree, int width) {
    QStyleOption option;
    option.initFrom(tree);
    option.rect = QRect(0, 0, width, width);
    // macOS insets the disclosure hit area. Keep the entire SVG inside it.
    const int inset = tree->style()->subElementRect(QStyle::SE_TreeViewDisclosureItem, &option, tree).left();
    tree->setIndentation(width + 2 * inset);
    if (inset > 0) tree->setStyleSheet(QStringLiteral("QTreeWidget::branch { padding: 0 %1px; }").arg(inset));
}

class RoundedTreeWidget : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

protected:
    void drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        // Qt paints branch and item backgrounds separately. Round only the whole row.
        QPainterPath clip;
        clip.addRoundedRect(QRectF(option.rect), 6, 6);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setClipPath(clip, Qt::IntersectClip);
        QTreeWidget::drawRow(painter, option, index);
        painter->restore();
    }
};
