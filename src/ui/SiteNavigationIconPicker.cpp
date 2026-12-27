#include "SiteNavigationIconPicker.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/SiteNavigationIcons.h"
#include "SettingsComboBox.h"
#include <QColor>
#include <QDomDocument>
#include <QDynamicPropertyChangeEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QImage>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QSvgRenderer>
#include <QTimer>
#include <cmath>
#include <memory>

namespace {
double parseSmilTime(const QString &value, double fallback = 0.0) {
    const auto trimmed = value.section(';', 0, 0).trimmed().toLower();
    if (trimmed.isEmpty()) return fallback;
    bool ok = false;
    if (trimmed.endsWith("ms")) {
        const double ms = trimmed.chopped(2).trimmed().toDouble(&ok);
        return ok ? ms / 1000.0 : fallback;
    }
    if (trimmed.endsWith('s')) {
        const double sec = trimmed.chopped(1).trimmed().toDouble(&ok);
        return ok ? sec : fallback;
    }
    const double sec = trimmed.toDouble(&ok);
    return ok ? sec : fallback;
}

QList<double> parseNumbers(const QString &text, bool *allOk = nullptr) {
    static const QRegularExpression sep(QStringLiteral("[\\s,]+"));
    const auto parts = text.split(sep, Qt::SkipEmptyParts);
    QList<double> values;
    values.reserve(parts.size());
    bool okAll = !parts.isEmpty();
    for (const auto &part : parts) {
        bool ok = false;
        const double v = part.toDouble(&ok);
        if (!ok || !std::isfinite(v)) {
            okAll = false;
            break;
        }
        values.append(v);
    }
    if (allOk) *allOk = okAll;
    return okAll ? values : QList<double>{};
}

QString interpolateSmilValue(const QString &a, const QString &b, double u) {
    bool okA = false;
    bool okB = false;
    const auto numsA = parseNumbers(a, &okA);
    const auto numsB = parseNumbers(b, &okB);
    if (okA && okB && numsA.size() == numsB.size()) {
        QStringList out;
        out.reserve(numsA.size());
        for (int i = 0; i < numsA.size(); ++i) {
            out.append(QString::number(numsA.at(i) + (numsB.at(i) - numsA.at(i)) * u, 'g', 8));
        }
        return out.join(' ');
    }
    const QColor ca(a.trimmed());
    const QColor cb(b.trimmed());
    if (ca.isValid() && cb.isValid()) {
        const auto mix = [u](int x, int y) { return qBound(0, qRound(x + (y - x) * u), 255); };
        return QColor(mix(ca.red(), cb.red()), mix(ca.green(), cb.green()), mix(ca.blue(), cb.blue())).name();
    }
    return u < 0.5 ? a : b;
}

QString extractUrlId(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral(R"(url\(\s*['"]?#([A-Za-z0-9_.:-]+)['"]?\s*\))"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(value);
    return match.hasMatch() ? match.captured(1) : QString();
}

void resolveColorsAndLinks(QDomElement &root, const QString &textColor) {
    static const QSet<QString> colorAttrs{"fill", "stroke", "stop-color", "flood-color"};
    bool needsXlink = false;
    QList<QPair<QDomElement, QString>> stack{{root, textColor}};
    while (!stack.isEmpty()) {
        auto [element, inheritedColor] = stack.takeLast();
        if (element.tagName() == "symbol") element.setTagName("g");
        QString currentColor = inheritedColor;
        if (element.hasAttribute("color")) {
            const auto value = element.attribute("color").trimmed();
            if (!value.isEmpty() && value.compare("inherit", Qt::CaseInsensitive) != 0
                && value.compare("currentColor", Qt::CaseInsensitive) != 0) {
                currentColor = value;
            }
        }
        if (element.hasAttribute("href") && !element.hasAttribute("xlink:href")) {
            element.setAttribute("xlink:href", element.attribute("href"));
            element.removeAttribute("href");
            needsXlink = true;
        }
        const auto attrs = element.attributes();
        for (int i = 0; i < attrs.size(); ++i) {
            auto attr = attrs.item(i).toAttr();
            if (colorAttrs.contains(attr.name())
                && attr.value().trimmed().compare("currentColor", Qt::CaseInsensitive) == 0) {
                attr.setValue(currentColor);
            }
        }
        for (auto child = element.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
            stack.append({child, currentColor});
        }
    }
    if (needsXlink && !root.hasAttribute("xmlns:xlink")) {
        root.setAttribute("xmlns:xlink", "http://www.w3.org/1999/xlink");
    }
}

bool applySmilAtTime(QDomElement &root, double timeSeconds) {
    bool hasAnimations = false;
    QList<QDomElement> animNodes;
    QList<QDomElement> stack{root};
    while (!stack.isEmpty()) {
        auto el = stack.takeLast();
        const auto tag = el.tagName();
        if (tag == "animate" || tag == "animateTransform" || tag == "animateMotion" || tag == "set") {
            hasAnimations = true;
            animNodes.append(el);
            continue;
        }
        for (auto child = el.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
            stack.append(child);
        }
    }
    for (const auto &anim : animNodes) {
        auto parent = anim.parentNode().toElement();
        if (parent.isNull()) continue;
        const auto tag = anim.tagName();
        const auto attrName = anim.attribute("attributeName").trimmed();
        const double begin = parseSmilTime(anim.attribute("begin"), 0.0);
        const double dur = parseSmilTime(anim.attribute("dur"), 0.0);
        const bool freeze = anim.attribute("fill").trimmed().compare("freeze", Qt::CaseInsensitive) == 0;
        const auto repeatStr = anim.attribute("repeatCount").trimmed().toLower();
        const bool indefinite = repeatStr == "indefinite";
        const double repeatCount = indefinite ? 0.0 : (repeatStr.isEmpty() ? 1.0 : qMax(1.0, repeatStr.toDouble()));

        if (tag == "set") {
            if (!attrName.isEmpty() && timeSeconds >= begin && (dur <= 0.0 || timeSeconds < begin + dur || freeze)) {
                parent.setAttribute(attrName, anim.attribute("to"));
            }
            continue;
        }
        if ((tag != "animate" && tag != "animateTransform") || attrName.isEmpty() || dur <= 0.0) continue;
        if (timeSeconds < begin) continue;

        const double elapsed = timeSeconds - begin;
        double u = 0.0;
        if (!indefinite && elapsed >= dur * repeatCount) {
            if (!freeze) continue;
            u = 1.0;
        } else {
            u = std::fmod(elapsed, dur) / dur;
        }

        QStringList keyframes;
        const auto valuesAttr = anim.attribute("values").trimmed();
        if (!valuesAttr.isEmpty()) {
            keyframes = valuesAttr.split(';', Qt::SkipEmptyParts);
            for (auto &kf : keyframes) kf = kf.trimmed();
        } else {
            const auto fromVal = anim.hasAttribute("from") ? anim.attribute("from").trimmed()
                                                           : parent.attribute(attrName).trimmed();
            const auto toVal = anim.attribute("to").trimmed();
            if (!fromVal.isEmpty() && !toVal.isEmpty()) keyframes = {fromVal, toVal};
        }
        if (keyframes.isEmpty()) continue;

        QString evaluated;
        if (keyframes.size() == 1) {
            evaluated = keyframes.constFirst();
        } else {
            const double scaled = u * static_cast<double>(keyframes.size() - 1);
            const int seg = qBound(0, static_cast<int>(std::floor(scaled)), static_cast<int>(keyframes.size()) - 2);
            const double localU = qBound(0.0, scaled - static_cast<double>(seg), 1.0);
            evaluated = interpolateSmilValue(keyframes.at(seg), keyframes.at(seg + 1), localU);
        }

        if (tag == "animateTransform") {
            const auto type = anim.attribute("type", "translate").trimmed();
            const auto transformPart = type + '(' + evaluated + ')';
            const auto existing = parent.attribute("transform").trimmed();
            if (anim.attribute("additive").trimmed().compare("sum", Qt::CaseInsensitive) == 0 && !existing.isEmpty()) {
                parent.setAttribute("transform", existing + ' ' + transformPart);
            } else {
                parent.setAttribute("transform", transformPart);
            }
        } else {
            parent.setAttribute(attrName, evaluated);
        }
    }
    for (auto &anim : animNodes) {
        if (!anim.parentNode().isNull()) anim.parentNode().removeChild(anim);
    }
    return hasAnimations;
}

QImage renderSvgNode(const QDomElement &rootTemplate, const QDomElement &defsTemplate, const QDomElement &node,
                     const QSize &pixelSize, const QRectF &targetRect, qreal dpr) {
    QDomDocument doc;
    auto svg = doc.createElement("svg");
    svg.setAttribute("xmlns", "http://www.w3.org/2000/svg");
    if (rootTemplate.hasAttribute("xmlns:xlink")) svg.setAttribute("xmlns:xlink", "http://www.w3.org/1999/xlink");
    svg.setAttribute("viewBox", rootTemplate.attribute("viewBox"));
    if (rootTemplate.hasAttribute("preserveAspectRatio")) {
        svg.setAttribute("preserveAspectRatio", rootTemplate.attribute("preserveAspectRatio"));
    }
    if (!defsTemplate.isNull()) svg.appendChild(doc.importNode(defsTemplate, true));
    svg.appendChild(doc.importNode(node, true));
    doc.appendChild(svg);

    QImage image(pixelSize, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    QSvgRenderer renderer(doc.toByteArray(-1));
    if (renderer.isValid()) {
        QPainter painter(&image);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        renderer.render(&painter, targetRect);
    }
    return image;
}

void convertLuminanceToAlpha(QImage &maskImage) {
    QImage argb = maskImage.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < argb.height(); ++y) {
        auto *scan = reinterpret_cast<QRgb *>(argb.scanLine(y));
        for (int x = 0; x < argb.width(); ++x) {
            const QRgb px = scan[x];
            const double lum = 0.2126 * qRed(px) + 0.7152 * qGreen(px) + 0.0722 * qBlue(px);
            const int alpha = qBound(0, qRound(lum * qAlpha(px) / 255.0), 255);
            scan[x] = qRgba(255, 255, 255, alpha);
        }
    }
    maskImage = argb.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    maskImage.setDevicePixelRatio(maskImage.devicePixelRatio());
}

void forceClipWhite(QDomElement &root) {
    QList<QDomElement> stack{root};
    while (!stack.isEmpty()) {
        auto element = stack.takeLast();
        element.setAttribute("fill", "#ffffff");
        element.setAttribute("stroke", "none");
        for (auto child = element.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
            stack.append(child);
        }
    }
}

class SvgIconPreviewWidget final : public QWidget {
public:
    explicit SvgIconPreviewWidget(QWidget *parent) : QWidget(parent) {
        setObjectName("navigationIconPreview");
        setFixedHeight(80);
        timer_.setInterval(33);
        connect(&timer_, &QTimer::timeout, this, [this] {
            if (!manualTime_) update();
        });
    }

