param(
    [string]$Version = '1.0.0'
)

$ErrorActionPreference = 'Stop'
$projectDir = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $projectDir 'build-windows'
$packageDir = Join-Path $buildDir 'package'

if ($env:Qt6_DIR) { $env:PATH = "$env:Qt6_DIR/bin;$env:PATH" }
$null = Get-Command windeployqt.exe -ErrorAction Stop
& "$PSScriptRoot/prepare-windows-runtime.ps1"

cmake -S $projectDir -B $buildDir -G 'Visual Studio 17 2022' -A x64 "-DAPP_VERSION=$Version"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
cmake --build $buildDir --config Release --parallel --target qsnote qsnote_user_docs
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

if (Test-Path $packageDir) { Remove-Item $packageDir -Recurse -Force }
cmake --install $buildDir --config Release --prefix $packageDir
if ($LASTEXITCODE -ne 0) { throw 'Install failed' }
$binDir = Join-Path $packageDir 'bin'
windeployqt --release --no-compiler-runtime --qmldir "$projectDir/src/resources/reader" "$binDir/qsnote.exe" "$binDir/VTextEdit.dll"
if ($LASTEXITCODE -ne 0) { throw 'Qt deployment failed' }

# The application loads its own embedded translators. Keep all Chromium locales.
Get-ChildItem "$binDir/translations" -File -Filter 'qt_*.qm' | Remove-Item
Get-ChildItem $binDir -Recurse -File -Filter '*.qmltypes' | Remove-Item
foreach ($item in 'resources/qtwebengine_devtools_resources.pak', 'qmltooling', 'QtQuick/tooling') {
    if (Test-Path "$binDir/$item") { Remove-Item "$binDir/$item" -Recurse -Force }
}

# DiagramRuntime uses dot -K<engine> and its registered plugins, not the
# standalone Graphviz utilities, Tcl bindings, SDK or example graphs.
$graphviz = Join-Path $binDir 'runtime/graphviz'
foreach ($item in 'include', 'lib', 'share/man', 'share/graphviz/graphs', 'share/graphviz/gvpr') {
    if (Test-Path "$graphviz/$item") { Remove-Item "$graphviz/$item" -Recurse -Force }
}
Get-ChildItem "$graphviz/bin" -File -Filter '*.exe' | Where-Object Name -ne 'dot.exe' | Remove-Item
Get-ChildItem "$graphviz/bin/*" -File -Include 'tcl*.dll', 'gdtclft.dll', 'gvpr.dll' | Remove-Item

foreach ($file in @(
    'qsnote.exe', 'VTextEdit.dll', 'Qt6Core.dll', 'Qt6WebEngineCore.dll',
    'msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'vcruntime140.dll', 'vcruntime140_1.dll',
    'QtWebEngineProcess.exe', 'platforms/qwindows.dll',
    'resources/icudtl.dat', 'resources/qtwebengine_resources.pak',
    'resources/qtwebengine_resources_100p.pak', 'resources/qtwebengine_resources_200p.pak',
    'translations/qtwebengine_locales/en-US.pak', 'translations/qtwebengine_locales/zh-CN.pak',
    'runtime/plantuml/plantuml.jar', 'runtime/graphviz/bin/dot.exe',
    'runtime/graphviz/COPYING', 'runtime/plantuml/LICENSE.txt',
    'Qt6Pdf.dll', 'Qt6PdfQuick.dll', 'licenses/chmlib/COPYING',
    'runtime/manifest.json', 'licenses/vtextedit/COPYING.LESSER',
    'docs/index.html'
)) {
    if (!(Test-Path "$binDir/$file")) { throw "Missing package file: $file" }
}

Copy-Item "$projectDir/docs/dev/build-and-install.md" "$binDir/BUILD.md"
$base = "$buildDir/qsnote-$Version-windows-x64"
$sevenZip = (Get-Command 7z.exe -ErrorAction SilentlyContinue).Source
if (!$sevenZip) { $sevenZip = "$env:ProgramFiles/7-Zip/7z.exe" }
if (!(Test-Path $sevenZip)) {
    Write-Warning '7-Zip unavailable. Building the standard ZIP only.'
    Compress-Archive -Path "$binDir/*" -DestinationPath "$base.zip" -Force
    return
}
Push-Location $binDir
try {
    foreach ($format in 'zip', '7z') {
        $archive = "$base.$format"
        if (Test-Path $archive) { Remove-Item -LiteralPath $archive }
        [string[]]$options = if ($format -eq 'zip') { '-mm=Deflate' } else {
            '-ms=on', '-md=128m', '-mfb=128', '-mmt=2', '-mqs=on'
        }
        & $sevenZip a "-t$format" -mx=9 @options -bso0 $archive '*'
        if ($LASTEXITCODE -ne 0) { throw "Failed to compress $archive" }
        & $sevenZip t -bso0 $archive
        if ($LASTEXITCODE -ne 0) { throw "Archive check failed: $archive" }
        Write-Output "$archive $((Get-Item $archive).Length) bytes"
    }
} finally {
    Pop-Location
}
