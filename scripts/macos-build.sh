#!/usr/bin/env bash
set -euo pipefail

scriptDir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
projectDir="$(cd -- "${scriptDir}/.." && pwd)"
buildDir="${projectDir}/build-macos"
packageDir="${buildDir}/package"
version="${1:-1.0.0}"
arch="$(uname -m)"

if [[ -n "${Qt6_DIR:-}" ]]; then
    export PATH="${Qt6_DIR}/bin:${PATH}"
fi
command -v macdeployqt >/dev/null

cmake -S "$projectDir" -B "$buildDir" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DCMAKE_OSX_ARCHITECTURES="$arch" \
    -DQSNOTE_UNCOMPRESSED_RESOURCES=ON -DAPP_VERSION="$version"
cmake --build "$buildDir" --parallel --target qsnote qsnote_user_docs

# Always deploy into a fresh install tree; keep the build bundle reusable.
echo "==> Installing app bundle"
rm -rf "$packageDir"
cmake --install "$buildDir" --config Release --prefix "$packageDir"
cd "$packageDir"
# macdeployqt resolves @rpath deps only against the bundle's own rpaths, so
# stage VTextEdit into Frameworks before deploying Qt.
mkdir -p qsnote.app/Contents/Frameworks
cp -a lib/libVTextEdit*.dylib qsnote.app/Contents/Frameworks/
# Deploy plugins explicitly. macdeployqt's automatic plugin deployment picks up
# every installed plugin, including qtvirtualkeyboard's input context, whose
# @rpath frameworks it cannot resolve with Homebrew's per-module Qt prefixes.
qtPluginDir="$(qtpaths6 --query QT_INSTALL_PLUGINS 2>/dev/null || qtpaths --query QT_INSTALL_PLUGINS)"
echo "==> Staging Qt plugins from ${qtPluginDir}"
mkdir -p qsnote.app/Contents/PlugIns
for pluginGroup in platforms styles iconengines imageformats tls networkinformation; do
    if [[ -d "${qtPluginDir}/${pluginGroup}" ]]; then
        cp -RL "${qtPluginDir}/${pluginGroup}" qsnote.app/Contents/PlugIns/
    fi
done
# macOS uses Secure Transport natively; drop OpenSSL/cert-only TLS backends.
rm -f qsnote.app/Contents/PlugIns/tls/libqopensslbackend.dylib \
      qsnote.app/Contents/PlugIns/tls/libqcertonlybackend.dylib
test -f qsnote.app/Contents/PlugIns/platforms/libqcocoa.dylib
pluginArgs=()
while IFS= read -r -d '' plugin; do
    pluginArgs+=("-executable=${plugin}")
done < <(find qsnote.app/Contents/PlugIns -name '*.dylib' -print0)
# No -always-overwrite: the install tree is recreated above, and that flag makes
# macdeployqt wipe and re-copy every framework each time it meets one again
# (QtCore was copied 75 times, ~5200 copies in total), so deployment crawls.
echo "==> Deploying Qt frameworks with macdeployqt (silent for a couple of minutes)"
macdeployqt qsnote.app "-qmldir=${projectDir}/src/resources/reader" -no-plugins "${pluginArgs[@]}"
echo "==> Preparing $arch runtime"
du -sh qsnote.app
# Remove development resources and unused QML modules. Keep all Chromium locales,
# high-DPI assets, and the native macOS/Fusion/Basic QML controls used by the PDF viewer.
find qsnote.app/Contents/Frameworks/QtWebEngineCore.framework -type f -name qtwebengine_devtools_resources.pak -delete
find qsnote.app/Contents/Frameworks -type f -name '*.prl' -delete
find qsnote.app/Contents/Resources/qml -type f -name '*.qmltypes' -delete
for unusedQml in \
    QtQuick/Controls/Material \
    QtQuick/Controls/Imagine \
    QtQuick/Controls/Universal \
    QtQuick/Controls/Windows \
    QtQuick/Controls/iOS \
    QtQuick/Pdf/+Material \
    QtQuick/Pdf/+Universal \
    QtQuick/Dialogs \
    QtQuick/Particles \
    QtQuick/LocalStorage \
    QtQml/XmlListModel; do
    rm -rf "qsnote.app/Contents/Resources/qml/${unusedQml}"