    bool setMarkup(const QString &markup) {
        markup_ = markup;
        manualTime_ = false;
        elapsed_.restart();
        QDomDocument probe;
        if (!probe.setContent(markup_, false) || probe.documentElement().tagName() != "svg") {
            valid_ = false;
            timer_.stop();
            update();
            return false;
        }
        auto root = probe.documentElement();
        resolveColorsAndLinks(root, Theme::color("text").name());
        animated_ = applySmilAtTime(root, 0.0);
        valid_ = true;
        if (animated_) timer_.start();
        else timer_.stop();
        update();
        return true;
    }

protected:
    bool event(QEvent *event) override {
        if (event->type() == QEvent::DynamicPropertyChange) {
            const auto *change = dynamic_cast<QDynamicPropertyChangeEvent *>(event);
            if (change && change->propertyName() == "animationTime") {
                const auto val = property("animationTime");
                if (val.isValid()) {
                    manualTime_ = true;
                    manualSeconds_ = val.toDouble();
                    timer_.stop();
                    update();
                }
            }
        }
        return QWidget::event(event);
    }

    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setBrush(Theme::color("panelAlt"));
        painter.setPen(QPen(Theme::color("border"), 1.0));
        painter.drawRoundedRect(frame, 7.0, 7.0);
        if (!valid_) return;

