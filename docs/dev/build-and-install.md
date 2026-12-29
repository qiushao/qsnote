# 源码编译、翻译与打包安装

[开发文档](./README.md) · [总体架构设计](./architecture.md)

本文档介绍 QSNote 在 Linux、macOS 与 Windows 平台上的环境准备、源码编译、翻译维护、代码静态检查、本地打包以及 GitHub Actions 自动化发布流程。

---

## 1. 环境与通用依赖

- **CMake**：3.18+
- **编译器**：支持 C11 / C++17（macOS 另需 Objective-C++）
- **Qt 6 组件**：`Core`、`Core5Compat`、`Gui`、`Widgets`、`Svg`、`Network`、`Xml`、`Concurrent`、`QuickWidgets`、`Pdf`、`LinguistTools`
- **代码静态检查**：Linux 平台默认开启 `clang-tidy`（将告警视为错误）
- **离线构建**：`third_party/` 已直接包含 VTextEdit（含 cmark、hunspell、sonnet、syntax-highlighting、katevi）、Tree-sitter（运行库及 8 语言解析器）、miniz 3.1.2、CHMLib、SingleApplication 与 VNote Web 运行库，配置和编译本身**无需联网或初始化 Git 子模块**。
- **离线文档生成**：构建阶段调用系统 `Python 3`（仅使用标准库，无需额外 pip 依赖）运行 `scripts/build-user-docs.py`，将 `docs/user/` 与 `docs/assets/` 编译为离线静态 HTML 使用文档并随三端安装包一并分发。

---

## 2. Linux 编译与打包

### 2.1 安装依赖（Ubuntu / Debian）

```bash
sudo apt install build-essential cmake \
  qt6-base-dev qt6-tools-dev qt6-tools-dev-tools \
  qt6-l10n-tools qt6-svg-dev qt6-5compat-dev qt6-pdf-dev \
  qt6-declarative-dev qml6-module-qtquick-pdf qml6-module-qtqml-workerscript \
  qml6-module-qtquick-layouts \
  libgl1-mesa-dev clang-tidy dpkg-dev plantuml graphviz default-jre-headless
```

### 2.2 配置、编译与运行

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
./build/src/qsnote
```

### 2.3 安装到本地系统

```bash
# 安装到默认前缀 /usr/local
sudo cmake --install build

# 或安装到用户目录
cmake --install build --prefix "$HOME/.local"
```

安装步骤会自动部署 `.desktop` 文件与图标，并在系统提供 `gtk-update-icon-cache` 时刷新图标缓存。升级图标后请重启 QSNote（如桌面缓存未刷新可重新登录会话）。

### 2.4 Release 构建与 DEB 打包

```bash
./scripts/linux-build.sh [版本号]
```

- 优先使用传入的版本号；未传入时通过 `git describe --tags --abbrev=0` 读取最近标签并去掉 `v`/`V` 前缀，无标签时回退为 `1.0.0`。
- 产物位于 `build/qsnote_<版本号>_<架构>.deb`，由 CPack 自动分析 Qt 共享库依赖并声明 `plantuml`、`graphviz`、`default-jre-headless` 及 Qt Quick PDF QML 模块依赖。
- 安装本地 DEB 包请使用 `apt`（不要仅用 `dpkg -i`）以自动补齐依赖：
  ```bash
  sudo apt install ./qsnote_1.0.0_amd64.deb
  ```

### 2.5 Arch Linux 与 AUR 打包

在 Arch Linux x86_64 上安装 `base-devel`，用普通用户从仓库根目录执行以下命令。`makepkg` 会按 `packaging/aur/PKGBUILD` 中的版本号下载稳定版源码、校验 SHA-256、编译并安装。

```bash
sudo pacman -Syu --needed base-devel
cd packaging/aur
makepkg -si
```

Arch 把 Qt PDF 和 Qt Quick PDF 放在 [`qt6-webengine` 软件包](https://archlinux.org/packages/extra/x86_64/qt6-webengine/files/) 中，因此安装 QSNote 会一并安装该包。QSNote 本身不链接 Qt WebEngine 或 WebChannel。构建时会生成离线文档，并通过 `scripts/check-package.py` 在无显示器环境下测试公式与图表渲染。

安装 Git 和上述构建依赖后，可在仓库根目录运行 `./scripts/archlinux-build.sh` 编译当前 Git 提交，产物在 `build-archlinux/`。发布时在对应提交上运行 `./scripts/archlinux-build.sh V2.0.1`（替换为已推送的实际标签），脚本会校验 GitHub 源码归档的提交号，同时生成 `.pkg.tar.zst` 安装包和 `.src.tar.gz` 源包。

向 AUR 提交时，解压对应版本的 `.src.tar.gz`，核对其中的 `PKGBUILD` 和 `.SRCINFO` 后，在独立的 AUR Git 仓库中按 [AUR 提交指南](https://wiki.archlinux.org/title/AUR_submission_guidelines) 发布。将 `PKGBUILD` 同步回本仓库的 `packaging/aur/` 后，在该目录执行 `makepkg --printsrcinfo > .SRCINFO`，避免把源包中的生成时间写入版本库。CI 不会自动推送到 AUR。

### 2.6 Fedora 编译与 RPM 打包

在 Fedora 45 x86_64 上安装构建依赖，从仓库根目录运行打包脚本。

```bash
sudo dnf install git-core gcc-c++ cmake make rpm-build python3-pillow \
  qt6-qtbase-devel qt6-qt5compat-devel \
  qt6-qtdeclarative-devel qt6-qtpdf-devel qt6-qtsvg-devel qt6-qttools-devel \
  qt6-qttranslations plantuml graphviz java-headless dejavu-sans-fonts
