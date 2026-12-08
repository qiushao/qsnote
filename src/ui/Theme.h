#pragma once

#include <QColor>
#include <QString>

// 应用外观主题：跟随系统 / 浅色 / 深色 / 暖色。
namespace Theme {

// Appearance/mode 的归一化值：system / light / dark / warm
QString mode();
// 解析后的实际深浅模式（system 时读取系统外观，warm 属于浅色）
bool isDark();

QColor accentColor();
// 当前主题的令牌色值，token 为不含 @ 的令牌名，如 "window"、"accentSoft"
QColor color(const QString &token);

// 将样式表中的 @token 占位符替换为当前主题的色值
QString process(const QString &stylesheet);

}// namespace Theme
