#include "MarkdownEditor.h"
#include "FindReplaceDialog.h"
#include "Theme.h"
#include "UiStyle.h"
#include "InplacePreview.h"
#include <QAbstractTextDocumentLayout>
#include <QActionGroup>
#include <QBuffer>
#include <QCheckBox>
#include "SettingsComboBox.h"
#include <QDialog>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextBlock>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cmath>
#include <functional>
#include <vtextedit/markdowneditorconfig.h>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/markdownutils.h>
#include <vtextedit/texteditutils.h>
#include <vtextedit/viconfig.h>
#include <vtextedit/vtextedit.h>

namespace {
QStringList imagePaths(const QMimeData *source) {
    QStringList paths;
    for (const auto &url: source->urls()) {
        if (!url.isLocalFile() || !QImageReader(url.toLocalFile()).canRead()) return {};
        paths.append(url.toLocalFile());
    }
    return paths;
}

QString imageLink(const QImage &image, const QString &description) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return vte::MarkdownUtils::generateImageLink(description, "data:image/png;base64," + QString::fromLatin1(bytes.toBase64()), {});
}

// Empty path on failure. Never reuses an existing file.
QString imageTarget(const QString &directoryPath, const QString &name, const QString &suffix) {
    const QDir directory(directoryPath);
    if (!QDir().mkpath(directory.path())) return {};
    auto target = directory.filePath(name + '.' + suffix);
    for (int index = 1; QFileInfo::exists(target); ++index) {
        target = directory.filePath(QStringLiteral("%1-%2.%3").arg(name).arg(index).arg(suffix));
    }
    return target;
}

// Preserve subdirectories while encoding characters special to Markdown URLs.
QString imageUrl(const QString &basePath, const QString &path) {
    return QString::fromLatin1(QUrl::toPercentEncoding(QDir(basePath).relativeFilePath(path), "/"));
}

// Copies the image file into the resource directory, keeping its name and format.
QString storeImage(const QString &basePath, const QString &directory, const QString &source) {
    const QFileInfo info(source);
    const auto target = imageTarget(directory, info.completeBaseName(), info.suffix());
    if (target.isEmpty() || !QFile::copy(source, target)) return {};
    return imageUrl(basePath, target);
}

// Writes a clipboard image into the resource directory as PNG.
QString storePastedImage(const QString &basePath, const QString &directory, const QImage &image) {
    const auto target = imageTarget(directory, "image-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"), "png");
    if (target.isEmpty() || !image.save(target, "PNG")) return {};
    return imageUrl(basePath, target);
}

// 深色底上的语法配色保留色相，只把亮度抬到可读区间。
QColor readableOnDark(const QColor &color) {
    constexpr float readableLightness = 0.7f;
    const auto hsl = color.toHsl();
    if (hsl.lightnessF() >= readableLightness) return color;
    // 无色相时 hslHueF() 返回 -1，这里归一化到 fromHslF() 需要的 0~1。
    const float hue = (hsl.hslHueF() < 0.0f ? 0.0f : hsl.hslHueF()) / 360.0f;
    return QColor::fromHslF(hue, hsl.saturationF(), readableLightness, hsl.alphaF());
}

// Markdown 语法配色默认按浅底调好，深色模式下需要整体提亮。
void adaptSyntaxToDark(vte::Theme &theme) {
    auto &styles = *theme.markdownSyntaxStyles();
    for (auto &format: styles) {
        // 自带底色的样式（标记、表格竖线、分隔线）明暗关系不变，保持原样。
        if (format.m_backgroundColor || !format.m_textColor) continue;
        format.m_textColor = readableOnDark(QColor(format.m_textColor)).rgb();
    }
    for (const auto style: {vte::Theme::H1, vte::Theme::H2, vte::Theme::H3, vte::Theme::H4, vte::Theme::H5, vte::Theme::H6}) {
        styles[style].m_textColor = Theme::color("textStrong").rgb();
    }
}