        QDomDocument doc;
        if (!doc.setContent(markup_, false)) return;
        auto root = doc.documentElement();
        if (root.isNull() || root.tagName() != "svg") return;

        resolveColorsAndLinks(root, Theme::color("text").name());
        const double t = manualTime_ ? manualSeconds_ : (animated_ ? static_cast<double>(elapsed_.elapsed()) / 1000.0 : 0.0);
        applySmilAtTime(root, t);

        QRectF vb;
        const auto parts = root.attribute("viewBox").split(QRegularExpression("[\\s,]+"), Qt::SkipEmptyParts);
        if (parts.size() == 4) {
            vb = QRectF(parts[0].toDouble(), parts[1].toDouble(), parts[2].toDouble(), parts[3].toDouble());
        }
        QSizeF target(48.0, 48.0);
        if (vb.width() > 0.0 && vb.height() > 0.0) {
            const qreal scale = qMin(48.0 / vb.width(), 48.0 / vb.height());
            target = QSizeF(vb.width() * scale, vb.height() * scale);
        }
        const QRectF dst((width() - target.width()) / 2.0, (height() - target.height()) / 2.0,
                         target.width(), target.height());

        QHash<QString, QDomElement> masks;
        QHash<QString, QDomElement> clipPaths;
        bool hasMaskOrClip = false;
        QList<QDomElement> scan{root};
        while (!scan.isEmpty()) {
            auto el = scan.takeLast();
            if (el.tagName() == "mask" && el.hasAttribute("id")) masks.insert(el.attribute("id"), el);
            if (el.tagName() == "clipPath" && el.hasAttribute("id")) clipPaths.insert(el.attribute("id"), el);
            if (el.hasAttribute("mask") || el.hasAttribute("clip-path")) hasMaskOrClip = true;
            for (auto child = el.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
                scan.append(child);
            }
        }

