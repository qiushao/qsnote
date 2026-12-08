#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QLineEdit;

// 应用外观主题：跟随系统 / 浅色 / 深色 / 暖色。
namespace Theme {

// Appearance/mode 的归一化值：system / light / dark / warm
QString mode();
// 解析后的实际深浅模式（system 时读取系统外观，warm 属于浅色）
bool isDark();

QColor accentColor();
// 当前主题的令牌色值，token 为不含 @ 的令牌名，如 "window"、"accentSoft"
QColor color(const QString &token);

// 加载 :/icons/<name>.svg 并按当前主题颜色实时渲染（Bootstrap Icons，MIT 许可）
QIcon icon(const QString &name);
QIcon icon(const QString &name, const QString &colorToken);
// 为 QLineEdit 添加按物理像素对齐的矢量前置图标，避免小数缩放下发虚
void addLeadingIcon(QLineEdit *edit, const QString &name);

// 将样式表中的 @token 占位符及主题相关图标替换为当前主题的色值与资源
QString process(const QString &stylesheet);

}// namespace Theme