QSharedPointer<vte::MarkdownEditorConfig> editorConfig(bool livePreview = false) {
    vte::VTextEditor::addSyntaxCustomSearchPaths({":/demo/data"});
    QSettings settings;
    settings.beginGroup("editor");
    auto text = QSharedPointer<vte::TextEditorConfig>::create();
    text->m_viConfig = QSharedPointer<vte::ViConfig>::create();
    text->m_inputMode = static_cast<vte::InputMode>(settings.value("inputMode", vte::NormalMode).toInt());
    text->m_lineNumberType = livePreview ? vte::VTextEditor::LineNumberType::None
                                         : static_cast<vte::VTextEditor::LineNumberType>(settings.value("lineNumbers", 1).toInt());
    text->m_wrapMode = static_cast<vte::WrapMode>(settings.value("wrapMode", vte::WordWrapOrAnywhere).toInt());
    text->m_centerCursor = static_cast<vte::CenterCursor>(settings.value("centerCursor", vte::NeverCenter).toInt());
    text->m_textFoldingEnabled = livePreview ? false : settings.value("folding", true).toBool();
    text->m_expandTab = settings.value("expandTab", true).toBool();
    text->m_tabStopWidth = settings.value("tabWidth", 4).toInt();
    text->m_syntaxTheme = Theme::isDark() ? QStringLiteral("Breeze Dark") : QStringLiteral("Default");
    text->m_highlightWhitespace = livePreview ? false : settings.value("whitespace", false).toBool();
    text->m_lineSpacing = settings.value("lineSpacing", 1.0).toDouble();
    if (livePreview && text->m_lineSpacing < 1.2) text->m_lineSpacing = 1.25;
    text->m_maxContentWidth = settings.value("contentWidth", 0).toInt();
    if (livePreview && text->m_maxContentWidth == 0) {
        text->m_maxContentWidth = QSettings().value("reader/contentWidth", 0).toInt();
    }
    // 从主题文件新建，库内的默认主题实例是共享的，直接改会互相影响。
    text->m_theme = vte::Theme::createThemeFromFile(QStringLiteral(":/vtextedit/editor/data/themes/default.theme"));
    auto config = QSharedPointer<vte::MarkdownEditorConfig>::create(text);
    const auto family = settings.value("fontFamily").toString();
    config->overrideTextFontFamily(family.isEmpty() ? defaultUiFontFamily() : family);
    if (Theme::isDark()) adaptSyntaxToDark(*text->m_theme);
    // 编辑区与窗口同色，主题色改变时背景一起偏移。
    auto &font = text->m_theme->editorStyle(vte::Theme::Text);
    font.m_fontPointSize = settings.value("fontSize", 12).toInt();
    font.m_textColor = Theme::color("text").rgb();
    font.m_backgroundColor = Theme::color("window").rgb();
    text->m_theme->editorStyle(vte::Theme::CursorLine).m_backgroundColor = Theme::color("hoverSoft").rgb();
    text->m_theme->editorStyle(vte::Theme::ContentMargin).m_backgroundColor = font.m_backgroundColor;
    text->m_theme->editorStyle(vte::Theme::IndicatorsBorder).m_backgroundColor = font.m_backgroundColor;
    if (livePreview) {
        const bool dark = Theme::isDark();
        auto &styles = *text->m_theme->markdownSyntaxStyles();
        const int baseSize = font.m_fontPointSize;
        // Match ReadingView::headingScale: H1/H2 1.5x, H3 1.17x, H4 1.0x, H5 0.83x, H6 0.67x.
        const double headingScales[] = {1.5, 1.5, 1.17, 1.0, 0.83, 0.67};
        const vte::Theme::MarkdownSyntaxStyle headingStyles[] = {
                vte::Theme::H1, vte::Theme::H2, vte::Theme::H3,
                vte::Theme::H4, vte::Theme::H5, vte::Theme::H6};
        for (int i = 0; i < 6; ++i) {
            auto &h = styles[headingStyles[i]];
            h.m_fontPointSize = qMax(8, qRound(baseSize * headingScales[i]));
            h.m_textColor = Theme::color("text").rgb();
            h.m_bold = true;
            h.m_hasBold = true;
        }
        const QRgb linkColor = dark ? qRgb(0x8c, 0xb4, 0xff) : qRgb(0x35, 0x67, 0xc7);
        for (const auto style: {vte::Theme::LINK, vte::Theme::AUTO_LINK_URL, vte::Theme::AUTO_LINK_EMAIL}) {
            styles[style].m_textColor = linkColor;
            styles[style].m_underline = true;
            styles[style].m_hasUnderline = true;
        }
        styles[vte::Theme::CODE].m_fontFamily = QStringLiteral("Liberation Mono");
        styles[vte::Theme::CODE].m_fontFamilies = {QStringLiteral("Liberation Mono"),
                                                   QStringLiteral("Noto Sans CJK SC"),
                                                   QStringLiteral("monospace")};
        styles[vte::Theme::CODE].m_backgroundColor = dark ? qRgb(0x2b, 0x31, 0x3a) : qRgb(0xf1, 0xf5, 0xf9);
        styles[vte::Theme::CODE].m_textColor = dark ? qRgb(0xf4, 0x72, 0xb6) : qRgb(0xbe, 0x12, 0x3c);
        styles[vte::Theme::MARK].m_textColor = 0x0;
        styles[vte::Theme::MARK].m_backgroundColor = dark ? qRgb(0x57, 0x44, 0x18) : qRgb(0xfe, 0xf2, 0xa0);
        styles[vte::Theme::BLOCKQUOTE].m_textColor = dark ? qRgb(0xaa, 0xb6, 0xc4) : qRgb(0x64, 0x74, 0x8b);
        styles[vte::Theme::STRIKE].m_textColor = 0x0;
        styles[vte::Theme::HRULE].m_backgroundColor = 0x0;
        styles[vte::Theme::HRULE].m_textColor = dark ? qRgb(0x48, 0x54, 0x63) : qRgb(0xe3, 0xe5, 0xe8);
        styles[vte::Theme::LIST_BULLET].m_textColor = dark ? qRgb(0x8b, 0x98, 0xa9) : qRgb(0x64, 0x74, 0x8b);
        styles[vte::Theme::LIST_BULLET].m_bold = false;
        styles[vte::Theme::LIST_BULLET].m_hasBold = false;
        styles[vte::Theme::LIST_ENUMERATOR].m_textColor = Theme::color("text").rgb();
    }
    config->m_webCodeBlockHighlighterEnabled = false;
    config->m_inplacePreviewSources |= vte::MarkdownEditorConfig::Table;
    config->m_inplacePreviewSources.setFlag(vte::MarkdownEditorConfig::ImageLink, livePreview || settings.value("previewImages", true).toBool());
    config->m_inplacePreviewSources.setFlag(vte::MarkdownEditorConfig::Table, livePreview || settings.value("previewTables", true).toBool());
    config->m_inplacePreviewSources.setFlag(vte::MarkdownEditorConfig::Math, livePreview || settings.value("previewMath", true).toBool());
    config->m_inplacePreviewSources.setFlag(vte::MarkdownEditorConfig::CodeBlock, livePreview || settings.value("previewGraphs", true).toBool() || settings.value("previewMath", true).toBool());
    config->m_constrainInplacePreviewWidthEnabled = livePreview || settings.value("constrainPreviewWidth", false).toBool();
    config->m_autoFoldPreviewedBlocksEnabled = livePreview ? false : settings.value("autoFoldPreviews", false).toBool();
    config->m_concealElements = {};
    config->m_autoFormatTableSourceEnabled = settings.value("formatTables", true).toBool();
    config->m_autoNumberOrderedListsEnabled = settings.value("numberLists", true).toBool();
    return config;
}
}// namespace

