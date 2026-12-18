param(
    [Parameter(Mandatory = $true)]
    [string] $CppExecutable,
    [string] $RustExecutable = (Join-Path $PSScriptRoot "..\..\app\target\debug\q3aformal-sourcecheck.exe")
)

$ErrorActionPreference = 'Stop'
foreach ($executable in @($CppExecutable, $RustExecutable)) {
    if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
        throw "Executable not found: $executable"
    }
}
$CppExecutable = (Resolve-Path -LiteralPath $CppExecutable).Path
$RustExecutable = (Resolve-Path -LiteralPath $RustExecutable).Path

$parityRunRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("q3a-rust-bmc-parity-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $parityRunRoot | Out-Null

function Normalize-HexValue([string] $Value) {
    $normalized = $Value.TrimStart('0').ToLowerInvariant()
    if ([string]::IsNullOrEmpty($normalized)) { return '0' }
    return $normalized
}

function Get-CppSignalTrace([string] $Output, [string] $SignalName) {
    $trace = [System.Collections.Generic.SortedDictionary[int, string]]::new()
    $pattern = '(?m)^Q3A_BMC_TRACE_SIGNAL frame=(\d+) name=' + [regex]::Escape($SignalName) + ' width=\d+ value=0x([0-9A-Fa-f]+)\r?$'
    foreach ($match in [regex]::Matches($Output, $pattern)) {
        $trace[[int]$match.Groups[1].Value] = Normalize-HexValue $match.Groups[2].Value
    }
    return ,$trace
}

function Get-RustSignalTrace([string] $Output, [string] $SignalName) {
    $trace = [System.Collections.Generic.SortedDictionary[int, string]]::new()
    foreach ($line in ($Output -split "`r?`n")) {
        if ($line -notmatch '^Q3A_RUST_BMC_TRACE_FRAME frame=(\d+)') { continue }
        $frame = [int]$Matches[1]
        foreach ($field in ($line -split '\s+')) {
            if ($field -match ('^' + [regex]::Escape($SignalName) + '=0x([0-9A-Fa-f]+)$')) {
                $trace[$frame] = Normalize-HexValue $Matches[1]
                break
            }
        }
    }
    return ,$trace
}

$cases = @(
    @{
        Directory = 'cpp-vector-state-assert'
        Project = 'project.q3a'
        Reference = 'scalar_vector_state.tir.json'
        Property = 'p_q_matches_a5'
        Bounds = @(
            @{ Transitions = 0; Cpp = 'BOUNDED_PASS'; Rust = 'BOUNDED_PASS_DRAT_CHECKED' },
            @{ Transitions = 1; Cpp = 'BOUNDED_FAIL'; Rust = 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED'; Counterexample = 'q=(?!165\b)\d+'; CppCounterexample = '(?m)^Q3A_BMC_TRACE_SIGNAL frame=1 name=q width=8 value=0x(?!0*a5\r?$)[0-9A-Fa-f]+\r?$' }
        )
    },
    @{
        Directory = 'cpp-vector-arithmetic-assert'
        Project = 'project.q3a'
        Reference = 'scalar_vector_arithmetic.tir.json'
        Property = 'p_q_zero'
        Bounds = @(
            @{ Transitions = 0; Cpp = 'BOUNDED_PASS'; Rust = 'BOUNDED_PASS_DRAT_CHECKED' },
            @{ Transitions = 1; Cpp = 'BOUNDED_FAIL'; Rust = 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED'; Counterexample = 'q=3\b'; CppCounterexample = '(?m)^Q3A_BMC_TRACE_SIGNAL frame=1 name=q width=8 value=0x0*3\r?$' }
        )
    }
)

foreach ($case in $cases) {
    $directory = Join-Path $PSScriptRoot $case.Directory
    $project = Join-Path $directory $case.Project
    $reference = Join-Path $directory $case.Reference
    $cppTir = (& $CppExecutable --lower-project $project 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "C++ lowering failed for $($case.Directory)`n$cppTir"
    }
    $rustTir = (& $RustExecutable --lower-project $project 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "Rust lowering failed for $($case.Directory)`n$rustTir"
    }
    $expectedTir = (Get-Content -LiteralPath $reference -Raw).TrimEnd("`r", "`n")
    $cppNormalized = $cppTir.TrimEnd("`r", "`n")
    $rustNormalized = $rustTir.TrimEnd("`r", "`n")
    if ($cppNormalized -cne $expectedTir) {
        throw "Pinned C++ T-IR differs from the checked-in fixture: $($case.Directory)"
    }
    if ($rustNormalized -cne $cppNormalized) {
        throw "Rust T-IR differs from pinned C++: $($case.Directory)"
    }
    "PASS $($case.Directory): byte-identical Rust/C++ T-IR"

    foreach ($bound in $case.Bounds) {
        $cppBundle = Join-Path $parityRunRoot ("$($case.Directory)-$($bound.Transitions)")
        $cppOutput = (& $CppExecutable --bmc $project --property $case.Property --frames $bound.Transitions --bundle-dir $cppBundle 2>&1 | Out-String)
        if ($LASTEXITCODE -ne 0 -or $cppOutput -notmatch [regex]::Escape("Q3A_BMC_STATUS $($bound.Cpp)")) {
            throw "C++ BMC mismatch for $($case.Directory) at bound $($bound.Transitions)`n$cppOutput"
        }
        $rustOutput = (& $RustExecutable --rust-bmc-project $project --property $case.Property --transitions $bound.Transitions 2>&1 | Out-String)
        if ($LASTEXITCODE -ne 0 -or $rustOutput -notmatch [regex]::Escape("Q3A_RUST_BMC_STATUS $($bound.Rust)")) {
            throw "Rust BMC mismatch for $($case.Directory) at bound $($bound.Transitions)`n$rustOutput"
        }
        if ($bound.Counterexample -and $rustOutput -notmatch "Q3A_RUST_BMC_CEX frame=1 .* $($bound.Counterexample)") {
            throw "Rust packed counterexample mismatch for $($case.Directory)`n$rustOutput"
        }
        if ($bound.CppCounterexample -and $cppOutput -notmatch $bound.CppCounterexample) {
            throw "C++ packed counterexample mismatch for $($case.Directory)`n$cppOutput"
        }
        if ($bound.Counterexample) {
            $cppTrace = Get-CppSignalTrace $cppOutput 'q'
            $rustTrace = Get-RustSignalTrace $rustOutput 'q'
            if ($cppTrace.Count -ne $rustTrace.Count -or $cppTrace.Count -ne ($bound.Transitions + 1)) {
                throw "Full witness trace length differs for $($case.Directory) at bound $($bound.Transitions)`nC++=$($cppTrace.Count) Rust=$($rustTrace.Count)"
            }
            if ($cppTrace[0] -cne $rustTrace[0]) {
                throw "Initial q value differs for $($case.Directory)`nC++=$($cppTrace[0]) Rust=$($rustTrace[0])"
            }
            "PASS full q witness coverage and failed sample: $($case.Directory) frames=$($cppTrace.Count)"
        }

        $fallbackLog = Join-Path $parityRunRoot ("fallback-$($case.Directory)-$($bound.Transitions).log")

        $previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
        $env:RUST_ANYTHING_FALLBACK_LOG = $fallbackLog
        Push-Location $parityRunRoot
        try {
            $appOutput = (& $RustExecutable --bmc $project --property $case.Property --frames $bound.Transitions 2>&1 | Out-String)
            $appExit = $LASTEXITCODE
        }
        finally {
            Pop-Location
            $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
        }
        if ($appExit -ne 0 -or $appOutput -notmatch [regex]::Escape("Q3A_BMC_STATUS $($bound.Cpp)")) {
            throw "Rust product --bmc mismatch for $($case.Directory) at bound $($bound.Transitions)`n$appOutput"
        }
        if ($bound.Cpp -eq 'BOUNDED_PASS' -and $appOutput -match 'Q3A_BMC_REPLAY|Q3A_BUNDLE_CREATED') {
            throw "Rust product PASS path emitted unexpected witness artifacts`n$appOutput"
        }
        if ($bound.Cpp -eq 'BOUNDED_FAIL') {
            $productTraceFrames = [regex]::Matches($appOutput, '(?m)^Q3A_BMC_TRACE_FRAME frame=\d+').Count
            if ($appOutput -notmatch 'Q3A_BMC_REPLAY VALIDATED' -or
                $productTraceFrames -ne ($bound.Transitions + 1)) {
                throw "Rust product counterexample did not emit its complete independently replayed trace`n$appOutput"
            }
        }
        if ($bound.Cpp -eq 'BOUNDED_PASS' -and (Test-Path -LiteralPath (Join-Path $parityRunRoot 'q3aformal-results'))) {
            throw 'Product PASS unexpectedly created default witness artifacts'
        }
        if ($bound.Cpp -eq 'BOUNDED_FAIL' -and (Test-Path -LiteralPath (Join-Path $parityRunRoot 'q3aformal-results'))) {
            throw 'Product FAIL unexpectedly created default witness artifacts'
        }
        $fallbackArguments = ''
        if (Test-Path -LiteralPath $fallbackLog) {
            $fallbackArguments = [System.IO.File]::ReadAllText($fallbackLog).Trim()
        }
        if ($fallbackArguments) {
            throw "Rust product BMC unexpectedly used the C++ fallback (journal $fallbackLog): $fallbackArguments"
        }
        "PASS product --bmc: $($case.Directory) status=$($bound.Cpp)"
        "PASS $($case.Property) transitions=$($bound.Transitions): C++=$($bound.Cpp), Rust=$($bound.Rust)"
    }
}

$vectorCaseProject = (Resolve-Path (Join-Path $PSScriptRoot "..\..\source-manager\fixtures\lower-vector-case\project.q3a")).Path
$vectorCaseProperty = 'a_q_self_equality'
$cppVectorTir = (& $CppExecutable --lower-project $vectorCaseProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0) { throw "C++ multi-bit case lowering failed`n$cppVectorTir" }
$rustVectorTir = (& $RustExecutable --lower-project $vectorCaseProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $rustVectorTir -cne $cppVectorTir) {
    throw "Rust multi-bit case lowering differs from frozen C++`n$rustVectorTir"
}
$cppVectorBmc = (& $CppExecutable --bmc $vectorCaseProject --property $vectorCaseProperty --frames 1 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppVectorBmc -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $cppVectorBmc -notmatch 'Q3A_BMC_VACUITY NONVACUOUS') {
    throw "C++ multi-bit case BMC reference failed`n$cppVectorBmc"
}
$vectorFallbackLog = Join-Path $parityRunRoot 'fallback-vector-case.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$env:RUST_ANYTHING_FALLBACK_LOG = $vectorFallbackLog
Push-Location $parityRunRoot
try {
    $rustVectorBmc = (& $RustExecutable --bmc $vectorCaseProject --property $vectorCaseProperty --frames 1 2>&1 | Out-String)
    $rustVectorExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
}
$vectorFallbackArguments = if (Test-Path -LiteralPath $vectorFallbackLog) { [System.IO.File]::ReadAllText($vectorFallbackLog).Trim() } else { '' }
if ($rustVectorExit -ne 0 -or $rustVectorBmc -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $rustVectorBmc -notmatch 'Q3A_BMC_VACUITY NONVACUOUS' -or $vectorFallbackArguments) {
    throw "Rust native product BMC did not match the multi-bit case reference`n$rustVectorBmc`nfallback=$vectorFallbackArguments"
}
'PASS multi-bit case: frozen C++ T-IR parity and native Rust product BMC status/vacuity'

$singleStatementProject = (Resolve-Path (Join-Path $PSScriptRoot "..\..\source-manager\fixtures\lower-single-statement\project.q3a")).Path
$singleStatementReference = Join-Path (Split-Path $singleStatementProject) 'reference.json'
$cppSingleStatementTir = (& $CppExecutable --lower-project $singleStatementProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $cppSingleStatementTir -cne (Get-Content -LiteralPath $singleStatementReference -Raw).TrimEnd("`r", "`n")) {
    throw "Frozen C++ single-statement always_ff T-IR differs from the checked-in fixture`n$cppSingleStatementTir"
}
$rustSingleStatementTir = (& $RustExecutable --lower-project $singleStatementProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $rustSingleStatementTir -cne $cppSingleStatementTir) {
    throw "Rust single-statement always_ff lowering differs from frozen C++`n$rustSingleStatementTir"
}
'PASS single-statement always_ff: frozen C++ and Rust T-IR parity'

$vectorCasezProject = (Resolve-Path (Join-Path $PSScriptRoot "..\..\source-manager\fixtures\lower-vector-casez\project.q3a")).Path
$vectorCasezReference = Join-Path (Split-Path $vectorCasezProject) 'reference.json'
$vectorCasezProperty = 'a_q_self_equality'
$cppVectorCasezTir = (& $CppExecutable --lower-project $vectorCasezProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $cppVectorCasezTir -cne (Get-Content -LiteralPath $vectorCasezReference -Raw).TrimEnd("`r", "`n")) {
    throw "Frozen C++ multi-bit casez T-IR differs from the checked-in fixture`n$cppVectorCasezTir"
}
$rustVectorCasezTir = (& $RustExecutable --lower-project $vectorCasezProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $rustVectorCasezTir -cne $cppVectorCasezTir) {
    throw "Rust multi-bit casez lowering differs from frozen C++`n$rustVectorCasezTir"
}
$cppVectorCasezBmc = (& $CppExecutable --bmc $vectorCasezProject --property $vectorCasezProperty --frames 1 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppVectorCasezBmc -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $cppVectorCasezBmc -notmatch 'Q3A_BMC_VACUITY NONVACUOUS') {
    throw "C++ multi-bit casez BMC reference failed`n$cppVectorCasezBmc"
}
$rustVectorCasezDiagnostic = (& $RustExecutable --rust-bmc-project $vectorCasezProject --property $vectorCasezProperty --transitions 1 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $rustVectorCasezDiagnostic -notmatch 'Q3A_RUST_BMC_STATUS BOUNDED_PASS_DRAT_CHECKED') {
    throw "Rust native multi-bit casez diagnostic BMC failed`n$rustVectorCasezDiagnostic"
}
$casezFallbackLog = Join-Path $parityRunRoot 'fallback-vector-casez.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$env:RUST_ANYTHING_FALLBACK_LOG = $casezFallbackLog
Push-Location $parityRunRoot
try {
    $rustVectorCasezBmc = (& $RustExecutable --bmc $vectorCasezProject --property $vectorCasezProperty --frames 1 2>&1 | Out-String)
    $rustVectorCasezExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
}
$casezFallbackArguments = if (Test-Path -LiteralPath $casezFallbackLog) { [System.IO.File]::ReadAllText($casezFallbackLog).Trim() } else { '' }
if ($rustVectorCasezExit -ne 0 -or $rustVectorCasezBmc -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $rustVectorCasezBmc -notmatch 'Q3A_BMC_VACUITY NONVACUOUS' -or $casezFallbackArguments) {
    throw "Rust native product BMC did not match the multi-bit casez reference`n$rustVectorCasezBmc`nfallback=$casezFallbackArguments"
}
'PASS multi-bit casez: frozen C++ T-IR parity, DRAT-checked Rust BMC, and native product path without fallback'

$multiplyProject = (Resolve-Path (Join-Path $PSScriptRoot "..\..\source-manager\fixtures\lower-vector-multiply\project.q3a")).Path
$multiplyReference = Join-Path (Split-Path $multiplyProject) 'reference.json'
$multiplyProperty = 'p_matches_product'
$cppMultiplyTir = (& $CppExecutable --lower-project $multiplyProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $cppMultiplyTir -cne (Get-Content -LiteralPath $multiplyReference -Raw).TrimEnd("`r", "`n")) {
    throw "Current C++ R0.10 multiplication T-IR differs from its checked-in fixture`n$cppMultiplyTir"
}
$rustMultiplyTir = (& $RustExecutable --lower-project $multiplyProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $rustMultiplyTir -cne $cppMultiplyTir) {
    throw "Rust packed multiplication T-IR differs from current C++`n$rustMultiplyTir"
}
$cppMultiplyBmc = (& $CppExecutable --bmc $multiplyProject --property $multiplyProperty --frames 0 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppMultiplyBmc -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $cppMultiplyBmc -notmatch 'Q3A_BMC_VACUITY NONVACUOUS') {
    throw "Current C++ R0.10 multiplication BMC reference failed`n$cppMultiplyBmc"
}
$rustMultiplyDiagnostic = (& $RustExecutable --rust-bmc-project $multiplyProject --property $multiplyProperty --transitions 0 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $rustMultiplyDiagnostic -notmatch 'Q3A_RUST_BMC_STATUS BOUNDED_PASS_DRAT_CHECKED') {
    throw "Rust multiplication BMC diagnostic failed`n$rustMultiplyDiagnostic"
}
$multiplyFallbackLog = Join-Path $parityRunRoot 'fallback-vector-multiply.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$env:RUST_ANYTHING_FALLBACK_LOG = $multiplyFallbackLog
Push-Location $parityRunRoot
try {
    $rustMultiplyBmc = (& $RustExecutable --bmc $multiplyProject --property $multiplyProperty --frames 0 2>&1 | Out-String)
    $rustMultiplyExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
}
$multiplyFallbackArguments = if (Test-Path -LiteralPath $multiplyFallbackLog) { [System.IO.File]::ReadAllText($multiplyFallbackLog).Trim() } else { '' }
if ($rustMultiplyExit -ne 0 -or $rustMultiplyBmc -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $rustMultiplyBmc -notmatch 'Q3A_BMC_VACUITY NONVACUOUS' -or $multiplyFallbackArguments) {
    throw "Rust product multiplication BMC did not match C++ without fallback`n$rustMultiplyBmc`nfallback=$multiplyFallbackArguments"
}
'PASS R0.10 packed multiplication: T-IR parity, DRAT-checked BMC, and native product route'

$cppMultiplyFail = (& $CppExecutable --bmc $multiplyProject --property p_is_zero --frames 0 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppMultiplyFail -notmatch 'Q3A_BMC_STATUS BOUNDED_FAIL' -or
    $cppMultiplyFail -notmatch 'Q3A_BMC_REPLAY VALIDATED') {
    throw "Current C++ R0.10 multiplication counterexample reference failed`n$cppMultiplyFail"
}
$rustMultiplyFail = (& $RustExecutable --rust-bmc-project $multiplyProject --property p_is_zero --transitions 0 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $rustMultiplyFail -notmatch 'Q3A_RUST_BMC_STATUS BOUNDED_FAIL_CNF_WITNESS_VALIDATED' -or
    $rustMultiplyFail -notmatch 'Q3A_RUST_BMC_CEX frame=0 ') {
    throw "Rust multiplication counterexample did not pass independent replay`n$rustMultiplyFail"
}
$rustMultiplyTrace = [regex]::Match($rustMultiplyFail, '(?m)^Q3A_RUST_BMC_TRACE_FRAME frame=0 .* a=0x([0-9a-f]+) b=0x([0-9a-f]+) p=0x([0-9a-f]+)\r?$')
if (-not $rustMultiplyTrace.Success -or
    (([Convert]::ToInt64($rustMultiplyTrace.Groups[1].Value, 16) * [Convert]::ToInt64($rustMultiplyTrace.Groups[2].Value, 16)) % 8) -ne
        [Convert]::ToInt64($rustMultiplyTrace.Groups[3].Value, 16) -or
    [Convert]::ToInt64($rustMultiplyTrace.Groups[3].Value, 16) -eq 0) {
    throw "Rust multiplication witness values are inconsistent`n$rustMultiplyFail"
}
$multiplyFailFallbackLog = Join-Path $parityRunRoot 'fallback-vector-multiply-fail.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $multiplyFailFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $rustProductMultiplyFail = (& $RustExecutable --bmc $multiplyProject --property p_is_zero --frames 0 2>&1 | Out-String)
    $rustProductMultiplyFailExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$multiplyFailFallbackArguments = if (Test-Path -LiteralPath $multiplyFailFallbackLog) { [System.IO.File]::ReadAllText($multiplyFailFallbackLog).Trim() } else { '' }
if ($rustProductMultiplyFailExit -ne 0 -or $rustProductMultiplyFail -notmatch 'Q3A_BMC_STATUS BOUNDED_FAIL' -or
    $rustProductMultiplyFail -notmatch 'Q3A_BMC_REPLAY VALIDATED' -or
    $rustProductMultiplyFail -notmatch 'Q3A_BMC_TRACE_FRAME frame=0' -or $multiplyFailFallbackArguments) {
    throw "Rust product multiplication FAIL did not emit its independently replayed witness without fallback`n$rustProductMultiplyFail`nfallback=$multiplyFailFallbackArguments"
}
'PASS R0.10 multiplication FAIL: Rust product emits independently replayed witness without C++ fallback'

$bundleCase = $cases[0]
$bundleProject = Join-Path (Join-Path $PSScriptRoot $bundleCase.Directory) $bundleCase.Project
$requestedBundle = Join-Path $parityRunRoot 'rust-requested-bundle'
$bundleFallbackLog = Join-Path $parityRunRoot 'fallback-requested-bundle.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$env:RUST_ANYTHING_FALLBACK_LOG = $bundleFallbackLog
Push-Location $parityRunRoot
try {
    $bundleOutput = (& $RustExecutable --bmc $bundleProject --property $bundleCase.Property --frames 0 --bundle-dir $requestedBundle 2>&1 | Out-String)
    $bundleExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
}
$bundleFallbackArguments = if (Test-Path -LiteralPath $bundleFallbackLog) { [System.IO.File]::ReadAllText($bundleFallbackLog).Trim() } else { '' }
if ($bundleExit -ne 0 -or $bundleOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $bundleOutput -notmatch 'Q3A_BUNDLE_CREATED' -or $bundleFallbackArguments) {
    throw "Explicit PASS bundle request did not use native Rust without fallback`n$bundleOutput`n$fallback=$bundleFallbackArguments"
}
$bundleVerification = (& $RustExecutable --verify-bundle $requestedBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $bundleVerification -notmatch 'Q3A_BUNDLE_QUERY_REGENERATION MATCHED' -or
    $bundleVerification -notmatch 'Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED' -or
    $bundleVerification -notmatch 'Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED') {
    throw "Rust could not regenerate and DRAT-check the explicit PASS bundle`n$bundleVerification"
}
'PASS explicit PASS bundle request: Rust creates and revalidates without fallback'
$cppRustPassVerification = (& $CppExecutable --verify-bundle $requestedBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $cppRustPassVerification -notmatch 'Q3A_BUNDLE_STATUS HISTORIC' -or
    $cppRustPassVerification -match 'Q3A_BUNDLE_ERROR') {
    throw "Frozen C++ reader did not safely classify Rust PASS evidence with a nonmatching SAT fingerprint`n$cppRustPassVerification"
}
'PASS frozen C++ reader classifies the Rust SAT fingerprint as HISTORIC without rejecting the bundle'

$cppPassBundle = Join-Path $parityRunRoot 'cpp-reference-bmc-pass'
$cppPassOutput = (& $CppExecutable --bmc $bundleProject --property $bundleCase.Property --frames 0 --bundle-dir $cppPassBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppPassOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $cppPassOutput -notmatch 'Q3A_BUNDLE_CREATED') {
    throw "Frozen C++ reference could not create a PASS bundle for fallback verification`n$cppPassOutput"
}
$passBundleFallbackLog = Join-Path $parityRunRoot 'fallback-rust-verify-pass-bundle.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $passBundleFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $rustPassBundleVerification = (& $RustExecutable --verify-bundle $cppPassBundle 2>&1 | Out-String)
    $rustPassBundleVerificationExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$passBundleFallbackArguments = if (Test-Path -LiteralPath $passBundleFallbackLog) { [System.IO.File]::ReadAllText($passBundleFallbackLog).Trim() } else { '' }
if ($rustPassBundleVerificationExit -ne 0 -or
    $rustPassBundleVerification -notmatch 'Q3A_BUNDLE_STATUS REVALIDATED' -or
    -not $passBundleFallbackArguments.Contains('--verify-bundle')) {
    throw "Rust did not preserve the reference verifier path for an unsupported PASS bundle`n$rustPassBundleVerification`nfallback=$passBundleFallbackArguments"
}
'PASS unsupported BMC PASS bundle: reference verifier fallback preserved'

$witnessBundle = Join-Path $parityRunRoot 'rust-verified-bmc-witness'
$cppWitnessOutput = (& $CppExecutable --bmc $multiplyProject --property p_is_zero --frames 0 --bundle-dir $witnessBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppWitnessOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_FAIL' -or
    $cppWitnessOutput -notmatch 'Q3A_BUNDLE_CREATED') {
    throw "C++ reference could not create the BMC witness bundle for Rust verification`n$cppWitnessOutput"
}
$verifyFallbackLog = Join-Path $parityRunRoot 'fallback-rust-verify-bundle.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $verifyFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $rustWitnessVerification = (& $RustExecutable --verify-bundle $witnessBundle 2>&1 | Out-String)
    $rustWitnessVerificationExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$verifyFallbackArguments = if (Test-Path -LiteralPath $verifyFallbackLog) { [System.IO.File]::ReadAllText($verifyFallbackLog).Trim() } else { '' }
if ($rustWitnessVerificationExit -ne 0 -or
    $rustWitnessVerification -notmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED frames=1 candidate_frame=0' -or
    $rustWitnessVerification -notmatch 'Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED' -or
    $rustWitnessVerification -notmatch 'Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED' -or
    $rustWitnessVerification -notmatch 'Q3A_BUNDLE_SCOPE REPLAYED_BMC_WITNESS_AND_RECOMPILED_SOURCE_TIR' -or
    $rustWitnessVerification -notmatch 'Q3A_BUNDLE_STATUS REVALIDATED' -or $verifyFallbackArguments) {
    throw "Rust did not revalidate the saved BMC witness without falling back`n$rustWitnessVerification`nfallback=$verifyFallbackArguments"
}
'PASS Rust --verify-bundle: C++ BMC witness replayed against serialized T-IR without fallback'

$semanticInvalidBundle = Join-Path $parityRunRoot 'rust-verify-bundle-semantic-invalid'
Copy-Item -LiteralPath $witnessBundle -Destination $semanticInvalidBundle -Recurse
$semanticTracePath = Join-Path $semanticInvalidBundle 'properties\p_is_zero\trace.json'
$semanticTrace = Get-Content -LiteralPath $semanticTracePath -Raw | ConvertFrom-Json
$semanticTrace.frames[0].signals.p = '0x0'
[System.IO.File]::WriteAllText($semanticTracePath, (ConvertTo-Json -InputObject $semanticTrace -Depth 64 -Compress))
$semanticManifestPath = Join-Path $semanticInvalidBundle 'manifest.json'
$semanticManifest = Get-Content -LiteralPath $semanticManifestPath -Raw | ConvertFrom-Json
foreach ($artifact in $semanticManifest.artifacts) {
    if ($artifact.path -ceq 'properties/p_is_zero/trace.json') {
        $artifact.size_bytes = [long](Get-Item -LiteralPath $semanticTracePath).Length
        $artifact.sha256 = (Get-FileHash -LiteralPath $semanticTracePath -Algorithm SHA256).Hash.ToLowerInvariant()
    }
}
[System.IO.File]::WriteAllText($semanticManifestPath, (ConvertTo-Json -InputObject $semanticManifest -Depth 64 -Compress))
$semanticManifestHash = (Get-FileHash -LiteralPath $semanticManifestPath -Algorithm SHA256).Hash.ToLowerInvariant()
[System.IO.File]::WriteAllText((Join-Path $semanticInvalidBundle 'manifest.sha256'), "$semanticManifestHash`r`n")
$semanticFallbackLog = Join-Path $parityRunRoot 'fallback-rust-verify-semantic-invalid.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $semanticFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $semanticInvalidOutput = (& $RustExecutable --verify-bundle $semanticInvalidBundle 2>&1 | Out-String)
    $semanticInvalidExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$semanticFallbackArguments = if (Test-Path -LiteralPath $semanticFallbackLog) { [System.IO.File]::ReadAllText($semanticFallbackLog).Trim() } else { '' }
if ($semanticInvalidExit -eq 0 -or $semanticInvalidOutput -notmatch 'Q3A_BUNDLE_ERROR' -or
    $semanticInvalidOutput -match 'SHA-256 mismatch' -or $semanticFallbackArguments) {
    throw "Rust did not reject a hash-consistent but semantically invalid witness without fallback`n$semanticInvalidOutput`nfallback=$semanticFallbackArguments"
}
'PASS Rust --verify-bundle: hash-consistent forged trace rejected by independent replay'

$divmodProject = (Resolve-Path (Join-Path $PSScriptRoot "..\..\source-manager\fixtures\lower-vector-divmod\project.q3a")).Path
$divmodReference = Join-Path (Split-Path $divmodProject) 'reference.json'
$cppDivmodTir = (& $CppExecutable --lower-project $divmodProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $cppDivmodTir -cne (Get-Content -LiteralPath $divmodReference -Raw).TrimEnd("`r", "`n")) {
    throw "Current C++ R0.10 division/modulo T-IR differs from its checked-in fixture`n$cppDivmodTir"
}
$rustDivmodTir = (& $RustExecutable --lower-project $divmodProject 2>&1 | Out-String).TrimEnd("`r", "`n")
if ($LASTEXITCODE -ne 0 -or $rustDivmodTir -cne $cppDivmodTir) {
    throw "Rust division/modulo T-IR differs from current C++`n$rustDivmodTir"
}
'PASS R0.10 packed division/modulo: byte-identical T-IR'

$divmodCases = @(
    @{ Property = 'q_matches_quotient'; Cpp = 'BOUNDED_FAIL'; Rust = 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED' },
    @{ Property = 'r_matches_remainder'; Cpp = 'BOUNDED_FAIL'; Rust = 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED' },
    @{ Property = 'q_nonzero_matches_quotient'; Cpp = 'BOUNDED_PASS'; Rust = 'BOUNDED_PASS_DRAT_CHECKED' },
    @{ Property = 'r_nonzero_matches_remainder'; Cpp = 'BOUNDED_PASS'; Rust = 'BOUNDED_PASS_DRAT_CHECKED' }
)
foreach ($case in $divmodCases) {
    $cppOutput = (& $CppExecutable --bmc $divmodProject --property $case.Property --frames 0 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0 -or $cppOutput -notmatch [regex]::Escape("Q3A_BMC_STATUS $($case.Cpp)")) {
        throw "Current C++ R0.10 division/modulo reference failed for $($case.Property)`n$cppOutput"
    }
    $rustOutput = (& $RustExecutable --rust-bmc-project $divmodProject --property $case.Property --transitions 0 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0 -or $rustOutput -notmatch [regex]::Escape("Q3A_RUST_BMC_STATUS $($case.Rust)")) {
        throw "Rust R0.10 division/modulo result differs for $($case.Property)`n$rustOutput"
    }
    if ($case.Rust -eq 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED' -and $rustOutput -notmatch 'Q3A_RUST_BMC_CEX frame=0 ') {
        throw "Rust did not independently replay the division/modulo witness for $($case.Property)`n$rustOutput"
    }
    "PASS R0.10 div/mod $($case.Property): C++ $($case.Cpp), Rust $($case.Rust)"

    $productFallbackLog = Join-Path $parityRunRoot ("fallback-divmod-$($case.Property).log")
    $previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
    $previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
    $env:RUST_ANYTHING_FALLBACK_LOG = $productFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
    Push-Location $parityRunRoot
    try {
        $productOutput = (& $RustExecutable --bmc $divmodProject --property $case.Property --frames 0 2>&1 | Out-String)
        $productExit = $LASTEXITCODE
    }
    finally {
        Pop-Location
        $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
        $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
    }
    $productFallbackArguments = if (Test-Path -LiteralPath $productFallbackLog) { [System.IO.File]::ReadAllText($productFallbackLog).Trim() } else { '' }
    if ($productExit -ne 0 -or $productOutput -notmatch [regex]::Escape("Q3A_BMC_STATUS $($case.Cpp)") -or
        $productOutput -notmatch 'Q3A_BMC_VACUITY NONVACUOUS' -or $productFallbackArguments -or
        ($case.Cpp -eq 'BOUNDED_FAIL' -and $productOutput -notmatch 'Q3A_BMC_REPLAY VALIDATED')) {
        throw "Rust product div/mod BMC did not match C++ without fallback for $($case.Property)`n$productOutput`nfallback=$productFallbackArguments"
    }
    "PASS product div/mod $($case.Property): status parity without C++ fallback"
}

$directProject = (Resolve-Path (Join-Path $PSScriptRoot 'cpp-direct-assert\project.q3a')).Path
$rustProductBundle = Join-Path $parityRunRoot 'rust-product-bmc-failure'
$rustBundleFallbackLog = Join-Path $parityRunRoot 'fallback-rust-product-bmc-bundle.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $rustBundleFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $rustProductBundleOutput = (& $RustExecutable --bmc $directProject --property p_request --frames 0 --bundle-dir $rustProductBundle 2>&1 | Out-String)
    $rustProductBundleExit = $LASTEXITCODE
    $rustProductBundleVerify = (& $RustExecutable --verify-bundle $rustProductBundle 2>&1 | Out-String)
    $rustProductBundleVerifyExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$rustBundleFallbackArguments = if (Test-Path -LiteralPath $rustBundleFallbackLog) { [System.IO.File]::ReadAllText($rustBundleFallbackLog).Trim() } else { '' }
if ($rustProductBundleExit -ne 0 -or
    $rustProductBundleOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_FAIL' -or
    $rustProductBundleOutput -notmatch 'Q3A_BUNDLE_CREATED' -or
    $rustProductBundleVerifyExit -ne 0 -or
    $rustProductBundleVerify -notmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED' -or
    $rustProductBundleVerify -notmatch 'Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED' -or
    $rustProductBundleVerify -notmatch 'Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED' -or
    $rustProductBundleVerify -notmatch 'Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED' -or
    $rustProductBundleVerify -notmatch 'Q3A_BUNDLE_STATUS REVALIDATED' -or
    $rustBundleFallbackArguments) {
    throw "Rust product BMC did not create and revalidate its bounded failure bundle without fallback`n$rustProductBundleOutput`n$rustProductBundleVerify`nfallback=$rustBundleFallbackArguments"
}
$cppRustBundleVerification = (& $CppExecutable --verify-bundle $rustProductBundle 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or
    $cppRustBundleVerification -notmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED' -or
    $cppRustBundleVerification -notmatch 'Q3A_BUNDLE_BMC_WITNESS_QUERY UNVERIFIED' -or
    $cppRustBundleVerification -notmatch 'Q3A_BUNDLE_STATUS REVALIDATED') {
    throw "C++ reference did not safely replay the Rust-authored bundle with query limits disclosed`n$cppRustBundleVerification"
}
'PASS native Rust BMC failure bundle: Rust and C++ validate the saved trace and disclose unverified RTL/query evidence'

$rustPassBundle = Join-Path $parityRunRoot 'rust-product-bmc-pass'
$passBundleFallbackLog = Join-Path $parityRunRoot 'fallback-rust-product-bmc-pass-bundle.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $passBundleFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $productPassBundleOutput = (& $RustExecutable --bmc $directProject --property p_tautology --frames 0 --bundle-dir $rustPassBundle 2>&1 | Out-String)
    $productPassBundleExit = $LASTEXITCODE
    $productPassBundleVerify = (& $RustExecutable --verify-bundle $rustPassBundle 2>&1 | Out-String)
    $productPassBundleVerifyExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$passBundleFallbackArguments = if (Test-Path -LiteralPath $passBundleFallbackLog) { [System.IO.File]::ReadAllText($passBundleFallbackLog).Trim() } else { '' }
if ($productPassBundleExit -ne 0 -or
    $productPassBundleOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS' -or
    $productPassBundleOutput -notmatch 'Q3A_BUNDLE_CREATED' -or
    $productPassBundleVerifyExit -ne 0 -or
    $productPassBundleVerify -notmatch 'Q3A_BUNDLE_QUERY_REGENERATION MATCHED' -or
    $productPassBundleVerify -notmatch 'Q3A_BUNDLE_DRAT_ARTIFACT ACCEPTED' -or
    $productPassBundleVerify -notmatch 'Q3A_BUNDLE_SOURCE_MODEL UNVERIFIED' -or
    $productPassBundleVerify -notmatch 'Q3A_BUNDLE_SOURCE_TO_TIR RECOMPILED_MATCHED' -or
    $productPassBundleVerify -notmatch 'Q3A_BUNDLE_SOURCE_SEMANTICS INDEPENDENTLY_UNVERIFIED' -or
    $productPassBundleVerify -notmatch 'Q3A_BUNDLE_STATUS REVALIDATED' -or
    $passBundleFallbackArguments) {
    throw "Rust product BMC did not create and reexecute a DRAT-checked PASS bundle without fallback`n$productPassBundleOutput`n$productPassBundleVerify`nfallback=$passBundleFallbackArguments"
}
'PASS native Rust BMC PASS bundle: exact query regeneration and DRAT reexecution against saved T-IR'

$sourceMismatchBundle = Join-Path $parityRunRoot 'rust-product-source-tir-mismatch'
Copy-Item -LiteralPath $rustPassBundle -Destination $sourceMismatchBundle -Recurse
$sourceMismatchModelPath = Join-Path $sourceMismatchBundle 'model\model.json'
$sourceMismatchModel = [System.IO.File]::ReadAllText($sourceMismatchModelPath)
$sourceColumn = [regex]::Match($sourceMismatchModel, '"column":(\d+)')
if (-not $sourceColumn.Success) {
    throw 'Cannot locate a T-IR source column for the source-recompilation tamper check'
}
$nextColumn = [int]$sourceColumn.Groups[1].Value + 1
$alteredModel = $sourceMismatchModel.Remove($sourceColumn.Index, $sourceColumn.Length).Insert($sourceColumn.Index, "`"column`":$nextColumn")
[System.IO.File]::WriteAllText($sourceMismatchModelPath, $alteredModel, [System.Text.UTF8Encoding]::new($false))
$sourceMismatchManifestPath = Join-Path $sourceMismatchBundle 'manifest.json'
$sourceMismatchManifest = Get-Content -LiteralPath $sourceMismatchManifestPath -Raw | ConvertFrom-Json
$alteredModelInfo = Get-Item -LiteralPath $sourceMismatchModelPath
$alteredModelHash = (Get-FileHash -LiteralPath $sourceMismatchModelPath -Algorithm SHA256).Hash.ToLowerInvariant()
$sourceMismatchManifest.model.sha256 = $alteredModelHash
$sourceMismatchManifest.model.size_bytes = [long]$alteredModelInfo.Length
foreach ($artifact in $sourceMismatchManifest.artifacts) {
    if ($artifact.path -ceq 'model/model.json') {
        $artifact.size_bytes = [long]$alteredModelInfo.Length
        $artifact.sha256 = $alteredModelHash
    }
}
[System.IO.File]::WriteAllText($sourceMismatchManifestPath, (ConvertTo-Json -InputObject $sourceMismatchManifest -Depth 64 -Compress), [System.Text.UTF8Encoding]::new($false))
$sourceMismatchManifestHash = (Get-FileHash -LiteralPath $sourceMismatchManifestPath -Algorithm SHA256).Hash.ToLowerInvariant()
[System.IO.File]::WriteAllText((Join-Path $sourceMismatchBundle 'manifest.sha256'), "$sourceMismatchManifestHash`r`n", [System.Text.UTF8Encoding]::new($false))
$sourceMismatchFallbackLog = Join-Path $parityRunRoot 'fallback-source-tir-mismatch.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $sourceMismatchFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
try {
    $sourceMismatchOutput = (& $RustExecutable --verify-bundle $sourceMismatchBundle 2>&1 | Out-String)
    $sourceMismatchExit = $LASTEXITCODE
}
finally {
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$sourceMismatchFallbackArguments = if (Test-Path -LiteralPath $sourceMismatchFallbackLog) { [System.IO.File]::ReadAllText($sourceMismatchFallbackLog).Trim() } else { '' }
if ($sourceMismatchExit -eq 0 -or
    $sourceMismatchOutput -notmatch 're-elaborated RTL source does not reproduce the bundled canonical T-IR' -or
    $sourceMismatchFallbackArguments) {
    throw "Rust did not fail closed on a hash-consistent source/T-IR mismatch`n$sourceMismatchOutput`nfallback=$sourceMismatchFallbackArguments"
}
'PASS hash-consistent altered T-IR rejected by Rust source re-elaboration without fallback'

$expandedBundle = Join-Path $parityRunRoot 'cpp-fallback-r010-bmc-failure'
$expandedBundleFallbackLog = Join-Path $parityRunRoot 'fallback-r010-bmc-bundle.log'
$previousFallbackLog = $env:RUST_ANYTHING_FALLBACK_LOG
$previousReferenceBinary = $env:Q3AFORMAL_REFERENCE_BINARY
$env:RUST_ANYTHING_FALLBACK_LOG = $expandedBundleFallbackLog
$env:Q3AFORMAL_REFERENCE_BINARY = $CppExecutable
Push-Location $parityRunRoot
try {
    $expandedBundleOutput = (& $RustExecutable --bmc $divmodProject --property q_matches_quotient --frames 0 --bundle-dir $expandedBundle 2>&1 | Out-String)
    $expandedBundleExit = $LASTEXITCODE
}
finally {
    Pop-Location
    $env:RUST_ANYTHING_FALLBACK_LOG = $previousFallbackLog
    $env:Q3AFORMAL_REFERENCE_BINARY = $previousReferenceBinary
}
$expandedBundleFallbackArguments = if (Test-Path -LiteralPath $expandedBundleFallbackLog) { [System.IO.File]::ReadAllText($expandedBundleFallbackLog).Trim() } else { '' }
if ($expandedBundleExit -ne 0 -or
    $expandedBundleOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_FAIL' -or
    $expandedBundleOutput -notmatch 'Q3A_BUNDLE_CREATED' -or
    -not $expandedBundleFallbackArguments.Contains('--bundle-dir') -or
    -not (Test-Path -LiteralPath (Join-Path $expandedBundle 'manifest.json'))) {
    throw "Unsupported R0.10 source snapshot did not safely retain C++ bundle generation`n$expandedBundleOutput`nfallback=$expandedBundleFallbackArguments"
}
'PASS R0.10 BMC bundle remains on the C++ reference path when Rust source snapshotting declines the project'
