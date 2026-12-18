param(
    [string]$Compiler = 'g++',
    [string]$Output,
    [switch]$Compact,
    [switch]$EnableDevelopmentMemory,
    [switch]$EnableDevelopmentEventMask,
    [switch]$EnableDevelopmentSampledValues,
    [switch]$EnableDevelopmentLiveness,
    [switch]$EnableDevelopmentFourState,
    [string]$ResourceCompiler = 'windres'
)

$ErrorActionPreference = 'Stop'
$prototypeRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
$sourceRoot = Join-Path $prototypeRoot 'prototype\source\source_manager'
$releasedOutput = Join-Path $prototypeRoot 'prototype\bin\q3aformal-sourcecheck.exe'
$outputPath = if ($Output) { [IO.Path]::GetFullPath($Output) } else { $releasedOutput }
if (($EnableDevelopmentMemory -or $EnableDevelopmentEventMask -or $EnableDevelopmentSampledValues -or $EnableDevelopmentLiveness -or $EnableDevelopmentFourState) -and (!$Output -or
        [string]::Equals($outputPath, $releasedOutput, [StringComparison]::OrdinalIgnoreCase))) {
    throw 'The development profile build requires a separate output executable.'
}
$outputRoot = Split-Path -Parent $outputPath
New-Item -ItemType Directory -Force -Path $outputRoot | Out-Null
$outputName = [IO.Path]::GetFileNameWithoutExtension($outputPath)
$outputExtension = [IO.Path]::GetExtension($outputPath)
$referenceOutputPath = Join-Path $outputRoot ($outputName + '-reference' + $outputExtension)
$archiveVerifierOutputPath = Join-Path $outputRoot 'q3aformal-install.exe'
if ([string]::Equals($outputPath, $archiveVerifierOutputPath, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The sourcecheck output path is reserved for the archive verifier.'
}

$frontendRoot = Join-Path $prototypeRoot 'prototype\source\frontend'
$elaboratorRoot = Join-Path $prototypeRoot 'prototype\source\elaborator'
$loweringRoot = Join-Path $prototypeRoot 'prototype\source\lowering'
$satRoot = Join-Path $prototypeRoot 'prototype\source\sat'
$cacheRoot = Join-Path $prototypeRoot 'prototype\source\cache'
$replayRoot = Join-Path $prototypeRoot 'prototype\source\replay'
$checkerRoot = Join-Path $prototypeRoot 'prototype\checker'
function Get-Sha256Hex([byte[]]$Bytes) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        return ([System.BitConverter]::ToString($sha.ComputeHash($Bytes))).Replace('-', '').ToLowerInvariant()
    } finally {
        $sha.Dispose()
    }
}
$componentDefinitions = @(
    @{ Id = 'source_manager'; Files = @((Join-Path $sourceRoot 'source_manager.cpp'), (Join-Path $sourceRoot 'source_manager.hpp'), (Join-Path $sourceRoot 'platform_support.cpp'), (Join-Path $sourceRoot 'platform_support.hpp'), (Join-Path $sourceRoot 'batch_worker.cpp'), (Join-Path $sourceRoot 'batch_worker.hpp'), (Join-Path $sourceRoot 'proof_composition.cpp'), (Join-Path $sourceRoot 'memory_proof.cpp'), (Join-Path $sourceRoot 'proof_composition.hpp'), (Join-Path $sourceRoot 'memory_proof.hpp'), (Join-Path $sourceRoot 'equivalence.cpp'), (Join-Path $sourceRoot 'equivalence.hpp'), (Join-Path $sourceRoot 'main.cpp'), (Join-Path $sourceRoot 'induction_feasibility.hpp'), (Join-Path $sourceRoot 'write_locked_input.hpp'), (Join-Path $sourceRoot 'vcd_import.cpp'), (Join-Path $sourceRoot 'vcd_import.hpp')) },
    @{ Id = 'frontend'; Root = $frontendRoot },
    @{ Id = 'elaborator'; Root = $elaboratorRoot },
    @{ Id = 'lowering_sva'; Root = $loweringRoot },
    @{ Id = 'sat_bit_blaster'; Root = $satRoot },
    @{ Id = 'witness_replay'; Root = $replayRoot },
    @{ Id = 'proof_checker'; Root = $checkerRoot },
    @{ Id = 'result_bundle'; Root = (Join-Path $prototypeRoot 'prototype\source\bundle') },
    @{ Id = 'proof_cache'; Root = $cacheRoot }
)
$componentFingerprints = [ordered]@{}
foreach ($component in $componentDefinitions) {
    $componentFiles = if ($component.Files) {
        @($component.Files | ForEach-Object { Get-Item -LiteralPath $_ })
    } else {
        @(Get-ChildItem -LiteralPath $component.Root -Recurse -File |
            Where-Object { $_.Extension -in @('.cpp', '.hpp', '.inc', '.rc', '.bmp') })
    }
    $canonicalParts = foreach ($file in ($componentFiles | Sort-Object FullName)) {
        $relative = $file.FullName.Substring($prototypeRoot.Length).TrimStart('\', '/').Replace('\', '/')
        $fileHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash.ToLowerInvariant()
        "$relative`t$fileHash`n"
    }
    $canonicalText = $canonicalParts -join ''
    $canonicalBytes = [System.Text.Encoding]::UTF8.GetBytes($canonicalText)
    $componentHash = Get-Sha256Hex $canonicalBytes
    $componentFingerprints[$component.Id] = $componentHash
}
$compilerVersion = ((& $Compiler --version 2>&1 | Select-Object -First 1) -join '').Trim()
$optimization = if ($Compact) { @('-Os','-s','-ffunction-sections','-fdata-sections','-Wl,--gc-sections') } else { @('-O2') }
$buildFlags = @('-std=c++17','-Wall','-Wextra','-Wpedantic','-static','-municode') + $optimization
if ($EnableDevelopmentMemory) { $buildFlags += '-DQ3A_ENABLE_DEVELOPMENT_MEMORY' }
if ($EnableDevelopmentEventMask) { $buildFlags += '-DQ3A_ENABLE_DEVELOPMENT_EVENT_MASK' }
if ($EnableDevelopmentSampledValues) { $buildFlags += '-DQ3A_ENABLE_DEVELOPMENT_SAMPLED_VALUES' }
$livenessSources = @()
if ($EnableDevelopmentLiveness) {
    $buildFlags += '-DQ3A_ENABLE_DEVELOPMENT_LIVENESS'
    $livenessRoot = Join-Path $prototypeRoot 'prototype/source/liveness'
    $livenessSources = @((Join-Path $livenessRoot 'fair_cycle.cpp'), (Join-Path $livenessRoot 'source_graph.cpp'), (Join-Path $livenessRoot 'evidence.cpp'))
    $fingerprints = Get-ChildItem -LiteralPath $livenessRoot -File | Where-Object Extension -in '.cpp','.hpp' |
        Sort-Object Name | ForEach-Object { "$($_.Name)`t$(Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName | Select-Object -ExpandProperty Hash)`n" }
    $componentFingerprints['explicit_liveness'] = Get-Sha256Hex ([System.Text.Encoding]::UTF8.GetBytes(($fingerprints -join '')))
}
$fourStateSources = @()
if ($EnableDevelopmentFourState) {
    $buildFlags += '-DQ3A_ENABLE_DEVELOPMENT_FOUR_STATE'
    $fourStateRoot = Join-Path $prototypeRoot 'prototype/source/four_state'
    $fourStateSources = @((Join-Path $fourStateRoot 'word.cpp'), (Join-Path $fourStateRoot 'source.cpp'), (Join-Path $fourStateRoot 'encode.cpp'), (Join-Path $fourStateRoot 'proof.cpp'), (Join-Path $fourStateRoot 'sequence.cpp'))
    $fingerprints = Get-ChildItem -LiteralPath $fourStateRoot -File | Where-Object Extension -in '.cpp','.hpp' |
        Sort-Object Name | ForEach-Object { "$($_.Name)`t$(Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName | Select-Object -ExpandProperty Hash)`n" }
    $componentFingerprints['four_state'] = Get-Sha256Hex ([Text.Encoding]::UTF8.GetBytes(($fingerprints -join '')))
}
$buildConfiguration = $buildFlags -join ' '
$sourceCommit = ''
$sourceDirty = 'null'
$version = 'development'
$gitCommand = Get-Command git -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if ($gitCommand -and (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $prototypeRoot) '.git'))) {
    $revision = (& $gitCommand.Source -C $prototypeRoot rev-parse --verify HEAD 2>$null) -join ''
    if ($LASTEXITCODE -eq 0 -and $revision -cmatch '^(?:[0-9a-f]{40}|[0-9a-f]{64})$') {
        $sourceCommit = $revision
        $changes = (& $gitCommand.Source -C $prototypeRoot status --porcelain --untracked-files=normal 2>$null) -join ''
        if ($LASTEXITCODE -eq 0) { $sourceDirty = if ($changes) { 'true' } else { 'false' } }
        $tag = (& $gitCommand.Source -C $prototypeRoot describe --exact-match --tags HEAD 2>$null) -join ''
        if ($LASTEXITCODE -eq 0 -and $tag -cmatch '^[A-Za-z0-9._+/-]+$') { $version = $tag }
    }
}
$buildDescription = "$buildConfiguration|$compilerVersion`n" +
    "$sourceCommit|$sourceDirty|$version`n" +
    (($componentFingerprints.GetEnumerator() | ForEach-Object { "$($_.Key)=$($_.Value)`n" }) -join '')