MarkdownEditor::MarkdownEditor(QWidget *parent)
    : MarkdownEditor(editorConfig(), parent) {}

MarkdownEditor::MarkdownEditor(const QSharedPointer<vte::MarkdownEditorConfig> &config, QWidget *parent)
    : VMarkdownEditor(config, QSharedPointer<vte::TextEditorParameters>::create(), parent), config_(config) {
    setObjectName("markdownEditor");
    getTextEdit()->setObjectName("editor");
    getTextEdit()->viewport()->installEventFilter(this);
    enableInternalContextMenu();
    connect(getTextEdit(), &vte::VTextEdit::contextMenuEventRequested, this,
            [this](QContextMenuEvent *, bool *, QScopedPointer<QMenu> *menu) {
        auto *options = createEditorMenu(menu->data());
        options->setTitle(tr("编辑器选项"));
        (*menu)->addSeparator();
        (*menu)->addMenu(options);
        emit preparingMenu(menu->data());
    });
    inplacePreview_ = new InplacePreview(this, config->m_webCodeBlockHighlighterEnabled);
    scrollAnchorTimer_ = new QTimer(this);
    scrollAnchorTimer_->setSingleShot(true);
    scrollAnchorTimer_->setInterval(300);
    connect(scrollAnchorTimer_, &QTimer::timeout, this, [this] {
        if (scrollAnchorLine_ < 0) return;
        if (inplacePreview_ && inplacePreview_->isBusy() && scrollAnchorElapsed_.elapsed() < 30000) {
            scrollAnchorTimer_->start();
            return;
        }
        scrollAnchorLine_ = -1;
    });
    auto *textEdit = getTextEdit();
    connect(textEdit, &vte::VTextEdit::resized, this, &MarkdownEditor::scheduleScrollAnchor);
    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this](const QSizeF &) { scheduleScrollAnchor(); });
    connect(getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted, this, &MarkdownEditor::scheduleScrollAnchor);
    if (auto *vbar = textEdit->verticalScrollBar()) {
        connect(vbar, &QScrollBar::rangeChanged, this, [this](int, int) { scheduleScrollAnchor(); });
        connect(vbar, &QScrollBar::actionTriggered, this, [this](int) { clearScrollAnchor(); });
    }
    connect(textEdit, &QTextEdit::cursorPositionChanged, this, [this] {
        if (!applyingSettings_ && !restoringScrollAnchor_) clearScrollAnchor();
    });
    reloadSettings();
    connect(this, &VMarkdownEditor::spellCheckStateChanged, this, [this] {
        if (applyingSettings_) return;
        QSettings settings;
        settings.setValue("editor/spellCheck", isSpellCheckEnabled());
        settings.setValue("editor/autoDetectLanguage", isAutoDetectLanguageEnabled());
        settings.setValue("editor/spellLanguage", currentSpellCheckLanguage());
        emit settingsChanged();
    });
    connect(this, &VMarkdownEditor::imageInsertionRequested, this, &MarkdownEditor::insertImage);
    connect(getTextEdit(), &vte::VTextEdit::canInsertFromMimeDataRequested, this,
            [this](const QMimeData *source, bool *handled, bool *allowed) {
        if (!source->hasImage() && imagePaths(source).isEmpty()) return;
        *handled = true;
        *allowed = !getTextEdit()->isReadOnly()
            && (!source->hasImage() || !qvariant_cast<QImage>(source->imageData()).isNull());
    });
    connect(getTextEdit(), &vte::VTextEdit::insertFromMimeDataRequested, this,
            [this](const QMimeData *source, bool *handled) {
        const auto paths = imagePaths(source);
        if (!source->hasImage() && paths.isEmpty()) return;
        *handled = true;
        if (getTextEdit()->isReadOnly()) return;
        // Without a note directory there is nowhere to store resources, so embed them.
        const auto basePath = getBasePath();
        const auto directory = imageDirectory();
        const auto failCopy = [this, &directory] {
            QMessageBox::warning(this, tr("无法插入图片"), tr("无法将图片复制到 %1").arg(directory));
        };
        if (source->hasImage()) {
            const auto image = qvariant_cast<QImage>(source->imageData());
            if (image.isNull()) return;
            const auto description = getTextEdit()->textCursor().selectedText();
            if (basePath.isEmpty()) {
                insertText(imageLink(image, description));
                return;
            }
            const auto url = storePastedImage(basePath, directory, image);
            if (url.isEmpty()) {
                failCopy();
                return;
            }
            insertText(vte::MarkdownUtils::generateImageLink(description, url, {}));
            return;
        }
        QStringList links;
        for (const auto &path: paths) {
            const auto image = QImageReader(path).read();
            if (image.isNull()) {
                QMessageBox::warning(this, tr("无法插入图片"), tr("无法读取所选图片。"));
                return;
            }
            const auto description = QFileInfo(path).completeBaseName();
            if (basePath.isEmpty()) {
                links.append(imageLink(image, description));
                continue;
            }
            const auto url = storeImage(basePath, directory, path);
            if (url.isEmpty()) {
                failCopy();
                return;
            }
            links.append(vte::MarkdownUtils::generateImageLink(description, url, {}));
        }
        insertText(links.join('\n'));
    });
    const QList<QPair<QKeySequence, vte::TypeAction>> shortcuts = {
            {QKeySequence::Bold, vte::TypeAction::TypeBold},
            {QKeySequence::Italic, vte::TypeAction::TypeItalic},
            {QKeySequence("Ctrl+Shift+S"), vte::TypeAction::TypeStrikethrough},
            {QKeySequence("Ctrl+K"), vte::TypeAction::TypeLink}};
    for (const auto &entry: shortcuts) {
        auto *shortcut = new QShortcut(entry.first, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, action = entry.second] { type(action); });
    }
}

