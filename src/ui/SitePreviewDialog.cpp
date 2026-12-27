#include "SitePreviewDialog.h"
#include "UiStyle.h"
#include "core/NotebookStore.h"
#include "core/SitePreviewServer.h"
#include "core/StaticSite.h"
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QHostAddress>
#include <QLineEdit>

SitePreviewDialog::SitePreviewDialog(const Notebook &book, QWidget *parent)
    : OverlayDialog(parent, "sitePreviewDialog", true),
      server_(new SitePreviewServer(book.path + "/public", StaticSite::rootPath(book), this)),
      root_(StaticSite::rootPath(book)) {
    const QSize target(520, 230);
    setMaximumSize(parent->size());
    resize(qMin(target.width(), parent->width()), qMin(target.height(), parent->height()));
    auto *layout = column(this);
    auto *bar = new QWidget(this);
    bar->setObjectName("dialogBar");
    auto *barLayout = row(bar, 16, 11);
    auto *title = label(QCoreApplication::translate("MainWindow", "站点预览"), bar);
    title->setProperty("dialogTitle", true);
    barLayout->addWidget(title);
    barLayout->addWidget(label(book.config["theme"].toString() == "custom" ? QCoreApplication::translate("MainWindow", "自定义") : book.config["theme"].toString() == "next" ? "NexT"
                                                                                                                           : book.config["theme"].toString() == "3-jekyll"   ? "3-Jekyll"
                                                                                                                           : book.config["theme"].toString() == "shiro"      ? "Shiro"
                                                                                                                           : book.config["theme"].toString() == "plume"      ? "Plume"
                                                                                                                                                                             : "Pure",
                               bar, true));
    barLayout->addStretch();
    layout->addWidget(bar);

    auto *body = new QWidget(this);
    auto *bodyLayout = column(body, 20, 12);
    auto *hint = label(QCoreApplication::translate("MainWindow", "本地预览服务已启动，已在系统默认浏览器中打开。关闭此窗口后将停止服务。"), body, true);
    hint->setWordWrap(true);
    bodyLayout->addWidget(hint);

    address_ = new QLineEdit(body);
    address_->setObjectName("sitePreviewUrl");
    address_->setReadOnly(true);
    bodyLayout->addWidget(address_);
    bodyLayout->addStretch();
    layout->addWidget(body, 1);

    auto *footer = new QWidget(this);
    footer->setObjectName("dialogFooter");
    auto *actionsLayout = row(footer, 20, 12, 8);
    actionsLayout->addStretch();
    auto *openBtn = button(QCoreApplication::translate("MainWindow", "在浏览器中打开"), "openSitePreview", footer);
    setPrimaryButton(openBtn);
    auto *copyBtn = button(QCoreApplication::translate("MainWindow", "复制地址"), "copySitePreviewUrl", footer);
    auto *closeBtn = button(QCoreApplication::translate("MainWindow", "停止并关闭"), "closeSitePreview", footer);
    actionsLayout->addWidget(openBtn);
    actionsLayout->addWidget(copyBtn);
    actionsLayout->addWidget(closeBtn);
    layout->addWidget(footer);
    resize(qMin(target.width(), parent->width()), qMin(qMax(target.height(), sizeHint().height()), parent->height()));

    connect(openBtn, &QPushButton::clicked, this, [this] {
        if (url_.isValid()) QDesktopServices::openUrl(url_);
    });
    connect(copyBtn, &QPushButton::clicked, this, [this] {
        if (url_.isValid()) QApplication::clipboard()->setText(url_.toString());
    });
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    connect(this, &QDialog::finished, server_, &QTcpServer::close);
}

bool SitePreviewDialog::start(QString *error, bool openBrowser) {
    if (!server_->listen(QHostAddress::LocalHost)) {
        *error = server_->errorString();
        return false;
    }
    url_.clear();
    url_.setScheme("http");
    url_.setHost("127.0.0.1");
    url_.setPort(server_->serverPort());
    url_.setPath(root_);
    address_->setText(url_.toString());
    if (openBrowser && !qApp->property("disableExternalOpen").toBool()) {
        QDesktopServices::openUrl(url_);
    }
    return true;
}
