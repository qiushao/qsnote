#include "DiagramRuntime.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <utility>

#ifdef Q_OS_WIN
#include <QApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <memory>
#endif

namespace {
QString findExecutable(const QString &name) {
    auto executable = QStandardPaths::findExecutable(name);
#ifdef Q_OS_MACOS
    // Finder launches do not inherit the user's shell PATH.
    if (executable.isEmpty()) executable = QStandardPaths::findExecutable(name, {"/opt/homebrew/bin", "/usr/local/bin"});
#endif
    return executable;
}

#ifdef Q_OS_WIN
QString userRuntimeDir() {
    const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return base.isEmpty() ? QString() : QDir(base).filePath("runtime");
}

QStringList runtimeRoots() {
    QStringList roots;
    const auto overrideDir = qEnvironmentVariable("QSNOTE_DIAGRAM_RUNTIME_DIR");
    if (!overrideDir.isEmpty()) roots.append(overrideDir);
    roots.append(QCoreApplication::applicationDirPath() + "/runtime");
    const auto cachedDir = userRuntimeDir();
    if (!cachedDir.isEmpty()) roots.append(cachedDir);
    return roots;
}

QString runtimeFile(const QString &relativePath) {
    for (const auto &root: runtimeRoots()) {
        const auto file = QDir(root).filePath(relativePath);
        if (QFileInfo(file).isFile()) return file;
    }
    return {};
}

QString findWindowsGraphviz() {
    const auto bundled = runtimeFile("graphviz/bin/dot.exe");
    if (!bundled.isEmpty()) return bundled;
    const auto fromPath = findExecutable("dot");
    if (!fromPath.isEmpty()) return fromPath;
    QStringList searchDirs;
    for (const auto &envName: {"ProgramFiles", "ProgramFiles(x86)"}) {
        const auto base = qEnvironmentVariable(envName);
        if (!base.isEmpty()) searchDirs.append(QDir(base).filePath("Graphviz/bin"));
    }
    return QStandardPaths::findExecutable("dot", searchDirs);
}

bool hasPlantUmlRuntime() {
    return !runtimeFile("plantuml/plantuml.jar").isEmpty() || !findExecutable("plantuml").isEmpty();
}

QWidget *activeWindowForPrompt() {
    if (auto *active = QApplication::activeWindow(); active != nullptr && active->isVisible()) return active;
    for (auto *widget: QApplication::topLevelWidgets()) {
        if (widget != nullptr && widget->isVisible()) return widget;
    }
    return nullptr;
}

QString locateDotRoot(const QString &extractDir) {
    QDirIterator it(extractDir, {"dot.exe"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        QDir binDir = info.dir();
        if (binDir.dirName().compare("bin", Qt::CaseInsensitive) == 0 && binDir.cdUp()) {
            return binDir.absolutePath();
        }
    }
    return {};
}

void pruneGraphviz(const QString &rootPath) {
    const QDir root(rootPath);
    for (const auto &sub: {"include", "lib", "share/man", "share/graphviz/graphs", "share/graphviz/gvpr"}) {
        QDir(root.filePath(sub)).removeRecursively();
    }
    const QDir binDir(root.filePath("bin"));
    for (const auto &info: binDir.entryInfoList(QDir::Files)) {
        const auto name = info.fileName();
        const auto lower = name.toLower();
        const bool isExtraExe = lower.endsWith(".exe") && lower != "dot.exe";
        const bool isExtraPlugin = lower == "gvplugin_gd.dll" || lower == "gvplugin_gdiplus.dll" ||
                                   lower == "gvplugin_kitty.dll" || lower == "gvplugin_vt.dll" ||
                                   lower == "gvplugin_webp.dll" || lower == "gdtclft.dll" || lower == "gvpr.dll";
        const bool isExtraDep = lower.startsWith("tcl") || lower == "ann.dll" || lower == "cgraph++.dll" ||
                                lower == "gvc++.dll" || lower == "getopt.dll" || lower == "jpeg62.dll" ||
                                lower == "libgd.dll" || lower == "liblzma.dll" || lower == "libsharpyuv.dll" ||
                                lower == "libwebp.dll" || lower == "tiff.dll" || lower == "dot_sandbox" ||
                                lower == "gvmap.sh";
        if (isExtraExe || isExtraPlugin || isExtraDep) {
            QFile::remove(info.absoluteFilePath());
        }
    }
}

class RuntimeDownloader : public QObject {
public:
    struct PendingCall {
        QPointer<QObject> context;
        std::function<void(const QString &)> callback;
    };

    struct PackageSpec {
        QString name;
        QString label;
        QString url;
        QString sha256;
    };

    static RuntimeDownloader &instance() {
        static RuntimeDownloader downloader;
        return downloader;
    }

    void ensure(bool requirePlantUml, bool requireGraphviz, QObject *context, const std::function<void(const QString &)> &callback) {
        const bool needPlantUml = requirePlantUml && !hasPlantUmlRuntime();
        const bool needGraphviz = requireGraphviz && findWindowsGraphviz().isEmpty();
        if (!needPlantUml && !needGraphviz) {
            callback({});
            return;
        }
        if (declined_ || activeWindowForPrompt() == nullptr) {
            callback({});
            return;
        }
        pending_.append({context, callback});
        needPlantUml_ = needPlantUml_ || needPlantUml;
        needGraphviz_ = needGraphviz_ || needGraphviz;
        if (busy_) return;
        busy_ = true;
        QTimer::singleShot(0, this, [this] { promptAndDownload(); });
    }

private:
    RuntimeDownloader() : manager_(new QNetworkAccessManager(this)) {}

    bool loadSpecs(QList<PackageSpec> &specs, QString &error) const {
        QFile file(":/runtime/windows-runtime.json");
        if (!file.open(QIODevice::ReadOnly)) {
            error = QCoreApplication::translate("DiagramRuntime", "无法读取图表运行时配置。");
            return false;
        }
        const auto doc = QJsonDocument::fromJson(file.readAll());
        if (!doc.isObject()) {
            error = QCoreApplication::translate("DiagramRuntime", "图表运行时配置格式无效。");
            return false;
        }
        const auto root = doc.object();
        const auto addSpec = [&](const QString &key, const QString &label) {
            const auto obj = root.value(key).toObject();
            const auto url = obj.value("url").toString();
            const auto sha256 = obj.value("sha256").toString().toLower();
            if (url.isEmpty() || sha256.isEmpty()) return false;
            specs.append({key, label, url, sha256});
            return true;
        };
        if (needPlantUml_ && !addSpec("plantuml", "PlantUML")) {
            error = QCoreApplication::translate("DiagramRuntime", "缺少 PlantUML 下载配置。");
            return false;
        }
        if (needGraphviz_ && !addSpec("graphviz", "Graphviz")) {
            error = QCoreApplication::translate("DiagramRuntime", "缺少 Graphviz 下载配置。");
            return false;
        }
        return true;
    }

    void promptAndDownload() {
        auto *parent = activeWindowForPrompt();
        if (parent == nullptr) {
            finishAll({});
            return;
        }

        QStringList names;
        if (needPlantUml_) names.append("PlantUML");
        if (needGraphviz_) names.append("Graphviz");

        QMessageBox box(parent);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(QCoreApplication::translate("DiagramRuntime", "下载图表运行时"));
        auto text = QCoreApplication::translate("DiagramRuntime", "渲染当前图表需要 %1。是否立即下载并缓存到本地？下载完成后将永久离线可用。")
                        .arg(names.join(" + "));
        if (needPlantUml_) {
            text += "\n\n" + QCoreApplication::translate("DiagramRuntime", "提示：PlantUML 运行需要系统已安装 Java。");
        }
        box.setText(text);
        auto *downloadButton = box.addButton(QCoreApplication::translate("DiagramRuntime", "立即下载"), QMessageBox::AcceptRole);
        box.addButton(QCoreApplication::translate("DiagramRuntime", "取消"), QMessageBox::RejectRole);
        box.setDefaultButton(downloadButton);
        box.exec();
        if (box.clickedButton() != downloadButton) {
            declined_ = true;
            finishAll({});
            return;
        }

        QString error;
        queue_.clear();
        if (!loadSpecs(queue_, error)) {
            finishAll(error);
            return;
        }

        const auto baseDir = userRuntimeDir();
        if (baseDir.isEmpty() || !QDir().mkpath(baseDir)) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法创建本地运行时缓存目录。"));
            return;
        }
        tempDir_ = QDir(baseDir).filePath(".download");
        QDir(tempDir_).removeRecursively();
        if (!QDir().mkpath(tempDir_)) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法创建临时下载目录。"));
            return;
        }

        totalCount_ = static_cast<int>(queue_.size());
        currentIndex_ = 0;
        cancelled_ = false;
        progress_ = new QProgressDialog(parent);
        progress_->setWindowTitle(QCoreApplication::translate("DiagramRuntime", "下载图表运行时"));
        progress_->setCancelButtonText(QCoreApplication::translate("DiagramRuntime", "取消"));
        progress_->setWindowModality(Qt::WindowModal);
        progress_->setMinimumDuration(0);
        progress_->setAutoClose(false);
        progress_->setAutoReset(false);
        progress_->setRange(0, 0);
        connect(progress_, &QProgressDialog::canceled, this, [this] { cancelActive(); });
        progress_->show();

        startNextDownload();
    }