./scripts/linux-build.sh 2.0.1 RPM
sudo dnf install ./build-fedora/qsnote-2.0.1-1.fc45.x86_64.rpm
```

脚本的第二个参数默认为 `DEB`。指定 `RPM` 时使用独立目录 `build-fedora/`，关闭本次构建的 clang-tidy 检查，由 CPack 和 rpmbuild 生成安装包。Fedora 的 `qt6-qtpdf` 提供 Qt PDF 和 Qt Quick PDF，无需安装 Qt WebEngine。

Fedora 官方容器默认只安装英文翻译。若在容器内构建，请在安装依赖前执行以下命令，确保 Qt 中文翻译文件 `qtbase_zh_CN.qm` 可用。

```bash
echo '%_install_langs en_US:zh_CN' > /etc/rpm/macros.image-language-conf
```

### 2.7 Linux x86_64 AppImage 打包

在 Ubuntu 24.04 x86_64 上按第 2.1 节准备依赖。AppImage 复用 DEB 中的程序、离线文档、桌面入口、图标和许可证。已有 DEB 时可跳过第二条命令。

```bash
sudo apt install curl desktop-file-utils qt6-wayland qml6-module-qt-labs-animation
./scripts/linux-build.sh 2.0.1
./scripts/appimage-build.sh build/qsnote_2.0.1_amd64.deb
```

脚本从 GitHub 下载固定版本的 linuxdeploy、Qt 插件和 AppImage 运行时，校验 SHA-256 后打包。它会扫描 `src/resources/reader` 下的 QML 导入，检查 PDF 阅读器依赖，并在无 FUSE 挂载的情况下运行离线渲染测试。通过后在 DEB 同目录生成 `qsnote-2.0.1-x86_64.AppImage`。运行时仍依赖宿主系统的 glibc 和图形库，旧版发行版需单独验证。

---

## 3. macOS 编译与 DMG 打包

### 3.1 源码编译与运行

```bash
brew install cmake qt plantuml graphviz
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix qt)" -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
open build/src/qsnote.app
```

### 3.2 一键打包 DMG

确保 Qt 的 `bin` 目录在 `PATH` 中，或指定 `Qt6_DIR`：

```bash
export Qt6_DIR="$(brew --prefix qt)"
./scripts/macos-build.sh 1.2.3
```

- 脚本在独立目录 `build-macos/` 中构建（启用 `-DQSNOTE_UNCOMPRESSED_RESOURCES=ON` 以提升外层 LZMA 压缩率），生成 `qsnote.icns` 图标，通过 `macdeployqt` 收集 Qt、QML PDF 与 VTextEdit 动态库，并附带第三方许可证文件。
- 签名前，移除未使用的 QML 模块和无引用 Framework，用 `lipo` 将包内的通用二进制文件裁剪到目标架构，对自编二进制执行 `strip -x`，检查架构与动态库依赖并完成本地签名后，以 HFS+ + ULMO（LZMA）压缩生成 `build-macos/qsnote-macos-x86_64.dmg`（Intel）或 `build-macos/qsnote-macos-arm64.dmg`（Apple Silicon）。macOS 包目前未进行 Apple 签名或公证。

### 3.3 Homebrew Cask 分发

仓库中的 `Casks/qsnote.rb` 会按本机架构拉取最新 Release 的 Intel / ARM64 DMG（支持 macOS 12+），并自动通过 Homebrew 安装 `plantuml`、`graphviz` 及其 Java 依赖：

```bash
brew tap qiushao/qsnote https://github.com/qiushao/qsnote.git
brew install --cask qiushao/qsnote/qsnote
# 更新：
brew upgrade --cask --greedy qiushao/qsnote/qsnote
```

如果直接手动拖拽 DMG 安装，可自行执行 `brew install plantuml graphviz`；从 Finder 启动时应用会自动查找 `/opt/homebrew/bin` 与 `/usr/local/bin`。

---

## 4. Windows 编译与打包

### 4.1 环境要求

安装 CMake、Visual Studio 2022 C++ 工具链及 Qt 6 MSVC 套件。通过 Qt MaintenanceTool 为同一 Qt 版本与 MSVC 架构补装以下附加组件（仅装基础桌面套件不足以编译）：

- `Qt PDF`
- `Qt 5 Compatibility Module`

### 4.2 编译与运行

在 PowerShell 中执行（将 `Qt6_DIR` 替换为实际 Qt 安装路径）：

```powershell
$env:Qt6_DIR = "C:/Qt/6.8.3/msvc2022_64"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
& "$env:Qt6_DIR/bin/windeployqt.exe" --no-opengl-sw --qmldir src/resources/reader build/src/Release/qsnote.exe
./build/src/Release/qsnote.exe
```

- Windows 安装包不再内置 PlantUML 与 Graphviz：首次渲染 PlantUML 或 Graphviz (`sfdp`) 图表时，应用会弹窗提示按需下载并进行 SHA-256 校验，缓存到本地应用数据目录后永久离线可用（也可使用系统 `PATH` 或 `Program Files\Graphviz` 已安装的版本；Java 仍由应用从 `PATH` 或 `JAVA_HOME/bin` 查找）。
- `scripts/prepare-windows-runtime.ps1` 仍保留用于打包构建期渲染离线用户文档中的 PlantUML 示例图（通过环境变量 `QSNOTE_DIAGRAM_RUNTIME_DIR` 指定，不打入最终安装包）。
- 若使用 Ninja，请在 MSVC Developer PowerShell 中配置构建，或在 CLion 中选择 Visual Studio 工具链。

### 4.3 一键打包 Windows x64

安装 .NET SDK，并在 PowerShell 中安装 WiX 5 和 Pillow（用于生成安装图标）。首次安装后若找不到 `wix.exe`，请重新打开 PowerShell。

```powershell
dotnet tool install --global wix --version 5.0.2
python -m pip install pillow
```

使用三段数字版本号打包，例如 `1.2.3`。

```powershell
$env:Qt6_DIR = "C:/Qt/6.8.3/msvc2022_64"
./scripts/windows-build.ps1 -Version 1.2.3
```

脚本在 `build-windows/` 生成两个文件。

- `qsnote-1.2.3-windows-x64.msi` 安装到 `Program Files\QSNote`，为所有用户添加开始菜单快捷方式。首次安装时默认勾选 `.md` 文件关联，升级时沿用上次选择。静默安装时可在 `msiexec /i` 命令中指定 `ASSOCIATE_MD=1` 启用关联，或指定 `ASSOCIATE_MD=0` 跳过。卸载时会清除 MSI 注册的关联。
- `qsnote-1.2.3-windows-x64.zip` 为便携包，完整解压后即可运行。

两个包共用同一个发布目录，包含主程序、VTextEdit、Qt 和 Qt PDF、离线文档和第三方许可证。CMake 从 Visual Studio 的可再发行目录安装 x64 CRT DLL 到主程序旁，无需另行运行 `vc_redist.x64.exe`。打包脚本会剔除 `opengl32sw.dll` 及未使用的 QML 模块、插件和无引用 DLL，保留 `d3dcompiler_47.dll`。本地部署的 DLL 随应用更新，制作发布包前应更新 Visual Studio 工具链。

---

## 5. 开发配置、翻译维护与静态检查

### 5.1 常用 CMake 选项

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `APP_VERSION` | 自动读取 Git 标签 | 覆盖 `qsnote --version` 与安装包版本号（如 `-DAPP_VERSION=1.2.3`） |
| `QSNOTE_CLANG_TIDY_ENABLE` | `ON`（仅 Linux） | 传入 `-DQSNOTE_CLANG_TIDY_ENABLE=OFF` 可临时关闭静态检查 |
| `CMAKE_PREFIX_PATH` | 空 | 指定非系统安装的 Qt 6 安装前缀 |
| `BUILD_TESTING` | 关闭 | 开启后需 Qt Test，显式构建 `test_epub`、`test_livepreview` 和 `test_sitepublisher` |
| `QSNOTE_UNCOMPRESSED_RESOURCES` | `OFF` | 开启后关闭 Qt RCC 内置逐文件压缩，提升外层 LZMA/Deflate 打包压缩率 |

CLion 可直接打开仓库根目录 `CMakeLists.txt` 并选择对应 Qt 6 工具链。

### 5.2 代码风格与 `.clang-tidy`

- 统一使用 4 空格缩进（禁止 Tab）、附着大括号、无固定列宽限制。
- 类名与对应文件使用 `PascalCase`，函数与局部变量使用 `camelCase`，私有/保护成员变量带尾下划线（如 `store_`）。
- Linux 下默认对 `src/` 启用 `.clang-tidy` 并将告警视为错误；`third_party/` 已显式清空 `CMAKE_CXX_CLANG_TIDY` 不受规则影响。

### 5.3 国际化与翻译更新

源码中的界面文案以简体中文为准，英文翻译位于 `src/translations/qsnote_en_US.ts`。修改或新增界面文字后执行：

```bash
lupdate src/ui src/core -no-obsolete -locations relative -ts src/translations/qsnote_en_US.ts
```

补齐译文后重新编译即可：CMake 会调用 Qt LinguistTools 编译 `.qm` 并连同 Qt 中文、VTextEdit 中文翻译一起编译进内嵌 QRC 资源，无需随包单独分发翻译文件。

### 5.4 EPUB、即写即看和 Qt 接口检查

主程序与 VTextEdit 只使用 Qt 公开接口。Linux 下从仓库根目录执行以下检查。即写即看基准使用 Noto Sans CJK SC 12 pt，安装该字体可复现相同条件。CHM 用例需要 `chmcmd`，缺少编译器时该例跳过。

```bash
cmake -S . -B build-check -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-check --parallel 4 --target qsnote qsnote_user_docs test_epub test_livepreview test_sitepublisher
build-check/src/test_sitepublisher
python3 tests/check-epub.py build-check/src/test_epub
QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=1 QT_FONT_DPI=96 build-check/src/test_livepreview
cmake --install build-check --prefix "$PWD/build-check/stage/usr"
./scripts/check-qt-public.sh build-check/stage/usr

