#include "SettingsDialog.h"
#include "MarkdownEditor.h"
#include "SettingsComboBox.h"
#include "Theme.h"
#include "UiStyle.h"
#include "core/PyplotRenderer.h"
#include <QCheckBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>

SettingsDialog::SettingsDialog(MarkdownEditor *editor, QWidget *parent) : OverlayDialog(parent, "settingsDialog", true) {
    resize(qMin(960, parent->width() * 92 / 100), height());
    auto *layout = column(this);
    auto *bar = new QWidget(this);
    bar->setObjectName("dialogBar");
    auto *barLayout = row(bar, 16, 11);
    auto *title = label(QCoreApplication::translate("MainWindow", "设置"), bar);
    title->setProperty("dialogTitle", true);
    barLayout->addWidget(title);
    barLayout->addStretch();
    auto *close = button(QCoreApplication::translate("MainWindow", "关闭"), "closeSettings", bar);
    barLayout->addWidget(close);
    layout->addWidget(bar);
    auto *contentPane = new QWidget(this);
    auto *contentLayout = row(contentPane, 0, 0, 0);
    auto *sections = new QListWidget(contentPane);
    sections->setObjectName("settingsNavigation");
    sections->setFixedWidth(qBound(112, width() / 5, 192));
    sections->setWordWrap(true);
    sections->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    contentLayout->addWidget(sections);
    layout->addWidget(contentPane, 1);
    auto *scroll = new QScrollArea(contentPane);
    scroll->setWidgetResizable(true);
    auto *body = new QWidget(scroll);
    body->setObjectName("configBody");
    auto *cards = column(body, 20, 16);
    auto section = [&](const QString &name, const QString &caption) {
        auto *card = new QWidget(body);
        card->setObjectName(name);
        card->setProperty("configCard", true);
        card->setAttribute(Qt::WA_StyledBackground, true);
        auto *content = column(card, 18, 12);
        auto *title = label(caption, card);
        title->setProperty("heading", true);
        content->addWidget(title);
        cards->addWidget(card);
        sections->addItem(caption);
        card->setVisible(sections->count() == 1);
        return content;
    };
    QSettings settings;
    auto *general = section("generalSettingsCard", QCoreApplication::translate("MainWindow", "常用设置"));
    const auto makeForm = [] {
        auto *form = new QFormLayout;
        form->setSpacing(12);
        form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return form;
    };
    auto *fields = makeForm();
    auto *language = new SettingsComboBox(body);
    language->setObjectName("uiLanguage");
    language->addItem(QCoreApplication::translate("MainWindow", "跟随系统"), "system");
    language->addItem("简体中文", "zh_CN");
    language->addItem("English", "en_US");
    language->setCurrentIndex(qMax(0, language->findData(settings.value("General/language", "system"))));
    fields->addRow(QCoreApplication::translate("MainWindow", "语言"), language);
    general->addLayout(fields);
    auto *tray = new QCheckBox(QCoreApplication::translate("MainWindow", "关闭时最小化到系统托盘"), body);
    tray->setObjectName("minimizeToTray");
    tray->setChecked(settings.value("General/minimizeToTray", false).toBool());
    general->addWidget(tray);
    general->addWidget(label(QCoreApplication::translate("MainWindow", "托盘菜单可恢复窗口或退出；系统没有可用托盘时正常退出。"), body, true));
    auto *updates = new QCheckBox(QCoreApplication::translate("MainWindow", "启动时检查更新"), body);
    updates->setObjectName("checkUpdatesOnStartup");
    updates->setChecked(settings.value("General/checkUpdatesOnStartup", true).toBool());
    general->addWidget(updates);
    general->addWidget(label(QCoreApplication::translate("MainWindow", "通过 GitHub 检查新版本，有更新时提示下载。"), body, true));
    general->addWidget(label(QCoreApplication::translate("MainWindow", "设置保存后生效。语言设置在重启后生效。"), body, true));

    auto *appearance = section("appearanceSettingsCard", QCoreApplication::translate("MainWindow", "外观"));
    auto *appearanceFields = makeForm();
    auto *themeMode = new SettingsComboBox(body);
    themeMode->setObjectName("themeMode");
    themeMode->addItem(QCoreApplication::translate("MainWindow", "跟随系统"), "system");
    themeMode->addItem(QCoreApplication::translate("MainWindow", "浅色"), "light");
    themeMode->addItem(QCoreApplication::translate("MainWindow", "深色"), "dark");
    themeMode->addItem(QCoreApplication::translate("MainWindow", "暖色"), "warm");
    themeMode->setCurrentIndex(qMax(0, themeMode->findData(Theme::mode())));
    auto *font = new SettingsFontComboBox(body);
    font->setObjectName("uiFontFamily");
    font->setCurrentFont(QFont(settings.value("General/uiFontFamily", this->font().family()).toString()));
    font->setMinimumWidth(0);
    font->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *fontSize = new QSpinBox(body);
    fontSize->setObjectName("uiFontSize");
    fontSize->setRange(10, 24);
    fontSize->setValue(settings.value("General/uiFontSize", 14).toInt());
    appearanceFields->addRow(QCoreApplication::translate("MainWindow", "界面主题"), themeMode);
    appearanceFields->addRow(QCoreApplication::translate("MainWindow", "UI 字体"), font);
    appearanceFields->addRow(QCoreApplication::translate("MainWindow", "UI 字号（px）"), fontSize);
    appearance->addLayout(appearanceFields);

    auto *editorCard = section("editorSettingsCard", QCoreApplication::translate("MainWindow", "编辑器设置"));
    // An empty workspace still allows editing the same settings as an open note.
    auto *settingsEditor = editor;
    if (!settingsEditor) {
        settingsEditor = new MarkdownEditor(this);
        settingsEditor->hide();
    }
    std::function<void()> applyEditor;
    editorCard->addWidget(label(QCoreApplication::translate("MainWindow", "应用于所有笔记。"), body, true));
    editorCard->addWidget(settingsEditor->createSettingsPage(body, applyEditor));

    auto *python = section("pyplotSettingsCard", tr("Python 绘图"));
    auto *enablePython = new QCheckBox(tr("启用 Python 绘图"), body);
    enablePython->setObjectName("enablePyplot");
    enablePython->setChecked(PyplotEnvironment::enabled());
    python->addWidget(enablePython);
    connect(enablePython, &QCheckBox::toggled, this, [](bool enabled) { PyplotEnvironment::instance().setEnabled(enabled); });
    auto *redrawPython = button(tr("重新绘图"), "refreshPyplot", body);
    redrawPython->setEnabled(PyplotEnvironment::enabled());
    python->addWidget(redrawPython, 0, Qt::AlignLeft);
    connect(redrawPython, &QPushButton::clicked, this, [] { PyplotEnvironment::instance().refresh(); });
    connect(&PyplotEnvironment::instance(), &PyplotEnvironment::changed, this, [enablePython, redrawPython] {
        enablePython->setChecked(PyplotEnvironment::enabled());
        redrawPython->setEnabled(PyplotEnvironment::enabled());
    });
    auto *pythonPath = new QLineEdit(settings.value("pyplot/interpreter").toString(), body);
    pythonPath->setPlaceholderText(tr("留空自动查找 Python 3，可选择虚拟环境中的解释器"));
    python->addWidget(label(tr("Python 解释器路径"), body));
    python->addWidget(pythonPath);
    auto *browsePython = button(tr("选择解释器…"), "browsePython", body);
    python->addWidget(browsePython, 0, Qt::AlignLeft);
    connect(browsePython, &QPushButton::clicked, this, [this, pythonPath] {
        const auto path = QFileDialog::getOpenFileName(this, tr("选择 Python 解释器"), pythonPath->text());
        if (!path.isEmpty()) pythonPath->setText(path);
    });
    auto *checkPython = button(tr("检查 Python 环境"), "checkPython", body);
    python->addWidget(checkPython, 0, Qt::AlignLeft);
    auto *pythonStatus = label({}, body, true);
    pythonStatus->setTextFormat(Qt::PlainText);
    pythonStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    python->addWidget(pythonStatus);
    connect(checkPython, &QPushButton::clicked, this, [this, pythonPath, pythonStatus, checkPython] {
        const auto executable = PyplotEnvironment::interpreter(pythonPath->text().trimmed());
        if (executable.isEmpty()) { pythonStatus->setText(tr("未找到 Python 3，请选择解释器。")); return; }
        auto *process = new QProcess(this);
        auto *timeout = new QTimer(process);
        timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, process, &QProcess::kill);
        connect(this, &QDialog::finished, process, [process] { process->kill(); });
        const auto complete = [this, process, pythonStatus, checkPython, executable](const QString &error) {
            pythonStatus->setText(error.isEmpty() ? QString::fromUtf8(process->readAllStandardOutput()) :
                error + '\n' + QString::fromUtf8(process->readAllStandardError()) + '\n' + tr("安装依赖（在终端运行）：") +
                "\n\"" + executable + "\" -m pip install matplotlib numpy");
            checkPython->setEnabled(true);
            process->deleteLater();
        };
        connect(process, &QProcess::errorOccurred, this, [complete, process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) complete(process->errorString());
        });
        connect(process, &QProcess::finished, this, [this, complete](int code, QProcess::ExitStatus status) {
            complete(code == 0 && status == QProcess::NormalExit ? QString() : tr("Python 环境检查失败。需要 Python 3、matplotlib 和 NumPy。"));
        });
        checkPython->setEnabled(false);
        pythonStatus->setText(tr("正在检查…"));
        timeout->start(15000);
        process->start(executable, {"-c", "import sys; assert sys.version_info.major == 3; import matplotlib, numpy; print(sys.executable); print(sys.version); print('matplotlib ' + matplotlib.__version__); print('NumPy ' + numpy.__version__)"});
    });
    auto *about = section("aboutSettingsCard", QCoreApplication::translate("MainWindow", "关于"));
    about->addWidget(label("qsnote", body));
    about->addWidget(label(QCoreApplication::translate("MainWindow", "版本 %1").arg(QCoreApplication::applicationVersion()), body, true));
    about->addWidget(label(QCoreApplication::translate("MainWindow", "本地 Markdown 笔记、静态站点、电子书与待办管理。"), body, true));
    auto *check = button(QCoreApplication::translate("MainWindow", "检查更新"), "checkUpdates", body);
    about->addWidget(check, 0, Qt::AlignLeft);
    auto *updateStatus = label("", body, true);
    updateStatus->setObjectName("updateStatus");
    updateStatus->setTextFormat(Qt::PlainText);
    about->addWidget(updateStatus);
    connect(check, &QPushButton::clicked, this, [this, updateStatus] { emit updateCheckRequested(updateStatus); });
    auto *project = label(QCoreApplication::translate("MainWindow", "<a href=\"https://github.com/qiushao/qsnote\">项目主页</a> · <a href=\"https://github.com/qiushao/qsnote/releases/latest\">版本下载</a>"), body);
    project->setOpenExternalLinks(true);
    about->addWidget(project);
    cards->addStretch();
    scroll->setWidget(body);
    contentLayout->addWidget(scroll, 1);
    sections->setCurrentRow(0);
    connect(sections, &QListWidget::currentRowChanged, this, [cards, scroll](int index) {
        for (int i = 0; i < cards->count() - 1; ++i) cards->itemAt(i)->widget()->setVisible(i == index);
        scroll->verticalScrollBar()->setValue(0);
    });
    auto *footer = new QWidget(this);
    footer->setObjectName("dialogFooter");
    auto *footerLayout = row(footer, 16, 12);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, footer);
    buttons->button(QDialogButtonBox::Save)->setText(QCoreApplication::translate("MainWindow", "保存"));
    setPrimaryButton(buttons->button(QDialogButtonBox::Save));
    buttons->button(QDialogButtonBox::Cancel)->setText(QCoreApplication::translate("MainWindow", "取消"));
    footerLayout->addWidget(buttons);
    layout->addWidget(footer);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    apply_ = [language, font, fontSize, tray, updates, themeMode, applyEditor, pythonPath] {
        QSettings settings;
        settings.setValue("General/language", language->currentData());
        settings.setValue("General/uiFontFamily", font->currentFont().family());
        settings.setValue("General/uiFontSize", fontSize->value());
        settings.setValue("General/minimizeToTray", tray->isChecked());
        settings.setValue("General/checkUpdatesOnStartup", updates->isChecked());
        settings.setValue("Appearance/mode", themeMode->currentData().toString());
        settings.sync();
        PyplotEnvironment::instance().setInterpreter(pythonPath->text().trimmed());
        applyEditor();
    };
}

void SettingsDialog::accept() {
    apply_();
    OverlayDialog::accept();
}
