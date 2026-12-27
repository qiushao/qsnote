#include "OverlayDialog.h"
#include <QPainter>
#include <QStyle>
#include <QStyleOption>

OverlayDialog::OverlayDialog(QWidget *parent, const QString &name, bool wide) : QDialog(parent), scrim_(new QWidget(parent)) {
    setObjectName(name);
    setProperty("overlayDialog", true);
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_StyledBackground);
    setContentsMargins(1, 1, 1, 1);
    setModal(true);
    scrim_->setStyleSheet("background: rgba(0,0,0,77);");
    scrim_->setGeometry(parent->rect());
    scrim_->show();
    scrim_->raise();
    const int preferred = wide ? 660 : 440;
    resize(qMin(preferred, parent->width() * 92 / 100), wide ? parent->height() * 80 / 100 : qMin(340, parent->height() * 80 / 100));
    setMaximumSize(parent->size() * 0.92);
}

OverlayDialog::~OverlayDialog() { delete scrim_; }

void OverlayDialog::paintEvent(QPaintEvent *) {
    QStyleOption opt;
    opt.initFrom(this);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &painter, this);
}

void OverlayDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    move(parentWidget()->mapToGlobal(parentWidget()->rect().center()) - rect().center());
}
