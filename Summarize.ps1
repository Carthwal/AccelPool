param([Parameter(Mandatory=$true)][string]$Directory)
$ErrorActionPreference='Stop'
function Get-Distribution([object[]]$Rows,[string]$Field) {
    $sorted = @($Rows | ForEach-Object {
        $value = [double]::Parse($_.$Field,[Globalization.CultureInfo]::InvariantCulture)
        if ([double]::IsNaN($value) -or [double]::IsInfinity($value) -or $value -lt 0) { throw "Invalid $Field" }
        $value
    } | Sort-Object)
    $n=$sorted.Count
    if ($n -eq 0) { throw "Empty $Field series" }
    $lo=[int][math]::Floor(($n-1)/2)
    $hi=[int][math]::Floor($n/2)
    $tail=[int][math]::Ceiling(0.95*$n)-1
    $p99=[int][math]::Ceiling(0.99*$n)-1
    [ordered]@{ n=$n; median_us=[math]::Round(($sorted[$lo]+$sorted[$hi])/2,3); p95_us=$sorted[$tail]; p99_us=$sorted[$p99] }
}
function Read-Measurements([string]$File,[int]$Count) {
    $rows=@(Import-Csv -LiteralPath (Join-Path $Directory $File))
    if ($rows.Count -ne $Count -or @($rows | Where-Object verification -ne 'pass').Count) { throw "Incomplete $File" }
    $rows
}
$summary=[ordered]@{}
if (Test-Path -LiteralPath (Join-Path $Directory 'pipeline.csv')) {
    $pipeline=@(Import-Csv -LiteralPath (Join-Path $Directory 'pipeline.csv'))
    $sampleCount=($pipeline.Count-48)/4
    if ($sampleCount -notin 32,1000 -or !(Test-Path -LiteralPath (Join-Path $Directory 'pipeline.txt'))) {
        throw 'Incomplete pipeline run'
    }
    $trials=@('GTX','RX-each','RX-chain','Adaptive')
    $seen=@{}
    foreach ($r in $pipeline) {
        $key="$($r.phase)-$($r.block)-$($r.trial)"
        $limit=if ($r.phase -eq 'warmup') {12} else {$sampleCount}
        $crossings=if ($r.trial -eq 'RX-each') {6} elseif ($r.route -eq 'RX') {2} else {0}
        if ($r.phase -notin 'warmup','measure' -or $r.trial -notin $trials -or
            $r.verification -ne 'pass' -or [int]$r.block -lt 0 -or [int]$r.block -ge $limit -or
            $seen.ContainsKey($key) -or $r.route -notin 'GTX','RX' -or
            ($r.trial -eq 'GTX' -and $r.route -ne 'GTX') -or
            ($r.trial -like 'RX-*' -and $r.route -ne 'RX') -or
            [int]$r.crossings -ne $crossings -or [int]$r.payload_bytes -ne $crossings*147456) {
            throw "Invalid pipeline sample $key"
        }
        $seen[$key]=$true
    }
    $summary.pipeline=foreach ($trial in $trials) {
        $rows=@($pipeline | Where-Object { $_.phase -eq 'measure' -and $_.trial -eq $trial })
        [ordered]@{
            trial=$trial
            wall=Get-Distribution $rows wall_us
            filters=Get-Distribution $rows filters_gpu_us
            render=Get-Distribution $rows draw_gpu_us
            rx_count=@($rows | Where-Object route -eq RX).Count
        }
    }
    if (!(Test-Path -LiteralPath (Join-Path $Directory 'frames.csv'))) {
        $summary | ConvertTo-Json -Depth 6
        return
    }
}
if (Test-Path -LiteralPath (Join-Path $Directory 'transfer.csv')) {
    $transfers=Read-Measurements 'transfer.csv' 252
    $pages=Read-Measurements 'paging.csv' 20
    $summary.transfer=foreach ($set in ($transfers | Group-Object direction,bytes)) {
        if ($set.Count -ne 21) { throw 'Incorrect transfer count' }
        [ordered]@{ series=$set.Name; wall=Get-Distribution $set.Group wall_us }
    }
    $summary.paging=foreach ($set in ($pages | Group-Object bytes)) {
        if ($set.Count -ne 10) { throw 'Incorrect paging count' }
        [ordered]@{ bytes=[int]$set.Name; evict=Get-Distribution $set.Group evict_us; restore=Get-Distribution $set.Group restore_us }
    }
}
$frames=Read-Measurements 'frames.csv' 576
$summary.frames=foreach ($set in ($frames | Group-Object kernel,bytes,draw_cycles)) {
    $policy=@($set.Group | Where-Object { $_.reason -in @('overlap','cost','unavailable','cold','dependency') })
    $cal=@($set.Group | Where-Object reason -eq calibration)
    $local=@($cal | Where-Object route -eq GTX)
    $remote=@($cal | Where-Object route -eq RX)
    if ($policy.Count -ne 42 -or $local.Count -ne 12 -or $remote.Count -ne 12) {
        throw "Incomplete or budget-limited calibration for $($set.Name)"
    }
    [ordered]@{
        series=$set.Name
        local=Get-Distribution $local wall_us
        remote=Get-Distribution $remote wall_us
        local_kernel=Get-Distribution $local kernel_gpu_us
        remote_kernel=Get-Distribution $remote kernel_gpu_us
        adaptive=Get-Distribution $policy wall_us
        adaptive_rx=@($policy | Where-Object route -eq RX).Count
    }
}
$summary | ConvertTo-Json -Depth 6