void MarkdownEditor::type(vte::TypeAction action, const QVariant &data) {
    if (handleTypeAction(action, data)) return;
    if (action == vte::TypeAction::TypeImage) {
        insertImage(0, getTextEdit()->textCursor().selectedText());
    } else if (action == vte::TypeAction::TypeLink) {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("插入链接"));
        dialog.setMinimumWidth(420);
        auto *layout = new QFormLayout(&dialog);
        layout->setContentsMargins(20, 20, 20, 20);
        layout->setSpacing(12);
        layout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
        layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto *text = new QLineEdit(getTextEdit()->textCursor().selectedText(), &dialog);
        auto *url = new QLineEdit(&dialog);
        text->setObjectName("linkText");
        url->setObjectName("linkUrl");
        layout->addRow(tr("文字"), text);
        layout->addRow(tr("地址"), url);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        setPrimaryButton(buttons->button(QDialogButtonBox::Ok));
        layout->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted && !url->text().isEmpty()) {
            handleTypeAction(action, QStringList{text->text(), url->text()});
        }
    } else if (action == vte::TypeAction::TypeTable) {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("插入表格"));
        dialog.setMinimumWidth(340);
        auto *layout = new QFormLayout(&dialog);
        layout->setContentsMargins(20, 20, 20, 20);
        layout->setSpacing(12);
        layout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
        layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto *rows = new QSpinBox(&dialog);
        auto *columns = new QSpinBox(&dialog);
        rows->setRange(1, 100);
        columns->setRange(1, 50);
        rows->setValue(3);
        columns->setValue(3);
        layout->addRow(tr("数据行数"), rows);
        layout->addRow(tr("列数"), columns);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        setPrimaryButton(buttons->button(QDialogButtonBox::Ok));
        layout->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted) return;
        QString table = "\n|";
        for (int col = 0; col < columns->value(); ++col) table += tr(" 列%1 |").arg(col + 1);
        table += "\n|";
        for (int col = 0; col < columns->value(); ++col) table += " --- |";
        for (int row = 0; row < rows->value(); ++row) {
            table += "\n|";
            for (int col = 0; col < columns->value(); ++col) table += "  |";
        }
        insertText(table + "\n");
    }
}

QString MarkdownEditor::imageDirectory() {
    auto directory = QDir(getBasePath()).filePath("resources/images");
    emit imageDirectoryRequested(&directory);
    return directory;
}

void MarkdownEditor::insertImage(quint64 requestId, const QString &selectedText) {
    const auto path = QFileDialog::getOpenFileName(this, tr("插入图片"), {}, tr("图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.svg)"));
    if (path.isEmpty()) {
        if (requestId) cancelImageInsertion(requestId);
        return;
    }
    const auto image = QImageReader(path).read();
    if (image.isNull()) {
        if (requestId) cancelImageInsertion(requestId);
        QMessageBox::warning(this, tr("无法插入图片"), tr("无法读取所选图片。"));
        return;
    }
    const auto basePath = getBasePath();
    if (basePath.isEmpty()) {
        // No note directory to store resources next to, so fall back to embedding.
        const auto link = imageLink(image, selectedText);
        if (requestId) completeImageInsertion(requestId, link);
        else
            insertText(link);
        return;
    }
    const auto directory = imageDirectory();
    const auto relative = storeImage(basePath, directory, path);
    if (relative.isEmpty()) {
        if (requestId) cancelImageInsertion(requestId);
        QMessageBox::warning(this, tr("无法插入图片"), tr("无法将图片复制到 %1").arg(directory));
        return;
    }
    const auto link = vte::MarkdownUtils::generateImageLink(selectedText, relative, {});
    if (requestId) completeImageInsertion(requestId, link);
    else
        insertText(link);
}

void MarkdownEditor::showFindReplace() {
    FindReplaceDialog::openFor(getTextEdit());
}

