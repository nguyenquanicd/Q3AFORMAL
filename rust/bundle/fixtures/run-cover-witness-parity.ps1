param(
    [Parameter(Mandatory = $true)]
    [string] $CppExecutable,
    [string] $RustExecutable
)

$ErrorActionPreference = 'Stop'
function Repair-BundleArtifactDigest([string] $BundlePath, [string] $RelativePath) {
    $manifestPath = Join-Path $BundlePath 'manifest.json'
    $artifactPath = Join-Path $BundlePath ($RelativePath -replace '/', '\')
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $artifact = $manifest.artifacts | Where-Object { $_.path -ceq $RelativePath }
    if ($null -eq $artifact) { throw "Artifact is absent from bundle manifest: $RelativePath" }
    $artifact.size_bytes = (Get-Item -LiteralPath $artifactPath).Length
    $artifact.sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $artifactPath).Hash.ToLowerInvariant()
    $manifestText = ConvertTo-Json -InputObject $manifest -Depth 100 -Compress
    [System.IO.File]::WriteAllText($manifestPath, $manifestText, [System.Text.UTF8Encoding]::new($false))
    $manifestDigest = (Get-FileHash -Algorithm SHA256 -LiteralPath $manifestPath).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText((Join-Path $BundlePath 'manifest.sha256'), "$manifestDigest`n", [System.Text.UTF8Encoding]::new($false))
}
function Repair-BundleQueryDigest([string] $BundlePath, [string] $PropertyName = 'p_req') {
    $manifestPath = Join-Path $BundlePath 'manifest.json'
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $queryRelativePath = "queries/$PropertyName.cnf"
    $queryPath = Join-Path $BundlePath ($queryRelativePath -replace '/', '\')
    $queryHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $queryPath).Hash.ToLowerInvariant()
    $query = $manifest.queries | Where-Object { $_.property -ceq $PropertyName } | Select-Object -First 1
    if ($null -eq $query) { throw "Cover query record is absent: $PropertyName" }
    $query.cnf_sha256 = $queryHash

    $queryArtifact = $manifest.artifacts | Where-Object { $_.path -ceq $queryRelativePath }
    if ($null -eq $queryArtifact) { throw 'Cover query is absent from the bundle artifact inventory.' }
    $queryArtifact.size_bytes = (Get-Item -LiteralPath $queryPath).Length
    $queryArtifact.sha256 = $queryHash

    foreach ($relativePath in @("properties/$PropertyName/property.json", 'summary.json')) {
        $reportPath = Join-Path $BundlePath ($relativePath -replace '/', '\')
        $report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
        $reportQuery = $report.queries | Where-Object { $_.id -ceq 'property' } | Select-Object -First 1
        if ($null -eq $reportQuery) { throw "Query record is absent from $relativePath" }
        $reportQuery.cnf_sha256 = $queryHash
        $reportText = ConvertTo-Json -InputObject $report -Depth 100 -Compress
        [System.IO.File]::WriteAllText($reportPath, $reportText, [System.Text.UTF8Encoding]::new($false))
        $reportArtifact = $manifest.artifacts | Where-Object { $_.path -ceq $relativePath }
        if ($null -eq $reportArtifact) { throw "Query report is absent from bundle artifact inventory: $relativePath" }
        $reportArtifact.size_bytes = (Get-Item -LiteralPath $reportPath).Length
        $reportArtifact.sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $reportPath).Hash.ToLowerInvariant()
    }

    $manifestText = ConvertTo-Json -InputObject $manifest -Depth 100 -Compress
    [System.IO.File]::WriteAllText($manifestPath, $manifestText, [System.Text.UTF8Encoding]::new($false))
    $manifestDigest = (Get-FileHash -Algorithm SHA256 -LiteralPath $manifestPath).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText((Join-Path $BundlePath 'manifest.sha256'), "$manifestDigest`n", [System.Text.UTF8Encoding]::new($false))
}

