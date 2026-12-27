#include "Theme.h"

#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QIconEngine>
#include <QLineEdit>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QSettings>
#include <QSvgRenderer>
#include <QWidget>
#include <QWidgetAction>
#include <algorithm>
#include <cmath>
#include <utility>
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

const QHash<QString, QString> &themeTokens(const QString &resolved) {
    static const auto light = buildTokens(QStringLiteral("light"));
    static const auto dark = buildTokens(QStringLiteral("dark"));
    static const auto warm = buildTokens(QStringLiteral("warm"));
    if (resolved == QLatin1String("dark")) return dark;
    if (resolved == QLatin1String("warm")) return warm;
    return light;
}

class ThemedSvgIconEngine final : public QIconEngine {
public:
    ThemedSvgIconEngine(QByteArray svgTemplate, QString colorToken)
        : svgTemplate_(std::move(svgTemplate)), colorToken_(std::move(colorToken)) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override {
        Q_UNUSED(state)
        if (rect.isEmpty()) {
            return;
        }
        const QColor tint = Theme::color(mode == QIcon::Disabled ? QStringLiteral("textDisabled") : colorToken_);
        QByteArray svg = svgTemplate_;
        svg.replace("currentColor", tint.name().toLatin1());
        const int side = qMin(rect.width(), rect.height());
        const QRect target(rect.x() + (rect.width() - side) / 2,
                           rect.y() + (rect.height() - side) / 2, side, side);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        QSvgRenderer renderer(svg);
        renderer.render(painter, QRectF(target));
        painter->restore();
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        if (size.isEmpty()) {
            return {};
        }
        const qreal dpr = scale > 0.0 ? scale : 1.0;
        // Qt 6 passes `size` already in physical pixels (logicalSize * scale).
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        painter.end();
        pixmap.setDevicePixelRatio(dpr);
        return pixmap;
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    [[nodiscard]] QIconEngine *clone() const override {
        return new ThemedSvgIconEngine(*this);
    }

    [[nodiscard]] QString key() const override {
        return QStringLiteral("ThemedSvgIconEngine");
    }

private:
    QByteArray svgTemplate_;
    QString colorToken_;
};

class LeadingSvgIcon final : public QWidget {
public:
    LeadingSvgIcon(QByteArray svgTemplate, QWidget *parent)
        : QWidget(parent), svgTemplate_(std::move(svgTemplate)) {
        setFixedSize(22, 18);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *event) override {
        Q_UNUSED(event)
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor tint = Theme::color(isEnabled() ? QStringLiteral("textSecondary") : QStringLiteral("textDisabled"));
        QByteArray svg = svgTemplate_;
        svg.replace("currentColor", tint.name().toLatin1());
        const qreal dpr = devicePixelRatioF();
        const QPointF devOrigin = painter.deviceTransform().map(QPointF(0, 0));
        const qreal sidePx = std::round(16.0 * dpr);
        const qreal xPx = std::round(devOrigin.x() + (width() * dpr - sidePx) / 2.0) - devOrigin.x();
        const qreal yPx = std::round(devOrigin.y() + (height() * dpr - sidePx) / 2.0) - devOrigin.y();
        const QRectF target(xPx / dpr, yPx / dpr, sidePx / dpr, sidePx / dpr);
        QSvgRenderer renderer(svg);
        renderer.render(&painter, target);
    }

private:
    QByteArray svgTemplate_;
};

}// namespace

QString mode() {
    // Reuse the settings handle, but observe changes made by the settings dialog.
    thread_local const QSettings settings;
    return normalizeMode(settings.value("Appearance/mode", "system").toString());
}

bool isDark() {
    return resolvedMode() == QLatin1String("dark");
}

QColor accentColor() {
    return color("accent");
}

QColor color(const QString &token) {
    return {themeTokens(resolvedMode()).value("@" + token)};
}

QIcon icon(const QString &name) {
    return icon(name, QStringLiteral("textSecondary"));
}

QIcon icon(const QString &name, const QString &colorToken) {
    QFile file(QStringLiteral(":/icons/") + name + QStringLiteral(".svg"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QIcon(new ThemedSvgIconEngine(file.readAll(), colorToken));
}

void addLeadingIcon(QLineEdit *edit, const QString &name) {
    QFile file(QStringLiteral(":/icons/") + name + QStringLiteral(".svg"));
    if (!edit || !file.open(QIODevice::ReadOnly)) {
        return;
    }
    auto *action = new QWidgetAction(edit);
    action->setDefaultWidget(new LeadingSvgIcon(file.readAll(), edit));
    edit->addAction(action, QLineEdit::LeadingPosition);
}

QString process(const QString &stylesheet) {
    const QString resolved = resolvedMode();
    const auto &tokens = themeTokens(resolved);
    auto keys = tokens.keys();
    std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) { return a.length() > b.length(); });
    QString result = stylesheet;
    if (resolved == QLatin1String("dark")) {
        result.replace(QStringLiteral(":/icons/up.svg"), QStringLiteral(":/icons/up-dark.svg"));
        result.replace(QStringLiteral(":/icons/caret.svg"), QStringLiteral(":/icons/caret-dark.svg"));
        result.replace(QStringLiteral(":/icons/right.svg"), QStringLiteral(":/icons/right-dark.svg"));
        result.replace(QStringLiteral(":/icons/down.svg"), QStringLiteral(":/icons/down-dark.svg"));
        result.replace(QStringLiteral(":/icons/check.svg"), QStringLiteral(":/icons/check-dark.svg"));
    } else if (resolved == QLatin1String("warm")) {
        result.replace(QStringLiteral(":/icons/up.svg"), QStringLiteral(":/icons/up-warm.svg"));
        result.replace(QStringLiteral(":/icons/caret.svg"), QStringLiteral(":/icons/caret-warm.svg"));
        result.replace(QStringLiteral(":/icons/right.svg"), QStringLiteral(":/icons/right-warm.svg"));
        result.replace(QStringLiteral(":/icons/down.svg"), QStringLiteral(":/icons/down-warm.svg"));
    }
    for (const auto &key: keys) {
        result.replace(key, tokens.value(key));
    }
    return result;
}

}// namespace Theme
