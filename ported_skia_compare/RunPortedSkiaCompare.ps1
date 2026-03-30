param(
    [Parameter(Mandatory = $true)]
    [string]$RepoRoot,

    [Parameter(Mandatory = $true)]
    [string]$PortedRoot,

    [Parameter(Mandatory = $true)]
    [string]$OutputJson
)

$ErrorActionPreference = 'Stop'

function Normalize-RelativePath {
    param([string]$Path)
    return $Path.Replace('\', '/')
}

function Get-NormalizedFileText {
    param([string]$Path)
    return ((Get-Content -Raw -Path $Path) -replace "`r`n", "`n")
}

function Get-LinePreview {
    param([string]$Line)

    if ($null -eq $Line) {
        return '<missing>'
    }

    $trimmed = $Line.Trim()
    if ([string]::IsNullOrEmpty($trimmed)) {
        return '<blank>'
    }

    if ($trimmed.Length -gt 120) {
        return ($trimmed.Substring(0, 117) + '...')
    }

    return $trimmed
}

function Get-FirstDifferenceDetail {
    param(
        [Parameter(Mandatory = $true)][string]$RelativePath,
        [Parameter(Mandatory = $true)][string]$PortedText,
        [Parameter(Mandatory = $true)][string]$OriginalText
    )

    $portedLines = @($PortedText -split "`n")
    $originalLines = @($OriginalText -split "`n")
    $sharedCount = [Math]::Min($portedLines.Count, $originalLines.Count)

    for ($i = 0; $i -lt $sharedCount; ++$i) {
        if ($portedLines[$i] -ne $originalLines[$i]) {
            return [ordered]@{
                file    = $RelativePath
                kind    = 'line'
                line    = ($i + 1)
                summary = "line=$($i + 1) lhs=$(Get-LinePreview -Line $portedLines[$i]) rhs=$(Get-LinePreview -Line $originalLines[$i])"
                lhs     = $portedLines[$i]
                rhs     = $originalLines[$i]
            }
        }
    }

    if ($portedLines.Count -ne $originalLines.Count) {
        return [ordered]@{
            file    = $RelativePath
            kind    = 'line_count'
            line    = ($sharedCount + 1)
            summary = "lineCount lhs=$($portedLines.Count) rhs=$($originalLines.Count)"
            lhs     = $portedLines.Count
            rhs     = $originalLines.Count
        }
    }

    return [ordered]@{
        file    = $RelativePath
        kind    = 'text'
        line    = 0
        summary = 'text differs after normalization'
        lhs     = ''
        rhs     = ''
    }
}

$repoRoot = (Resolve-Path $RepoRoot).Path
$portedRoot = (Resolve-Path $PortedRoot).Path

if (-not (Test-Path $portedRoot)) {
    throw "Ported root does not exist: $portedRoot"
}

$identical = New-Object System.Collections.Generic.List[string]
$different = New-Object System.Collections.Generic.List[string]
$differentDetails = New-Object System.Collections.Generic.List[object]
$missingOriginal = New-Object System.Collections.Generic.List[string]
$missingOriginalDetails = New-Object System.Collections.Generic.List[object]

$portedFiles = Get-ChildItem -Path $portedRoot -Recurse -File | Sort-Object FullName

foreach ($file in $portedFiles) {
    $relativePath = Normalize-RelativePath $file.FullName.Substring($portedRoot.Length + 1)
    try {
        $originalPath = Join-Path $repoRoot $relativePath

        if (-not (Test-Path $originalPath)) {
            $missingOriginal.Add($relativePath)
            $missingOriginalDetails.Add([ordered]@{
                file    = $relativePath
                summary = 'missing in repo root'
            })
            continue
        }

        $portedText = Get-NormalizedFileText $file.FullName
        $originalText = Get-NormalizedFileText $originalPath
        if ($portedText -eq $originalText) {
            $identical.Add($relativePath)
        } else {
            $different.Add($relativePath)
            $differentDetails.Add((Get-FirstDifferenceDetail -RelativePath $relativePath -PortedText $portedText -OriginalText $originalText))
        }
    } catch {
        throw "compare failed for ${relativePath}: $($_.Exception.Message)"
    }
}

$result = [ordered]@{
    compared = $portedFiles.Count
    identical = @($identical)
    different = @($different)
    different_details = $differentDetails.ToArray()
    missing_original = @($missingOriginal)
    missing_original_details = $missingOriginalDetails.ToArray()
    missing_ported = @()
}

$outputDir = Split-Path -Parent $OutputJson
if ($outputDir) {
    New-Item -ItemType Directory -Force -Path $outputDir | Out-Null
}

$result | ConvertTo-Json -Depth 4 | Set-Content -Path $OutputJson -Encoding UTF8
