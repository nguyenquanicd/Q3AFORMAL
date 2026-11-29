#requires -Version 7.0
param([string]$ExecutablePath)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$prototype = Split-Path -Parent $PSScriptRoot
$exe = if ($ExecutablePath) { (Resolve-Path -LiteralPath $ExecutablePath).Path }
    else { Join-Path $prototype 'bin/q3aformal-sourcecheck.exe' }
$root = (New-Item -ItemType Directory -Path (
    Join-Path ([IO.Path]::GetTempPath()) ('q3a-review-regression-' + [guid]::NewGuid().ToString('N')))).FullName
$manifest = Join-Path $root 'review.q3a'
$source = Join-Path $root 'review.sv'
$stderr = Join-Path $root 'stderr.txt'

function Write-Project([string[]]$Body, [string]$Profile = 'Q3A-P0-R0.9.1') {
    $lines = @('module review(input logic clk, input logic req, input logic ack, input logic [3:0] a, output logic [3:0] y);') + $Body
    if (-not ($Body -match 'assign y =')) { $lines += 'assign y = a;' }
    if (-not ($Body -match 'p_check:')) { $lines += 'p_check: assert property (@(posedge clk) 1''b1);' }
    $lines += 'endmodule'
    $lines | Set-Content -LiteralPath $source -Encoding ascii
    @('Q3AFORMAL_PROJECT 2', 'top review', 'source systemverilog "review.sv"', "option profile $Profile") |
        Set-Content -LiteralPath $manifest -Encoding ascii
}