if ([string]::IsNullOrWhiteSpace($RustExecutable)) {
    $RustExecutable = Join-Path $PSScriptRoot '..\..\app\target\debug\q3aformal-sourcecheck.exe'
}
foreach ($executable in @($CppExecutable, $RustExecutable)) {
    if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
        throw "Executable not found: $executable"
    }
}
$CppExecutable = (Resolve-Path -LiteralPath $CppExecutable).Path
$RustExecutable = (Resolve-Path -LiteralPath $RustExecutable).Path
$project = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\source-manager\fixtures\direct-cover\project.q3a')).Path
$runRoot = Join-Path $PSScriptRoot '..\target\cover-witness-parity'
New-Item -ItemType Directory -Path $runRoot -Force | Out-Null
$runId = 'cover-' + [guid]::NewGuid().ToString('N')
$bundle = Join-Path $runRoot $runId

$cppOutput = (& $CppExecutable --bmc $project --property p_req --frames 2 --bundle-dir $bundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppOutput -notmatch '(?m)^Q3A_BMC_STATUS COVERED\r?$') {
    throw "C++ reference did not create a cover witness bundle.`n$cppOutput"
}

$rustOutput = (& $RustExecutable --verify-bundle $bundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $rustOutput -notmatch '(?m)^Q3A_BUNDLE_RESULT_STATUS COVERED\r?$' -or
    $rustOutput -notmatch '(?m)^Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames=3 candidate_frame=0\r?$' -or
    $rustOutput -notmatch '(?m)^Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED\r?$' -or
    $rustOutput -notmatch '(?m)^Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED\r?$') {
    throw "Rust did not revalidate the serialized cover witness as expected.`n$rustOutput"
}

$rustBundle = Join-Path $runRoot ($runId + '-rust')
$rustCreateOutput = (& $RustExecutable --bmc $project --property p_req --frames 2 --bundle-dir $rustBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $rustCreateOutput -notmatch '(?m)^Q3A_BMC_STATUS COVERED\r?$' -or
    $rustCreateOutput -notmatch '(?m)^Q3A_BUNDLE_CREATED ') {
    throw "Rust did not create the direct-cover witness bundle natively.`n$rustCreateOutput"
}
$rustCreatedVerifyOutput = (& $RustExecutable --verify-bundle $rustBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $rustCreatedVerifyOutput -notmatch '(?m)^Q3A_BUNDLE_RESULT_STATUS COVERED\r?$' -or
    $rustCreatedVerifyOutput -notmatch '(?m)^Q3A_BUNDLE_BMC_WITNESS_QUERY REGENERATED_MATCHED\r?$' -or
    $rustCreatedVerifyOutput -notmatch '(?m)^Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED\r?$') {
    throw "Rust did not independently revalidate its cover bundle.`n$rustCreatedVerifyOutput"
}
$cppRustBundleOutput = (& $CppExecutable --verify-bundle $rustBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $cppRustBundleOutput -notmatch '(?m)^Q3A_BUNDLE_RESULT_STATUS COVERED\r?$' -or
    $cppRustBundleOutput -notmatch '(?m)^Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames=3 candidate_frame=0\r?$' -or
    $cppRustBundleOutput -notmatch '(?m)^Q3A_BUNDLE_STATUS REVALIDATED\r?$') {
    throw "Frozen C++ reference did not replay the Rust-created cover bundle.`n$cppRustBundleOutput"
}

$cppMissBundle = Join-Path $runRoot ($runId + '-cpp-miss')
$cppMissOutput = (& $CppExecutable --bmc $project --property p_never --frames 2 --bundle-dir $cppMissBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $cppMissOutput -notmatch '(?m)^Q3A_BMC_STATUS UNKNOWN\r?$' -or
    $cppMissOutput -notmatch '(?m)^Q3A_BMC_COVER_RESULT NOT_FOUND_WITHIN_BOUND\r?$') {
    throw "Frozen C++ reference did not report the expected bounded cover miss.`n$cppMissOutput"
}