        if (!hasMaskOrClip) {
            QSvgRenderer renderer(doc.toByteArray(-1));
            if (renderer.isValid()) {
                painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
                renderer.render(&painter, dst);
            }
            return;
        }

        // Composite layer-by-layer to support <mask> and <clipPath> natively on Qt 6.4.
        const qreal dpr = devicePixelRatioF();
        const QSize pixelSize(qMax(1, qCeil(width() * dpr)), qMax(1, qCeil(height() * dpr)));
        QDomDocument defsDoc;
        auto cleanDefs = defsDoc.createElement("defs");
        for (auto child = root.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
            if (child.tagName() == "defs") {
                for (auto def = child.firstChildElement(); !def.isNull(); def = def.nextSiblingElement()) {
                    if (def.tagName() != "mask" && def.tagName() != "clipPath") {
                        cleanDefs.appendChild(defsDoc.importNode(def, true));
                    }
                }
            }
        }

        QList<QDomElement> paintStack;
        for (auto child = root.lastChildElement(); !child.isNull(); child = child.previousSiblingElement()) {
            paintStack.append(child);
        }
        while (!paintStack.isEmpty()) {
            const auto elem = paintStack.takeLast();
            if (elem.tagName() == "defs" || elem.tagName() == "mask" || elem.tagName() == "clipPath"
                || elem.tagName() == "title" || elem.tagName() == "desc") continue;

            const auto maskId = extractUrlId(elem.attribute("mask"));
            const auto clipId = extractUrlId(elem.attribute("clip-path"));
            if (maskId.isEmpty() && clipId.isEmpty()) {
                bool childNeedsComp = false;
                QList<QDomElement> sub{elem};
                while (!sub.isEmpty()) {
                    auto cur = sub.takeLast();
                    if (cur.hasAttribute("mask") || cur.hasAttribute("clip-path")) {
                        childNeedsComp = true;
                        break;
                    }
                    for (auto ch = cur.firstChildElement(); !ch.isNull(); ch = ch.nextSiblingElement()) sub.append(ch);
                }
                if (!childNeedsComp) {
                    const QImage layer = renderSvgNode(root, cleanDefs, elem, pixelSize, dst, dpr);
                    painter.drawImage(QPointF(0, 0), layer);
                    continue;
                }
                for (auto ch = elem.lastChildElement(); !ch.isNull(); ch = ch.previousSiblingElement()) {
                    paintStack.append(ch);
                }
                continue;
            }

            QDomDocument elemDoc;
            auto stripped = elemDoc.importNode(elem, true).toElement();
            stripped.removeAttribute("mask");
            stripped.removeAttribute("clip-path");
            QImage content = renderSvgNode(root, cleanDefs, stripped, pixelSize, dst, dpr);

            if (!maskId.isEmpty() && masks.contains(maskId)) {
                QDomDocument maskDoc;
                auto group = maskDoc.createElement("g");
                for (auto ch = masks.value(maskId).firstChildElement(); !ch.isNull(); ch = ch.nextSiblingElement()) {
                    group.appendChild(maskDoc.importNode(ch, true));
                }
                QImage maskImg = renderSvgNode(root, cleanDefs, group, pixelSize, dst, dpr);
                convertLuminanceToAlpha(maskImg);
                maskImg.setDevicePixelRatio(dpr);
                QPainter cp(&content);
                cp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                cp.drawImage(QPointF(0, 0), maskImg);
            }
            if (!clipId.isEmpty() && clipPaths.contains(clipId)) {
                QDomDocument clipDoc;
                auto group = clipDoc.createElement("g");
                for (auto ch = clipPaths.value(clipId).firstChildElement(); !ch.isNull(); ch = ch.nextSiblingElement()) {
                    auto imported = clipDoc.importNode(ch, true).toElement();
                    forceClipWhite(imported);
                    group.appendChild(imported);
                }
                const QImage clipImg = renderSvgNode(root, cleanDefs, group, pixelSize, dst, dpr);
                QPainter cp(&content);
                cp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                cp.drawImage(QPointF(0, 0), clipImg);
            }
            painter.drawImage(QPointF(0, 0), content);
        }
    }

