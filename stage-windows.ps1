# Select the Windows Qt 6.5.2 runtime for this application from a windeployqt staging tree.
param(
    [string]$Program = 'build/RiwoDrop.exe',
    [string]$Runtime = 'build/runtime',
    [string]$Output = 'dist'
)
$ErrorActionPreference = 'Stop'
$binary = (Resolve-Path -LiteralPath $Program).Path
$runtimeRoot = (Resolve-Path -LiteralPath $Runtime).Path
if (Test-Path -LiteralPath $Output) { throw 'Choose a new output directory.' }
$dest = (New-Item -ItemType Directory -Path $Output).FullName
Copy-Item -LiteralPath $binary -Destination $dest
$programDir = Split-Path -Parent $binary
foreach ($module in 'core','system','crypto','http','websocket') {
    Copy-Item -LiteralPath (Join-Path $programDir "riwo.$module.dll") -Destination $dest
}
foreach ($name in 'libssl-3-x64.dll','libcrypto-3-x64.dll','nghttp2.dll') {
    Copy-Item -LiteralPath (Join-Path $programDir $name) -Destination $dest
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'licenses') -Destination $dest -Recurse

# windeployqt may copy optional modules that have different license terms.
$modules = @(
    'Core','Gui','Network','OpenGL','WebSockets','Svg','Widgets','Multimedia','MultimediaQuick',
    'Qml','QmlModels','QmlWorkerScript','Quick','QuickControls2','QuickControls2Impl',
    'QuickTemplates2','QuickLayouts','QuickDialogs2','QuickDialogs2QuickImpl',
    'QuickDialogs2Utils','QuickShapes','QuickEffects'
)
foreach ($module in $modules) {
    Copy-Item -LiteralPath (Join-Path $runtimeRoot "Qt6$module.dll") -Destination $dest
}
Get-ChildItem -LiteralPath $runtimeRoot -File |
    Where-Object { $_.Name -match '^(msvcp|vcruntime|vccorlib|concrt)140[^\\]*\.dll$' } |
    Copy-Item -Destination $dest

function Copy-RuntimeFiles([string]$Subfolder, [string[]]$Names) {
    $from = Join-Path $runtimeRoot $Subfolder
    $to = New-Item -ItemType Directory -Path (Join-Path $dest $Subfolder) -Force
    foreach ($name in $Names) {
        Copy-Item -LiteralPath (Join-Path $from $name) -Destination $to.FullName
    }
}

Copy-RuntimeFiles 'platforms' @('qwindows.dll')
Copy-RuntimeFiles 'imageformats' @('qgif.dll','qico.dll','qjpeg.dll','qsvg.dll')
Copy-RuntimeFiles 'multimedia' @('windowsmediaplugin.dll')
Copy-RuntimeFiles 'qml/QtMultimedia' @('qmldir','plugins.qmltypes','Video.qml','quickmultimediaplugin.dll')
Copy-RuntimeFiles 'iconengines' @('qsvgicon.dll')
Copy-RuntimeFiles 'networkinformation' @('qnetworklistmanager.dll')
Copy-RuntimeFiles 'tls' @('qcertonlybackend.dll','qschannelbackend.dll','qopensslbackend.dll')
Copy-RuntimeFiles 'translations' @('qt_zh_CN.qm','qt_zh_TW.qm','qt_ru.qm','qt_ko.qm','qt_ja.qm',
    'qt_de.qm','qt_es.qm','qt_fr.qm','qt_it.qm','qt_pt_BR.qm','qt_tr.qm')
foreach ($path in 'qml/QtQml','qml/QtQuick','qml/QtQuick/Controls') {
    $files = Get-ChildItem -LiteralPath (Join-Path $runtimeRoot $path) -File
    Copy-RuntimeFiles $path $files.Name
}
foreach ($path in @(
    'QtQml/Base','QtQml/Models','QtQml/WorkerScript','QtQuick/Controls/Basic',
    'QtQuick/Controls/impl','QtQuick/Layouts','QtQuick/Dialogs','QtQuick/Effects',
    'QtQuick/Shapes','QtQuick/Templates','QtQuick/Window'
)) {
    Copy-Item -LiteralPath (Join-Path $runtimeRoot "qml/$path") -Destination (Join-Path $dest "qml/$path") -Recurse
}
