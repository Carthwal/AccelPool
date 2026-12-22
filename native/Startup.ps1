param([Parameter(Mandatory)][ValidateSet('enable','disable')][string]$Action)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$bin = Join-Path $root 'bin\0.6'
if (!(Test-Path -LiteralPath "$bin\pool_watch.exe")) { $bin = Join-Path $root 'build\native\Release' }
$dest = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'AccelPool'
$target = Join-Path $dest 'pool_watch.exe'
$name = 'AccelPool GPU Routing.lnk'
$startup = Join-Path ([Environment]::GetFolderPath('Startup')) $name
$parked = Join-Path $dest $name
$shell = New-Object -ComObject WScript.Shell

function Check-Link([string]$Path) {
    $link = $shell.CreateShortcut($Path)
    if ($link.TargetPath -ne $target -or $link.Arguments) {
        throw "Unexpected shortcut; leaving it unchanged: $Path"
    }
}
function Stop-Watcher {
    & "$bin\pool_route.exe" stop
    if ($LASTEXITCODE) { throw 'Could not stop the running watcher.' }
}

if (Test-Path -LiteralPath $startup) { Check-Link $startup }
if (Test-Path -LiteralPath $parked) { Check-Link $parked }
if ($Action -eq 'disable') {
    if (Test-Path -LiteralPath $startup) { Move-Item -LiteralPath $startup -Destination $parked }
    Stop-Watcher
    Write-Host 'Sign-in launch disabled. Existing app GPU preferences retained.'
    return
}

$source = Join-Path $bin 'pool_watch.exe'
$hash = (Get-FileHash -LiteralPath $source).Hash
[IO.Directory]::CreateDirectory($dest) | Out-Null
if (!(Test-Path -LiteralPath $target) -or (Get-FileHash -LiteralPath $target).Hash -ne $hash) {
    if (Test-Path -LiteralPath $target) { Stop-Watcher }
    Copy-Item -LiteralPath $source -Destination $target
    if ((Get-FileHash -LiteralPath $target).Hash -ne $hash) { throw 'Watcher copy failed verification.' }
}
if (!(Test-Path -LiteralPath $startup)) {
    if (Test-Path -LiteralPath $parked) {
        Move-Item -LiteralPath $parked -Destination $startup
    } else {
        $link = $shell.CreateShortcut($startup)
        $link.TargetPath = $target
        $link.WorkingDirectory = $dest
        $link.Description = 'AccelPool background GPU routing for this user'
        $link.Save()
    }
}
Check-Link $startup
$ready = [Threading.EventWaitHandle]::new($false,'ManualReset','Local\AccelPool.Watcher.Ready')
try {
    Start-Process -FilePath $startup
    if (!$ready.WaitOne(60000)) { throw 'Startup shortcut saved, but the watcher did not confirm its first scan.' }
    Write-Host "Watcher active. Sign-in shortcut: $startup"
} finally {
    $ready.Dispose()
}
