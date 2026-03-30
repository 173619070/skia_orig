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
    $blocked = $false
    try {
        $output = & $Exe @Args 2>&1
        $exitCode = $LASTEXITCODE
    } catch {
        $exitCode = -1
        $blocked = ($_.ToString() -like "*Application Control policy has blocked this file*" -or
                    $_.ToString() -like "*Device Guard policy*")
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
        Blocked  = $blocked
    }
}

function Get-FileSizeOrZero {
    param([string]$Path)
    if (Test-Path $Path) {
        return [int64](Get-Item $Path).Length
    }
    return [int64]0
}

function Get-StepStatus {
    param(
        [int]$LeftExitCode,
        [int]$RightExitCode,
        [int]$CompareExitCode,
        [bool]$LeftBlocked = $false,
        [bool]$RightBlocked = $false
    )

    if ($LeftBlocked -or $RightBlocked) {
        return "BLOCKED"
    }
    if ($LeftExitCode -ne 0 -or $RightExitCode -ne 0) {
        return "ERROR"
    }
    if ($CompareExitCode -eq 2) {
        return "DIFF"
    }
    if ($CompareExitCode -ne 0) {
        return "ERROR"
    }
    return "PASS"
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
        [Parameter(Mandatory = $true)][string]$StepStatus,
        [Parameter(Mandatory = $true)]$LeftRun,
        [Parameter(Mandatory = $true)]$RightRun,
        [Parameter(Mandatory = $true)]$CompareRun
    )

    if ($StepStatus -eq "PASS") {
        return ""
    }

    if ($StepStatus -eq "BLOCKED") {
        if ($LeftRun.Blocked) {
            return "$StepName direct blocked by policy"
        }
        if ($RightRun.Blocked) {
            return "$StepName legacy blocked by policy"
        }
        return "$StepName blocked by policy"
    }

    if ($StepStatus -eq "ERROR") {
        if ($LeftRun.ExitCode -ne 0) {
            $detail = Get-FirstSummaryLine -Text $LeftRun.Output
            if (-not [string]::IsNullOrWhiteSpace($detail)) {
                return "$StepName direct: $detail"
            }
            return "$StepName direct failed with exit $($LeftRun.ExitCode)"
        }
        if ($RightRun.ExitCode -ne 0) {
            $detail = Get-FirstSummaryLine -Text $RightRun.Output
            if (-not [string]::IsNullOrWhiteSpace($detail)) {
                return "$StepName legacy: $detail"
            }
            return "$StepName legacy failed with exit $($RightRun.ExitCode)"
        }
        if ($CompareRun.ExitCode -ne 0 -and $CompareRun.ExitCode -ne 2) {
            $detail = Get-FirstSummaryLine -Text $CompareRun.Output
            if (-not [string]::IsNullOrWhiteSpace($detail)) {
                return "$StepName compare: $detail"
            }
            return "$StepName compare failed with exit $($CompareRun.ExitCode)"
        }
        return "$StepName failed"
    }

    if ($StepStatus -eq "DIFF") {
        $detail = Get-FirstSummaryLine -Text $CompareRun.Output
        if (-not [string]::IsNullOrWhiteSpace($detail)) {
            return $detail
        }
        return "$StepName compare reported differences"
    }

    return "$StepName status=$StepStatus"
}

function Get-CaseSummaryDetail {
    param(
        [string]$SignatureDetail,
        [string]$OfficialDetail,
        [string]$PortedDetail
    )

    foreach ($detail in @($SignatureDetail, $OfficialDetail, $PortedDetail)) {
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
    $ManifestPath = Join-Path $scriptRoot "phase1_cases\\manifest.json"
}
$ManifestPath = (Resolve-Path $ManifestPath).Path
$manifestDir = Split-Path -Parent $ManifestPath

if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $BuildDir "phase1_regression"
}
if (-not [string]::IsNullOrWhiteSpace($Config)) {
    $OutputDir = Join-Path $OutputDir $Config
}
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path $OutputDir).Path