cmake -S third_party/vtextedit -B build-vte -DQT_DEFAULT_MAJOR_VERSION=6 -DCMAKE_BUILD_TYPE=Release
cmake --build build-vte --parallel 4
(cd build-vte && ctest -N && QT_QPA_PLATFORM=offscreen ctest --output-on-failure)
```

`check-qt-public.sh` 复查源码和 CMake，并用 `nm -DCu` 检查安装目录的 `bin/qsnote` 和实际的 `libVTextEdit.so.*`。缺少产物、工具失败或命中 Qt 私有导入都会使检查失败。Arch 的 `qt6-base` 自带私有头，仍需执行这两类检查。

EPUB 往返、即写即看和离线渲染已在 x86_64 的 Linux Mint 22.2 / Qt 6.4.2（DEB）、Fedora 45 / Qt 6.11.2（RPM）及 Arch Linux / Qt 6.12.1（普通分支包）上通过验证。旧版系统的 Qt 公开符号和 glibc 兼容性需单独验证。

---

## 6. GitHub Actions 与版本发布

`.github/workflows/` 提供五套独立工作流（`ubuntu-24.04.yml`、`fedora-45.yml`、`archlinux-rolling.yml`、`macos-15.yml`、`windows-2022.yml`），复用上述本地打包脚本：

- **构建矩阵**：Ubuntu 24.04 使用系统 Qt 包构建 DEB 和 AppImage；RPM 在 Fedora 45 容器中构建，验证依赖、安装、离线渲染与卸载；Arch Linux 在 `archlinux:base-devel` 容器中用 `makepkg` 构建并安装测试；macOS 使用 `macos-15-intel` + `macos-15`（ARM64）并安装 Qt 6.4.2 附加组件；Windows 使用 `windows-2022` 与 Qt 6.4.2 MSVC。
- **触发策略**：推送或 PR 到 `master` / `main` 时自动构建、校验产物并上传 Actions Artifact；仅修改 `docs/**` 或根目录 Markdown 文件时跳过构建。
- **发布版本**：提交并推送代码后，推送 `V*` / `v*` 标签触发 Release 发布：
  ```bash
  git tag V1.2.3
  git push origin V1.2.3
  ```
  各工作流校验通过后会将产物附加到对应的 GitHub Release，包括 `.deb`、Linux x86_64 `.AppImage`、Fedora x86_64 `.rpm`、Arch x86_64 `.pkg.tar.zst` 和 AUR `.src.tar.gz`、Intel/ARM64 `.dmg` 与 Windows x64 `.msi` 和 `.zip`。

Windows 与 macOS 发布包保留高分屏资源、Windows `d3dcompiler_47.dll` 和 PDF 阅读器所需的 QML 组件，省去 QML 类型描述和未使用的样式、插件。离线用户文档中的图片在构建期无损转换为 WebP。调试时使用开发环境中的完整 Qt。Windows 工作流分别解压 ZIP 和安装 MSI，测试完成后卸载 MSI。macOS 工作流只读挂载 DMG。两个工作流均调用 `scripts/check-package.py` 检查 miniz 许可证、主程序和 VTextEdit 的导入符号，并运行包内程序验证离线图表与公式。Windows 使用 MSVC 的 `dumpbin.exe /imports`，macOS 使用 `nm -u`。