    void changeEvent(QEvent *event) override {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) {
            update();
        }
    }

private:
    QString markup_;
    QTimer timer_;
    QElapsedTimer elapsed_;
    bool valid_ = false;
    bool animated_ = false;
    bool manualTime_ = false;
    double manualSeconds_ = 0.0;
};
} // namespace

SiteNavigationIconPicker::SiteNavigationIconPicker(const QJsonObject &item, QWidget *parent) : QWidget(parent) {
    auto *layout = column(this, 0, 8);
    choice_ = new SettingsComboBox(this);
    choice_->setObjectName("navigationIcon");
    choice_->addItem(tr("无图标"), QString());
    for (const auto &entry: SiteNavigationIcons::items())
        choice_->addItem(QIcon(SiteNavigationIcons::resource(QLatin1String(entry.id))), QCoreApplication::translate("SiteNavigationIcons", entry.label), QString::fromLatin1(entry.id));
    choice_->addItem("Iconify", "iconify");
    layout->addWidget(choice_);
    details_ = new QWidget(this);
    detailsLayout_ = column(details_, 0, 8);
    auto *entry = new QWidget(details_);
    auto *entryLayout = row(entry, 0, 0, 8);
    name_ = new QLineEdit(entry);
    name_->setObjectName("navigationIconifyName");
    name_->setPlaceholderText("line-md:coffee-loop");
    name_->setAccessibleName(tr("Iconify 图标名称"));
    download_ = new QPushButton(tr("下载并预览"), entry);
    download_->setObjectName("downloadNavigationIcon");
    download_->setCursor(Qt::PointingHandCursor);
    entryLayout->addWidget(name_, 1);
    entryLayout->addWidget(download_);
    detailsLayout_->addWidget(entry);
    auto *help = label(tr("填写“图标集:名称”，例如 map:wind-surfing。<a href=\"https://icon-sets.iconify.design/\">浏览 Iconify 图标库</a>"), details_, true);
    help->setOpenExternalLinks(true);
    detailsLayout_->addWidget(help);
    status_ = label({}, details_, true);
    status_->setObjectName("navigationIconStatus");
    status_->setTextFormat(Qt::PlainText);
    detailsLayout_->addWidget(status_);
    layout->addWidget(details_);
    network_ = new QNetworkAccessManager(this);
    const auto id = item["icon"].toString();
    if (id.contains(':')) {
        choice_->setCurrentIndex(choice_->findData("iconify"));
        name_->setText(id);
        svg_ = SiteNavigationIcons::normalizeSvg(item["iconSvg"].toString().toUtf8());
        if (!svg_.isEmpty()) loadedName_ = id;
    } else choice_->setCurrentIndex(qMax(0, choice_->findData(id)));
    connect(choice_, &QComboBox::currentIndexChanged, this, &SiteNavigationIconPicker::updateState);
    connect(name_, &QLineEdit::textChanged, this, &SiteNavigationIconPicker::updateState);
    connect(download_, &QPushButton::clicked, this, &SiteNavigationIconPicker::download);
    updateState();
}