$rustMissBundle = Join-Path $runRoot ($runId + '-rust-miss')
$rustMissOutput = (& $RustExecutable --bmc $project --property p_never --frames 2 --bundle-dir $rustMissBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $rustMissOutput -notmatch '(?m)^Q3A_BMC_STATUS UNKNOWN\r?$' -or
    $rustMissOutput -notmatch '(?m)^Q3A_BMC_COVER_RESULT NOT_FOUND_WITHIN_BOUND\r?$' -or
    $rustMissOutput -notmatch '(?m)^Q3A_BUNDLE_CREATED ') {
    throw "Rust did not create the matching bounded cover-miss bundle.`n$rustMissOutput"
}
$cppMissStatus = [regex]::Match($cppMissOutput, '(?m)^Q3A_BMC_STATUS ([^\r\n]+)').Groups[1].Value
$rustMissStatus = [regex]::Match($rustMissOutput, '(?m)^Q3A_BMC_STATUS ([^\r\n]+)').Groups[1].Value
$cppMissResult = [regex]::Match($cppMissOutput, '(?m)^Q3A_BMC_COVER_RESULT ([^\r\n]+)').Groups[1].Value
$rustMissResult = [regex]::Match($rustMissOutput, '(?m)^Q3A_BMC_COVER_RESULT ([^\r\n]+)').Groups[1].Value
if ($cppMissStatus -ne $rustMissStatus -or $cppMissResult -ne $rustMissResult) {
    throw "C++/Rust bounded cover-miss contract differs: C++=$cppMissStatus/$cppMissResult Rust=$rustMissStatus/$rustMissResult"
}
$rustMissVerify = (& $RustExecutable --verify-bundle $rustMissBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $rustMissVerify -notmatch '(?m)^Q3A_BUNDLE_RESULT_STATUS UNKNOWN\r?$' -or
    $rustMissVerify -notmatch '(?m)^Q3A_BUNDLE_COVER_RESULT NOT_FOUND_WITHIN_BOUND\r?$' -or
    $rustMissVerify -notmatch '(?m)^Q3A_BUNDLE_QUERY_REGENERATION MATCHED ' -or
    $rustMissVerify -notmatch '(?m)^Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED ') {
    throw "Rust did not regenerate and DRAT-check its cover-miss bundle.`n$rustMissVerify"
}

$forgedMissQuery = Join-Path $runRoot ($runId + '-rust-miss-forged-query')
Copy-Item -LiteralPath $rustMissBundle -Destination $forgedMissQuery -Recurse
$missQueryPath = Join-Path $forgedMissQuery 'queries\p_never.cnf'
$missQueryText = Get-Content -LiteralPath $missQueryPath -Raw
$missHeader = [regex]::Match($missQueryText, '(?m)^p cnf (\d+) (\d+)$')
if (-not $missHeader.Success) { throw 'Rust cover-miss CNF has no DIMACS header.' }
$newClauseCount = [int]$missHeader.Groups[2].Value + 1
$forgedMissHeader = "p cnf $($missHeader.Groups[1].Value) $newClauseCount"
$forgedMissQueryText = $missQueryText.Substring(0, $missHeader.Index) +
    $forgedMissHeader + "`n1 0" +
    $missQueryText.Substring($missHeader.Index + $missHeader.Length)
