#include "Theme.h"

#include <QGuiApplication>
#include <QHash>
#include <QPalette>
#include <QSettings>
#include <algorithm>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QStyleHints>
#endif

namespace Theme {
namespace {

QColor mix(const QColor &base, const QColor &tint, double t) {
    const auto f = static_cast<float>(t);
    return QColor::fromRgbF(base.redF() + (tint.redF() - base.redF()) * f,
                            base.greenF() + (tint.greenF() - base.greenF()) * f,
                            base.blueF() + (tint.blueF() - base.blueF()) * f);
}

QString normalizeMode(const QString &value) {
    if (value == QLatin1String("light") || value == QLatin1String("dark") || value == QLatin1String("warm")) {
        return value;
    }
    return QStringLiteral("system");
}

bool systemIsDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (const auto *hints = QGuiApplication::styleHints()) {
        if (hints->colorScheme() == Qt::ColorScheme::Dark) {
            return true;
        }
        if (hints->colorScheme() == Qt::ColorScheme::Light) {
            return false;
        }
    }
#endif
    const QPalette palette = QGuiApplication::palette();
    return palette.color(QPalette::Window).lightness() < palette.color(QPalette::WindowText).lightness();
}

QString resolvedMode() {
    QString value = mode();
    if (value == QLatin1String("system")) {
        return systemIsDark() ? QStringLiteral("dark") : QStringLiteral("light");
    }
    return value;
}

QHash<QString, QString> buildTokens(const QString &resolved) {
    QHash<QString, QString> tokens;
    const bool dark = resolved == QLatin1String("dark");
    if (dark) {
        tokens["@window"] = "#12151b";
        tokens["@surface"] = "#1a1e26";
        tokens["@panel"] = "#15181f";
        tokens["@panelAlt"] = "#1e232d";
        tokens["@disabledBg"] = "#1e232d";
        tokens["@border"] = "#343c4a";
        tokens["@borderLight"] = "#262b36";
        tokens["@inputBorder"] = "#343c4a";
        tokens["@cardBorder"] = "#343c4a";
        tokens["@text"] = "#f8fafc";
        tokens["@textStrong"] = "#f8fafc";
        tokens["@textSecondary"] = "#bec6d3";
        tokens["@textDim"] = "#94a0b4";
        tokens["@textDisabled"] = "#737e91";
        tokens["@textFaint"] = "#485368";
        tokens["@hover"] = "#323947";
        tokens["@hoverBorder"] = "#485368";
        tokens["@hoverSoft"] = "#262b36";
        tokens["@tabHover"] = "#272d38";
        tokens["@scrollbar"] = "#343c4a";
        tokens["@scrollbarHover"] = "#485368";
        tokens["@inputHoverBorder"] = "#485368";
        tokens["@checkBorder"] = "#485368";
        tokens["@tooltipBg"] = "#262b36";
        tokens["@tooltipText"] = "#f8fafc";
        tokens["@accent"] = "#4c8bf5";
        tokens["@accentStrong"] = "#7cb0ff";
        tokens["@accentPressed"] = "#3b7ce8";
        tokens["@accentSoft"] = "#2d466e";
        tokens["@accentMuted"] = "#2d466e";
        tokens["@onAccent"] = "#0f1114";
    } else if (resolved == QLatin1String("warm")) {
        tokens["@window"] = "#f4efe6";
        tokens["@surface"] = "#fbf8f3";
        tokens["@panel"] = "#efe8dc";
        tokens["@panelAlt"] = "#f4efe6";
        tokens["@disabledBg"] = "#ebe3d5";
        tokens["@border"] = "#d8cbb6";
        tokens["@borderLight"] = "#e3d8c6";
        tokens["@inputBorder"] = "#d8cbb6";
        tokens["@cardBorder"] = "#d8cbb6";
        tokens["@text"] = "#181009";
        tokens["@textStrong"] = "#181009";
        tokens["@textSecondary"] = "#4a3b2e";
        tokens["@textDim"] = "#6e5b49";
        tokens["@textDisabled"] = "#9e8d7b";
        tokens["@textFaint"] = "#c0ae94";
        tokens["@hover"] = "#e5dac8";
        tokens["@hoverBorder"] = "#c0ae94";
        tokens["@hoverSoft"] = "#e5dac8";
        tokens["@tabHover"] = "#ebe3d5";
        tokens["@scrollbar"] = "#d8cbb6";
        tokens["@scrollbarHover"] = "#c0ae94";
        tokens["@inputHoverBorder"] = "#c0ae94";
        tokens["@checkBorder"] = "#c0ae94";
        tokens["@tooltipBg"] = "#3b2a1c";
        tokens["@tooltipText"] = "#fbf8f3";
        tokens["@accent"] = "#b8561e";
        tokens["@accentStrong"] = "#a24917";
        tokens["@accentPressed"] = "#8a3c12";
        tokens["@accentSoft"] = "#f2dcc6";
        tokens["@accentMuted"] = "#f2dcc6";
        tokens["@onAccent"] = "#ffffff";
    } else {
        tokens["@window"] = "#ffffff";
        tokens["@surface"] = "#ffffff";
        tokens["@panel"] = "#f2f4f8";
        tokens["@panelAlt"] = "#eef2f7";
        tokens["@disabledBg"] = "#e8edf4";
        tokens["@border"] = "#cfd6e0";
        tokens["@borderLight"] = "#dce2ea";
        tokens["@inputBorder"] = "#cfd6e0";
        tokens["@cardBorder"] = "#cfd6e0";
        tokens["@text"] = "#0b0f19";
        tokens["@textStrong"] = "#0b0f19";
        tokens["@textSecondary"] = "#374151";
        tokens["@textDim"] = "#525f70";
        tokens["@textDisabled"] = "#8c96a5";
        tokens["@textFaint"] = "#b3bfcf";
        tokens["@hover"] = "#e2e8f0";
        tokens["@hoverBorder"] = "#b3bfcf";
        tokens["@hoverSoft"] = "#e8edf4";
        tokens["@tabHover"] = "#e8edf4";
        tokens["@scrollbar"] = "#cfd6e0";
        tokens["@scrollbarHover"] = "#b3bfcf";
        tokens["@inputHoverBorder"] = "#b3bfcf";
        tokens["@checkBorder"] = "#b3bfcf";
        tokens["@tooltipBg"] = "#0b0f19";
        tokens["@tooltipText"] = "#ffffff";
        tokens["@accent"] = "#2563eb";
        tokens["@accentStrong"] = "#1d4ed8";
        tokens["@accentPressed"] = "#1e40af";
        tokens["@accentSoft"] = "#dbeafe";
        tokens["@accentMuted"] = "#dbeafe";
        tokens["@onAccent"] = "#ffffff";
    }

    const QColor surface(tokens.value("@surface"));
    const QColor accent(tokens.value("@accent"));
    tokens["@accentFaint"] = mix(surface, accent, dark ? 0.14 : 0.06).name();
    tokens["@accentWash"] = mix(surface, accent, dark ? 0.20 : 0.10).name();
    tokens["@accentBorder"] = mix(surface, accent, dark ? 0.55 : 0.45).name();
    tokens["@focus"] = tokens.value("@accent");
    tokens["@focusBorder"] = tokens.value("@accentBorder");
    tokens["@focusStrong"] = tokens.value("@text");
    return tokens;
}

}// namespace

QString mode() {
    return normalizeMode(QSettings().value("Appearance/mode", "system").toString());
}

bool isDark() {
    return resolvedMode() == QLatin1String("dark");
}

QColor accentColor() {
    return color("accent");
}

QColor color(const QString &token) {
    return {buildTokens(resolvedMode()).value("@" + token)};
}

QString process(const QString &stylesheet) {
    const auto tokens = buildTokens(resolvedMode());
    auto keys = tokens.keys();
    std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) { return a.length() > b.length(); });
    QString result = stylesheet;
    for (const auto &key: keys) {
        result.replace(key, tokens.value(key));
    }
    return result;
}

}// namespace Theme