    void cancelActive() {
        if (cancelled_) return;
        cancelled_ = true;
        if (reply_ != nullptr) reply_->abort();
        if (process_ != nullptr) process_->kill();
    }

    void startNextDownload() {
        if (cancelled_) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "已取消下载图表运行时。"));
            return;
        }
        if (currentIndex_ >= queue_.size()) {
            writeManifest();
            finishAll({});
            return;
        }
        const auto &spec = queue_.at(currentIndex_);
        if (progress_ != nullptr) {
            progress_->setLabelText(
                QCoreApplication::translate("DiagramRuntime", "正在下载 %1（%2/%3）...")
                    .arg(spec.label)
                    .arg(currentIndex_ + 1)
                    .arg(totalCount_));
            progress_->setRange(0, 0);
        }

        const auto extension = spec.name == "plantuml" ? ".jar" : ".zip";
        const auto partPath = QDir(tempDir_).filePath(spec.name + extension);
        currentFile_ = std::make_unique<QFile>(partPath);
        if (!currentFile_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法写入临时文件：%1").arg(currentFile_->errorString()));
            return;
        }
        currentHash_ = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);

        QNetworkRequest request{QUrl(spec.url)};
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setHeader(QNetworkRequest::UserAgentHeader, "QSNote");
        reply_ = manager_->get(request);

        connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
            if (progress_ == nullptr || cancelled_) return;
            if (total > 0) {
                progress_->setRange(0, 100);
                progress_->setValue(static_cast<int>((received * 100) / total));
            }
        });
        connect(reply_, &QNetworkReply::readyRead, this, [this] {
            if (reply_ == nullptr || currentFile_ == nullptr || cancelled_) return;
            const auto chunk = reply_->readAll();
            if (chunk.isEmpty()) return;
            currentHash_->addData(chunk);
            if (currentFile_->write(chunk) != chunk.size()) {
                writeFailed_ = true;
                reply_->abort();
            }
        });
        connect(reply_, &QNetworkReply::finished, this, [this, spec, partPath] {
            auto *reply = reply_.data();
            reply_ = nullptr;
            const auto netError = reply->error();
            const auto errorString = reply->errorString();
            const auto statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            reply->deleteLater();

            const bool hadWriteError = writeFailed_;
            writeFailed_ = false;
            if (currentFile_ != nullptr) {
                currentFile_->flush();
                currentFile_->close();
                currentFile_.reset();
            }
            const auto actualSha256 = currentHash_ != nullptr ? QString::fromLatin1(currentHash_->result().toHex()) : QString();
            currentHash_.reset();

            if (cancelled_) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "已取消下载图表运行时。"));
                return;
            }
            if (hadWriteError) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "写入 %1 下载文件失败。").arg(spec.label));
                return;
            }
            if (netError != QNetworkReply::NoError || (statusCode >= 400 && statusCode != 0)) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "下载 %1 失败：%2").arg(spec.label, errorString));
                return;
            }
            if (actualSha256 != spec.sha256) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "%1 SHA-256 校验失败，已中止安装。").arg(spec.label));
                return;
            }
            installPackage(spec, partPath);
        });
    }

    void installPackage(const PackageSpec &spec, const QString &partPath) {
        const QDir baseDir(userRuntimeDir());
        if (spec.name == "plantuml") {
            const auto targetDir = baseDir.filePath("plantuml");
            if (!QDir().mkpath(targetDir)) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "无法创建 PlantUML 缓存目录。"));
                return;
            }
            const auto targetFile = QDir(targetDir).filePath("plantuml.jar");
            QFile::remove(targetFile);
            if (!QFile::rename(partPath, targetFile)) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "无法保存 plantuml.jar。"));
                return;
            }
            ++currentIndex_;
            startNextDownload();
            return;
        }

        if (progress_ != nullptr) {
            progress_->setLabelText(QCoreApplication::translate("DiagramRuntime", "正在解压并配置 Graphviz..."));
            progress_->setRange(0, 0);
        }
        const auto extractDir = QDir(tempDir_).filePath("graphviz-extract");
        QDir(extractDir).removeRecursively();
        if (!QDir().mkpath(extractDir)) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法创建 Graphviz 解压目录。"));
            return;
        }
        extractGraphvizWithTar(partPath, extractDir, false);
    }

    void extractGraphvizWithTar(const QString &zipPath, const QString &extractDir, bool usePowerShell) {
        process_ = new QProcess(this);
        connect(process_, &QProcess::errorOccurred, this, [this, zipPath, extractDir, usePowerShell](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart || process_ == nullptr) return;
            process_->deleteLater();
            process_ = nullptr;
            if (!usePowerShell && !cancelled_) {
                extractGraphvizWithTar(zipPath, extractDir, true);
                return;
            }
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法解压 Graphviz 安装包。"));
        });
        connect(process_, &QProcess::finished, this, [this, zipPath, extractDir, usePowerShell](int exitCode, QProcess::ExitStatus status) {
            if (process_ == nullptr) return;
            process_->deleteLater();
            process_ = nullptr;
            if (cancelled_) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "已取消下载图表运行时。"));
                return;
            }
            if (status != QProcess::NormalExit || exitCode != 0) {
                if (!usePowerShell) {
                    QDir(extractDir).removeRecursively();
                    QDir().mkpath(extractDir);
                    extractGraphvizWithTar(zipPath, extractDir, true);
                    return;
                }
                finishAll(QCoreApplication::translate("DiagramRuntime", "解压 Graphviz 失败。"));
                return;
            }
            finalizeGraphviz(extractDir);
        });
        if (!usePowerShell) {
            process_->start("tar.exe", {"-xf", QDir::toNativeSeparators(zipPath), "-C", QDir::toNativeSeparators(extractDir)});
        } else {
            auto escapedZip = QDir::toNativeSeparators(zipPath);
            auto escapedDest = QDir::toNativeSeparators(extractDir);
            escapedZip.replace('\'', "''");
            escapedDest.replace('\'', "''");
            const auto command = QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force").arg(escapedZip, escapedDest);
            process_->start("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command", command});
        }
    }

    void finalizeGraphviz(const QString &extractDir) {
        const auto rootPath = locateDotRoot(extractDir);
        if (rootPath.isEmpty()) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "Graphviz 压缩包中未找到 dot.exe。"));
            return;
        }
        pruneGraphviz(rootPath);
        const auto targetDir = QDir(userRuntimeDir()).filePath("graphviz");
        QDir(targetDir).removeRecursively();
        if (!QDir().rename(rootPath, targetDir)) {
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法保存 Graphviz 到本地缓存目录。"));
            return;
        }
        const auto dotExe = QDir(targetDir).filePath("bin/dot.exe");
        process_ = new QProcess(this);
        connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart || process_ == nullptr) return;
            process_->deleteLater();
            process_ = nullptr;
            finishAll(QCoreApplication::translate("DiagramRuntime", "无法注册 Graphviz 插件。"));
        });
        connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
            if (process_ == nullptr) return;
            process_->deleteLater();
            process_ = nullptr;
            if (cancelled_) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "已取消下载图表运行时。"));
                return;
            }
            if (status != QProcess::NormalExit || exitCode != 0) {
                finishAll(QCoreApplication::translate("DiagramRuntime", "Graphviz 插件注册失败。"));
                return;
            }
            ++currentIndex_;
            startNextDownload();
        });
        process_->start(dotExe, {"-c"});
    }

    static void writeManifest() {
        QFile source(":/runtime/windows-runtime.json");
        if (!source.open(QIODevice::ReadOnly)) return;
        const auto target = QDir(userRuntimeDir()).filePath("manifest.json");
        QFile dest(target);
        if (dest.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            dest.write(source.readAll());
        }
    }

    void finishAll(const QString &error) {
        if (!tempDir_.isEmpty()) {
            QDir(tempDir_).removeRecursively();
            tempDir_.clear();
        }
        if (progress_ != nullptr) {
            progress_->close();
            progress_->deleteLater();
            progress_ = nullptr;
        }
        busy_ = false;
        needPlantUml_ = false;
        needGraphviz_ = false;
        queue_.clear();
        auto callbacks = std::move(pending_);
        pending_.clear();
        for (const auto &entry: callbacks) {
            if (entry.context != nullptr) entry.callback(error);
        }
    }

    QNetworkAccessManager *manager_ = nullptr;
    QPointer<QNetworkReply> reply_;
    QPointer<QProcess> process_;
    QPointer<QProgressDialog> progress_;
    std::unique_ptr<QFile> currentFile_;
    std::unique_ptr<QCryptographicHash> currentHash_;
    QList<PackageSpec> queue_;
    QList<PendingCall> pending_;
    QString tempDir_;
    int currentIndex_ = 0;
    int totalCount_ = 0;
    bool busy_ = false;
    bool declined_ = false;
    bool cancelled_ = false;
    bool writeFailed_ = false;
    bool needPlantUml_ = false;
    bool needGraphviz_ = false;
};
#endif
}

