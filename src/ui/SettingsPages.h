#pragma once

#include <QWidget>

class QFormLayout;
class QLabel;
class QListWidget;
class QStackedWidget;
class QVBoxLayout;

// 设置类对话框的通用布局：左侧为标题和图标导航，右侧每页由若干分组卡片组成。
class SettingsPages : public QWidget {
public:
    SettingsPages(const QString &title, QWidget *parent);
    // 返回页面内容布局，用于继续添加分组卡片。
    QVBoxLayout *addPage(const QString &name, const QString &icon);
    // 返回卡片内容布局；title 为空时不显示卡片标题。
    static QVBoxLayout *addGroup(QVBoxLayout *page, const QString &name, const QString &title = QString());
    // 创建统一间距和对齐方式的设置表单布局。
    static QFormLayout *createForm(QWidget *parent = nullptr);

private:
    QWidget *sidebar_;
    QLabel *title_;
    QListWidget *navigation_;
    QStackedWidget *pages_;
};
