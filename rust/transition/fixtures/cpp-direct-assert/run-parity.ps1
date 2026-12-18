param(
    [Parameter(Mandatory = $true)]
    [string] $CppExecutable,
    [string] $RustExecutable = (Join-Path $PSScriptRoot "..\..\..\app\target\debug\q3aformal-sourcecheck.exe")
)

$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'project.q3a'
$referenceTir = Join-Path $PSScriptRoot 'scalar_direct.tir.json'

if (-not (Test-Path -LiteralPath $CppExecutable -PathType Leaf)) {
    throw "C++ reference executable not found: $CppExecutable"
}
if (-not (Test-Path -LiteralPath $RustExecutable -PathType Leaf)) {
    throw "Rust executable not found: $RustExecutable"
}

$cases = @(
    @{ Property = 'p_tautology'; CppStatus = 'BOUNDED_PASS'; RustStatus = 'BOUNDED_PASS_DRAT_CHECKED'; Counterexample = $false },
    @{ Property = 'p_request'; CppStatus = 'BOUNDED_FAIL'; RustStatus = 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED'; Counterexample = $true }
)

$cppTir = (& $CppExecutable --lower-project $project 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0) {
    throw "C++ reference RTL lowering failed with exit code $LASTEXITCODE`n$cppTir"
}
$rustTir = (& $RustExecutable --lower-project $project 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0) {
    throw "Rust RTL lowering failed with exit code $LASTEXITCODE`n$rustTir"
}
$expectedTir = Get-Content -LiteralPath $referenceTir -Raw
$cppNormalized = $cppTir.TrimEnd("`r", "`n")
$rustNormalized = $rustTir.TrimEnd("`r", "`n")
$expectedNormalized = $expectedTir.TrimEnd("`r", "`n")
if ($cppNormalized -cne $expectedNormalized) {
    throw 'The pinned C++ executable no longer matches the checked-in T-IR reference fixture.'
}
if ($rustNormalized -cne $cppNormalized) {
    throw 'Rust lowered T-IR differs from the pinned C++ T-IR output.'
}

foreach ($case in $cases) {
    $cppOutput = (& $CppExecutable --bmc $project --property $case.Property --frames 0 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "C++ reference failed for $($case.Property) with exit code $LASTEXITCODE`n$cppOutput"
    }
    $cppExpected = "Q3A_BMC_STATUS $($case.CppStatus)"
    if ($cppOutput -notmatch [regex]::Escape($cppExpected)) {
        throw "C++ result mismatch for $($case.Property); expected '$cppExpected'`n$cppOutput"
    }

    $rustOutput = (& $RustExecutable --rust-bmc-project $project --property $case.Property --transitions 0 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "Rust project BMC failed for $($case.Property) with exit code $LASTEXITCODE`n$rustOutput"
    }
    $rustExpected = "Q3A_RUST_BMC_STATUS $($case.RustStatus)"
    if ($rustOutput -notmatch [regex]::Escape($rustExpected)) {
        throw "Rust result mismatch for $($case.Property); expected '$rustExpected'`n$rustOutput"
    }

    if ($case.Counterexample -and $rustOutput -notmatch 'Q3A_RUST_BMC_CEX frame=0 clk=1 req=0') {
        throw "Rust counterexample mismatch for $($case.Property); expected frame 0 with req=0`n$rustOutput"
    }

    "PASS $($case.Property): C++=$($case.CppStatus), Rust=$($case.RustStatus)"
}

    $stateProject = Join-Path $PSScriptRoot '..\cpp-state-assert\project.q3a'
    $stateReferenceTir = Join-Path $PSScriptRoot '..\cpp-state-assert\scalar_step.tir.json'
    $cppStateTir = (& $CppExecutable --lower-project $stateProject 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "C++ state RTL lowering failed with exit code $LASTEXITCODE`n$cppStateTir"
    }
    $rustStateTir = (& $RustExecutable --lower-project $stateProject 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "Rust state RTL lowering failed with exit code $LASTEXITCODE`n$rustStateTir"
    }
    $cppStateNormalized = $cppStateTir.TrimEnd("`r", "`n")
    $rustStateNormalized = $rustStateTir.TrimEnd("`r", "`n")
    $stateExpected = (Get-Content -LiteralPath $stateReferenceTir -Raw).TrimEnd("`r", "`n")
    if ($cppStateNormalized -cne $stateExpected) {
        throw 'The pinned C++ executable no longer matches the checked-in state T-IR fixture.'
    }
    if ($rustStateNormalized -cne $cppStateNormalized) {
        throw 'Rust state RTL lowering differs from the pinned C++ T-IR output.'
    }
    foreach ($case in @(
        @{ Transitions = 0; CppStatus = 'BOUNDED_PASS'; RustStatus = 'BOUNDED_PASS_DRAT_CHECKED'; Counterexample = $false },
        @{ Transitions = 1; CppStatus = 'BOUNDED_FAIL'; RustStatus = 'BOUNDED_FAIL_CNF_WITNESS_VALIDATED'; Counterexample = $true }
    )) {
        $cppOutput = (& $CppExecutable --bmc $stateProject --property p_q_stays_low --frames $case.Transitions 2>&1 | Out-String)
        if ($LASTEXITCODE -ne 0 -or $cppOutput -notmatch [regex]::Escape("Q3A_BMC_STATUS $($case.CppStatus)")) {
            throw "C++ state BMC mismatch at transition $($case.Transitions)`n$cppOutput"
        }
        $rustOutput = (& $RustExecutable --rust-bmc-project $stateProject --property p_q_stays_low --transitions $case.Transitions 2>&1 | Out-String)
        if ($LASTEXITCODE -ne 0 -or $rustOutput -notmatch [regex]::Escape("Q3A_RUST_BMC_STATUS $($case.RustStatus)")) {
            throw "Rust state BMC mismatch at transition $($case.Transitions)`n$rustOutput"
        }
        if ($case.Counterexample -and $rustOutput -notmatch 'Q3A_RUST_BMC_CEX frame=1 clk=1 q=1') {
            throw "Rust state counterexample mismatch at transition $($case.Transitions)`n$rustOutput"
        }
        "PASS p_q_stays_low at $($case.Transitions) transitions: C++=$($case.CppStatus), Rust=$($case.RustStatus)"
    }
