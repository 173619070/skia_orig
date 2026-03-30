param(
    [string]$BuildDir = "",
    [string]$Config = "",
    [string]$ManifestPath = "",
    [string]$OutputDir = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Resolve-ToolPath {
    param(
        [Parameter(Mandatory = $true)][string]$Root,
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$ConfigName = ""
    )

    $candidates = @()
    if (-not [string]::IsNullOrWhiteSpace($ConfigName)) {
        $candidates += (Join-Path (Join-Path $Root $ConfigName) ($Name + ".exe"))
    }
    $candidates += (Join-Path $Root ($Name + ".exe"))

    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) {
            return (Resolve-Path $candidate).Path
        }
    }

    throw "Missing executable: $Name under $Root"
}

function Invoke-Tool {
    param(
        [Parameter(Mandatory = $true)][string]$Exe,
        [Parameter(Mandatory = $true)][string[]]$Args,
        [Parameter(Mandatory = $true)][string]$LogPath
    )

    $output = $null
    $exitCode = 0
    try {
        $output = & $Exe @Args 2>&1
        $exitCode = $LASTEXITCODE
    } catch {
        $exitCode = -1
        $output = @($_.ToString())
    }
    $text = ""
    if ($null -ne $output) {
        $text = (($output | ForEach-Object { $_.ToString() }) -join [Environment]::NewLine).Trim()
    }
    Set-Content -Path $LogPath -Value $text -Encoding utf8
    return [pscustomobject]@{
        ExitCode = $exitCode
        Output   = $text
    }
}

function Get-FileSizeOrZero {
    param([string]$Path)
    if (Test-Path $Path) {
        return [int64](Get-Item $Path).Length
    }
    return [int64]0
}

function Get-FirstSummaryLine {
    param([string]$Text)

    if ([string]::IsNullOrWhiteSpace($Text)) {
        return ""
    }

    foreach ($line in ($Text -split "(`r`n|`n|`r)")) {
        $trimmed = $line.Trim()
        if (-not [string]::IsNullOrWhiteSpace($trimmed)) {
            return $trimmed
        }
    }

    return ""
}

function Get-StepDetail {
    param(
        [Parameter(Mandatory = $true)][string]$StepName,
        [Parameter(Mandatory = $true)][int]$StepExitCode,
        [Parameter(Mandatory = $true)]$Run
    )

    if ($StepExitCode -eq 0) {
        return ""
    }

    $detail = Get-FirstSummaryLine -Text $Run.Output
    if (-not [string]::IsNullOrWhiteSpace($detail)) {
        return "${StepName}: $detail"
    }

    return "$StepName failed with exit $StepExitCode"
}

function Get-CompareDetail {
    param(
        [Parameter(Mandatory = $true)][int]$CompareExitCode,
        [Parameter(Mandatory = $true)]$CompareRun
    )

    if ($CompareExitCode -eq 0) {
        return ""
    }

    $detail = Get-FirstSummaryLine -Text $CompareRun.Output
    if (-not [string]::IsNullOrWhiteSpace($detail)) {
        return $detail
    }

    if ($CompareExitCode -eq 2) {
        return "compare reported differences"
    }

    return "compare failed with exit $CompareExitCode"
}

function Get-CaseSummaryDetail {
    param(
        [string]$OfficialDetail,
        [string]$PortedDetail,
        [string]$CompareDetail
    )

    foreach ($detail in @($OfficialDetail, $PortedDetail, $CompareDetail)) {
        if (-not [string]::IsNullOrWhiteSpace($detail)) {
            return $detail
        }
    }
    return ""
}

function Resolve-CaseAssetPath {
    param(
        [Parameter(Mandatory = $true)][string]$ManifestDir,
        [Parameter(Mandatory = $true)][string]$ExampleRoot,
        [Parameter(Mandatory = $true)][string]$RelativePath
    )

    $candidate = Join-Path $ManifestDir $RelativePath
    if (Test-Path $candidate) {
        return (Resolve-Path $candidate).Path
    }

    $trimmed = $RelativePath
    while ($trimmed.StartsWith("../") -or $trimmed.StartsWith("..\\")) {
        $trimmed = $trimmed.Substring(3)
    }

    $fallback = Join-Path $ExampleRoot $trimmed
    if (Test-Path $fallback) {
        return (Resolve-Path $fallback).Path
    }

    throw "Missing case asset: $RelativePath"
}

