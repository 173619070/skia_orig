$ErrorActionPreference = 'Stop'

$exampleRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcRoot = Join-Path $exampleRoot 'ported_skia'
$dstRoot = Join-Path $exampleRoot 'ported_skia_demo'
$compatRoot = Join-Path $dstRoot 'ported_skia'
$vcxproj = Join-Path $exampleRoot 'build\demo\PathMeshCopiedSkiaDemo.vcxproj'

if (Test-Path $dstRoot) {
    Remove-Item $dstRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $compatRoot -Force | Out-Null

function Copy-Tree([string]$relativePath) {
    $src = Join-Path $srcRoot $relativePath
    if (!(Test-Path $src)) {
        return
    }
    $dst = Join-Path $compatRoot $relativePath
    robocopy $src $dst /E /NFL /NDL /NJH /NJS /NC /NS | Out-Null
    if ($LASTEXITCODE -gt 7) {
        throw "robocopy failed for $relativePath with exit code $LASTEXITCODE"
    }
}

Copy-Tree 'include'
Copy-Tree 'modules\skcms'
Copy-Tree 'modules\svg\include'
Copy-Tree 'src'

$vcxprojText = Get-Content $vcxproj -Raw
$pattern = [regex]::Escape($srcRoot) + '\\[^"]+'
$compiledFiles = [regex]::Matches($vcxprojText, $pattern) |
    ForEach-Object { $_.Value } |
    Sort-Object -Unique

foreach ($absPath in $compiledFiles) {
    $relativePath = $absPath.Substring($srcRoot.Length + 1)
    $targetPath = Join-Path $compatRoot $relativePath
    $targetDir = Split-Path -Parent $targetPath
    if (!(Test-Path $targetDir)) {
        New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
    }
    Copy-Item $absPath $targetPath -Force
}

$usedDirs = $compiledFiles | ForEach-Object { Split-Path -Parent $_ } | Sort-Object -Unique
foreach ($dir in $usedDirs) {
    $relativeDir = $dir.Substring($srcRoot.Length + 1)
    $targetDir = Join-Path $compatRoot $relativeDir
    if (!(Test-Path $targetDir)) {
        New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
    }
    Get-ChildItem $dir -File | Where-Object {
        $_.Extension -in @('.h', '.hpp', '.inc', '.def')
    } | ForEach-Object {
        Copy-Item $_.FullName (Join-Path $targetDir $_.Name) -Force
    }
}

$svgParserSrc = Join-Path $srcRoot 'modules\svg\src\SkSVGAttributeParser.cpp'
if (Test-Path $svgParserSrc) {
    $svgParserDstDir = Join-Path $compatRoot 'modules\svg\src'
    if (!(Test-Path $svgParserDstDir)) {
        New-Item -ItemType Directory -Path $svgParserDstDir -Force | Out-Null
    }
    Copy-Item $svgParserSrc (Join-Path $svgParserDstDir 'SkSVGAttributeParser.cpp') -Force
}

$fileCount = (Get-ChildItem $dstRoot -Recurse -File | Measure-Object).Count
Write-Host "ported_skia_demo created at $dstRoot"
Write-Host "file_count=$fileCount"
