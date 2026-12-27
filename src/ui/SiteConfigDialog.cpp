#include "SiteConfigDialog.h"
#include "FlowLayout.h"
#include "SettingsComboBox.h"
#include "SettingsPages.h"
#include "SiteContentSettings.h"
#include "UiStyle.h"
#include "core/NotebookCategories.h"
#include "core/SiteDocuments.h"
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHash>
#include <QImage>
#include <QInputDialog>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSaveFile>

SiteConfigDialog::SiteConfigDialog(Notebook &notebook, QWidget *parent)
    : OverlayDialog(parent, "siteConfigDialog", true), notebook_(notebook), draft_(notebook) {
    auto *book = &draft_;
    auto &dialog = *this;
    dialog.resize(qMin(960, parent->width() * 92 / 100), dialog.height());
    auto *layout = column(&dialog);
    auto *pages = new SettingsPages(QCoreApplication::translate("MainWindow", "站点配置"), &dialog);
    layout->addWidget(pages, 1);

    const auto makeLabel = [](const QString &caption, QWidget *owner) {
        auto *captionLabel = label(caption, owner, true);
        captionLabel->setMinimumWidth(96);
        captionLabel->setWordWrap(false);
        return captionLabel;
    };
    const auto addLineField = [&](QFormLayout *fields, const QString &key, const QString &caption, const QString &placeholder = QString()) {
        auto *owner = fields->parentWidget() ? fields->parentWidget() : static_cast<QWidget *>(pages);
        auto *captionLabel = makeLabel(caption, owner);
        auto *input = new QLineEdit(book->config[key].toString(), owner);
        input->setObjectName("config_" + key);
        input->setMinimumWidth(0);
        if (!placeholder.isEmpty()) input->setPlaceholderText(placeholder);
        captionLabel->setBuddy(input);
        fields->addRow(captionLabel, input);
        connect(input, &QLineEdit::textEdited, &dialog, [book, key](const QString &value) { book->config[key] = value; });
        return input;
    };
    const auto addComboField = [&](QFormLayout *fields, const QString &key, const QString &caption, const QStringList &choices, const QStringList &values) {
        auto *owner = fields->parentWidget() ? fields->parentWidget() : static_cast<QWidget *>(pages);
        auto *captionLabel = makeLabel(caption, owner);
        auto *select = new SettingsComboBox(owner);
        select->setObjectName("config_" + key);
        for (int index = 0; index < choices.size(); ++index) select->addItem(choices[index], values.value(index, choices[index]));
        select->setCurrentIndex(qMax(0, select->findData(book->config[key].toString())));
        captionLabel->setBuddy(select);
        fields->addRow(captionLabel, select);
        connect(select, &QComboBox::currentIndexChanged, &dialog, [book, key, select] { book->config[key] = select->currentData().toString(); });
        return select;
    };

    auto *basicPage = pages->addPage(QCoreApplication::translate("MainWindow", "基本信息"), "person-vcard");
    auto *siteCard = SettingsPages::addGroup(basicPage, "siteBasicCard", QCoreApplication::translate("MainWindow", "站点信息"));
    auto *siteFields = SettingsPages::createForm();
    addLineField(siteFields, "title", QCoreApplication::translate("MainWindow", "站点标题"));
    addLineField(siteFields, "description", QCoreApplication::translate("MainWindow", "站点描述"));
    addLineField(siteFields, "keywords", QCoreApplication::translate("MainWindow", "SEO 关键词"), QCoreApplication::translate("MainWindow", "逗号分隔"));
    addLineField(siteFields, "domain", QCoreApplication::translate("MainWindow", "域名"));
    addLineField(siteFields, "footer", QCoreApplication::translate("MainWindow", "页脚文字"));
    siteCard->addLayout(siteFields);

    auto *authorCard = SettingsPages::addGroup(basicPage, "siteAuthorCard", QCoreApplication::translate("MainWindow", "作者信息"));
    auto *authorFields = SettingsPages::createForm();
    addLineField(authorFields, "author", QCoreApplication::translate("MainWindow", "作者"));
    addLineField(authorFields, "github", QCoreApplication::translate("MainWindow", "GitHub 地址"), "https://github.com/username");
    addLineField(authorFields, "city", QCoreApplication::translate("MainWindow", "城市"));
    auto *avatarLabel = makeLabel(QCoreApplication::translate("MainWindow", "头像"), pages);
    auto *avatar = new QLineEdit(book->config["avatar"].toString(), pages);
    avatar->setObjectName("config_avatar");
    avatar->setMinimumWidth(0);
    avatar->setPlaceholderText(QCoreApplication::translate("MainWindow", "图片网址或 source 内相对路径；留空使用默认头像"));
    avatar->setClearButtonEnabled(true);
    avatarLabel->setBuddy(avatar);
    connect(avatar, &QLineEdit::textEdited, &dialog, [book](const QString &value) { book->config["avatar"] = value; });
    auto *chooseAvatar = button(QCoreApplication::translate("MainWindow", "选择图片…"), "chooseSiteAvatar", pages);
    auto *avatarRow = new QHBoxLayout;
    avatarRow->setSpacing(8);
    avatarRow->addWidget(avatar, 1);
    avatarRow->addWidget(chooseAvatar);
    authorFields->addRow(avatarLabel, avatarRow);
    authorCard->addLayout(authorFields);
    connect(chooseAvatar, &QPushButton::clicked, &dialog, [this, book, avatar, &dialog] {
        const auto selected = QFileDialog::getOpenFileName(&dialog, QCoreApplication::translate("MainWindow", "选择头像"), book->path,
                                                           QCoreApplication::translate("MainWindow", "图片 (*.png *.jpg *.jpeg *.webp *.bmp)"));
        if (selected.isEmpty()) return;
        if (QImage(selected).isNull()) {
            QMessageBox::warning(&dialog, QCoreApplication::translate("MainWindow", "头像设置失败"), QCoreApplication::translate("MainWindow", "无法读取所选图片。"));
            return;
        }
        // 图片在保存时才写入站点目录，取消不会改动已有头像。
        const auto relative = QStringLiteral("images/qsnote-avatar.png");
        avatar->setText(relative);
        book->config["avatar"] = relative;
        pendingAvatar_ = selected;
    });

    auto *aboutCard = SettingsPages::addGroup(basicPage, "siteAboutCard", QCoreApplication::translate("MainWindow", "关于页"));
    auto *editAbout = button(QCoreApplication::translate("MainWindow", "编辑关于页"), "editSiteAbout", pages);
    aboutCard->addWidget(editAbout, 0, Qt::AlignLeft);
    aboutCard->addWidget(label(QCoreApplication::translate("MainWindow", "保存当前配置并关闭此窗口，在编辑器中打开关于页。"), pages, true));
    connect(editAbout, &QPushButton::clicked, &dialog, [this] {
        accept();
        editAboutRequested_ = result() == QDialog::Accepted;
    });

    auto *commentsCard = SettingsPages::addGroup(pages->addPage(QCoreApplication::translate("MainWindow", "评论"), "chat-dots"), "siteCommentsCard");
    auto *commentsForm = SettingsPages::createForm();
    auto *comments = addComboField(commentsForm, "commentPlatform", QCoreApplication::translate("MainWindow", "评论平台"),
                                   {QCoreApplication::translate("MainWindow", "关闭"), "Giscus", "Twikoo", "Disqus"},
                                   {"none", "giscus", "twikoo", "disqus"});
    book->config["commentPlatform"] = comments->currentData().toString();
    commentsCard->addLayout(commentsForm);
    const auto makeConditionalGroup = [&](QVBoxLayout *parentLayout, QComboBox *selector, const QString &expected) {
        auto *group = new QWidget(pages);
        auto *groupLayout = column(group, 0, 10);
        auto *groupForm = SettingsPages::createForm();
        groupLayout->addLayout(groupForm);
        parentLayout->addWidget(group);
        const auto sync = [group, selector, expected] { group->setVisible(selector->currentData().toString() == expected); };
        connect(selector, &QComboBox::currentIndexChanged, group, sync);
        sync();
        return std::pair<QVBoxLayout *, QFormLayout *>{groupLayout, groupForm};
    };
    auto [giscusBox, giscusForm] = makeConditionalGroup(commentsCard, comments, "giscus");
    addLineField(giscusForm, "giscusRepo", QCoreApplication::translate("MainWindow", "评论仓库（所有者/仓库名）"));
    addLineField(giscusForm, "giscusRepoId", QCoreApplication::translate("MainWindow", "仓库 ID"));
    addLineField(giscusForm, "giscusCategory", QCoreApplication::translate("MainWindow", "Discussion 分类"));
    addLineField(giscusForm, "giscusCategoryId", QCoreApplication::translate("MainWindow", "分类 ID"));
    auto *giscusHint = label(QCoreApplication::translate("MainWindow", "请在 <a href=\"https://giscus.app/zh-CN\">giscus.app</a> 配置公开仓库和 Discussion 分类，将生成代码中的 data-repo、data-repo-id、data-category、data-category-id 填入上方。"), pages, true);
    giscusHint->setOpenExternalLinks(true);
    giscusBox->addWidget(giscusHint);

    auto [twikooBox, twikooForm] = makeConditionalGroup(commentsCard, comments, "twikoo");
    addLineField(twikooForm, "twikooEnvId", QCoreApplication::translate("MainWindow", "环境 ID / 服务地址"));
    addLineField(twikooForm, "twikooRegion", QCoreApplication::translate("MainWindow", "腾讯云地域（可选）"));
    auto *twikooHint = label(QCoreApplication::translate("MainWindow", "请先按 <a href=\"https://twikoo.js.org/quick-start.html\">Twikoo 文档</a> 部署服务。腾讯云填写环境 ID，其他部署填写服务 URL；地域仅腾讯云需要，留空使用默认地域。前端版本为 2.0.17，请保持服务端版本一致。"), pages, true);
    twikooHint->setOpenExternalLinks(true);
    twikooBox->addWidget(twikooHint);

    auto [disqusBox, disqusForm] = makeConditionalGroup(commentsCard, comments, "disqus");
    addLineField(disqusForm, "disqus", "Disqus Shortname", "my-learning-notes");
    auto *disqusHint = label(QCoreApplication::translate("MainWindow", "请先在 Disqus 注册站点，在站点设置中找到 Shortname 并填入上方（如 my-learning-notes），不要填写用户名或完整网址。在“基本信息 → 域名”填写含 https:// 的正式站点地址。保存并重新生成站点后，在文章底部查看评论。详见 <a href=\"https://help.disqus.com/en/articles/1717112-universal-embed-code\">Disqus 官方文档</a>。"), pages, true);
    disqusHint->setOpenExternalLinks(true);
    disqusBox->addWidget(disqusHint);

    auto *themePage = pages->addPage(QCoreApplication::translate("MainWindow", "主题设置"), "palette");
    auto *themeCard = SettingsPages::addGroup(themePage, "siteThemeCard");
    auto *themeForm = SettingsPages::createForm();
    auto *theme = addComboField(themeForm, "theme", QCoreApplication::translate("MainWindow", "站点主题"),
                                {"Pure", "NexT", "3-Jekyll", "Shiro", "Plume", QCoreApplication::translate("MainWindow", "自定义")},
                                {"pure", "next", "3-jekyll", "shiro", "plume", "custom"});
    themeCard->addLayout(themeForm);
    auto *customThemeGroup = new QWidget(pages);
    auto *customThemeLayout = column(customThemeGroup, 0, 10);
    auto *customThemeForm = SettingsPages::createForm();
    auto *themeDirLabel = makeLabel(QCoreApplication::translate("MainWindow", "主题目录"), customThemeGroup);
    auto *themeDirectory = new QLineEdit(book->config["themeDirectory"].toString(), customThemeGroup);
    themeDirectory->setObjectName("config_themeDirectory");
    themeDirectory->setMinimumWidth(0);
    themeDirectory->setPlaceholderText(QCoreApplication::translate("MainWindow", "站点内相对路径或完整路径"));
    themeDirLabel->setBuddy(themeDirectory);
    connect(themeDirectory, &QLineEdit::textEdited, &dialog, [book](const QString &value) { book->config["themeDirectory"] = value; });
    auto *chooseTheme = button(QCoreApplication::translate("MainWindow", "选择主题目录…"), "chooseSiteTheme", customThemeGroup);
    auto *themeDirRow = new QHBoxLayout;
    themeDirRow->setSpacing(8);
    themeDirRow->addWidget(themeDirectory, 1);
    themeDirRow->addWidget(chooseTheme);
    customThemeForm->addRow(themeDirLabel, themeDirRow);
    customThemeLayout->addLayout(customThemeForm);
    auto *themeHint = label(QCoreApplication::translate("MainWindow", "使用含 theme.json 的适配主题，由配置指定 HTML 模板和资源目录。旧主题需先迁移；Hexo 的 EJS、Nunjucks 和样式预处理文件需先转换，不执行主题插件或读取 _config.yml。"), customThemeGroup, true);
    themeHint->setWordWrap(true);
    customThemeLayout->addWidget(themeHint);
    themeCard->addWidget(customThemeGroup);
    auto *plumeCardLayout = SettingsPages::addGroup(themePage, "sitePlumeCard", QCoreApplication::translate("MainWindow", "Plume 内容与导航"));
    auto *plumeCard = plumeCardLayout->parentWidget();
    auto *plumeSettings = siteContentSettings(*book, plumeCard);
    plumeSettings->setObjectName("sitePlumeSettings");
    plumeCardLayout->addWidget(plumeSettings);
    const auto updateThemeFields = [theme, plumeCard, customThemeGroup] {
        plumeCard->setVisible(theme->currentData().toString() == "plume");
        customThemeGroup->setVisible(theme->currentData().toString() == "custom");
    };
    connect(theme, &QComboBox::currentIndexChanged, &dialog, updateThemeFields);
    updateThemeFields();
    connect(chooseTheme, &QPushButton::clicked, &dialog, [book, themeDirectory, &dialog] {
        const auto path = QFileDialog::getExistingDirectory(&dialog, QCoreApplication::translate("MainWindow", "选择主题目录"),
                                                            QDir(book->path).absoluteFilePath(themeDirectory->text().trimmed()));
        if (path.isEmpty()) return;
        const auto relative = QDir(book->path).relativeFilePath(path);
        themeDirectory->setText(relative != ".." && !relative.startsWith("../") ? relative : path);
        emit themeDirectory->textEdited(themeDirectory->text());
    });

    auto *categoriesCard = SettingsPages::addGroup(pages->addPage(QCoreApplication::translate("MainWindow", "分类管理"), "tags"), "siteCategoriesCard");
    auto *categories = new QListWidget(pages);
    categories->setObjectName("siteCategories");
    categories->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    categories->setFixedHeight(196);
    categories->addItems(NotebookCategories::site(*book));
    categoriesCard->addWidget(categories);
    auto *categoryActions = new QWidget(pages);
    categoryActions->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *categoryLayout = new FlowLayout(categoryActions, 0, 8);
    auto *addCategory = button(QCoreApplication::translate("MainWindow", "新建"), "addSiteCategory", categoryActions);
    auto *renameCategory = button(QCoreApplication::translate("MainWindow", "重命名"), "renameSiteCategory", categoryActions);
    auto *deleteCategory = button(QCoreApplication::translate("MainWindow", "删除"), "deleteSiteCategory", categoryActions);
    auto *moveCategoryUp = button(QCoreApplication::translate("MainWindow", "上移"), "moveSiteCategoryUp", categoryActions);
    auto *moveCategoryDown = button(QCoreApplication::translate("MainWindow", "下移"), "moveSiteCategoryDown", categoryActions);
    categoryLayout->addWidget(addCategory);
    categoryLayout->addWidget(renameCategory);
    categoryLayout->addWidget(deleteCategory);
    auto *editCategorySlug = button(QCoreApplication::translate("MainWindow", "编辑 Slug"), "editSiteCategorySlug", categoryActions);
    categoryLayout->addWidget(editCategorySlug);
    categoryLayout->addWidget(moveCategoryUp);
    categoryLayout->addWidget(moveCategoryDown);
    categoriesCard->addWidget(categoryActions);
    categoriesCard->addWidget(label(QCoreApplication::translate("MainWindow", "使用上移、下移调整分类顺序，保存后生效。删除分类后，文章将移入 default；默认分类不可重命名或删除。"), pages, true));
    connect(categories, &QListWidget::currentRowChanged, &dialog, [categories, renameCategory, deleteCategory, moveCategoryUp, moveCategoryDown](int index) {
        const auto name = index < 0 ? QString() : categories->item(index)->text();
        const bool editable = !name.isEmpty() && name != "default";
        renameCategory->setEnabled(editable);
        deleteCategory->setEnabled(editable);
        moveCategoryUp->setEnabled(index > 0);
        moveCategoryDown->setEnabled(index >= 0 && index < categories->count() - 1);
    });
    categories->setCurrentRow(0);
    const auto updateCategories = [this, book, categories](const QString &selected) {
        categories->clear();
        categories->addItems(NotebookCategories::site(*book));
        categories->setCurrentRow(static_cast<int>(NotebookCategories::site(*book).indexOf(selected)));
        categoriesDirty_ = true;
    };
    connect(editCategorySlug, &QPushButton::clicked, &dialog, [book, categories, updateCategories, &dialog] {
        if (!categories->currentItem()) return;
        const auto name = categories->currentItem()->text();
        bool accepted = false;
        const auto slug = QInputDialog::getText(&dialog, QCoreApplication::translate("MainWindow", "编辑 Slug"),
                                                QCoreApplication::translate("MainWindow", "分类 Slug："), QLineEdit::Normal,
                                                NotebookCategories::slug(*book, name), &accepted);
        if (!accepted) return;
        QString error;
        if (!NotebookCategories::setSlug(*book, name, slug, &error)) {
            QMessageBox::warning(&dialog, QCoreApplication::translate("MainWindow", "编辑 Slug"), error);
            return;
        }
        updateCategories(name);
    });
    const auto moveCategory = [book, categories, updateCategories](int offset) {
        const auto index = categories->currentRow();
        auto names = NotebookCategories::site(*book);
        if (index < 0 || index + offset < 0 || index + offset >= names.size()) return;
        const auto selected = names.at(index);
        names.move(index, index + offset);
        book->config["categories"] = QJsonArray::fromStringList(names);
        updateCategories(selected);
    };
    connect(moveCategoryUp, &QPushButton::clicked, &dialog, [moveCategory] { moveCategory(-1); });
    connect(moveCategoryDown, &QPushButton::clicked, &dialog, [moveCategory] { moveCategory(1); });
    const auto editCategory = [book, categories, updateCategories, &dialog](bool rename) {
        const auto previous = rename ? categories->currentItem()->text() : QString();
        bool accepted = false;
        const auto name = QInputDialog::getText(&dialog, rename ? QCoreApplication::translate("MainWindow", "重命名分类") : QCoreApplication::translate("MainWindow", "新建分类"), QCoreApplication::translate("MainWindow", "分类名称："),
                                                QLineEdit::Normal, previous, &accepted)
                                  .trimmed();
        if (!accepted || name.isEmpty() || name == previous) return;
        QString error;
        const bool changed = rename ? NotebookCategories::rename(*book, previous, name, &error)
                                    : NotebookCategories::create(*book, name, &error);
        if (!changed) {
            QMessageBox::warning(&dialog, QCoreApplication::translate("MainWindow", "分类已存在"), error);
            return;
        }
        updateCategories(name);
    };
    connect(addCategory, &QPushButton::clicked, &dialog, [editCategory] { editCategory(false); });
    connect(renameCategory, &QPushButton::clicked, &dialog, [editCategory] { editCategory(true); });
    connect(deleteCategory, &QPushButton::clicked, &dialog, [book, categories, updateCategories, &dialog] {
        const auto name = categories->currentItem()->text();
        if (QMessageBox::question(&dialog, QCoreApplication::translate("MainWindow", "删除分类"), QCoreApplication::translate("MainWindow", "删除分类「%1」？其中的文章将移入 default，不会删除文章。").arg(name),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        QString error;
        if (!NotebookCategories::remove(*book, name, &error)) {
            QMessageBox::warning(&dialog, QCoreApplication::translate("MainWindow", "删除分类"), error);
            return;
        }
        updateCategories("default");
    });

    auto *linksCard = SettingsPages::addGroup(pages->addPage(QCoreApplication::translate("MainWindow", "友链"), "link"), "siteLinksCard");
    auto *links = new QWidget(pages);
    auto *linksLayout = column(links, 0, 8);
    auto appendLink = [book, links, linksLayout](const QJsonObject &value) {
        auto *container = new QWidget(links);
        auto *linkLayout = row(container, 0, 0, 8);
        for (const auto &key: {QStringLiteral("name"), QStringLiteral("url")}) {
            auto *input = new QLineEdit(value[key].toString(), container);
            input->setObjectName(key);
            input->setPlaceholderText(key == "name" ? QCoreApplication::translate("MainWindow", "名称") : "https://");
            input->setMinimumWidth(0);
            linkLayout->addWidget(input, 1);
            connect(input, &QLineEdit::textEdited, links, [book, links] {
                QJsonArray entries;
                for (auto *linkRow: links->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
                    if (linkRow->isHidden()) continue;
                    entries.append(QJsonObject{{"name", linkRow->findChild<QLineEdit *>("name")->text()}, {"url", linkRow->findChild<QLineEdit *>("url")->text()}});
                }
                book->config["links"] = entries;
            });
        }
        auto *remove = button(QCoreApplication::translate("MainWindow", "删除"), "removeLink", container);
        linkLayout->addWidget(remove);
        connect(remove, &QPushButton::clicked, links, [container] {
            container->hide();
            auto *input = container->findChild<QLineEdit *>("name");
            emit input->textEdited(input->text());
            container->deleteLater();
        });
        linksLayout->addWidget(container);
    };
    for (const auto &entry: book->config["links"].toArray()) appendLink(entry.toObject());
    linksCard->addWidget(links);
    auto *addLink = button(QCoreApplication::translate("MainWindow", "＋ 添加友链"), "addLink", pages);
    linksCard->addWidget(addLink, 0, Qt::AlignLeft);
    connect(addLink, &QPushButton::clicked, &dialog, [appendLink] { appendLink({}); });

    auto *publishCard = SettingsPages::addGroup(pages->addPage(QCoreApplication::translate("MainWindow", "生成与发布"), "cloud-upload"), "sitePublishCard");
    auto *publishForm = SettingsPages::createForm();
    auto *method = addComboField(publishForm, "publishMethod", QCoreApplication::translate("MainWindow", "发布方式"),
                                 {QCoreApplication::translate("MainWindow", "请选择"), "GitHub Pages", "SSH SCP", QCoreApplication::translate("MainWindow", "自定义命令")},
                                 {"", "github", "scp", "custom"});
    publishCard->addLayout(publishForm);
    auto [githubBox, githubForm] = makeConditionalGroup(publishCard, method, "github");
    Q_UNUSED(githubBox);
    addLineField(githubForm, "githubRepository", QCoreApplication::translate("MainWindow", "仓库地址"), QCoreApplication::translate("MainWindow", "git@github.com:user/repo.git 或 HTTPS 地址"));
    addLineField(githubForm, "githubBranch", QCoreApplication::translate("MainWindow", "发布分支"), QCoreApplication::translate("MainWindow", "gh-pages（默认）"));
    auto [scpBox, scpForm] = makeConditionalGroup(publishCard, method, "scp");
    Q_UNUSED(scpBox);
    addLineField(scpForm, "sshHost", QCoreApplication::translate("MainWindow", "SSH 主机"), QCoreApplication::translate("MainWindow", "example.com / IP / SSH 配置别名"));
    addLineField(scpForm, "sshPort", QCoreApplication::translate("MainWindow", "SSH 端口"), QCoreApplication::translate("MainWindow", "22（默认）"));
    addLineField(scpForm, "sshUser", QCoreApplication::translate("MainWindow", "SSH 用户名"), QCoreApplication::translate("MainWindow", "部署用户"));
    addLineField(scpForm, "sshDirectory", QCoreApplication::translate("MainWindow", "远程目录"), QCoreApplication::translate("MainWindow", "/var/www/site（绝对路径，不含空格）"));
    addLineField(scpForm, "sshIdentityFile", QCoreApplication::translate("MainWindow", "私钥文件"), QCoreApplication::translate("MainWindow", "可选，填写本地完整路径；留空使用 SSH 默认配置"));
    auto [customPublishBox, customPublishForm] = makeConditionalGroup(publishCard, method, "custom");
    Q_UNUSED(customPublishBox);
    addLineField(customPublishForm, "publishCommand", QCoreApplication::translate("MainWindow", "发布命令"), QCoreApplication::translate("MainWindow", "例如 rsync -av public/ user@example.com:/var/www/site/"));
    auto *publishHint = label({}, pages, true);
    const auto updatePublishHint = [method, publishHint] {
        const auto platform = method->currentData().toString();
        publishHint->setText(platform == "github"
                                     ? QCoreApplication::translate("MainWindow", "使用本机 Git 凭据或 SSH 密钥。发布分支根目录将更新为站点内容；请在 GitHub 仓库 Settings → Pages 中选择该分支的 / (root)。域名请填写实际访问地址，项目站点需包含仓库子路径。")
                             : platform == "scp"
                                     ? QCoreApplication::translate("MainWindow", "使用 SSH 密钥或 ssh-agent；请先在终端连接主机并确认指纹。上传会覆盖同名文件，保留远端其他文件。")
                             : platform == "custom"
                                     ? QCoreApplication::translate("MainWindow", "生成站点后，在站点根目录执行命令，生成结果位于 public/。Linux/macOS 使用 /bin/sh，Windows 使用 cmd.exe；支持管道和重定向。命令须无需交互输入，5 分钟超时；退出码为 0 表示成功。")
                                     : QCoreApplication::translate("MainWindow", "选择发布方式后填写对应设置。预览无需发布设置。"));
    };
    connect(method, &QComboBox::currentIndexChanged, publishHint, updatePublishHint);
    updatePublishHint();
    publishCard->addWidget(publishHint);
    publishCard->addWidget(label(QCoreApplication::translate("MainWindow", "内置生成器离线生成 public 目录；第三方评论服务需要联网。"), pages, true));

    const auto addCodeField = [&](QVBoxLayout *target, const QString &key, const QString &caption, const QString &hint) {
        auto *captionLabel = label(caption, pages);
        target->addWidget(captionLabel);
        auto *input = new QPlainTextEdit(book->config[key].toString(), pages);
        input->setObjectName("config_" + key);
        input->setProperty("codeInput", true);
        input->setMinimumWidth(0);
        input->setMinimumHeight(150);
        input->setTabChangesFocus(true);
        input->setPlaceholderText(hint);
        captionLabel->setBuddy(input);
        target->addWidget(input);
        connect(input, &QPlainTextEdit::textChanged, &dialog, [book, key, input] { book->config[key] = input->toPlainText(); });
    };
    auto *analyticsCard = SettingsPages::addGroup(pages->addPage(QCoreApplication::translate("MainWindow", "站长统计"), "bar-chart"), "siteAnalyticsCard");
    auto *analyticsHint = label(QCoreApplication::translate("MainWindow", "粘贴统计平台提供的完整 HTML / JavaScript 代码，将原样插入所有页面的 </body> 前。留空关闭统计；预览时也会加载。"), pages, true);
    analyticsHint->setTextFormat(Qt::PlainText);
    analyticsCard->addWidget(analyticsHint);
    addCodeField(analyticsCard, "analyticsCode", QCoreApplication::translate("MainWindow", "统计代码"), QCoreApplication::translate("MainWindow", "例如统计平台提供的 <script>…</script>"));

    auto *customCodeCard = SettingsPages::addGroup(pages->addPage(QCoreApplication::translate("MainWindow", "自定义代码"), "code-square"), "siteCustomCodeCard");
    auto *customCodeHint = label(QCoreApplication::translate("MainWindow", "代码原样应用于所有主题的生成页面，预览时也会执行。JavaScript 请包含 <script> 标签，CSS 请包含 <style> 标签；留空不插入。"), pages, true);
    customCodeHint->setTextFormat(Qt::PlainText);
    customCodeCard->addWidget(customCodeHint);
    addCodeField(customCodeCard, "customHeadCode", QCoreApplication::translate("MainWindow", "Head 代码"), QCoreApplication::translate("MainWindow", "插入 </head> 前，例如 <meta>、<style> 或 <script> 标签"));
    addCodeField(customCodeCard, "customBodyCode", QCoreApplication::translate("MainWindow", "Body 底部代码"), QCoreApplication::translate("MainWindow", "插入 </body> 前，位于统计代码之后"));

    auto *footer = new QWidget(&dialog);
    footer->setObjectName("dialogFooter");
    auto *footerLayout = row(footer, 16, 12);
    footerLayout->setContentsMargins(16, 12, 24, 12);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, footer);
    buttons->button(QDialogButtonBox::Save)->setText(QCoreApplication::translate("MainWindow", "保存"));
    setPrimaryButton(buttons->button(QDialogButtonBox::Save));
    buttons->button(QDialogButtonBox::Cancel)->setText(QCoreApplication::translate("MainWindow", "取消"));
    footerLayout->addWidget(buttons);
    layout->addWidget(footer);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
}

void SiteConfigDialog::accept() {
    QString error;
    if (!SiteDocuments::validate(draft_, &error) || !SiteDocuments::validateNavigation(draft_, &error)) {
        QMessageBox::warning(this, tr("配置无效"), error);
        return;
    }
    const auto avatarPath = draft_.config["avatar"].toString();
    if (!pendingAvatar_.isEmpty() && !avatarPath.isEmpty()) {
        const QImage image(pendingAvatar_);
        const auto target = notebook_.path + "/source/" + avatarPath;
        QSaveFile file(target);
        if (image.isNull() || !QDir().mkpath(QFileInfo(target).absolutePath()) || !file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) {
            QMessageBox::warning(this, QCoreApplication::translate("MainWindow", "头像设置失败"), QCoreApplication::translate("MainWindow", "无法保存头像：%1").arg(target));
            return;
        }
    }
    notebook_.config = draft_.config;
    QHash<QString, QString> categories;
    for (const auto &note: draft_.notes) {
        if (note.metadata.contains("category")) categories.insert(note.id, note.metadata["category"].toString());
    }
    for (auto &note: notebook_.notes) {
        const auto entry = categories.constFind(note.id);
        if (entry != categories.constEnd()) note.metadata["category"] = entry.value();
    }
    if (categoriesDirty_) emit categoriesChanged();
    OverlayDialog::accept();
}
