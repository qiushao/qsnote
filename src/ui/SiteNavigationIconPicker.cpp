#include "SiteNavigationIconPicker.h"
#include "UiStyle.h"
#include "core/SiteNavigationIcons.h"
#include "SettingsComboBox.h"
#include <QDomDocument>
#include <QEvent>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QSet>
#include <QSvgRenderer>
#include <QTimer>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <memory>

namespace {
bool prepareNativeSvg(const QString &markup, const QString &textColor, QByteArray &prepared) {
    QDomDocument document;
    if (!document.setContent(markup, false)) return false;
    auto root = document.documentElement();
    if (root.isNull() || root.tagName() != "svg") return false;
    const auto ratio = root.attribute("preserveAspectRatio").trimmed();
    if (!ratio.isEmpty() && ratio != "xMidYMid meet") return false;

    static const QSet<QString> unsupportedTags{
        "symbol", "clipPath", "mask", "pattern", "filter",
        "feGaussianBlur", "feOffset", "feBlend", "feColorMatrix", "feComposite",
        "feFlood", "feMerge", "feMergeNode", "feDropShadow",
        "animate", "animateTransform", "animateMotion", "mpath", "set"
    };
    static const QSet<QString> unsupportedAttrs{
        "clip-path", "clip-rule", "mask", "mask-type", "maskUnits", "maskContentUnits",
        "filter", "filterUnits", "primitiveUnits", "vector-effect", "pathLength", "fr", "href"
    };
    static const QSet<QString> colorAttrs{"fill", "stroke", "stop-color"};

    QList<QPair<QDomElement, QString>> stack{{root, textColor}};
    while (!stack.isEmpty()) {
        auto [element, inheritedColor] = stack.takeLast();
        if (unsupportedTags.contains(element.tagName())) return false;
        QString currentColor = inheritedColor;
        if (element.hasAttribute("color")) {
            const auto value = element.attribute("color").trimmed();
            if (!value.isEmpty() && value.compare("inherit", Qt::CaseInsensitive) != 0
                && value.compare("currentColor", Qt::CaseInsensitive) != 0) {
                currentColor = value;
            }
        }
        const auto attrs = element.attributes();
        for (int i = 0; i < attrs.size(); ++i) {
            auto attr = attrs.item(i).toAttr();
            const auto name = attr.name();
            if (unsupportedAttrs.contains(name)) return false;
            if (colorAttrs.contains(name) && attr.value().trimmed().compare("currentColor", Qt::CaseInsensitive) == 0) {
                attr.setValue(currentColor);
            }
        }
        for (auto child = element.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
            stack.append({child, currentColor});
        }
    }

    prepared = document.toByteArray(-1);
    QSvgRenderer probe(prepared);
    return probe.isValid() && !probe.animated();
}

class SvgIconPreviewWidget final : public QWidget {
public:
    explicit SvgIconPreviewWidget(QWidget *parent) : QWidget(parent) {
        setObjectName("navigationIconPreview");
        setFixedHeight(80);
    }

    bool setMarkup(const QString &markup) {
        markup_ = markup;
        return reload();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Window));
        if (!renderer_.isValid()) return;
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF vb = renderer_.viewBoxF();
        QSizeF target(48.0, 48.0);
        if (vb.width() > 0.0 && vb.height() > 0.0) {
            const qreal scale = qMin(48.0 / vb.width(), 48.0 / vb.height());
            target = QSizeF(vb.width() * scale, vb.height() * scale);
        }
        const QRectF dst((width() - target.width()) / 2.0, (height() - target.height()) / 2.0,
                         target.width(), target.height());
        renderer_.render(&painter, dst);
    }

    void changeEvent(QEvent *event) override {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) {
            reload();
        }
    }

private:
    bool reload() {
        QByteArray prepared;
        if (!prepareNativeSvg(markup_, palette().color(QPalette::Text).name(), prepared)) return false;
        if (!renderer_.load(prepared)) return false;
        update();
        return true;
    }

    QString markup_;
    QSvgRenderer renderer_;
};
}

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
    const auto colors = palette();
    QByteArray prepared;
    const bool useNative = prepareNativeSvg(icon, colors.color(QPalette::Text).name(), prepared);

    if (useNative) {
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
        if (native->setMarkup(icon)) {
            native->show();
            return;
        }
    }

    auto *web = qobject_cast<QWebEngineView *>(preview_);
    if (!web) {
        if (preview_) {
            detailsLayout_->removeWidget(preview_);
            preview_->deleteLater();
            preview_ = nullptr;
        }
        web = new QWebEngineView(details_);
        web->setObjectName("navigationIconPreview");
        web->setFixedHeight(80);
        web->settings()->setAttribute(QWebEngineSettings::JavascriptEnabled, false);
        web->setContextMenuPolicy(Qt::NoContextMenu);
        detailsLayout_->addWidget(web);
        preview_ = web;
    }
    web->setHtml("<!doctype html><html><head><meta charset=\"utf-8\"><style>body{margin:0;display:flex;align-items:center;justify-content:center;height:80px;color:" + colors.color(QPalette::Text).name() +
        ";background:" + colors.color(QPalette::Window).name() + ";}svg{width:48px;height:48px}</style></head><body>" + icon + "</body></html>");
    web->show();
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
