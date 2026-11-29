# Windows counterpart of tests/run_smoke_test.sh.
# Usage: pwsh tests/run_smoke_test.ps1 -ObsRoot <OBS 33.0.1 zip extract> -Stage <staged plugin dir> -Harness <smoke_test.exe>
param(
    [Parameter(Mandatory = $true)][string]$ObsRoot,
    [Parameter(Mandatory = $true)][string]$Stage,
    [Parameter(Mandatory = $true)][string]$Harness,
    [string]$Out = (Join-Path $PSScriptRoot '..\build\tests')
)

$ErrorActionPreference = 'Stop'
$env:PATH = "$ObsRoot\bin\64bit;$env:PATH"
$Here = Resolve-Path (Join-Path $PSScriptRoot '..')
$Out = New-Item -ItemType Directory -Force -Path $Out
$Out = (Resolve-Path $Out).Path

# Test images (same generator as macOS; needs python on PATH).
python (Join-Path $Here 'tests\make_test_png.py') solid (Join-Path $Out 'ref_orange.png') 64 64 200 120 60
python (Join-Path $Here 'tests\make_test_png.py') hgrad (Join-Path $Out 'src_gradient.png') 1280 720
python (Join-Path $Here 'tests\make_test_png.py') split (Join-Path $Out 'ref_split.png') 512 288 0.75 48 48 48
python (Join-Path $Here 'tests\make_test_png.py') split (Join-Path $Out 'ref_bright.png') 512 288 0.75 200 200 200
python (Join-Path $Here 'tests\make_test_png.py') ramp (Join-Path $Out 'src_dim.png') 1280 720 40 120

$fails = 0
function Run-Case([string]$Name, [string[]]$CaseArgs) {
    # The harness imports obs.dll at load time, so OBS's bin folder must be on PATH first.
    $output = & $Harness $Stage "obsroot=$ObsRoot" @CaseArgs 2>&1
    $code = $LASTEXITCODE
    $output | ForEach-Object { Write-Host "    $_" }
    $line = $output | Select-String 'center_rgb=' | Select-Object -First 1
    $text = if ($line) { $line.Line } else { "no center_rgb output (exit $code)" }
    if ($code -eq 0) {
        Write-Host "PASS  $Name :: $text"
    } else {
        Write-Host "FAIL  $Name :: $text"
        $script:fails++
    }
}

Run-Case 'no reference, neutral (identity)'        @('ref=-', 'src=-', 'expect=1,0,255')
Run-Case 'solid reference -> color transfer'       @("ref=$Out\ref_orange.png", 'src=-', 'expect=200,120,60')
Run-Case 'no reference, brightness +50'            @('brightness=50', 'src=-', 'expect=31,31,255')
Run-Case 'saturation 0 -> grayscale (luma 18)'     @('saturation=0', 'src=-', 'expect=18,18,18')
Run-Case 'temperature +100 -> warm blue drop'      @('temperature=100', 'src=-', 'expect=0,0,216')
Run-Case 'mean/std transfer: bright tail'          @("ref=$Out\ref_bright.png", "src=$Out\src_dim.png", 'probe=0.95', 'expect=250,250,250')
Run-Case 'mean/std transfer: gradient -> two-tone' @("ref=$Out\ref_split.png", "src=$Out\src_gradient.png", 'expect=99,99,99')

Write-Host "failures: $fails"
exit $fails