$pathSigExe = Resolve-ToolPath -Root $BuildDir -Name "SkiaPathSignatureDump" -ConfigName $Config
$portedExe = Resolve-ToolPath -Root $BuildDir -Name "SkiaPortedPlanDump" -ConfigName $Config
$officialExe = Resolve-ToolPath -Root $BuildDir -Name "SkiaOfficialPlanDump" -ConfigName $Config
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

    $directSig = Join-Path $caseDir ($caseName + ".direct.pathsig.txt")
    $legacySig = Join-Path $caseDir ($caseName + ".legacy.pathsig.txt")
    $officialDirect = Join-Path $caseDir ($caseName + ".official.direct.planbin")
    $officialLegacy = Join-Path $caseDir ($caseName + ".official.legacy.planbin")
    $portedDirect = Join-Path $caseDir ($caseName + ".ported.direct.planbin")
    $portedLegacy = Join-Path $caseDir ($caseName + ".ported.legacy.planbin")

    $directSigRun = Invoke-Tool -Exe $pathSigExe -Args (@($caseSvg, $directSig) + $caseArgs + @("--path-source=direct")) -LogPath (Join-Path $caseDir "pathsig.direct.log.txt")
    $legacySigRun = Invoke-Tool -Exe $pathSigExe -Args (@($caseSvg, $legacySig) + $caseArgs + @("--path-source=legacy")) -LogPath (Join-Path $caseDir "pathsig.legacy.log.txt")

    $sigCompareRun = [pscustomobject]@{ ExitCode = -1; Output = ""; Blocked = $false }
    if ($directSigRun.ExitCode -eq 0 -and $legacySigRun.ExitCode -eq 0) {
        $sigCompareRun = Invoke-Tool -Exe $compareExe -Args @($directSig, $legacySig) -LogPath (Join-Path $caseDir "pathsig.compare.log.txt")
    } else {
        Set-Content -Path (Join-Path $caseDir "pathsig.compare.log.txt") -Value "compare skipped because signature generation failed" -Encoding utf8
    }

    $officialDirectRun = Invoke-Tool -Exe $officialExe -Args (@($caseSvg, $officialDirect) + $caseArgs + @("--path-source=direct")) -LogPath (Join-Path $caseDir "official.direct.log.txt")
    $officialLegacyRun = Invoke-Tool -Exe $officialExe -Args (@($caseSvg, $officialLegacy) + $caseArgs + @("--path-source=legacy")) -LogPath (Join-Path $caseDir "official.legacy.log.txt")

    $officialCompareRun = [pscustomobject]@{ ExitCode = -1; Output = ""; Blocked = $false }
    if ($officialDirectRun.ExitCode -eq 0 -and $officialLegacyRun.ExitCode -eq 0) {
        $officialCompareRun = Invoke-Tool -Exe $compareExe -Args @($officialDirect, $officialLegacy) -LogPath (Join-Path $caseDir "official.compare.log.txt")
    } else {
        Set-Content -Path (Join-Path $caseDir "official.compare.log.txt") -Value "compare skipped because official plan dump generation failed" -Encoding utf8
    }

    $portedDirectRun = Invoke-Tool -Exe $portedExe -Args (@($caseSvg, $portedDirect) + $caseArgs + @("--path-source=direct")) -LogPath (Join-Path $caseDir "ported.direct.log.txt")
    $portedLegacyRun = Invoke-Tool -Exe $portedExe -Args (@($caseSvg, $portedLegacy) + $caseArgs + @("--path-source=legacy")) -LogPath (Join-Path $caseDir "ported.legacy.log.txt")

    $portedCompareRun = [pscustomobject]@{ ExitCode = -1; Output = ""; Blocked = $false }
    if ($portedDirectRun.ExitCode -eq 0 -and $portedLegacyRun.ExitCode -eq 0) {
        $portedCompareRun = Invoke-Tool -Exe $compareExe -Args @($portedDirect, $portedLegacy) -LogPath (Join-Path $caseDir "ported.compare.log.txt")
    } else {
        Set-Content -Path (Join-Path $caseDir "ported.compare.log.txt") -Value "compare skipped because ported plan dump generation failed" -Encoding utf8
    }

    $signatureStatus = Get-StepStatus -LeftExitCode $directSigRun.ExitCode -RightExitCode $legacySigRun.ExitCode -CompareExitCode $sigCompareRun.ExitCode -LeftBlocked $directSigRun.Blocked -RightBlocked $legacySigRun.Blocked
    $officialStatus = Get-StepStatus -LeftExitCode $officialDirectRun.ExitCode -RightExitCode $officialLegacyRun.ExitCode -CompareExitCode $officialCompareRun.ExitCode -LeftBlocked $officialDirectRun.Blocked -RightBlocked $officialLegacyRun.Blocked
    $portedStatus = Get-StepStatus -LeftExitCode $portedDirectRun.ExitCode -RightExitCode $portedLegacyRun.ExitCode -CompareExitCode $portedCompareRun.ExitCode -LeftBlocked $portedDirectRun.Blocked -RightBlocked $portedLegacyRun.Blocked
    $signatureDetail = Get-StepDetail -StepName "path signature" -StepStatus $signatureStatus -LeftRun $directSigRun -RightRun $legacySigRun -CompareRun $sigCompareRun
    $officialDetail = Get-StepDetail -StepName "official plan" -StepStatus $officialStatus -LeftRun $officialDirectRun -RightRun $officialLegacyRun -CompareRun $officialCompareRun
    $portedDetail = Get-StepDetail -StepName "ported plan" -StepStatus $portedStatus -LeftRun $portedDirectRun -RightRun $portedLegacyRun -CompareRun $portedCompareRun

    $status = "PASS"
    if ($signatureStatus -ne "PASS" -or $officialStatus -ne "PASS" -or $portedStatus -ne "PASS") {
        if ($signatureStatus -eq "BLOCKED" -or $officialStatus -eq "BLOCKED" -or $portedStatus -eq "BLOCKED") {
            $status = "BLOCKED"
        } elseif ($signatureStatus -eq "ERROR" -or $officialStatus -eq "ERROR" -or $portedStatus -eq "ERROR") {
            $status = "ERROR"
        } else {
            $status = "DIFF"
        }
    }

    $results += [pscustomobject]@{
        name                   = $caseName
        description            = [string]$case.description
        svg                    = $caseSvg
        args                   = $caseArgs
        status                 = $status
        signatureStatus        = $signatureStatus
        officialStatus         = $officialStatus
        portedStatus           = $portedStatus
        signatureDirectBytes   = Get-FileSizeOrZero -Path $directSig
        signatureLegacyBytes   = Get-FileSizeOrZero -Path $legacySig
        officialDirectBytes    = Get-FileSizeOrZero -Path $officialDirect
        officialLegacyBytes    = Get-FileSizeOrZero -Path $officialLegacy
        portedDirectBytes      = Get-FileSizeOrZero -Path $portedDirect
        portedLegacyBytes      = Get-FileSizeOrZero -Path $portedLegacy
        signatureDetail        = $signatureDetail
        officialDetail         = $officialDetail
        portedDetail           = $portedDetail
        summaryDetail          = Get-CaseSummaryDetail -SignatureDetail $signatureDetail -OfficialDetail $officialDetail -PortedDetail $portedDetail
        signatureCompareOutput = $sigCompareRun.Output
        officialCompareOutput  = $officialCompareRun.Output
        portedCompareOutput    = $portedCompareRun.Output
        caseDir                = $caseDir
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
    pathSigExe  = $pathSigExe
    officialExe = $officialExe
    portedExe   = $portedExe
    compareExe  = $compareExe
    caseCount   = $results.Count
    passCount   = $passCount
    failCount   = $failCount
    cases       = $results
}