$buildId = Get-Sha256Hex ([System.Text.Encoding]::UTF8.GetBytes($buildDescription))
$compilerCpp = $compilerVersion.Replace('\', '\\').Replace('"', '\"')
$header = @"
#pragma once
namespace q3a::build_info {
inline constexpr char kBuildId[] = "$buildId";
inline constexpr char kCompiler[] = "$compilerCpp";
inline constexpr char kBuildConfiguration[] = "$buildConfiguration";
inline constexpr char kVersion[] = "$version";
inline constexpr char kSourceCommit[] = "$sourceCommit";
inline constexpr char kSourceDirty[] = "$sourceDirty";
$(($componentFingerprints.GetEnumerator() | ForEach-Object { "inline constexpr char kComponentHash_$($_.Key)[] = `"$($_.Value)`";" }) -join "`n")
}
"@
$buildInfoPath = Join-Path $outputRoot 'q3a_build_info.hpp'
Set-Content -LiteralPath $buildInfoPath -Value $header -NoNewline -Encoding ascii
$bundleSource = Join-Path $prototypeRoot 'prototype/source/bundle'
$guiResource = Join-Path $outputRoot 'q3aformal-gui-resource.o'
& $ResourceCompiler --include-dir $bundleSource --input (Join-Path $bundleSource 'native_debug_win32.rc') --output $guiResource --output-format coff
if ($LASTEXITCODE -ne 0) { throw "Windows resource compiler failed with exit code $LASTEXITCODE" }
& $Compiler @buildFlags @livenessSources @fourStateSources (Join-Path $sourceRoot 'equivalence.cpp') (Join-Path $sourceRoot 'proof_composition.cpp') (Join-Path $sourceRoot 'memory_proof.cpp') (Join-Path $sourceRoot 'batch_worker.cpp') (Join-Path $sourceRoot 'platform_support.cpp') (Join-Path $sourceRoot 'source_manager.cpp') (Join-Path $frontendRoot 'lexer.cpp') (Join-Path $frontendRoot 'parser.cpp') (Join-Path $frontendRoot 'preprocessor.cpp') (Join-Path $elaboratorRoot 'elaborator.cpp') (Join-Path $loweringRoot 'lowering.cpp') (Join-Path $loweringRoot 'horizon.cpp') (Join-Path $loweringRoot 'state_transition.cpp') (Join-Path $loweringRoot 'exact_memory_source.cpp') (Join-Path $loweringRoot 'event_mask_source.cpp') (Join-Path $loweringRoot 'sequence_monitor.cpp') (Join-Path $satRoot 'sat_solver.cpp') (Join-Path $satRoot 'dimacs.cpp') (Join-Path $satRoot 'tir_bit_blaster.cpp') (Join-Path $satRoot 'transition_encoder.cpp') (Join-Path $satRoot 'event_window.cpp') (Join-Path $satRoot 'pdr.cpp') (Join-Path $replayRoot 'property_replay.cpp') (Join-Path $checkerRoot 'drat_checker.cpp') (Join-Path $checkerRoot 'drat_prover.cpp') (Join-Path $checkerRoot 'proof_artifact.cpp') (Join-Path $cacheRoot 'proof_cache.cpp') (Join-Path $sourceRoot 'main.cpp') (Join-Path $sourceRoot 'vcd_import.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\run_bundle.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\verify_bundle.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\indexed_trace.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\event_witness.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\event_debug.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\memory_debug.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\trace_capture.cpp') (Join-Path $prototypeRoot 'prototype\source\bundle\debug_view.cpp') -I $sourceRoot -I $frontendRoot -I $elaboratorRoot -I $loweringRoot -I $satRoot -I $cacheRoot -I $replayRoot -I $checkerRoot -I (Join-Path $prototypeRoot 'prototype\source\bundle') -I $outputRoot (Join-Path $prototypeRoot 'prototype/source/bundle/waveform_win32.cpp') (Join-Path $prototypeRoot 'prototype/source/bundle/native_debug_win32.cpp') $guiResource -lbcrypt -luser32 -lgdi32 -lcomdlg32 -lshell32 -lole32 -lcomctl32 -o $referenceOutputPath
if ($LASTEXITCODE -ne 0) {
    throw "C++ compiler failed with exit code $LASTEXITCODE"
}

$cargoCommand = Get-Command cargo -CommandType Application -ErrorAction Stop
$repositoryRoot = [System.IO.Path]::GetFullPath((Join-Path $prototypeRoot '..'))
$rustManifest = Join-Path $repositoryRoot 'rust\app\Cargo.toml'
$rustTargetDirectory = Join-Path $prototypeRoot 'build\rust-sourcecheck-target'
$rustSourcecheck = Join-Path $rustTargetDirectory 'release\q3aformal-sourcecheck.exe'
$rustArchiveVerifier = Join-Path $rustTargetDirectory 'release\q3aformal-install.exe'
$previousCargoTarget = $env:CARGO_TARGET_DIR
$previousRustFlags = $env:RUSTFLAGS
$previousBuildReference = $env:Q3AFORMAL_BUILD_REFERENCE_BINARY
$env:CARGO_TARGET_DIR = $rustTargetDirectory
$env:Q3AFORMAL_BUILD_REFERENCE_BINARY = $referenceOutputPath
if ([string]::IsNullOrWhiteSpace($previousRustFlags)) {
    $env:RUSTFLAGS = '-C target-feature=+crt-static'
} else {
    $env:RUSTFLAGS = "$previousRustFlags -C target-feature=+crt-static"
}
Push-Location $repositoryRoot
try {
    & $cargoCommand.Source build --locked --offline --release --manifest-path $rustManifest --bin q3aformal-sourcecheck --bin q3aformal-install
    if ($LASTEXITCODE -ne 0) {
        throw "Rust sourcecheck and archive verifier build failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
    if ($null -eq $previousCargoTarget) {
        Remove-Item Env:CARGO_TARGET_DIR -ErrorAction SilentlyContinue
    } else {
        $env:CARGO_TARGET_DIR = $previousCargoTarget
    }
    if ($null -eq $previousRustFlags) {
        Remove-Item Env:RUSTFLAGS -ErrorAction SilentlyContinue
    } else {
        $env:RUSTFLAGS = $previousRustFlags
    }
    if ($null -eq $previousBuildReference) {
        Remove-Item Env:Q3AFORMAL_BUILD_REFERENCE_BINARY -ErrorAction SilentlyContinue
    } else {
        $env:Q3AFORMAL_BUILD_REFERENCE_BINARY = $previousBuildReference
    }
}
if ([IO.Path]::GetFullPath($rustSourcecheck) -cne [IO.Path]::GetFullPath($outputPath)) {
    Copy-Item -LiteralPath $rustSourcecheck -Destination $outputPath -Force
}
if (![string]::Equals([IO.Path]::GetFullPath($rustArchiveVerifier), [IO.Path]::GetFullPath($archiveVerifierOutputPath), [StringComparison]::OrdinalIgnoreCase)) {
    Copy-Item -LiteralPath $rustArchiveVerifier -Destination $archiveVerifierOutputPath -Force
}

Write-Output "Built $outputPath"
Write-Output "Built C++ reference $referenceOutputPath"
Write-Output "Built Rust archive verifier $archiveVerifierOutputPath"