if ($forgedMissQueryText -ceq $missQueryText) { throw 'Could not mutate the Rust bounded cover-miss CNF.' }
[System.IO.File]::WriteAllText($missQueryPath, $forgedMissQueryText, [System.Text.UTF8Encoding]::new($false))
Repair-BundleQueryDigest $forgedMissQuery 'p_never'
$previousErrorActionPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$forgedMissOutput = (& $RustExecutable --verify-bundle $forgedMissQuery 2>&1 | Out-String)
$forgedMissExitCode = $LASTEXITCODE
$ErrorActionPreference = $previousErrorActionPreference
if ($forgedMissExitCode -eq 0 -or $forgedMissOutput -notmatch 'regenerated BMC query CNF differs from the saved query') {
    throw "Rust accepted a hash-consistent forged cover-miss query.`n$forgedMissOutput"
}

$forged = Join-Path $runRoot ($runId + '-forged')
Copy-Item -LiteralPath $bundle -Destination $forged -Recurse
$tracePath = Join-Path $forged 'properties\p_req\trace.json'
$traceText = Get-Content -LiteralPath $tracePath -Raw
$forgedTrace = [regex]::new('"req":"0x1"').Replace($traceText, '"req":"0x0"', 1)
if ($forgedTrace -ceq $traceText) { throw 'Could not mutate the first cover witness sample.' }
[System.IO.File]::WriteAllText($tracePath, $forgedTrace, [System.Text.UTF8Encoding]::new($false))

Repair-BundleArtifactDigest $forged 'properties/p_req/trace.json'

$previousErrorActionPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$forgedOutput = (& $RustExecutable --verify-bundle $forged 2>&1 | Out-String)
$forgedExitCode = $LASTEXITCODE
$ErrorActionPreference = $previousErrorActionPreference
if ($forgedExitCode -eq 0 -or $forgedOutput -notmatch 'reported cover frame') {
    throw "Rust accepted a hash-consistent forged cover trace.`n$forgedOutput"
}

$forgedQuery = Join-Path $runRoot ($runId + '-forged-query')
Copy-Item -LiteralPath $bundle -Destination $forgedQuery -Recurse
$queryPath = Join-Path $forgedQuery 'queries\p_req.cnf'
$queryText = Get-Content -LiteralPath $queryPath -Raw
$forgedQueryText = $queryText.Replace('2 4 6 0', '2 4 5 0')
if ($forgedQueryText -ceq $queryText) { throw 'Could not mutate the saved cover CNF.' }
[System.IO.File]::WriteAllText($queryPath, $forgedQueryText, [System.Text.UTF8Encoding]::new($false))
Repair-BundleQueryDigest $forgedQuery

$previousErrorActionPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$forgedQueryOutput = (& $RustExecutable --verify-bundle $forgedQuery 2>&1 | Out-String)
$forgedQueryExitCode = $LASTEXITCODE
$ErrorActionPreference = $previousErrorActionPreference
if ($forgedQueryExitCode -eq 0 -or $forgedQueryOutput -notmatch 'regenerated BMC cover query CNF differs') {
    throw "Rust accepted a hash-consistent forged cover query.`n$forgedQueryOutput"
}

Write-Output 'Q3A_COVER_BUNDLE_REPLAY VALIDATED'
Write-Output 'Q3A_RUST_COVER_BUNDLE_CREATED_AND_REVALIDATED PASS'
Write-Output 'Q3A_CPP_REPLAYED_RUST_COVER_BUNDLE PASS'
Write-Output 'Q3A_COVER_BUNDLE_FORGED_TRACE REJECTED_AFTER_HASH_REPAIR'
Write-Output 'Q3A_COVER_BUNDLE_FORGED_QUERY REJECTED_AFTER_HASH_REPAIR'
Write-Output 'Q3A_COVER_MISS_CPP_RUST_CONTRACT MATCHED'
Write-Output 'Q3A_RUST_COVER_MISS_BUNDLE_DRAT_REVALIDATED PASS'
Write-Output 'Q3A_COVER_MISS_FORGED_QUERY REJECTED_AFTER_HASH_REPAIR'
Write-Output 'Q3A_COVER_BUNDLE_RESULT PASS'
Write-Output "Q3A_COVER_BUNDLE_PATH $bundle"
exit 0