function Escape-MarkdownCell {
    param([string]$Text)

    if ([string]::IsNullOrWhiteSpace($Text)) {
        return "-"
    }

    return ($Text -replace "\|", "\\|" -replace "(`r`n|`n|`r)", "<br>")
}

$scriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$exampleRoot = Split-Path -Parent $scriptRoot
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $exampleRoot "build"
}
$BuildDir = (Resolve-Path $BuildDir).Path

if ([string]::IsNullOrWhiteSpace($ManifestPath)) {
    $ManifestPath = Join-Path $scriptRoot "patch_cases\\manifest.json"
}
$ManifestPath = (Resolve-Path $ManifestPath).Path
$manifestDir = Split-Path -Parent $ManifestPath

if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $BuildDir "patch_dump_regression"
}
if (-not [string]::IsNullOrWhiteSpace($Config)) {
    $OutputDir = Join-Path $OutputDir $Config
}
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path $OutputDir).Path

$portedExe = Resolve-ToolPath -Root $BuildDir -Name "SkiaPortedPatchDump" -ConfigName $Config
$officialExe = Resolve-ToolPath -Root $BuildDir -Name "SkiaOfficialPatchDump" -ConfigName $Config
$compareExe = Resolve-ToolPath -Root $BuildDir -Name "SkiaDumpCompare" -ConfigName $Config

$manifest = Get-Content -Raw $ManifestPath | ConvertFrom-Json
$results = @()

foreach ($case in $manifest.cases) {
    $caseName = [string]$case.name
    $caseSvg = Resolve-CaseAssetPath -ManifestDir $manifestDir -ExampleRoot $exampleRoot -RelativePath ([string]$case.svg)
    $caseArgs = @()
    if ($null -ne $case.args) {
        $caseArgs = @($case.args | ForEach-Object { [string]$_ })
    }

    $caseDir = Join-Path $OutputDir $caseName
    New-Item -ItemType Directory -Force -Path $caseDir | Out-Null

    $officialDump = Join-Path $caseDir ($caseName + ".official.patchbin")
    $portedDump = Join-Path $caseDir ($caseName + ".ported.patchbin")

    $officialArgs = @($caseSvg, $officialDump) + $caseArgs
    $portedArgs = @($caseSvg, $portedDump) + $caseArgs

    $officialRun = Invoke-Tool -Exe $officialExe -Args $officialArgs -LogPath (Join-Path $caseDir "official.log.txt")
    $portedRun = Invoke-Tool -Exe $portedExe -Args $portedArgs -LogPath (Join-Path $caseDir "ported.log.txt")

    $compareRun = [pscustomobject]@{
        ExitCode = -1
        Output   = ""
    }
    if ($officialRun.ExitCode -eq 0 -and $portedRun.ExitCode -eq 0) {
        $compareRun = Invoke-Tool -Exe $compareExe -Args @($officialDump, $portedDump) -LogPath (Join-Path $caseDir "compare.log.txt")
    } else {
        $compareRun.Output = "compare skipped because dump generation failed"
        Set-Content -Path (Join-Path $caseDir "compare.log.txt") -Value $compareRun.Output -Encoding utf8
    }

    $status = "PASS"
    if ($officialRun.ExitCode -ne 0 -or $portedRun.ExitCode -ne 0) {
        $status = "ERROR"
    } elseif ($compareRun.ExitCode -eq 2) {
        $status = "DIFF"
    } elseif ($compareRun.ExitCode -ne 0) {
        $status = "ERROR"
    }

    $officialDetail = Get-StepDetail -StepName "official patch dump" -StepExitCode $officialRun.ExitCode -Run $officialRun
    $portedDetail = Get-StepDetail -StepName "ported patch dump" -StepExitCode $portedRun.ExitCode -Run $portedRun
    $compareDetail = Get-CompareDetail -CompareExitCode $compareRun.ExitCode -CompareRun $compareRun

    $results += [pscustomobject]@{
        name            = $caseName
        description     = [string]$case.description
        svg             = $caseSvg
        args            = $caseArgs
        status          = $status
        officialExit    = $officialRun.ExitCode
        portedExit      = $portedRun.ExitCode
        compareExit     = $compareRun.ExitCode
        officialBytes   = Get-FileSizeOrZero -Path $officialDump
        portedBytes     = Get-FileSizeOrZero -Path $portedDump
        caseDir         = $caseDir
        officialDump    = $officialDump
        portedDump      = $portedDump
        officialOutput  = $officialRun.Output
        portedOutput    = $portedRun.Output
        compareOutput   = $compareRun.Output
        officialDetail  = $officialDetail
        portedDetail    = $portedDetail
        compareDetail   = $compareDetail
        summaryDetail   = Get-CaseSummaryDetail -OfficialDetail $officialDetail -PortedDetail $portedDetail -CompareDetail $compareDetail
    }
}