$summaryJsonPath = Join-Path $OutputDir "phase1_regression_summary.json"
$summary | ConvertTo-Json -Depth 8 | Set-Content -Path $summaryJsonPath -Encoding utf8

$markdownLines = @(
    "# Phase 1 Regression Summary",
    "",
    "- Generated: $($summary.generatedAt)",
    "- BuildDir: $BuildDir",
    "- Config: $Config",
    "- Cases: $($summary.caseCount)",
    "- Passed: $passCount",
    "- Failed: $failCount",
    "",
    "| Case | Status | Path Sig | Official Plan | Ported Plan | Options | Summary |",
    "| --- | --- | --- | --- | --- | --- | --- |"
)

foreach ($result in $results) {
    $options = ""
    if ($result.args.Count -gt 0) {
        $options = ($result.args -join " ")
    }
    $markdownLines += "| $($result.name) | $($result.status) | $($result.signatureStatus) | $($result.officialStatus) | $($result.portedStatus) | $(Escape-MarkdownCell -Text $options) | $(Escape-MarkdownCell -Text $result.summaryDetail) |"
}

if ($failCount -gt 0) {
    $markdownLines += @(
        "",
        "## Failure Details",
        ""
    )

    foreach ($result in ($results | Where-Object { $_.status -ne "PASS" })) {
        $markdownLines += "- $($result.name): $(Escape-MarkdownCell -Text $result.summaryDetail)"
        if (-not [string]::IsNullOrWhiteSpace($result.signatureDetail)) {
            $markdownLines += "  - path signature: $(Escape-MarkdownCell -Text $result.signatureDetail)"
        }
        if (-not [string]::IsNullOrWhiteSpace($result.officialDetail)) {
            $markdownLines += "  - official plan: $(Escape-MarkdownCell -Text $result.officialDetail)"
        }
        if (-not [string]::IsNullOrWhiteSpace($result.portedDetail)) {
            $markdownLines += "  - ported plan: $(Escape-MarkdownCell -Text $result.portedDetail)"
        }
    }
}

$summaryMdPath = Join-Path $OutputDir "phase1_regression_summary.md"
Set-Content -Path $summaryMdPath -Value ($markdownLines -join [Environment]::NewLine) -Encoding utf8

Write-Host "Phase 1 regression summary: $summaryMdPath"
Write-Host "Phase 1 regression json: $summaryJsonPath"

if ($failCount -gt 0) {
    exit 1
}

exit 0
