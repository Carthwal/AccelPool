param([Parameter(Mandatory)][string]$Output, [switch]$Bench)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot
$bin = Join-Path $root 'build\native\Release'
if (Test-Path -LiteralPath $Output) { throw 'Use a new output directory' }
$out = (New-Item -ItemType Directory -Path $Output).FullName

function Invoke-Check([string]$Label,[string]$Tool,[string[]]$Options) {
    $exe = Join-Path $bin "$Tool.exe"
    $log = Join-Path $out "$Label.log"
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $exe
    $info.UseShellExecute = $false
    $info.Arguments = (($Options | ForEach-Object { '"' + $_ + '"' }) -join ' ')
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(120000)) {
            $process.Kill()
            throw "$Label exceeded 120 seconds"
        }
        $text = $stdout.Result + $stderr.Result
        [IO.File]::WriteAllText($log,$text)
        if ($process.ExitCode -ne 0 -or $text -notmatch '(?m)^PASS\b') {
            throw "$Label failed: $text"
        }
        Write-Host "$Label passed"
    } finally { $process.Dispose() }
}

function Render([string]$Label,[string]$Mode,[int]$Depth,[string[]]$Extra) {
    $dir = Join-Path $out $Label
    Invoke-Check $Label 'pool_render' (@($Mode,$dir,"$Depth") + $Extra)
    if ($Mode -eq 'recovery') {
        if ((Get-Content "$dir\summary.txt" -Raw) -notmatch 'FAIL: .*887[aA]0005') {
            throw 'Missing application-local removal'
        }
        $dir += '-recovered'
    }
    $summary = Get-Content "$dir\summary.txt" -Raw
    if ($summary -notmatch '(?m)^PASS\b' -or $summary -match 'excluded|worker disabled') {
        throw "Incomplete run: $Label"
    }
    $frames = @(Import-Csv "$dir\frames.csv")
    $blocks = @(Import-Csv "$dir\blocks.csv")
    $n = if ($Mode -eq 'bench') {32} else {8}
    $trials = if ($Mode -eq 'bench') {13} else {3}
    $modes = if ($Mode -eq 'recovery' -or $Extra -contains 'local') {'gtx'} else {'gtx','mixed','adaptive'}
    $expected = @{}
    foreach ($m in $modes) {
        for ($i=0;$i -lt $trials;$i++) { $expected["$m/$i"] = 0 }
    }
    if ($blocks.Count -ne $expected.Count -or $frames.Count -ne $blocks.Count*$n) {
        throw "Incomplete sample count: $Label"
    }
    $k = 0
    foreach ($b in $blocks) {
        $key = "$($b.mode)/$($b.block)"
        if (!$expected.ContainsKey($key) -or [int]$b.frames -ne $n -or [double]$b.wall_us -le 0) {
            throw "Invalid trial: $Label/$key"
        }
        $expected.Remove($key)
        $rx = 0
        for ($j=0;$j -lt $n;$j++) {
            $f = $frames[$k++]
            if ($f.block -ne $b.block -or $f.mode -ne $b.mode -or [int]$f.frame -ne $j -or
                [int]$f.verified_pixels -ne 589824 -or [double]$f.interval_us -le 0 -or
                $f.route -notin 'GTX','RX') { throw "Invalid sample: $Label/$key/$j" }
            if ($Mode -in 'present','interop' -and [double]$f.interval_us -ge 500000) {
                throw "Presentation stalled: $Label/$key/$j"
            }
            if ($f.route -eq 'RX') { $rx++ }
        }
        if ($rx -ne [int]$b.rx_frames -or ($b.mode -eq 'gtx' -and $rx) -or
            ($b.mode -eq 'mixed' -and $rx -ne $n)) { throw "Invalid routing: $Label/$key" }
    }
}

Invoke-Check 'contracts' 'pool_ddi_test' @()
Invoke-Check 'background-policy' 'pool_routing_test' @()
Invoke-Check 'default-adapters' 'pool_route' @('verify')
Invoke-Check 'probe' 'pool_probe' @()
Invoke-Check 'pages' 'pool_pages' @()
Invoke-Check 'client' 'pool_client' @()
Render 'check' 'check' 2 @()
Render 'interop' 'interop' 3 @()
Render 'present' 'present' 4 @()
Render 'local' 'check' 3 @('local')
Render 'recovery' 'recovery' 2 @()
if ($Bench) {
    foreach ($i in 1..3) {
        Render "standard-$i" 'bench' 4 @()
        Render "heavy-$i" 'bench' 4 @('heavy')
    }
}
Write-Host "PASS hardware validation: $out"