done

echo "==> Pruning unreachable frameworks"
python3 - <<'PY'
import os, re, shutil, subprocess
from pathlib import Path

app = Path("qsnote.app/Contents")
frameworks = app / "Frameworks"

def is_macho(p: Path) -> bool:
    if not p.is_file() or p.is_symlink():
        return False
    out = subprocess.run(["file", "-b", str(p)], capture_output=True, text=True, check=True).stdout
    return "Mach-O" in out

def otool_deps(p: Path):
    out = subprocess.run(["otool", "-L", str(p)], capture_output=True, text=True, check=True).stdout
    deps = []
    for line in out.splitlines()[1:]:
        dep = line.strip().split(" (", 1)[0]
        if dep and not dep.startswith(("/System/Library/", "/usr/lib/")):
            deps.append(dep)
    return deps

def resolve_bundled(dep: str):
    m = re.search(r"([^/]+\.framework/.+)$", dep)
    if m:
        candidate = frameworks / m.group(1)
        if candidate.exists():
            return candidate.resolve(), m.group(1).split("/", 1)[0]
    base = os.path.basename(dep)
    candidate = frameworks / base
    if candidate.exists():
        return candidate.resolve(), base
    return None, None

roots = [
    app / "MacOS/qsnote",
    frameworks / "QtWebEngineCore.framework/Helpers/QtWebEngineProcess.app/Contents/MacOS/QtWebEngineProcess",
]
for directory in (app / "PlugIns", app / "Resources/qml"):
    if directory.is_dir():
        for p in directory.rglob("*"):
            if is_macho(p):
                roots.append(p.resolve())

visited_files = set()
keep_entries = set()
stack = [p.resolve() for p in roots if p.exists()]
while stack:
    cur = stack.pop()
    if cur in visited_files or not cur.is_file():
        continue
    visited_files.add(cur)
    try:
        rel = cur.relative_to(frameworks.resolve())
        keep_entries.add(rel.parts[0])
    except ValueError:
        pass
    for dep in otool_deps(cur):
        target, top = resolve_bundled(dep)
        if top:
            keep_entries.add(top)
        if target and target not in visited_files:
            stack.append(target)

for entry in sorted(frameworks.iterdir()):
    if entry.name not in keep_entries:
        print(f"Removing unused framework/library: {entry.name}")
        if entry.is_dir() and not entry.is_symlink():
            shutil.rmtree(entry)
        else:
            entry.unlink()
PY
echo "==> Rewriting bundled dependencies"
# macdeployqt only writes qt.conf when it deploys plugins itself.
cat > qsnote.app/Contents/Resources/qt.conf <<'EOF'
[Paths]
Plugins = PlugIns
QmlImports = Resources/qml
EOF

isMachO() { file -b "$1" | grep -q 'Mach-O'; }
binaryArchs() { lipo -archs "$1" | xargs; }
# Dependencies that are not part of the OS and must be bundled.
externalDeps() {
    local id
    id="$(otool -D "$1" | sed -n 2p)"
    otool -L "$1" | awk -v id="$id" 'NR > 1 && $1 != id && $1 ~ /^\// && $1 !~ /^\/(System\/Library|usr\/lib)\// { print $1 }'
}

