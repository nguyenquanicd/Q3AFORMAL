param(
    [string]$CppExecutable = ''
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$appManifest = Join-Path $repoRoot 'rust\app\Cargo.toml'
$directProject = Join-Path $repoRoot 'rust\transition\fixtures\cpp-direct-assert\project.q3a'
$stateProject = Join-Path $repoRoot 'rust\transition\fixtures\cpp-state-assert\project.q3a'
if ([string]::IsNullOrWhiteSpace($CppExecutable)) {
    $CppExecutable = Join-Path $repoRoot 'q3aformal\build\rust-port-baseline\q3aformal-sourcecheck.exe'
}
if (-not (Test-Path -LiteralPath $CppExecutable)) {
    throw "C++ oracle executable not found: $CppExecutable"
}

$prefixRoot = Join-Path $repoRoot 'rust\transition\target\cpp-induction-oracle'
New-Item -ItemType Directory -Path $prefixRoot -Force | Out-Null
$cases = @(
    @{ name = 'direct'; project = $directProject; property = 'p_tautology'; depths = @(1, 2) },
    @{ name = 'state'; project = $stateProject; property = 'p_q_stays_low'; depths = @(1, 2) }
)
$tirCases = @()
foreach ($case in $cases) {
    $rustTirOutput = @(& cargo run --quiet --manifest-path $appManifest --bin q3aformal-sourcecheck -- --lower-project $case.project 2>&1)
    $rustTirExitCode = $LASTEXITCODE
    $cppTirOutput = @(& $CppExecutable --lower-project $case.project 2>&1)
    $cppTirExitCode = $LASTEXITCODE
    if ($rustTirExitCode -ne 0 -or $cppTirExitCode -ne 0) {
        throw "Rust/C++ lowering failed for $($case.name): Rust exit=$rustTirExitCode; C++ exit=$cppTirExitCode"
    }
    $rustTirText = ($rustTirOutput -join "`n") -replace "`r`n", "`n"
    $cppTirText = ($cppTirOutput -join "`n") -replace "`r`n", "`n"
    if ($rustTirText -cne $cppTirText) {
        throw "Rust/C++ canonical T-IR differs for $($case.name); k-induction query comparison is not meaningful until the source model matches."
    }
    $tirCases += "Q3A_ORACLE_TIR case=$($case.name) parity=BYTE_IDENTICAL"
}
$cppCases = @()
$rustCases = @()
$productCases = @()
$queryCases = @()
foreach ($case in $cases) {
    foreach ($depth in $case.depths) {
        $stem = "$($case.name)-k$depth-$( [guid]::NewGuid().ToString('N') )"
        $prefix = Join-Path $prefixRoot $stem
        $rustPrefix = Join-Path $prefixRoot "$stem-rust"
        $bundle = Join-Path $prefixRoot "$stem-bundle"
        $rustOutput = @(& cargo run --quiet --manifest-path $appManifest --bin q3aformal-sourcecheck -- `
            --rust-induction-project $case.project --property $case.property --k $depth `
            --query-prefix $rustPrefix)
        $rustExitCode = $LASTEXITCODE
        if ($rustExitCode -gt 3) {
            throw "Rust project k-induction failed for $($case.name) at k=${depth}:`n$($rustOutput -join "`n")"
        }
        $rustText = $rustOutput -join "`n"
        $rustBase = $rustOutput | Where-Object {
            $_ -match '^Q3A_RUST_INDUCTION_OBLIGATION base (SAT|UNSAT) '
        } | Select-Object -First 1
        $rustStep = $rustOutput | Where-Object {
            $_ -match '^Q3A_RUST_INDUCTION_OBLIGATION step (SAT|UNSAT) '
        } | Select-Object -First 1
        $rustStatus = $rustOutput | Where-Object {
            $_ -match '^Q3A_RUST_INDUCTION_STATUS (PROVEN|FAIL|NOT_K_INDUCTIVE|INCONSISTENT_MODEL|UNKNOWN)$'
        } | Select-Object -First 1
        if (-not $rustBase -or -not $rustStatus) {
            throw "Rust output omitted a base/status result for $($case.name) at k=${depth}:`n$($rustOutput -join "`n")"
        }
        $rustBaseStatus = ($rustBase -split ' ')[2]
        $rustStepStatus = 'SKIPPED'
        if ($rustBaseStatus -eq 'UNSAT') {
            if (-not $rustStep) {
                throw "Rust output omitted the induction step for $($case.name) at k=${depth}:`n$($rustOutput -join "`n")"
            }
            $rustStepStatus = ($rustStep -split ' ')[2]
        } elseif ($rustText -notmatch '(?m)^Q3A_RUST_INDUCTION_REPLAY base VALIDATED frame=\d+$') {
            throw "Rust base counterexample was not replay-validated for $($case.name) at k=${depth}."
        }
        if ($rustStepStatus -eq 'SAT' -and
            $rustText -notmatch '(?m)^Q3A_RUST_INDUCTION_REPLAY step VALIDATED frame=\d+$') {
            throw "Rust induction-step countermodel was not replay-validated for $($case.name) at k=${depth}."
        }
        $rustFinalStatus = ($rustStatus -split ' ')[1]
        $expectedExitCode = switch ($rustFinalStatus) {
            'UNKNOWN' { 3 }
            'NOT_K_INDUCTIVE' { 1 }
            'INCONSISTENT_MODEL' { 1 }
            default { 0 }
        }
        if ($rustExitCode -ne $expectedExitCode) {
            throw "Rust exit code $rustExitCode disagrees with status $rustFinalStatus for $($case.name) at k=${depth}."
        }
        $rustCases += "Q3A_ORACLE_CASE case=$($case.name) k=$depth status=$rustFinalStatus base=$rustBaseStatus step=$rustStepStatus"

        $cppOutput = @(& $CppExecutable prove $case.project --engine induction `
            --property $case.property --k $depth --output-prefix $prefix --bundle-dir $bundle 2>&1)
        $cppExitCode = $LASTEXITCODE
        if ($cppExitCode -gt 3) {
            throw "C++ oracle failed for $($case.name) at k=${depth}:`n$($cppOutput -join "`n")"
        }
        $cppText = $cppOutput -join "`n"
        $base = $cppOutput | Where-Object { $_ -match '^Q3A_INDUCTION_OBLIGATION base (SAT|UNSAT)$' } |
            Select-Object -First 1
        $step = $cppOutput | Where-Object { $_ -match '^Q3A_INDUCTION_OBLIGATION step (SAT|UNSAT)$' } |
            Select-Object -First 1
        $status = $cppOutput | Where-Object { $_ -match '^Q3A_INDUCTION_STATUS (PROVEN|FAIL|NOT_\d+_INDUCTIVE|UNKNOWN)$' } |
            Select-Object -First 1
        if (-not $base -or -not $status) {
            throw "C++ output omitted a base/status result for $($case.name) at k=${depth}:`n$($cppOutput -join "`n")"
        }
        $baseStatus = ($base -split ' ')[2]
        $stepStatus = 'SKIPPED'
        if ($baseStatus -eq 'UNSAT') {
            if (-not $step) {
                throw "C++ output omitted the induction step for $($case.name) at k=${depth}:`n$($cppOutput -join "`n")"
            }
            $stepStatus = ($step -split ' ')[2]
        } elseif ($cppText -notmatch '(?m)^Q3A_INDUCTION_REPLAY base VALIDATED frame=\d+$') {
            throw "C++ base counterexample was not replay-validated for $($case.name) at k=${depth}."
        }
        if ($stepStatus -eq 'SAT' -and
            $cppText -notmatch '(?m)^Q3A_INDUCTION_REPLAY step VALIDATED frame=\d+$') {
            throw "C++ induction-step countermodel was not replay-validated for $($case.name) at k=${depth}."
        }
        $finalStatus = ($status -split ' ')[1]
        if ($finalStatus -match '^NOT_\d+_INDUCTIVE$') {
            $finalStatus = 'NOT_K_INDUCTIVE'
        }
        $expectedExitCode = switch ($finalStatus) {
            'UNKNOWN' { 3 }
            'NOT_K_INDUCTIVE' { 1 }
            'INCONSISTENT_MODEL_OR_ASSUMPTIONS' { 1 }
            default { 0 }
        }
        if ($cppExitCode -ne $expectedExitCode) {
            throw "C++ exit code $cppExitCode disagrees with status $finalStatus for $($case.name) at k=${depth}."
        }
        $cppCases += "Q3A_ORACLE_CASE case=$($case.name) k=$depth status=$finalStatus base=$baseStatus step=$stepStatus"

        $productPrefix = Join-Path $prefixRoot "$stem-product"
        $productOutput = @(& cargo run --quiet --manifest-path $appManifest --bin q3aformal-sourcecheck -- `
            prove $case.project --engine induction --property $case.property --k $depth `
            --output-prefix $productPrefix 2>&1)
        $productExitCode = $LASTEXITCODE
        $productStatusLine = $productOutput | Where-Object {
            $_ -match '^Q3A_INDUCTION_STATUS (PROVEN|FAIL|NOT_\d+_INDUCTIVE|UNKNOWN)$'
        } | Select-Object -First 1
        if (-not $productStatusLine) {
            throw "Product prove omitted its final status for $($case.name) at k=${depth}:`n$($productOutput -join "`n")"
        }
        $productStatus = ($productStatusLine -split ' ')[1]
        if ($productStatus -match '^NOT_\d+_INDUCTIVE$') {
            $productStatus = 'NOT_K_INDUCTIVE'
        }
        if ($productStatus -cne $finalStatus -or $productExitCode -ne $cppExitCode) {
            throw "Product prove differs from C++ for $($case.name) at k=${depth}: C++=$finalStatus/$cppExitCode product=$productStatus/$productExitCode"
        }
        try {
            $productRecord = $productOutput[0] | ConvertFrom-Json -ErrorAction Stop
        } catch {
            throw "Native Rust prove did not begin with a valid JSON run record for $($case.name) at k=${depth}."
        }
        $expectedProductRecordStatus = if ($finalStatus -eq 'NOT_K_INDUCTIVE') {
            "NOT_${depth}_INDUCTIVE"
        } else {
            $finalStatus
        }
        if ($productRecord.status -cne $expectedProductRecordStatus -or
            $productRecord.run_configuration.engine -cne 'induction' -or
            $productRecord.run_configuration.resource_telemetry -cne 'NOT_MEASURED') {
            throw "Native Rust prove emitted an incomplete or mismatched run record for $($case.name) at k=${depth}."
        }

        $expectedArtifacts = switch ($finalStatus) {
            'PROVEN' { @('.base.cnf', '.step.cnf', '.base.q3adrat', '.step.q3adrat') }
            'NOT_K_INDUCTIVE' { @('.base.cnf', '.base.q3adrat', '.step.cnf', '.step.witness.txt') }
            'FAIL' { @('.base.cnf', '.base.witness.txt') }
            default { throw "Unexpected product result in this fixture: $finalStatus" }
        }
        foreach ($suffix in $expectedArtifacts) {
            $artifactPath = "$productPrefix$suffix"
            if (-not (Test-Path -LiteralPath $artifactPath)) {
                throw "Native Rust prove omitted evidence file $suffix."
            }
            if ($suffix.EndsWith('.q3adrat')) {
                $artifactRole = if ($suffix -like '*.base.q3adrat') { 'induction-base' } else { 'induction-step' }
                $artifactText = Get-Content -LiteralPath $artifactPath -Raw
                if ($artifactText -notmatch "(?m)^Q3A_DRAT_ARTIFACT 2\r?\nquery_kind $artifactRole\r?\n" -or
                    $artifactText -notmatch '(?m)^proof_begin\r?\n' -or
                    $artifactText -notmatch '(?m)^proof_end\r?\n?$') {
                    throw "Native Rust proof artifact is malformed: $suffix."
                }
            }
            if ($suffix.EndsWith('.witness.txt')) {
                $obligation = if ($suffix -like '*.base.witness.txt') { 'base' } else { 'step' }
                $cppWitnessPath = "$prefix.$obligation.witness.txt"
                if (-not (Test-Path -LiteralPath $cppWitnessPath)) {
                    throw "C++ oracle omitted $obligation witness for $($case.name) at k=${depth}."
                }
                $rustWitnessLines = @(Get-Content -LiteralPath $artifactPath | Where-Object { $_ -notmatch '^query_sha256 ' })
                $cppWitnessLines = @(Get-Content -LiteralPath $cppWitnessPath | Where-Object { $_ -notmatch '^query_sha256 ' })
                if (($rustWitnessLines -join "`n") -cne ($cppWitnessLines -join "`n")) {
                    throw "C++/Rust replay witness differs for $($case.name) $obligation at k=${depth}."
                }
            }
        }
        $productRoute = 'RUST_PROVE'
        $productCases += "Q3A_PRODUCT_CASE case=$($case.name) k=$depth status=$productStatus route=$productRoute exit=$productExitCode"

        foreach ($obligation in @('base', 'step')) {
            $rustQueryPath = "$rustPrefix.$obligation.cnf"
            if (-not (Test-Path -LiteralPath $rustQueryPath)) {
                continue
            }
            $cppQueryPath = "$prefix.$obligation.cnf"
            if (-not (Test-Path -LiteralPath $cppQueryPath)) {
                throw "C++ oracle omitted $obligation CNF for $($case.name) at k=${depth}."
            }
            $rustQueryHash = (Get-FileHash -LiteralPath $rustQueryPath -Algorithm SHA256).Hash
            $cppQueryHash = (Get-FileHash -LiteralPath $cppQueryPath -Algorithm SHA256).Hash
            $rustObligationLine = if ($obligation -eq 'base') { $rustBase } else { $rustStep }
            $cppObligationLine = if ($obligation -eq 'base') { $base } else { $step }
            $rustObligationStatus = ($rustObligationLine -split ' ')[2]
            $cppObligationStatus = ($cppObligationLine -split ' ')[2]
            if ($rustObligationStatus -cne $cppObligationStatus) {
                throw "C++/Rust $obligation status differs for $($case.name) at k=${depth}."
            }
            if ($rustObligationStatus -eq 'UNSAT') {
                $rustCheckPattern = "(?m)^Q3A_RUST_INDUCTION_OBLIGATION $obligation UNSAT drat_checked=true records=\d+$"
                $cppCheckPattern = "(?m)^Q3A_INDUCTION_OBLIGATION $obligation CHECKED records=\d+$"
                if ($rustText -notmatch $rustCheckPattern -or $cppText -notmatch $cppCheckPattern) {
                    throw "C++/Rust $obligation UNSAT result lacks its independent DRAT check for $($case.name) at k=${depth}."
                }
            } elseif ($rustObligationStatus -eq 'SAT') {
                if ($rustText -notmatch "(?m)^Q3A_RUST_INDUCTION_REPLAY $obligation VALIDATED frame=\d+$" -or
                    $cppText -notmatch "(?m)^Q3A_INDUCTION_REPLAY $obligation VALIDATED frame=\d+$") {
                    throw "C++/Rust $obligation SAT result lacks independently replayed evidence for $($case.name) at k=${depth}."
                }
            }
            $queryParity = if ($rustQueryHash -ceq $cppQueryHash) { 'BYTE_IDENTICAL' } else { 'ENCODING_DIFFERS_RESULTS_AND_EVIDENCE_MATCH' }
            $queryCases += "Q3A_ORACLE_QUERY case=$($case.name) k=$depth obligation=$obligation parity=$queryParity cpp_sha256=$cppQueryHash rust_sha256=$rustQueryHash"
        }
    }
}

if (($cppCases -join "`n") -cne ($rustCases -join "`n")) {
    throw @"
Normalized C++/Rust k-induction outcomes differ.
C++:
$($cppCases -join "`n")
Rust:
$($rustCases -join "`n")
"@
}

$tirCases
$cppCases
$productCases
$queryCases
Write-Output 'Q3A_K_INDUCTION_PARITY PASS'
