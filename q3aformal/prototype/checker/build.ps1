param(
    [string]$Output = ''
)

$ErrorActionPreference = 'Stop'
$prototypeRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$repositoryRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
$rustManifest = Join-Path $repositoryRoot 'rust\app\Cargo.toml'
$cargoCommand = Get-Command cargo -CommandType Application -ErrorAction Stop
if ([string]::IsNullOrWhiteSpace($Output)) {
    $outputRoot = Join-Path $prototypeRoot 'bin'
    New-Item -ItemType Directory -Force -Path $outputRoot | Out-Null
    $Output = Join-Path $outputRoot 'q3aformal-proofcheck.exe'
} else {
    $Output = [System.IO.Path]::GetFullPath($Output)
    $outputRoot = Split-Path -Parent $Output
    New-Item -ItemType Directory -Force -Path $outputRoot | Out-Null
}

Push-Location $repositoryRoot
$previousRustFlags = $env:RUSTFLAGS
if ([string]::IsNullOrWhiteSpace($previousRustFlags)) {
    $env:RUSTFLAGS = '-C target-feature=+crt-static'
} else {
    $env:RUSTFLAGS = "$previousRustFlags -C target-feature=+crt-static"
}
try {
    & $cargoCommand.Source build --locked --offline --release --manifest-path $rustManifest --bin q3aformal-proofcheck
    if ($LASTEXITCODE -ne 0) {
        throw "Rust proof checker build failed with exit code $LASTEXITCODE"
    }
} finally {
    if ($null -eq $previousRustFlags) {
        Remove-Item Env:RUSTFLAGS -ErrorAction SilentlyContinue
    } else {
        $env:RUSTFLAGS = $previousRustFlags
    }
    Pop-Location
}

$rustProofcheckPath = Join-Path $repositoryRoot 'rust\app\target\release\q3aformal-proofcheck.exe'
if (-not [string]::Equals($rustProofcheckPath, $Output, [StringComparison]::OrdinalIgnoreCase)) {
    Copy-Item -LiteralPath $rustProofcheckPath -Destination $Output -Force
}
Write-Output "Built $Output (Rust)"