# macdeployqt leaves helpers such as QtWebEngineProcess linked against absolute
# Homebrew paths; redirect every such dependency to the bundled copy.
while IFS= read -r -d '' binary; do
    isMachO "$binary" || continue
    # Qt's macOS SDK ships universal binaries, including the WebEngine helper.
    # Thin the staged copies before changing load commands and signing.
    if [[ "$(binaryArchs "$binary")" != "$arch" ]]; then
        lipo "$binary" -thin "$arch" -output "$binary.thin"
        mv -f "$binary.thin" "$binary"
    fi
    for dep in $(externalDeps "$binary"); do
        if [[ "$dep" == *.framework/* ]]; then
            target="$(sed -E 's|^.*/([^/]+\.framework/.*)$|\1|' <<<"$dep")"
        else
            target="$(basename "$dep")"
        fi
        test -e "qsnote.app/Contents/Frameworks/${target}" || { echo "Missing bundled dependency ${target} for ${binary}" >&2; exit 1; }
        # Existing rpaths of bundled binaries already point at Contents/Frameworks.
        install_name_tool -change "$dep" "@rpath/${target}" "$binary" 2>/dev/null
    done
done < <(find qsnote.app -type f -print0)

# Strip non-exported local symbols from project-built binaries before signing.
strip -x qsnote.app/Contents/MacOS/qsnote
while IFS= read -r -d '' lib; do
    strip -x "$lib"
done < <(find qsnote.app/Contents/Frameworks -maxdepth 1 -type f -name 'libVTextEdit*.dylib' -print0)

test -f qsnote.app/Contents/Resources/licenses/vtextedit/COPYING.LESSER
test -f qsnote.app/Contents/Resources/licenses/chmlib/COPYING
test -f qsnote.app/Contents/Resources/qml/QtQuick/Pdf/qmldir
test -d qsnote.app/Contents/Frameworks/QtWebEngineCore.framework
test -f qsnote.app/Contents/Frameworks/QtWebEngineCore.framework/Resources/qtwebengine_resources.pak
test -x qsnote.app/Contents/Frameworks/QtWebEngineCore.framework/Helpers/QtWebEngineProcess.app/Contents/MacOS/QtWebEngineProcess
test -x qsnote.app/Contents/MacOS/qsnote
test -f qsnote.app/Contents/Resources/qsnote.icns
test -f qsnote.app/Contents/Resources/docs/index.html

echo "==> Verifying bundle dependencies"
while IFS= read -r -d '' binary; do
    isMachO "$binary" || continue
    [[ "$(binaryArchs "$binary")" == "$arch" ]] || { echo "Wrong architecture: $binary" >&2; exit 1; }
    deps="$(externalDeps "$binary")"
    if [[ -n "$deps" ]]; then
        echo "Unbundled dependencies in ${binary}:" >&2
        echo "$deps" >&2
        exit 1
    fi
    for dep in $(otool -L "$binary" | awk 'NR > 1 && $1 ~ /^@rpath\// { print $1 }'); do
        test -e "qsnote.app/Contents/Frameworks/${dep#@rpath/}" || { echo "Unresolved ${dep} in ${binary}" >&2; exit 1; }
    done
done < <(find qsnote.app -type f -print0)

# install_name_tool invalidates code signatures; Apple Silicon refuses to run
# unsigned code, so re-sign the whole bundle ad hoc.
echo "==> Signing bundle"
codesign --force --deep --sign - qsnote.app
codesign --verify --deep --strict qsnote.app
du -sh qsnote.app

# Build the DMG with an Applications link so the app can be dragged to install.
echo "==> Creating DMG"
dmgRoot="${buildDir}/dmg-root"
dmgPath="${buildDir}/qsnote-macos-${arch}.dmg"
rm -rf "$dmgRoot" "$dmgPath"
mkdir -p "$dmgRoot"
cp -a qsnote.app "$dmgRoot/"
ln -s /Applications "$dmgRoot/Applications"
hdiutil create -volname "QSNote" -srcfolder "$dmgRoot" -fs HFS+ -ov -format ULMO "$dmgPath"
rm -rf "$dmgRoot"
hdiutil verify "$dmgPath"
echo "==> DMG: ${dmgPath}"
du -h "$dmgPath"