DiagramRuntime::Command DiagramRuntime::plantUml() {
#ifdef Q_OS_WIN
    const auto jar = runtimeFile("plantuml/plantuml.jar");
    if (!jar.isEmpty()) {
        auto java = QStandardPaths::findExecutable("java");
        const auto javaHome = qEnvironmentVariable("JAVA_HOME");
        if (java.isEmpty() && !javaHome.isEmpty()) java = QStandardPaths::findExecutable("java", {javaHome + "/bin"});
        if (java.isEmpty()) return {{}, {}, QCoreApplication::translate("DiagramRuntime", "未找到 Java，请安装 Java，并将 java 加入 PATH 或设置 JAVA_HOME。")};
        return {java, {"-Djava.awt.headless=true", "-Dfile.encoding=UTF-8", "-jar", QDir::toNativeSeparators(jar)}, {}};
    }
#endif
    return {findExecutable("plantuml"), {}, {}};
}

QString DiagramRuntime::graphviz() {
#ifdef Q_OS_WIN
    return findWindowsGraphviz();
#else
    return findExecutable("dot");
#endif
}

QProcessEnvironment DiagramRuntime::environment() {
    auto result = QProcessEnvironment::systemEnvironment();
    const auto dot = graphviz();
    if (!dot.isEmpty()) {
        result.insert("GRAPHVIZ_DOT", QDir::toNativeSeparators(dot));
        result.insert("PATH", QDir::toNativeSeparators(QFileInfo(dot).absolutePath()) + QDir::listSeparator() + result.value("PATH"));
    }
    return result;
}

void DiagramRuntime::ensureAvailable(bool requirePlantUml, bool requireGraphviz, QObject *context, const std::function<void(const QString &error)> &callback) {
#ifdef Q_OS_WIN
    RuntimeDownloader::instance().ensure(requirePlantUml, requireGraphviz, context, callback);
#else
    Q_UNUSED(requirePlantUml);
    Q_UNUSED(requireGraphviz);
    Q_UNUSED(context);
    callback({});
#endif
}