bool SiteNavigationIconPicker::isValid() const {
    return choice_->currentData().toString() != "iconify" ||
        (SiteNavigationIcons::isIconifyName(name_->text().trimmed()) && loadedName_ == name_->text().trimmed() && !svg_.isEmpty());
}

void SiteNavigationIconPicker::apply(QJsonObject &item) const {
    item.remove("icon");
    item.remove("iconSvg");
    const auto choice = choice_->currentData().toString();
    if (choice == "iconify" && isValid()) {
        item["icon"] = loadedName_;
        item["iconSvg"] = svg_;
    } else if (!choice.isEmpty() && choice != "iconify") item["icon"] = choice;
}

void SiteNavigationIconPicker::updateState() {
    const bool iconify = choice_->currentData().toString() == "iconify";
    details_->setVisible(iconify);
    name_->setEnabled(!loading_);
    download_->setEnabled(!loading_ && SiteNavigationIcons::isIconifyName(name_->text().trimmed()));
    if (loading_) status_->setText(tr("正在下载图标…"));
    else if (iconify && isValid()) status_->setText(tr("图标已缓存，保存后可离线生成站点。"));
    else status_->setText(tr("请输入有效名称，然后下载并预览。"));
    if (iconify && isValid()) showPreview();
    else if (preview_) preview_->hide();
    emit validityChanged();
}

void SiteNavigationIconPicker::showPreview() {
    const auto icon = SiteNavigationIcons::markup({{"icon", loadedName_}, {"iconSvg", svg_}}, "preview-");
    auto *native = dynamic_cast<SvgIconPreviewWidget *>(preview_);
    if (!native) {
        if (preview_) {
            detailsLayout_->removeWidget(preview_);
            preview_->deleteLater();
            preview_ = nullptr;
        }
        native = new SvgIconPreviewWidget(details_);
        detailsLayout_->addWidget(native);
        preview_ = native;
    }
    if (native->setMarkup(icon)) native->show();
    else native->hide();
}

void SiteNavigationIconPicker::download() {
    const auto id = name_->text().trimmed();
    if (loading_ || !SiteNavigationIcons::isIconifyName(id)) return;
    loading_ = true;
    updateState();
    auto path = id;
    path.replace(':', '/');
    QNetworkRequest request(QUrl("https://api.iconify.design/" + path + ".svg"));
    request.setTransferTimeout(15000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setRawHeader("Accept", "image/svg+xml");
    auto *reply = network_->get(request);
    const auto bytes = std::make_shared<QByteArray>();
    connect(reply, &QNetworkReply::readyRead, this, [reply, bytes] {
        *bytes += reply->readAll();
        if (bytes->size() > SiteNavigationIcons::maximumSvgBytes) reply->abort();
    });
    QTimer::singleShot(15000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, bytes, id] {
        *bytes += reply->readAll();
        QString error;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) error = tr("找不到该 Iconify 图标，请检查名称。");
        else if (reply->error() != QNetworkReply::NoError) error = tr("无法下载图标：%1").arg(reply->errorString());
        else {
            const auto svg = SiteNavigationIcons::normalizeSvg(*bytes, &error);
            if (!svg.isEmpty()) { loadedName_ = id; svg_ = svg; }
        }
        loading_ = false;
        updateState();
        if (!error.isEmpty()) status_->setText(error);
        reply->deleteLater();
    });
}
