param(
    [Parameter(Mandatory = $true)]
    [string]$RepoRoot,

    [Parameter(Mandatory = $true)]
    [string]$PortedRoot,

    [Parameter(Mandatory = $true)]
    [string]$OutputJson,

    [Parameter(Mandatory = $true)]
    [string]$SummaryPath
)

$ErrorActionPreference = 'Stop'

function Escape-MarkdownCell {
    param([string]$Text)

    if ([string]::IsNullOrWhiteSpace($Text)) {
        return '-'
    }

    return ($Text -replace '\|', '\\|' -replace "(`r`n|`n|`r)", '<br>')
}

$previousDifferent = $null
$previousIdentical = $null
if (Test-Path $OutputJson) {
    try {
        $previous = Get-Content -Raw -Path $OutputJson | ConvertFrom-Json
        $previousDifferent = @($previous.different).Count
        $previousIdentical = @($previous.identical).Count
    } catch {
        $previousDifferent = $null
        $previousIdentical = $null
    }
}

$compareScript = Join-Path $PSScriptRoot 'RunPortedSkiaCompare.ps1'
& $compareScript -RepoRoot $RepoRoot -PortedRoot $PortedRoot -OutputJson $OutputJson

$result = Get-Content -Raw -Path $OutputJson | ConvertFrom-Json
$identical = @($result.identical)
$different = @($result.different)
$differentDetails = @($result.different_details)
$missingOriginal = @($result.missing_original)
$missingOriginalDetails = @($result.missing_original_details)

$differentDetailByFile = @{}
foreach ($detail in $differentDetails) {
    if ($null -ne $detail -and -not [string]::IsNullOrWhiteSpace([string]$detail.file)) {
        $differentDetailByFile[[string]$detail.file] = [string]$detail.summary
    }
}

$missingOriginalDetailByFile = @{}
foreach ($detail in $missingOriginalDetails) {
    if ($null -ne $detail -and -not [string]::IsNullOrWhiteSpace([string]$detail.file)) {
        $missingOriginalDetailByFile[[string]$detail.file] = [string]$detail.summary
    }
}

$trackedFiles = @(
    'src/gpu/ganesh/tessellate/PathTessellator.h',
    'src/gpu/ganesh/tessellate/StrokeTessellator.h',
    'src/gpu/ganesh/GrMeshDrawTarget.cpp',
    'src/gpu/ganesh/GrOpFlushState.h',
    'src/gpu/ganesh/ops/PathTessellateOp.cpp',
    'src/gpu/ganesh/ops/PathInnerTriangulateOp.cpp',
    'src/gpu/ganesh/ops/PathStencilCoverOp.cpp',
    'src/gpu/ganesh/ops/StrokeTessellateOp.cpp'
)

$summaryLines = New-Object System.Collections.Generic.List[string]
$summaryLines.Add('# Phase 11 Regression Summary')
$summaryLines.Add('')
$summaryLines.Add("| Metric | Value |")
$summaryLines.Add("| --- | --- |")
$summaryLines.Add("| compared | $(@($result.compared)[0]) |")
$summaryLines.Add("| identical | $($identical.Count) |")
$summaryLines.Add("| different | $($different.Count) |")
$summaryLines.Add("| missing_original | $($missingOriginal.Count) |")
if ($null -ne $previousDifferent) {
    $summaryLines.Add("| previous_different | $previousDifferent |")
}
if ($null -ne $previousIdentical) {
$summaryLines.Add("| previous_identical | $previousIdentical |")
}
$summaryLines.Add('')
$summaryLines.Add("| File | Status | Summary |")
$summaryLines.Add("| --- | --- | --- |")
foreach ($file in $trackedFiles) {
    $detail = ''
    if ($identical -contains $file) {
        $status = 'IDENTICAL'
    } elseif ($different -contains $file) {
        $status = 'DIFFERENT'
        if ($differentDetailByFile.ContainsKey($file)) {
            $detail = $differentDetailByFile[$file]
        }
    } elseif ($missingOriginal -contains $file) {
        $status = 'MISSING_ORIGINAL'
        if ($missingOriginalDetailByFile.ContainsKey($file)) {
            $detail = $missingOriginalDetailByFile[$file]
        }
    } else {
        $status = 'NOT_TRACKED'
    }
    $summaryLines.Add("| $file | $status | $(Escape-MarkdownCell -Text $detail) |")
}

if ($differentDetails.Count -gt 0) {
    $summaryLines.Add('')
    $summaryLines.Add('## First Differences')
    $summaryLines.Add('')
    foreach ($detail in ($differentDetails | Select-Object -First 20)) {
        $summaryLines.Add("- $($detail.file): $(Escape-MarkdownCell -Text ([string]$detail.summary))")
    }
}

if ($missingOriginalDetails.Count -gt 0) {
    $summaryLines.Add('')
    $summaryLines.Add('## Missing Original')
    $summaryLines.Add('')
    foreach ($detail in $missingOriginalDetails) {
        $summaryLines.Add("- $($detail.file): $(Escape-MarkdownCell -Text ([string]$detail.summary))")
    }
}

$summaryDir = Split-Path -Parent $SummaryPath
if ($summaryDir) {
    New-Item -ItemType Directory -Force -Path $summaryDir | Out-Null
}

$summaryLines | Set-Content -Path $SummaryPath -Encoding UTF8
