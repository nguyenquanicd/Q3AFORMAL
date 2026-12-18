param(
    [Parameter(Mandatory = $true)]
    [string] $CppExecutable,
    [string] $RustExecutable = (Join-Path $PSScriptRoot "..\..\..\app\target\debug\q3aformal-sourcecheck.exe")
)

$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'project.q3a'
$referenceTir = Join-Path $PSScriptRoot 'scalar_sync_reset.tir.json'
$property = 'p_reset_keeps_q_zero'

foreach ($executable in @($CppExecutable, $RustExecutable)) {
    if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
        throw "Executable not found: $executable"
    }
}

$cppTir = (& $CppExecutable --lower-project $project 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0) {
    throw "C++ RTL lowering failed with exit code $LASTEXITCODE`n$cppTir"
}
$rustTir = (& $RustExecutable --lower-project $project 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0) {
    throw "Rust RTL lowering failed with exit code $LASTEXITCODE`n$rustTir"
}
$expected = (Get-Content -LiteralPath $referenceTir -Raw).TrimEnd("`r", "`n")
$cppNormalized = $cppTir.TrimEnd("`r", "`n")
$rustNormalized = $rustTir.TrimEnd("`r", "`n")
if ($cppNormalized -cne $expected) {
    throw 'The pinned C++ executable no longer matches the checked-in T-IR fixture.'
}
if ($rustNormalized -cne $cppNormalized) {
    throw 'Rust synchronous-reset RTL lowering differs from the pinned C++ T-IR output.'
}
'PASS synchronous-reset RTL lowering: Rust T-IR is byte-identical to pinned C++.'

$cppOutput = (& $CppExecutable --bmc $project --property $property --frames 3 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $cppOutput -notmatch 'Q3A_BMC_STATUS BOUNDED_PASS') {
    throw "C++ synchronous-reset BMC mismatch`n$cppOutput"
}
$rustOutput = (& $RustExecutable --rust-bmc-project $project --property $property --transitions 3 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $rustOutput -notmatch 'Q3A_RUST_BMC_STATUS BOUNDED_PASS_DRAT_CHECKED') {
    throw "Rust synchronous-reset BMC mismatch`n$rustOutput"
}
if ($cppOutput -notmatch 'Q3A_BMC_VACUITY NONVACUOUS') {
    throw "C++ baseline did not report the assertion as non-vacuous`n$cppOutput"
}
'PASS p_reset_keeps_q_zero at 3 transitions: C++=BOUNDED_PASS, Rust=BOUNDED_PASS_DRAT_CHECKED.'
'Scope: constant-active synchronous reset branch; bounded evidence only.'