try {
    Write-Project @('localparam int W = $bits(a);', 'logic [W-1:0] w_rd_src;',
        'assign w_rd_src = $bits(w_rd_src)''(a);', 'assign y = w_rd_src;') 'Q3A-P0-R0.10'
    $lowered = @(& $exe --lower-project $manifest 2> $stderr)
    if ($LASTEXITCODE -ne 0 -or $lowered.Count -ne 1) {
        throw "The packed-signal `$bits sized cast failed to lower: $($lowered -join "`n") $(Get-Content $stderr -Raw)"
    }
    $model = $lowered[0] | ConvertFrom-Json
    $ySignal = @($model.signals | Where-Object { $_.name -ceq 'y' -and $_.width -eq 4 })
    $castSignal = @($model.signals | Where-Object { $_.name -ceq 'w_rd_src' -and $_.width -eq 4 })
    $parameter = @($model.parameters | Where-Object { $_.name -ceq 'W' -and $_.value -eq 4 })
    if ($ySignal.Count -ne 1 -or $castSignal.Count -ne 1 -or $parameter.Count -ne 1) {
        throw 'The $bits parameter/signal sized casts did not preserve the expected four-bit layout.'
    }
    'PASS $bits(packed_signal) and integral size casts lower in Q3A-P0-R0.10'

    Write-Project @('assign y = 4''(a);') 'Q3A-P0-R0.10'
    $castOutput = @(& $exe --lower-project $manifest 2> $stderr)
    if ($LASTEXITCODE -ne 0 -or $castOutput.Count -ne 1) {
        throw "The standard integral size cast 4'(a) failed to lower in the released profile: $($castOutput -join "`n") $(Get-Content $stderr -Raw)"
    }
    $castModel = $castOutput[0] | ConvertFrom-Json
    $castTarget = @($castModel.signals | Where-Object { $_.name -ceq 'y' -and $_.width -eq 4 })
    if ($castTarget.Count -ne 1) { throw "The 4'(a) cast did not retain the expected result width: $($castOutput[0])" }
    'PASS integral size cast 4''(x) lowers in Q3A-P0-R0.10'

    Write-Project @('assign y = a * 4''d2;',
        'p_check: assert property (@(posedge clk) y == 4''b0000);') 'Q3A-P0-R0.10'
    $multiplyBundle = Join-Path $root 'multiply-bundle'
    $stdout = @(& $exe prove $manifest --engine bmc --property p_check --frames 0 `
        --bundle-dir $multiplyBundle 2> $stderr)
    if ($LASTEXITCODE -ne 0 -or $stdout.Count -ne 1) {
        throw "Q3A-P0-R0.10 multiplication did not produce a product result: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
    }
    $result = $stdout[0] | ConvertFrom-Json
    if ($result.status -cne 'BOUNDED_FAIL' -or $result.bundle_dir -cne $multiplyBundle -or
        !(Test-Path -LiteralPath $result.bundle_dir)) {
        throw "Multiplication did not yield a replay-validated counterexample: $($stdout[0])"
    }
    $reopened = @(& $exe --verify-bundle $result.bundle_dir --require-source-model 2>&1)
    if ($LASTEXITCODE -ne 0 -or ($reopened -join "`n") -cnotmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED') {
        throw "The multiplication witness did not replay independently: $($reopened -join "`n")"
    }
    Write-Project @('assign y = a * 4''d2;',
        'p_product_identity: assert property (@(posedge clk) y == (a << 1));') 'Q3A-P0-R0.10'
    $stdout = @(& $exe prove $manifest --engine bmc --property p_product_identity --frames 0 2> $stderr)
    if ($LASTEXITCODE -ne 1 -or $stdout.Count -ne 1 -or
        ($stdout[0] | ConvertFrom-Json).status -cne 'BOUNDED_PASS') {
        throw "Packed multiplication did not match the independent shift identity for every 4-bit input: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
    }
    'PASS two-state packed multiplication, identity check and independently replayed counterexample in Q3A-P0-R0.10'

    Write-Project @('assign y = 4''(a);',
        'p_check: assert property (@(posedge clk) y == 4''b0000);') 'Q3A-P0-R0.10'
    $castBundle = Join-Path $root 'integral-size-cast-bundle'
    $stdout = @(& $exe prove $manifest --engine bmc --property p_check --frames 0 `
        --bundle-dir $castBundle 2> $stderr)
    if ($LASTEXITCODE -ne 0 -or $stdout.Count -ne 1 -or
        ($stdout[0] | ConvertFrom-Json).status -cne 'BOUNDED_FAIL') {
        throw "Integral size cast did not produce the expected nonzero-value witness: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
    }
    $castReplay = @(& $exe --verify-bundle $castBundle --require-source-model 2>&1)
    if ($LASTEXITCODE -ne 0 -or ($castReplay -join "`n") -cnotmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED') {
        throw "The integral size-cast witness failed independent replay: $($castReplay -join "`n")"
    }
    'PASS integral size cast with independently replayed BMC witness in Q3A-P0-R0.10'

    $reductionCases = @(
        @{ Property = 'p_red_and'; Expression = '&a' },
        @{ Property = 'p_red_nand'; Expression = '~&a' },
        @{ Property = 'p_red_or'; Expression = '|a' },
        @{ Property = 'p_red_nor'; Expression = '~|a' },
        @{ Property = 'p_red_xor'; Expression = '^a' },
        @{ Property = 'p_red_xnor'; Expression = '~^a' },
        @{ Property = 'p_red_xnor_alt'; Expression = '^~a' }
    )
    foreach ($reduction in $reductionCases) {
        $body = @("$($reduction.Property): assert property (@(posedge clk) ($($reduction.Expression)) == 1'b0);")
        Write-Project $body 'Q3A-P0-R0.10'
        $bundlePath = Join-Path $root $reduction.Property
        $stdout = @(& $exe prove $manifest --engine bmc --property $reduction.Property --frames 0 `
            --bundle-dir $bundlePath 2> $stderr)
        if ($LASTEXITCODE -ne 0 -or $stdout.Count -ne 1) {
            throw "Q3A-P0-R0.10 reduction $($reduction.Expression) did not produce a result: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
        }
        $result = $stdout[0] | ConvertFrom-Json
        if ($result.status -cne 'BOUNDED_FAIL' -or !(Test-Path -LiteralPath $bundlePath)) {
            throw "Q3A-P0-R0.10 reduction $($reduction.Expression) did not find its expected one-bit counterexample: $($stdout[0])"
        }
        $replayed = @(& $exe --verify-bundle $bundlePath --require-source-model 2>&1)
        if ($LASTEXITCODE -ne 0 -or ($replayed -join "`n") -cnotmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED') {
            throw "Q3A-P0-R0.10 reduction $($reduction.Expression) failed independent replay: $($replayed -join "`n")"
        }
    }
    'PASS all seven unary reductions with source-backed BMC counterexamples and independent replay in Q3A-P0-R0.10'

    Write-Project @('p_check: assert property (@(posedge clk) a === a);') 'Q3A-P0-R0.10'
    $stdout = @(& $exe prove $manifest --engine bmc --property p_check --frames 0 2> $stderr)
    if ($LASTEXITCODE -ne 1 -or $stdout.Count -ne 1 -or
        ($stdout[0] | ConvertFrom-Json).status -cne 'BOUNDED_PASS') {
        throw "Two-state case equality did not prove reflexivity: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
    }
    Write-Project @('p_check: assert property (@(posedge clk) a !== a);') 'Q3A-P0-R0.10'
    $caseInequalityBundle = Join-Path $root 'case-inequality-bundle'
    $stdout = @(& $exe prove $manifest --engine bmc --property p_check --frames 0 `
        --bundle-dir $caseInequalityBundle 2> $stderr)
    if ($LASTEXITCODE -ne 0 -or $stdout.Count -ne 1 -or
        ($stdout[0] | ConvertFrom-Json).status -cne 'BOUNDED_FAIL') {
        throw "Two-state case inequality did not produce the expected witness: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
    }
    $caseReplay = @(& $exe --verify-bundle $caseInequalityBundle --require-source-model 2>&1)
    if ($LASTEXITCODE -ne 0 -or ($caseReplay -join "`n") -cnotmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED') {
        throw "The case-inequality witness failed independent replay: $($caseReplay -join "`n")"
    }
    'PASS case equality and inequality under the declared two-state semantics with replayed counterexample in Q3A-P0-R0.10'

    Write-Project @('assign y = $signed(a) >>> 1;',
        'p_check: assert property (@(posedge clk) y == {a[3], a[3:1]});') 'Q3A-P0-R0.10'
    $shiftOutput = @(& $exe --lower-project $manifest 2> $stderr)
    if ($LASTEXITCODE -ne 0 -or $shiftOutput.Count -ne 1 -or
        ($shiftOutput[0] | ConvertFrom-Json).combinational_equations[0].expression.value -cne '>>>') {
        throw "Q3A-P0-R0.10 arithmetic right shift failed to lower: $($shiftOutput -join "`n") $(Get-Content $stderr -Raw)"
    }
    $stdout = @(& $exe prove $manifest --engine bmc --property p_check --frames 0 2> $stderr)
    if ($LASTEXITCODE -ne 1 -or $stdout.Count -ne 1 -or
        ($stdout[0] | ConvertFrom-Json).status -cne 'BOUNDED_PASS') {
        throw "Signed arithmetic right shift disagreed with sign-bit reference: $($stdout -join "`n") $(Get-Content $stderr -Raw)"
    }
    'PASS signed arithmetic right shift against an independent bit-level reference for all 4-bit inputs in Q3A-P0-R0.10'

    $bindRoot = Join-Path $root 'bind-output-state'
    New-Item -ItemType Directory -Path $bindRoot | Out-Null
    $bindManifest = Join-Path $bindRoot 'bind.q3a'
    @'
module cnt_core #(parameter int W = 4) (
    input logic clk, input logic rst_n, input logic en, output logic [W-1:0] cnt
);
    always_ff @(posedge clk) begin
        if (!rst_n) cnt <= '0;
        else if (en) cnt <= cnt + 1'b1;
    end
    p_unrelated: assert property (@(posedge clk) cnt == cnt);
endmodule
'@ | Set-Content -LiteralPath (Join-Path $bindRoot 'cnt_core.sv') -Encoding ascii
    @'
module cnt_mon #(parameter int W = 4) (
    input logic clk, input logic rst_n, input logic en, input logic [W-1:0] cnt
);
    p_reset: assert property (@(posedge clk) !rst_n |=> cnt == '0);
endmodule
'@ | Set-Content -LiteralPath (Join-Path $bindRoot 'cnt_mon.sv') -Encoding ascii
    'bind cnt_core cnt_mon #(.W(W)) u_mon (.clk(clk), .rst_n(rst_n), .en(en), .cnt(cnt));' |
        Set-Content -LiteralPath (Join-Path $bindRoot 'bind.sv') -Encoding ascii
    @('Q3AFORMAL_PROJECT 2', 'top cnt_core', 'source systemverilog "cnt_core.sv"',
      'property_source systemverilog "cnt_mon.sv"', 'property_source systemverilog "bind.sv"') |
        Set-Content -LiteralPath $bindManifest -Encoding ascii
    $bindOutput = @(& $exe prove $bindManifest --engine bmc --property p_unrelated --frames 0 2> $stderr)
    $code = $LASTEXITCODE
    if ($bindOutput.Count -ne 1) { throw 'Bound monitor on a parameterized output-state port did not return JSON.' }
    $bindResult = $bindOutput[0] | ConvertFrom-Json
    if ($code -ne 1 -or $bindResult.status -cne 'BOUNDED_PASS' -or
        $bindResult.properties[0].status -cne 'BOUNDED_PASS') {
        throw "Bound read-only monitor blocked an unrelated state property: $($bindOutput[0]) $(Get-Content $stderr -Raw)"
    }
    'PASS bind monitor reading a parameterized output-state port does not break an unrelated proof query'

    $childBindRoot = Join-Path $root 'bind-child-output-state'
    New-Item -ItemType Directory -Path $childBindRoot | Out-Null
    $childManifest = Join-Path $childBindRoot 'bind.q3a'
    @'
module cnt_core #(parameter int W = 4) (
    input logic clk, input logic rst_n, input logic en, output logic [W-1:0] cnt
);
    always_ff @(posedge clk) begin
        if (!rst_n) cnt <= '0;
        else if (en) cnt <= cnt + 1'b1;
    end
endmodule
module child_top(input logic clk, input logic rst_n, input logic en, output logic [3:0] cnt_o);
    cnt_core #(.W(4)) u_cnt(.clk(clk), .rst_n(rst_n), .en(en), .cnt(cnt_o));
    p_unrelated: assert property (@(posedge clk) cnt_o == cnt_o);
endmodule
'@ | Set-Content -LiteralPath (Join-Path $childBindRoot 'design.sv') -Encoding ascii
    @'
module cnt_mon #(parameter int W = 4) (
    input logic clk, input logic rst_n, input logic en, input logic [W-1:0] cnt
);
    p_reset: assert property (@(posedge clk) !rst_n |=> cnt == '0);
endmodule
'@ | Set-Content -LiteralPath (Join-Path $childBindRoot 'cnt_mon.sv') -Encoding ascii
    'bind cnt_core cnt_mon #(.W(W)) u_mon (.clk(clk), .rst_n(rst_n), .en(en), .cnt(cnt));' |
        Set-Content -LiteralPath (Join-Path $childBindRoot 'bind.sv') -Encoding ascii
    @('Q3AFORMAL_PROJECT 2', 'top child_top', 'source systemverilog "design.sv"',
      'property_source systemverilog "cnt_mon.sv"', 'property_source systemverilog "bind.sv"') |
        Set-Content -LiteralPath $childManifest -Encoding ascii
    $childProperties = & $exe properties $childManifest 2> $stderr | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0 -or
        @($childProperties.properties | Where-Object name -CEQ 'u_cnt.u_mon.p_reset').Count -ne 1) {
        throw "The monitor was not bound into the child instance. $(Get-Content $stderr -Raw)"
    }
    $childOutput = @(& $exe prove $childManifest --engine bmc --property p_unrelated --frames 0 2> $stderr)
    if ($LASTEXITCODE -ne 1 -or $childOutput.Count -ne 1 -or
        ($childOutput[0] | ConvertFrom-Json).status -cne 'BOUNDED_PASS') {
        throw "A child bind on a register output broke an unrelated proof. $($childOutput -join "`n") $(Get-Content $stderr -Raw)"
    }
    'PASS bind monitor on child register output preserves child state and unrelated proof'

    Write-Project @('p_leading_delay: assert property (@(posedge clk) req |-> ##2 ack);',
        'p_leading_delay_true: assert property (@(posedge clk) req |-> ##2 1''b1);')
    $bundle = Join-Path $root 'leading-delay-bundle'
    $stdout = @(& $exe prove $manifest --engine bmc --property p_leading_delay --frames 2 `
        --bundle-dir $bundle 2> $stderr)
    $code = $LASTEXITCODE
    if ($stdout.Count -ne 1) { throw "Expected one JSON result for leading consequent delay. $stdout" }
    $result = $stdout[0] | ConvertFrom-Json
    if ($code -ne 0 -or $result.exit_code -ne 0 -or $result.status -cne 'BOUNDED_FAIL' -or
        $result.properties.Count -ne 1 -or $result.properties[0].status -cne 'BOUNDED_FAIL' -or
        !$result.bundle_dir -or !(Test-Path -LiteralPath $result.bundle_dir)) {
        throw "Leading ##2 implication consequent did not yield a replay-validated counterexample. $($stdout[0]) $(Get-Content $stderr -Raw)"
    }
    $reopened = @(& $exe --verify-bundle $bundle --require-source-model 2>&1)
    $reopenedText = $reopened -join "`n"
    if ($LASTEXITCODE -ne 0 -or $reopenedText -cnotmatch 'Q3A_BUNDLE_SOURCE_MODEL VERIFIED' -or
        $reopenedText -cnotmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED') {
        throw "Leading-delay witness bundle did not independently reopen: $($reopened -join "`n")"
    }
    'PASS implication consequent beginning with ##2; counterexample replay and source/model bundle verification'

    $proof = Join-Path $root 'leading-delay-proof'
    $stdout = @(& $exe prove $manifest --engine pdr --property p_leading_delay_true `
        --max-depth 4 --evidence-dir $proof 2> $stderr)
    $code = $LASTEXITCODE
    if ($stdout.Count -ne 1) { throw "Expected one JSON PDR result for leading consequent delay. $stdout" }
    $result = $stdout[0] | ConvertFrom-Json
    if ($code -ne 0 -or $result.status -cne 'PROVEN' -or !$result.certificate) {
        throw "PDR did not prove a true delayed consequent with checked evidence: $($stdout[0]) $(Get-Content $stderr -Raw)"
    }
    $verified = @(& $exe verify-pdr $manifest --property p_leading_delay_true --evidence-dir $proof 2>&1)
    if ($LASTEXITCODE -ne 0 -or ($verified -join "`n") -cnotmatch 'Q3A_PDR_CERTIFICATE VERIFIED') {
        throw "The PDR/DRAT evidence for the leading delay did not verify independently: $($verified -join "`n")"
    }
    'PASS implication consequent beginning with ##2; PDR proof rechecked by the independent certificate verifier'

    $namedRoot = Join-Path $root 'baseline-named-property'
    New-Item -ItemType Directory -Path $namedRoot | Out-Null
    @'
module named_probe(input logic clk, input logic req);
    property p_req;
        @(posedge clk) req;
    endproperty
    p_named: assert property (p_req);
endmodule
'@ | Set-Content -LiteralPath (Join-Path $namedRoot 'named.sv') -Encoding ascii
    @('Q3AFORMAL_PROJECT 2', 'top named_probe', 'source systemverilog "named.sv"') |
        Set-Content -LiteralPath (Join-Path $namedRoot 'named.q3a') -Encoding ascii
    $namedBundle = Join-Path $namedRoot 'bundle'
    $stdout = @(& $exe prove (Join-Path $namedRoot 'named.q3a') --engine bmc `
        --property p_named --frames 0 --bundle-dir $namedBundle 2> $stderr)
    $code = $LASTEXITCODE
    if ($stdout.Count -ne 1) { throw "Expected a structured result for a module-local named property. $stdout" }
    $namedResult = $stdout[0] | ConvertFrom-Json
    if ($code -ne 0 -or $namedResult.status -cne 'BOUNDED_FAIL') {
        throw "The baseline profile did not lower and check a no-argument named property: $($stdout[0]) $(Get-Content $stderr -Raw)"
    }
    $namedCheck = @(& $exe --verify-bundle $namedBundle --require-source-model 2>&1)
    if ($LASTEXITCODE -ne 0 -or ($namedCheck -join "`n") -cnotmatch 'Q3A_BUNDLE_TRACE_REPLAY VALIDATED') {
        throw "The baseline named-property witness did not revalidate from source: $($namedCheck -join "`n")"
    }
    'PASS no-argument module-local property declaration/reference in the released profile; source-backed witness revalidated'

    $unsupported = @(
        @{ Name = 'default clocking'; Body = @('default clocking cb @(posedge clk); endclocking'); Message = 'default clocking declarations' },
        @{ Name = 'SVA not operator'; Body = @('p_check: assert property (@(posedge clk) not (req ##1 ack));'); Message = "SVA property operator 'not'" },
        @{ Name = 'unbounded consequent range'; Body = @('p_check: assert property (@(posedge clk) req |-> ##[1:$] ack);'); Message = 'unbounded sequence or repetition bounds' },
        @{ Name = 'immediate assertion'; Body = @('always_comb begin assert (a[0]); end'); Message = 'immediate procedural assertions' },
        @{ Name = 'case inside'; Body = @('always_comb begin case (a) inside 4''b0: ; default: ; endcase end'); Message = 'case inside item matching' },
        @{ Name = 'legacy profile multiplication'; Body = @('assign y = a * 4''d2;'); Message = "operator '*' is outside" },
        @{ Name = 'legacy profile reduction'; Body = @('p_check: assert property (@(posedge clk) (^a) == 1''b0);'); Message = 'reduction operator' },
        @{ Name = 'legacy profile case equality'; Body = @('p_check: assert property (@(posedge clk) a === a);'); Message = "operator '===' is outside" },
        @{ Name = 'legacy profile integral size cast'; Body = @('assign y = 4''(a);'); Message = 'integral size casts require Q3A-P0-R0.10' }
    )
    foreach ($case in $unsupported) {
        $profile = if ($case.Profile) { $case.Profile } else { 'Q3A-P0-R0.9.1' }
        Write-Project $case.Body $profile
        $stdout = @(& $exe prove $manifest --engine bmc --property p_check --frames 0 2> $stderr)
        $code = $LASTEXITCODE
        if ($stdout.Count -ne 1) { throw "$($case.Name) did not return one structured diagnostic." }
        $result = $stdout[0] | ConvertFrom-Json
        if ($code -ne 2 -or $result.exit_code -ne 2 -or $result.status -cne 'UNSUPPORTED' -or
            $result.diagnostics.Count -ne 1 -or
            !$result.diagnostics[0].message.Contains($case.Message, [StringComparison]::Ordinal)) {
            throw "$($case.Name) should be a structured UNSUPPORTED result; got $($stdout[0]) $(Get-Content $stderr -Raw)"
        }
        "PASS $($case.Name): UNSUPPORTED with construct-specific diagnostic"
    }
} finally {
    $resolved = (Resolve-Path -LiteralPath $root).ProviderPath
    if ($resolved -ceq $root -and (Split-Path -Leaf $resolved) -like 'q3a-review-regression-*') {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