void MarkdownEditor::reloadSettings() {
    const QScopedValueRollback<bool> guard(applyingSettings_, true);
    VMarkdownEditor::zoom(0);
    config_ = editorConfig(livePreviewMode_);
    setConfig(config_, livePreviewMode_);
    const bool dark = Theme::isDark();
    auto *textEdit = getTextEdit();
    QPalette pal = textEdit->palette();
    pal.setColor(QPalette::Window, Theme::color("window"));
    pal.setColor(QPalette::Base, Theme::color("window"));
    pal.setColor(QPalette::WindowText, Theme::color("text"));
    pal.setColor(QPalette::Text, Theme::color("text"));
    pal.setColor(QPalette::Highlight, Theme::color("accent"));
    textEdit->setPalette(pal);
    if (textEdit->viewport()) textEdit->viewport()->setPalette(pal);
    // Ensure color emoji fallback matching ReadingView.
    auto baseFont = textEdit->font();
    auto families = baseFont.families();
    if (!families.contains(QStringLiteral("Noto Color Emoji"))) {
        families.append(QStringLiteral("Noto Color Emoji"));
        baseFont.setFamilies(families);
        textEdit->setFont(baseFont);
        textEdit->document()->setDefaultFont(baseFont);
    }
    setLivePreviewColors(Theme::color("accent"), Theme::color("textSecondary"),
                         QColor(dark ? "#21262d" : "#f8fafc"),
                         QColor(dark ? "#485463" : "#e3e5e8"));
    QSettings settings;
    setInplacePreviewEnabled(livePreviewMode_ || (!splitMode_ && settings.value("editor/inplacePreview", true).toBool()));
    setSpellCheckLanguage(settings.value("editor/spellLanguage", "en_US").toString());
    setAutoDetectLanguageEnabled(settings.value("editor/autoDetectLanguage", false).toBool());
    setSpellCheckEnabled(settings.value("editor/spellCheck", false).toBool());
    zoom(settings.value("editor/zoom", 0).toInt());
}

void MarkdownEditor::setSplitMode(bool enabled) {
    splitMode_ = enabled;
    setInplacePreviewEnabled(livePreviewMode_ || (!splitMode_ && QSettings().value("editor/inplacePreview", true).toBool()));
}

void MarkdownEditor::setLivePreviewMode(bool enabled) {
    if (livePreviewMode_ == enabled) return;
    livePreviewMode_ = enabled;
    reloadSettings();
}

void MarkdownEditor::setRenderingActive(bool active) {
    inplacePreview_->setRenderingActive(active, splitMode_);
}

void MarkdownEditor::setViewModes(bool split, bool livePreview) {
    if (livePreviewMode_ != livePreview) {
        splitMode_ = split;
        livePreviewMode_ = livePreview;
        reloadSettings();
    } else if (splitMode_ != split) {
        setSplitMode(split);
    }
}

int MarkdownEditor::topSourceLine() const {
    if (scrollAnchorLine_ >= 0) return scrollAnchorLine_;
    auto *edit = getTextEdit();
    auto *vbar = edit->verticalScrollBar();
    if (!vbar || vbar->value() <= vbar->minimum()) return 0;
    const int topY = vbar->value();
    auto *doc = edit->document();
    auto *layout = doc->documentLayout();
    auto block = vte::TextEditUtils::firstVisibleBlock(edit);
    if (!block.isValid()) return 0;
    auto rect = layout->blockBoundingRect(block);
    // Avoid drifting back a line when only a subpixel sliver of the previous block remains visible.
    if (rect.bottom() - topY < 1.0) {
        auto next = block.next();
        while (next.isValid() && (!next.isVisible() || layout->blockBoundingRect(next).height() < 0.5)) {
            next = next.next();
        }
        if (next.isValid()) {
            block = next;
            rect = layout->blockBoundingRect(block);
        }
    }
    const int blockNumber = block.blockNumber();
    if (livePreviewMode_) {
        const auto &ranges = getHighlighter()->getLivePreviewData().m_blockRanges;
        for (const auto &range: ranges) {
            if (range.m_previewBlock != blockNumber || range.m_startBlock >= range.m_endBlock) continue;
            const auto startBlock = doc->findBlockByNumber(range.m_startBlock);
            if (!startBlock.isValid() || layout->blockBoundingRect(startBlock).height() >= 0.5) break;
            const int span = range.m_endBlock - range.m_startBlock + 1;
            const qreal frac = rect.height() > 1.0 ? qBound(0.0, (topY - rect.y()) / rect.height(), 1.0) : 0.0;
            const int offset = qBound(0, qRound(frac * span), span - 1);
            return range.m_startBlock + offset;
        }
    }
    return blockNumber;
}

