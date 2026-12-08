#include "SettingsPages.h"
#include "Theme.h"
#include "UiStyle.h"
#include <QFormLayout>
#include <QListWidget>
#include <QScrollArea>
#include <QStackedWidget>

SettingsPages::SettingsPages(const QString &title, QWidget *parent)
    : QWidget(parent), sidebar_(new QWidget(this)), title_(label(title, sidebar_)), navigation_(new QListWidget(sidebar_)), pages_(new QStackedWidget(this)) {
    auto *layout = row(this, 0, 0, 0);
    sidebar_->setObjectName("settingsSidebar");
    sidebar_->setAttribute(Qt::WA_StyledBackground, true);
    auto *side = column(sidebar_, 0, 16);
    side->setContentsMargins(12, 22, 12, 16);
    title_->setObjectName("settingsSidebarTitle");
    title_->setWordWrap(false);
    title_->setIndent(10);
    side->addWidget(title_);
    navigation_->setObjectName("settingsNavigation");
    navigation_->setIconSize(QSize(18, 18));
    navigation_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    side->addWidget(navigation_, 1);
    layout->addWidget(sidebar_);
    pages_->setObjectName("settingsPages");
    pages_->setAttribute(Qt::WA_StyledBackground, true);
    layout->addWidget(pages_, 1);
    connect(navigation_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
}

QVBoxLayout *SettingsPages::addPage(const QString &name, const QString &icon) {
    new QListWidgetItem(Theme::icon(icon), name, navigation_);
    auto *scroll = new QScrollArea(pages_);
    scroll->setObjectName("settingsPage");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->viewport()->setAutoFillBackground(false);
    auto *page = new QWidget(scroll);
    page->setObjectName("settingsPageContent");
    auto *content = column(page, 0, 14);
    content->setContentsMargins(24, 22, 24, 22);
    content->setAlignment(Qt::AlignTop);
    auto *heading = label(name, page);
    heading->setProperty("pageTitle", true);
    content->addWidget(heading);
    scroll->setWidget(page);
    pages_->addWidget(scroll);
    title_->ensurePolished();
    navigation_->ensurePolished();
    const int width = qMax(168, qMax(navigation_->sizeHintForColumn(0) + 40, title_->sizeHint().width() + 44));
    sidebar_->setFixedWidth(qMin(width, 240));
    if (navigation_->currentRow() < 0) navigation_->setCurrentRow(0);
    return content;
}

QVBoxLayout *SettingsPages::addGroup(QVBoxLayout *page, const QString &name, const QString &title) {
    auto *card = new QWidget(page->parentWidget());
    card->setObjectName(name);
    card->setProperty("configCard", true);
    card->setAttribute(Qt::WA_StyledBackground, true);
    auto *content = column(card, 0, 10);
    content->setContentsMargins(18, 14, 18, 16);
    if (!title.isEmpty()) {
        auto *heading = label(title, card);
        heading->setProperty("heading", true);
        content->addWidget(heading);
    }
    page->addWidget(card);
    return content;
}

QFormLayout *SettingsPages::createForm(QWidget *parent) {
    auto *form = new QFormLayout(parent);
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(20);
    form->setVerticalSpacing(10);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return form;
}
