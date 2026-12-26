# SWYNEX Task 04 Edge-Case Suite (Windows PowerShell)
$ErrorActionPreference = "Continue"

if (-not (Get-Command gcc -ErrorAction SilentlyContinue)) {
    $mingw = "C:\Program Files\CodeBlocks\MinGW\bin"
    if (Test-Path $mingw) {
        $env:Path += ";$mingw"
    }
}

Write-Host "Compiling menu_cli.c..."
gcc -std=c11 -Wall -Wextra -Werror -pedantic -o menu_cli.exe menu_cli.c
if ($LASTEXITCODE -ne 0) {
    Write-Host "BUILD FAILED (exit $LASTEXITCODE)" -ForegroundColor Red
    exit 1
}

$script:Pass = 0
$script:Fail = 0

function Check-Case {
    param(
        [string]$Tid,
        [string]$Label,
        [int]$ExpRc,
        [string]$ExpText,
        [string]$InputText,
        [string[]]$CliArgs = @()
    )
    $outFile = "test-out-stdout.txt"
    $errFile = "test-out-stderr.txt"
    $inFile  = "test-out-stdin.txt"
    [System.IO.File]::WriteAllText((Join-Path $PWD $inFile), $InputText, [System.Text.UTF8Encoding]::new($false))

    if ($CliArgs.Count -gt 0) { $proc = Start-Process -FilePath ".\menu_cli.exe" -ArgumentList $CliArgs -RedirectStandardInput $inFile -RedirectStandardOutput $outFile -RedirectStandardError $errFile -Wait -NoNewWindow -PassThru } else { $proc = Start-Process -FilePath ".\menu_cli.exe" -RedirectStandardInput $inFile -RedirectStandardOutput $outFile -RedirectStandardError $errFile -Wait -NoNewWindow -PassThru }
    $gotRc = $proc.ExitCode
    $stdout = if (Test-Path $outFile) { Get-Content $outFile -Raw } else { "" }
    $stderr = if (Test-Path $errFile) { Get-Content $errFile -Raw } else { "" }
    $combined = "$stdout`n$stderr"

    $ok = ($gotRc -eq $ExpRc) -and ([string]::IsNullOrEmpty($ExpText) -or $combined.Contains($ExpText))
    if ($ok) {
        $script:Pass++
        Write-Host "[PASS] $Tid | rc=$gotRc | $Label" -ForegroundColor Green
    } else {
        $script:Fail++
        Write-Host "[FAIL] $Tid | expected rc=$ExpRc got rc=$gotRc | expected '$ExpText' | $Label" -ForegroundColor Red
        if ($stderr) { Write-Host $stderr }
    }
    Remove-Item $outFile, $errFile, $inFile -ErrorAction SilentlyContinue
}

Write-Host "=== SWYNEX Task 04 Edge-Case Suite (.\menu_cli.exe) ==="
Write-Host ("Compiler: " + (gcc --version | Select-Object -First 1))

$name127 = "N" * 127
$long520 = "9" * 520

