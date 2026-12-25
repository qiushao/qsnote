#pragma once

#include "OverlayDialog.h"
#include <QUrl>

struct Notebook;
class SitePreviewServer;
class QLineEdit;

class SitePreviewDialog : public OverlayDialog {
public:
    SitePreviewDialog(const Notebook &book, QWidget *parent);
    bool start(QString *error, bool openBrowser = true);
    [[nodiscard]] QUrl url() const { return url_; }

private:
    SitePreviewServer *server_;
    QLineEdit *address_ = nullptr;
    QString root_;
    QUrl url_;
};