$passCount = @($results | Where-Object { $_.status -eq "PASS" }).Count
$failCount = $results.Count - $passCount

$summary = [pscustomobject]@{
    suite       = [string]$manifest.suite
    generatedAt = (Get-Date).ToString("o")
    buildDir    = $BuildDir
    config      = $Config
    manifest    = $ManifestPath
    outputDir   = $OutputDir
    officialExe = $officialExe
    portedExe   = $portedExe
    compareExe  = $compareExe
    caseCount   = $results.Count
    passCount   = $passCount
    failCount   = $failCount
    cases       = $results
}

$summaryJsonPath = Join-Path $OutputDir "patch_dump_regression_summary.json"
$summary | ConvertTo-Json -Depth 8 | Set-Content -Path $summaryJsonPath -Encoding utf8

$markdownLines = @(
    "# Patch Dump Regression Summary",
    "",
    "- Generated: $($summary.generatedAt)",
    "- BuildDir: $BuildDir",
    "- Config: $Config",
    "- Cases: $($summary.caseCount)",
    "- Passed: $passCount",
    "- Failed: $failCount",
    "",
    "| Case | Status | Official Bytes | Ported Bytes | Options | Summary |",
    "| --- | --- | ---: | ---: | --- | --- |"
)

foreach ($result in $results) {
    $options = ""
    if ($result.args.Count -gt 0) {
        $options = ($result.args -join " ")
    }
    $markdownLines += "| $($result.name) | $($result.status) | $($result.officialBytes) | $($result.portedBytes) | $(Escape-MarkdownCell -Text $options) | $(Escape-MarkdownCell -Text $result.summaryDetail) |"
}

if ($failCount -gt 0) {
    $markdownLines += @(
        "",
        "## Failure Details",
        ""
    )

    foreach ($result in ($results | Where-Object { $_.status -ne "PASS" })) {
        $markdownLines += "- $($result.name): $(Escape-MarkdownCell -Text $result.summaryDetail)"
        if (-not [string]::IsNullOrWhiteSpace($result.officialDetail)) {
            $markdownLines += "- $($result.name) official: $(Escape-MarkdownCell -Text $result.officialDetail)"
        }
        if (-not [string]::IsNullOrWhiteSpace($result.portedDetail)) {
            $markdownLines += "- $($result.name) ported: $(Escape-MarkdownCell -Text $result.portedDetail)"
        }
        if (-not [string]::IsNullOrWhiteSpace($result.compareDetail)) {
            $markdownLines += "- $($result.name) compare: $(Escape-MarkdownCell -Text $result.compareDetail)"
        }
    }
}

$summaryMdPath = Join-Path $OutputDir "patch_dump_regression_summary.md"
Set-Content -Path $summaryMdPath -Value ($markdownLines -join [Environment]::NewLine) -Encoding utf8

Write-Host "Patch dump regression summary: $summaryMdPath"
Write-Host "Patch dump regression json: $summaryJsonPath"

if ($failCount -gt 0) {
    exit 1
}

exit 0
