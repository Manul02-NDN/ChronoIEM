param(
    [string]$Root = (Split-Path -Parent $PSScriptRoot)
)
$ErrorActionPreference = "Stop"

$files = Get-ChildItem -Path $Root -Recurse -File | Where-Object {
    $_.FullName -notmatch '\\\.git\\' -and
    $_.FullName -notmatch '\\build\\' -and
    $_.FullName -notmatch '\\build-' -and
    $_.Extension -in @('.h','.hpp','.c','.cpp','.txt','.md','.cmake','.ps1','.sh','.json')
}

$violations = 0
$rules = @(
    @{ Name = "Private IPv4 192.168/10.x"; Pattern = '\b(192\.168\.\d+\.\d+|10\.\d+\.\d+\.\d+)\b' },
    @{ Name = "Windows User Path";         Pattern = '[A-Za-z]:\\Users\\[^\\]+' },
    @{ Name = "file:// User Path";         Pattern = 'file:///[A-Za-z]:/Users/' },
    @{ Name = "Private Key Material";      Pattern = 'BEGIN (OPENSSH|RSA|EC|PRIVATE) PRIVATE KEY' }
)

foreach ($f in $files) {
    if ($f.Name -eq "privacy_audit.ps1") { continue }
    $content = Get-Content -Path $f.FullName -Raw -ErrorAction SilentlyContinue
    if (-not $content) { continue }
    foreach ($r in $rules) {
        if ($content -match $r.Pattern) {
            Write-Host "[FAIL] $($r.Name) in $($f.FullName)" -ForegroundColor Red
            $violations++
        }
    }
}

if ($violations -gt 0) {
    Write-Host "[FAIL] Privacy audit found $violations violation(s)." -ForegroundColor Red
    exit 1
}
Write-Host "[PASS] ChronoIEM privacy audit clean: 0 violations across $($files.Count) file(s)." -ForegroundColor Green
exit 0