void MarkdownEditor::scrollToSourceLine(int line) {
    auto *edit = getTextEdit();
    auto *vbar = edit->verticalScrollBar();
    auto *doc = edit->document();
    if (!vbar || !doc || doc->blockCount() <= 0) return;
    const int clamped = qBound(0, line, doc->blockCount() - 1);
    if (clamped == 0) {
        vbar->setValue(vbar->minimum());
        return;
    }
    auto *layout = doc->documentLayout();
    qreal targetY = 0.0;
    bool resolved = false;
    if (livePreviewMode_) {
        const auto &ranges = getHighlighter()->getLivePreviewData().m_blockRanges;
        for (const auto &range: ranges) {
            if (clamped < range.m_startBlock || clamped > range.m_endBlock || range.m_startBlock >= range.m_endBlock) continue;
            const auto startBlock = doc->findBlockByNumber(range.m_startBlock);
            const auto previewBlock = doc->findBlockByNumber(range.m_previewBlock);
            if (!startBlock.isValid() || !previewBlock.isValid()) break;
            if (layout->blockBoundingRect(startBlock).height() >= 0.5) break;
            const auto rect = layout->blockBoundingRect(previewBlock);
            const int span = range.m_endBlock - range.m_startBlock + 1;
            const qreal frac = static_cast<qreal>(clamped - range.m_startBlock) / static_cast<qreal>(span);
            targetY = rect.y() + frac * rect.height();
            resolved = true;
            break;
        }
    }
    if (!resolved) {
        auto block = doc->findBlockByNumber(clamped);
        if (!block.isVisible()) {
            auto probe = block.previous();
            while (probe.isValid() && !probe.isVisible()) probe = probe.previous();
            if (!probe.isValid()) {
                probe = block.next();
                while (probe.isValid() && !probe.isVisible()) probe = probe.next();
            }
            if (probe.isValid()) block = probe;
        }
        if (!block.isValid()) return;
        targetY = layout->blockBoundingRect(block).y();
    }
    const int target = qBound(vbar->minimum(), static_cast<int>(std::ceil(targetY - 1e-4)), vbar->maximum());
    vbar->setValue(target);
}

void MarkdownEditor::anchorScrollToLine(int line) {
    const int count = document() ? document()->blockCount() : 0;
    scrollAnchorLine_ = count > 0 ? qBound(0, line, count - 1) : 0;
    scrollAnchorElapsed_.restart();
    scrollAnchorTimer_->start();
    scheduleScrollAnchor();
}

void MarkdownEditor::clearScrollAnchor() {
    scrollAnchorLine_ = -1;
    scrollAnchorTimer_->stop();
}

void MarkdownEditor::scheduleScrollAnchor() {
    if (scrollAnchorLine_ < 0 || scrollAnchorPending_) return;
    scrollAnchorPending_ = true;
    QTimer::singleShot(0, this, &MarkdownEditor::applyScrollAnchor);
}

void MarkdownEditor::applyScrollAnchor() {
    scrollAnchorPending_ = false;
    if (scrollAnchorLine_ < 0 || !isVisible()) return;
    const QScopedValueRollback<bool> guard(restoringScrollAnchor_, true);
    scrollToSourceLine(scrollAnchorLine_);
    scrollAnchorTimer_->start();
}

void MarkdownEditor::zoom(int delta) {
    VMarkdownEditor::zoom(delta);
    if (inplacePreview_) inplacePreview_->refresh();
}

bool MarkdownEditor::eventFilter(QObject *watched, QEvent *event) {
    if (watched == getTextEdit()->viewport() && event->type() == QEvent::Resize) {
        scheduleScrollAnchor();
    }
    if (watched == getTextEdit() || watched == getTextEdit()->viewport()) {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress) {
            clearScrollAnchor();
        }
    }
    if (watched == getTextEdit() && event->type() == QEvent::KeyPress) {
        auto *key = dynamic_cast<QKeyEvent *>(event);
        if (key && key->modifiers() == Qt::AltModifier && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
            auto *edit = getTextEdit();
            if (!edit->isReadOnly()) {
                auto cursor = edit->textCursor();
                const auto current = cursor.block();
                const bool up = key->key() == Qt::Key_Up;
                const auto adjacent = up ? current.previous() : current.next();
                if (adjacent.isValid()) {
                    const int column = cursor.positionInBlock();
                    const auto first = up ? adjacent : current;
                    const auto last = up ? current : adjacent;
                    const int start = first.position();
                    const int position = start + (up ? 0 : adjacent.length()) + column;
                    const auto text = last.text() + '\n' + first.text();
                    cursor.beginEditBlock();
                    cursor.setPosition(start);
                    cursor.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
                    cursor.insertText(text);
                    cursor.setPosition(position);
                    cursor.endEditBlock();
                    edit->setTextCursor(cursor);
                    edit->ensureCursorVisible();
                }
            }
            key->accept();
            return true;
        }
    }
    if ((watched == getTextEdit() || watched == getTextEdit()->viewport()) && event->type() == QEvent::Wheel) {
        auto *wheel = dynamic_cast<QWheelEvent *>(event);
        if (wheel && (wheel->modifiers() & Qt::ControlModifier)) {
            const int steps = wheel->angleDelta().y() / 120;
            const int delta = qMax(2 - baseEditorFontPointSize(), zoomDelta() + steps);
            if (steps != 0 && delta != zoomDelta()) {
                zoom(delta);
                QSettings settings;
                settings.setValue("editor/zoom", zoomDelta());
                settings.sync();
                emit settingsChanged();
            }
            wheel->accept();
            return true;
        }
        clearScrollAnchor();
    }
    return VMarkdownEditor::eventFilter(watched, event);
}

void MarkdownEditor::saveSetting(const QString &key, const QVariant &value) {
    QSettings settings;
    settings.setValue("editor/" + key, value);
    reloadSettings();
    emit settingsChanged();
}

