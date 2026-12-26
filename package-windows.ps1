# Keep the portable application together when users extract the ZIP in place.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$name = 'RiwoDrop-Windows-x64'
$dist = Join-Path $PSScriptRoot 'dist'
if (!(Test-Path -LiteralPath "$dist/RiwoDrop.exe" -PathType Leaf)) {
    throw 'Run stage-windows.ps1 to prepare dist/RiwoDrop.exe first.'
}

$archive = Join-Path $PSScriptRoot "$name.zip"
$temp = Join-Path $PSScriptRoot ([IO.Path]::GetRandomFileName())
$zip = [IO.Compression.ZipFile]::Open($temp, [IO.Compression.ZipArchiveMode]::Create)
try {
    try {
        [void]$zip.CreateEntry("$name/")
        foreach ($file in Get-ChildItem -LiteralPath $dist -File -Recurse -Force) {
            $path = $file.FullName.Substring($dist.Length + 1).Replace('\', '/')
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $file.FullName, "$name/$path")
        }
    } finally {
        $zip.Dispose()
    }
    Move-Item -LiteralPath $temp -Destination $archive -Force
} finally {
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
}