Check-Case "T01"  "Normal practice-data.csv (24 rows, report + save + reload)" 0 "23361 cents (233.61 units)" "1`n4`ntest-out-t01.txt`n5`ntest-out-t01.txt`n0`n"
Check-Case "T01b" "Normal practice-data.csv raw total check" 0 "38710 cents (387.10 units, units qty: 142)" "1`n0`n"
Check-Case "T02"  "Missing CSV file (does-not-exist.csv)" 1 "No such file or directory" "" @("does-not-exist.csv")
Check-Case "T03"  "Zero-byte empty file (synthetic-zero-byte.csv)" 1 "is empty (0 bytes)" "" @("synthetic-zero-byte.csv")
Check-Case "T04"  "Header-only empty CSV (synthetic-empty.csv)" 1 "header but 0 data rows" "" @("synthetic-empty.csv")
Check-Case "T05"  "Whitespace-only CSV (synthetic-whitespace.csv)" 1 "starts with a blank header line" "" @("synthetic-whitespace.csv")
Check-Case "T06"  "Wrong CSV header (synthetic-bad-header.csv)" 1 "Unexpected CSV header on line 1" "" @("synthetic-bad-header.csv")
Check-Case "T07"  "Max valid name length 127 chars + save/reload" 0 $name127 "1`n4`ntest-out-t07.txt`n5`ntest-out-t07.txt`n0`n" @("synthetic-name-127.csv")
Check-Case "T08"  "Over-max name length 128 chars rejected" 2 "name exceeds max length (127 chars)" "" @("synthetic-name-128.csv")
Check-Case "T09a" "Max valid item_id length 63 chars accepted" 0 "200 cents (2.00 units)" "1`n0`n" @("synthetic-id-63.csv")
Check-Case "T09b" "Over-max item_id length 64 chars rejected" 2 "item_id exceeds max length (63 chars)" "" @("synthetic-id-64.csv")
Check-Case "T10"  "Over-max CSV line > 511 chars rejected" 2 "Line exceeds bounded buffer (511 chars)" "" @("synthetic-long-line.csv")
Check-Case "T11a" "Out-of-stock mix: billable 1000 cents" 0 "1000 cents (10.00 units)" "1`n0`n" @("synthetic-out-of-stock.csv")
Check-Case "T11b" "Out-of-stock mix: held-back 6550 cents" 0 "6550 cents (65.50 units)" "1`n0`n" @("synthetic-out-of-stock.csv")
Check-Case "T12"  "All rows out of stock: billable 0 cents" 0 "0 cents (0.00 units)" "1`n0`n" @("synthetic-all-out-of-stock.csv")
Check-Case "T13a" "Menu update exact stock boundary (ITEM-0001 qty 6->24 OK)" 0 "UPDATED: ITEM-0001 qty 6 -> 24 | line_cents=2520 | status=OK" "3`nITEM-0001`n24`n0`n"
Check-Case "T13b" "Menu update 1 over stock (ITEM-0001 qty 6->25 OVER_STOCK)" 0 "UPDATED: ITEM-0001 qty 6 -> 25 | line_cents=2625 | status=OVER_STOCK" "3`nITEM-0001`n25`n0`n"
Check-Case "T14a" "Invalid CSV (6 bad rows rejected)" 2 "ROW ERROR [line 8] (SYN-0007)" "" @("synthetic-invalid.csv")
Check-Case "T14b" "Duplicate item_id rejected in CSV" 2 "duplicate item_id is not allowed" "" @("synthetic-duplicate-id.csv")
Check-Case "T14c" "Line total integer overflow rejected" 2 "line total integer overflow" "" @("synthetic-overflow.csv")
Check-Case "T15a" "Menu invalid choice rejected + clean exit" 0 "MENU ERROR: invalid choice 'abc'" "abc`n9`n-1`n1.5`n0`n"
Check-Case "T15b" "Menu malformed quantities rejected" 0 "INPUT REJECTED (quantity): line exceeds max length (511 chars)" "3`nITEM-0001`n0`n3`nITEM-0001`n-3`n3`nITEM-0001`n2.5`n3`nITEM-0001`nabc`n3`nITEM-0001`n3 4`n3`nITEM-0001`n99999999999999999999999`n3`nITEM-0001`n$long520`n0`n"
Check-Case "T16a" "Corrupt END footer rejected on --store" 1 "Store integrity check FAILED" "" @("--store", "synthetic-corrupt-store.txt")
Check-Case "T16b" "Truncated snapshot missing END footer rejected" 1 "missing END integrity footer" "" @("--store", "synthetic-truncated-store.txt")
Check-Case "T16c" "Wrong snapshot magic header rejected" 1 "Invalid store magic header" "" @("--store", "synthetic-bad-magic-store.txt")
Check-Case "T16d" "Trailing garbage after END footer rejected" 1 "Unexpected trailing data after END footer" "" @("--store", "synthetic-trailing-store.txt")
Check-Case "T16e" "In-menu option 5 rejects corrupt snapshot and keeps 24 records" 0 "Records loaded: 24" "5`nsynthetic-corrupt-store.txt`n0`n"

Remove-Item test-out-t01.txt, test-out-t07.txt -ErrorAction SilentlyContinue
Write-Host "=== Summary: $($script:Pass) passed, $($script:Fail) failed ==="
if ($script:Fail -ne 0) { exit 1 }
