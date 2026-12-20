param(
    [string]$Version = '1.0.0'
)

$ErrorActionPreference = 'Stop'
$projectDir = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $projectDir 'build-windows'
$packageDir = Join-Path $buildDir 'package'

if ($env:Qt6_DIR) { $env:PATH = "$env:Qt6_DIR/bin;$env:PATH" }
$null = Get-Command windeployqt.exe -ErrorAction Stop

# Prepare PlantUML + Graphviz only for build-time offline docs rendering;
# the Windows release package downloads them on demand on first use.
$buildRuntimeDir = Join-Path $projectDir 'build-runtime/windows'
& "$PSScriptRoot/prepare-windows-runtime.ps1" -OutputDir $buildRuntimeDir
$env:QSNOTE_DIAGRAM_RUNTIME_DIR = $buildRuntimeDir

cmake -S $projectDir -B $buildDir -G 'Visual Studio 17 2022' -A x64 `
    -DQSNOTE_UNCOMPRESSED_RESOURCES=ON "-DAPP_VERSION=$Version"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
cmake --build $buildDir --config Release --parallel --target qsnote qsnote_user_docs
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }

if (Test-Path $packageDir) { Remove-Item $packageDir -Recurse -Force }
cmake --install $buildDir --config Release --prefix $packageDir
if ($LASTEXITCODE -ne 0) { throw 'Install failed' }
$binDir = Join-Path $packageDir 'bin'
windeployqt --release --no-compiler-runtime --no-opengl-sw --qmldir "$projectDir/src/resources/reader" "$binDir/qsnote.exe" "$binDir/VTextEdit.dll"
if ($LASTEXITCODE -ne 0) { throw 'Qt deployment failed' }

# The application loads its own embedded translators. Keep all Chromium locales
# and d3dcompiler_47.dll; prune development artifacts and unused plugins/QML modules.
Get-ChildItem "$binDir/translations" -File -Filter 'qt_*.qm' | Remove-Item
Get-ChildItem $binDir -Recurse -File -Filter '*.qmltypes' | Remove-Item
foreach ($item in @(
    'resources/qtwebengine_devtools_resources.pak',
    'qmltooling', 'QtQuick/tooling',
    'QtQuick/Controls/Material', 'QtQuick/Controls/Imagine', 'QtQuick/Controls/Universal',
    'QtQuick/Pdf/+Material', 'QtQuick/Pdf/+Universal',
    'QtQuick/Dialogs', 'QtQuick/Particles', 'QtQuick/LocalStorage',
    'QtQml/XmlListModel',
    'sqldrivers', 'position',
    'tls/qopensslbackend.dll', 'tls/qcertonlybackend.dll'
)) {
    if (Test-Path "$binDir/$item") { Remove-Item "$binDir/$item" -Recurse -Force }
}

# Remove unreachable root DLLs (keeping dynamically loaded d3dcompiler_47.dll).
$dumpbin = (Get-Command dumpbin.exe -ErrorAction SilentlyContinue).Source
if ($dumpbin) {
    $rootDlls = @{}
    Get-ChildItem $binDir -File -Filter '*.dll' | ForEach-Object { $rootDlls[$_.Name.ToLowerInvariant()] = $_.FullName }
    $keep = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    $null = $keep.Add('d3dcompiler_47.dll')
    $queue = [System.Collections.Generic.Queue[string]]::new()
    foreach ($entry in @("$binDir/qsnote.exe", "$binDir/QtWebEngineProcess.exe", "$binDir/VTextEdit.dll")) {
        if (Test-Path $entry) { $queue.Enqueue($entry) }
    }
    Get-ChildItem $binDir -Recurse -File -Filter '*.dll' | Where-Object { $_.DirectoryName -ne $binDir } | ForEach-Object {
        $queue.Enqueue($_.FullName)
    }
    $visited = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    while ($queue.Count -gt 0) {
        $current = $queue.Dequeue()
        if (!$visited.Add($current)) { continue }
        $output = & $dumpbin /nologo /dependents $current 2>$null
        foreach ($line in $output) {
            if ($line -match '^\s+([^\s]+\.dll)\s*$') {
                $dep = $Matches[1].ToLowerInvariant()
                if ($rootDlls.ContainsKey($dep) -and $keep.Add($dep)) {
                    $queue.Enqueue($rootDlls[$dep])
                }
            }
        }
    }
    foreach ($name in $rootDlls.Keys) {
        if (!$keep.Contains($name) -and $name -ne 'vtextedit.dll') {
            Write-Output "Removing unused DLL: $name"
            Remove-Item -LiteralPath $rootDlls[$name] -Force
        }
    }
} else {
    foreach ($dll in @(
        'Qt6Sql.dll', 'Qt6QuickDialogs2.dll', 'Qt6QuickDialogs2QuickImpl.dll',
        'Qt6QuickDialogs2Utils.dll', 'Qt6QuickParticles.dll',
        'Qt6QmlLocalStorage.dll', 'Qt6QmlXmlListModel.dll',
        'concrt140.dll', 'msvcp140_atomic_wait.dll', 'msvcp140_codecvt_ids.dll'
    )) {
        if (Test-Path "$binDir/$dll") { Remove-Item "$binDir/$dll" -Force }
    }
}

if (Test-Path "$binDir/runtime") { throw 'Unexpected bundled runtime directory in Windows package' }
if (Test-Path "$binDir/opengl32sw.dll") { throw 'Unexpected opengl32sw.dll in Windows package' }

foreach ($file in @(
    'qsnote.exe', 'VTextEdit.dll', 'Qt6Core.dll', 'Qt6WebEngineCore.dll',
    'd3dcompiler_47.dll',
    'msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'vcruntime140.dll', 'vcruntime140_1.dll',
    'QtWebEngineProcess.exe', 'platforms/qwindows.dll', 'tls/qschannelbackend.dll',
    'resources/icudtl.dat', 'resources/qtwebengine_resources.pak',
    'resources/qtwebengine_resources_100p.pak', 'resources/qtwebengine_resources_200p.pak',
    'translations/qtwebengine_locales/en-US.pak', 'translations/qtwebengine_locales/zh-CN.pak',
    'Qt6Pdf.dll', 'Qt6PdfQuick.dll', 'licenses/chmlib/COPYING',
    'licenses/vtextedit/COPYING.LESSER',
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
            '-ms=on', '-md=128m', '-mfb=273', '-mmt=2', '-mqs=on'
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
