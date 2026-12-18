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
$project = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\source-manager\fixtures\direct-cover\project.q3a')).Path

function Invoke-Cover([string] $Executable, [string] $Property) {
    $output = (& $Executable --bmc $project --property $Property --frames 2 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) {
        throw "$Executable returned exit code $LASTEXITCODE for $Property`n$output"
    }
    return $output
}

function Get-Value([string] $Output, [string] $Pattern) {
    $match = [regex]::Match($Output, $Pattern)
    if (-not $match.Success) { throw "Missing expected result line: $Pattern`n$Output" }
    return $match.Groups[1].Value
}

foreach ($property in @('p_req', 'p_never')) {
    $cpp = Invoke-Cover $CppExecutable $property
    $rust = Invoke-Cover $RustExecutable $property

    $cppStatus = Get-Value $cpp '(?m)^Q3A_BMC_STATUS ([^\r\n]+)'
    $rustStatus = Get-Value $rust '(?m)^Q3A_BMC_STATUS ([^\r\n]+)'
    $cppResult = Get-Value $cpp '(?m)^Q3A_BMC_COVER_RESULT ([^\r\n]+)'
    $rustResult = Get-Value $rust '(?m)^Q3A_BMC_COVER_RESULT ([^\r\n]+)'
    if ($cppStatus -ne $rustStatus -or $cppResult -ne $rustResult) {
        throw "Status/result mismatch for ${property}: C++=$cppStatus/$cppResult Rust=$rustStatus/$rustResult"
    }

    $tracePattern = '(?m)^Q3A_BMC_(?:COVER_WITNESS frame=|TRACE_FRAME |TRACE_SIGNAL ).*$'
    $cppTrace = [regex]::Matches($cpp, $tracePattern).Value -join "`n"
    $rustTrace = [regex]::Matches($rust, $tracePattern).Value -join "`n"
    if ($cppTrace -ne $rustTrace) {
        throw "Witness-frame or trace mismatch for ${property}:`nC++:`n$cppTrace`nRust:`n$rustTrace"
    }

    $cppStats = Get-Value $cpp '(?m)^Q3A_BMC_STATS ([^\r\n]+)'
    $rustStats = Get-Value $rust '(?m)^Q3A_BMC_STATS ([^\r\n]+)'
    if ($cppStats -ne $rustStats) {
        Write-Output "Q3A_COVER_PARITY_NOTE property=$property result/status matched; encoder stats differ (C++: $cppStats; Rust: $rustStats)"
    } else {
        Write-Output "Q3A_COVER_PARITY property=$property status=$rustStatus result=$rustResult trace=matched stats=matched"
    }
}

Write-Output 'Q3A_COVER_PARITY_RESULT PASS'