void MarkdownEditor::showSettings() {
    QDialog dialog(this);
    dialog.setObjectName("editorSettings");
    dialog.setWindowTitle(tr("编辑器设置（所有笔记）"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    std::function<void()> apply;
    layout->addWidget(createSettingsPage(&dialog, apply));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    setPrimaryButton(buttons->button(QDialogButtonBox::Ok));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) apply();
}

QWidget *MarkdownEditor::createSettingsPage(QWidget *parent, std::function<void()> &apply) {
    auto *tabs = new QTabWidget(parent);
    tabs->setObjectName("editorSettingsTabs");
    auto page = [&tabs](const QString &title) {
        auto *widget = new QWidget(tabs);
        tabs->addTab(widget, title);
        auto *form = new QFormLayout(widget);
        form->setContentsMargins(0, 16, 0, 12);
        form->setHorizontalSpacing(20);
        form->setVerticalSpacing(10);
        form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return form;
    };
    auto *general = page(tr("文本"));
    auto *markdown = page("Markdown");
    auto *spelling = page(tr("拼写"));
    QSettings settings;
    settings.beginGroup("editor");
    // Read controls only after acceptance, so Cancel never changes live settings.
    QList<std::function<void()>> saveControls;
    auto combo = [&](QFormLayout *form, const QString &key, const QString &label, const QStringList &items, int current) {
        auto *input = new SettingsComboBox(tabs);
        input->setObjectName(key);
        input->addItems(items);
        input->setCurrentIndex(current);
        form->addRow(label, input);
        saveControls.append([key, input] { QSettings().setValue("editor/" + key, input->currentIndex()); });
    };
    auto check = [&](QFormLayout *form, const QString &key, const QString &label, bool current) {
        auto *input = new QCheckBox(label, tabs);
        input->setObjectName(key);
        input->setChecked(current);
        form->addRow(input);
        saveControls.append([key, input] { QSettings().setValue("editor/" + key, input->isChecked()); });
    };
    auto number = [&](QFormLayout *form, const QString &key, const QString &label, int current, int minimum, int maximum) {
        auto *input = new QSpinBox(tabs);
        input->setObjectName(key);
        input->setRange(minimum, maximum);
        input->setMaximumWidth(140);
        input->setValue(current);
        form->addRow(label, input);
        saveControls.append([key, input] { QSettings().setValue("editor/" + key, input->value()); });
    };
    const auto &config = getConfig();
    combo(general, "inputMode", tr("输入模式"), {tr("普通"), "Vim", "VS Code"}, config.m_inputMode);
    combo(general, "lineNumbers", tr("行号"), {tr("隐藏"), tr("绝对行号"), tr("相对行号")}, static_cast<int>(config.m_lineNumberType));
    combo(general, "wrapMode", tr("换行"), {tr("不换行"), tr("按单词"), tr("任意位置"), tr("优先按单词")}, config.m_wrapMode);
    combo(general, "centerCursor", tr("光标居中"), {tr("不居中"), tr("始终居中"), tr("到达底部时居中")}, config.m_centerCursor);
    auto *font = new SettingsFontComboBox(tabs);
    font->setObjectName("fontFamily");
    font->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    font->setCurrentFont(getTextEdit()->font());
    general->addRow(tr("字体"), font);
    saveControls.append([font] { QSettings().setValue("editor/fontFamily", font->currentFont().family()); });
    number(general, "fontSize", tr("字号（pt）"), baseEditorFontPointSize(), 6, 72);
    number(general, "zoom", tr("字号缩放增量"), zoomDelta(), -5, 50);
    number(general, "tabWidth", tr("Tab 宽度"), config.m_tabStopWidth, 1, 32);
    auto *spacing = new QDoubleSpinBox(tabs);
    spacing->setObjectName("lineSpacing");
    spacing->setRange(1.0, 5.0);
    spacing->setSingleStep(0.1);
    spacing->setDecimals(1);
    spacing->setMaximumWidth(140);
    spacing->setValue(config.m_lineSpacing);
    general->addRow(tr("行距倍数"), spacing);
    saveControls.append([spacing] { QSettings().setValue("editor/lineSpacing", spacing->value()); });
    number(general, "contentWidth", tr("最大正文宽度（px，0 为不限）"), config.m_maxContentWidth, 0, 3000);
    check(general, "expandTab", tr("将 Tab 展开为空格"), config.m_expandTab);
    check(general, "folding", tr("允许文本折叠"), config.m_textFoldingEnabled);
    check(general, "whitespace", tr("标记 Tab 和行尾空白"), config.m_highlightWhitespace);
    check(markdown, "inplacePreview", tr("启用就地预览"), settings.value("inplacePreview", true).toBool());
    check(markdown, "previewImages", tr("图片就地预览"), config_->m_inplacePreviewSources.testFlag(vte::MarkdownEditorConfig::ImageLink));
    check(markdown, "previewTables", tr("可编辑表格就地预览"), config_->m_inplacePreviewSources.testFlag(vte::MarkdownEditorConfig::Table));
    check(markdown, "previewMath", tr("公式就地预览"), config_->m_inplacePreviewSources.testFlag(vte::MarkdownEditorConfig::Math));
    check(markdown, "previewGraphs", tr("图表就地预览"), settings.value("previewGraphs", true).toBool());
    check(markdown, "constrainPreviewWidth", tr("限制就地预览宽度"), config_->m_constrainInplacePreviewWidthEnabled);
    check(markdown, "autoFoldPreviews", tr("自动折叠已有预览的源码"), config_->m_autoFoldPreviewedBlocksEnabled);
    check(markdown, "formatTables", tr("自动对齐表格源码"), config_->m_autoFormatTableSourceEnabled);
    check(markdown, "numberLists", tr("自动编号有序列表"), config_->m_autoNumberOrderedListsEnabled);
    check(spelling, "spellCheck", tr("启用拼写检查"), isSpellCheckEnabled());
    check(spelling, "autoDetectLanguage", tr("自动识别语言"), isAutoDetectLanguageEnabled());
    auto *languages = new SettingsComboBox(tabs);
    languages->setObjectName("spellLanguage");
    const auto dictionaries = availableSpellCheckDictionaries();
    for (auto it = dictionaries.begin(); it != dictionaries.end(); ++it) languages->addItem(it.key(), it.value());
    int selected = languages->findData(currentSpellCheckLanguage());
    if (selected < 0) {
        languages->addItem(currentSpellCheckLanguage() + tr("（未安装）"), currentSpellCheckLanguage());
        selected = languages->count() - 1;
    }
    languages->setCurrentIndex(selected);
    spelling->addRow(tr("词典"), languages);
    if (dictionaries.isEmpty()) {
        auto *hint = new QLabel(tr("未找到拼写词典，请安装所需语言的 Hunspell 词典。"), tabs);
        hint->setWordWrap(true);
        spelling->addRow(hint);
    }
    saveControls.append([languages] { QSettings().setValue("editor/spellLanguage", languages->currentData()); });
    apply = [this, saveControls] {
        for (const auto &save: saveControls) save();
        QSettings().sync();
        reloadSettings();
        emit settingsChanged();
    };
    for (auto *label: tabs->findChildren<QLabel *>()) label->setWordWrap(true);
    tabs->ensurePolished();
    tabs->setMinimumHeight(tabs->sizeHint().height());
    return tabs;
}

QMenu *MarkdownEditor::createEditorMenu(QWidget *parent) {
    auto *menu = new QMenu(parent);
    menu->addAction(tr("查找和替换…"), this, &MarkdownEditor::showFindReplace);
    auto *headings = menu->addMenu(tr("标题级别"));
    for (int level = 0; level <= 6; ++level) {
        headings->addAction(level == 0 ? tr("正文") : QStringLiteral("H%1").arg(level), this,
                            [this, level] { type(vte::TypeAction::TypeHeading, level); });
    }
    menu->addAction(tr("已完成任务"), this, [this] { type(vte::TypeAction::TypeTodoList, true); });
    menu->addAction(tr("折叠当前区域"), this, [this] { foldAtCursor(); });
    menu->addAction(tr("展开当前区域"), this, [this] { unfoldAtCursor(); });
    menu->addAction(tr("补全"), this, [this] { getTextEdit()->setFocus(); triggerCompletion(false); });
    menu->addAction(tr("放大"), this, [this] { saveSetting("zoom", zoomDelta() + 1); });
    menu->addAction(tr("缩小"), this, [this] { saveSetting("zoom", zoomDelta() - 1); });
    auto *modes = menu->addMenu(tr("输入模式"));
    auto *group = new QActionGroup(modes);
    const QStringList names = {tr("普通"), "Vim", "VS Code"};
    for (int index = 0; index < names.size(); ++index) {
        auto *action = modes->addAction(names[index]);
        action->setCheckable(true);
        action->setChecked(index == getConfig().m_inputMode);
        group->addAction(action);
        connect(menu, &QMenu::aboutToShow, action, [this, action, index] { action->setChecked(index == getConfig().m_inputMode); });
        connect(action, &QAction::triggered, this, [this, index] {
            saveSetting("inputMode", index);
            getTextEdit()->setFocus();
        });
    }
    menu->addSeparator();
    auto toggle = [this, menu](const QString &label, const QString &key, const QVariant &on, const QVariant &off, const QVariant &fallback) {
        auto *action = menu->addAction(label);
        action->setCheckable(true);
        auto update = [action, key, off, fallback] { action->setChecked(QSettings().value("editor/" + key, fallback) != off); };
        update();
        connect(menu, &QMenu::aboutToShow, action, update);
        connect(action, &QAction::triggered, this, [this, key, on, off](bool enabled) { saveSetting(key, enabled ? on : off); });
    };
    toggle(tr("显示行号"), "lineNumbers", 1, 0, 1);
    toggle(tr("自动换行"), "wrapMode", int(vte::WordWrapOrAnywhere), int(vte::NoWrap), int(vte::WordWrapOrAnywhere));
    toggle(tr("图片和表格就地预览"), "inplacePreview", true, false, true);
    toggle(tr("自动对齐表格源码"), "formatTables", true, false, true);
    toggle(tr("自动编号有序列表"), "numberLists", true, false, true);
    toggle(tr("光标居中"), "centerCursor", int(vte::AlwaysCenter), int(vte::NeverCenter), int(vte::NeverCenter));
    toggle(tr("拼写检查"), "spellCheck", true, false, false);
    menu->addSeparator();
    menu->addAction(tr("编辑器设置…"), this, &MarkdownEditor::showSettings);
    return menu;
}

void MarkdownEditor::setPyplotContext(const QString &root, const QString &directory) {
    inplacePreview_->setPyplotContext(root, directory);
}
