# SWYNEX Test Edge Cases (Inventory Billing CLI)

C Programming Internship (Curriculum V2, Task 04).

This final task tests the Task 03 inventory menu program (`menu_cli.c`) on **empty files, long names/IDs/lines, and out-of-stock requests**, plus constraint, overflow, menu, and corrupt snapshot cases. It ships with repeatable build commands and automated test scripts for both Windows PowerShell and Linux/macOS.

All inputs in this repository are **synthetic practice data**. No real customer data, passwords, API keys, or confidential files are included.

## Files in This Repository

- `menu_cli.c`: ISO C11 interactive billing CLI carried forward unchanged from Task 03.
- `run_tests.ps1`: Windows PowerShell build and automated edge-case runner (27 checks across `T01` to `T16`).
- `run_tests.sh`: Linux/macOS bash build and automated edge-case runner (same 27 checks).
- `Makefile`: Short build targets (`build`, `sanitize`, `test`, `test-san`, `clean`).
- `build-and-test-commands.txt`: Plain copy-paste command list for Windows and Linux/macOS.
- `practice-data.csv`: Supplied practice input (24 synthetic rows, 5 fields).
- `mock-input.json`: Supplied JSON copy of the same 24 rows (checked outside C; all 24 rows, keys, and integer types match `practice-data.csv`).
- `data-dictionary.csv`: Field guide (`item_id`, `name`, `quantity`, `unit_price`, `stock`).
- `validation-template.csv`: Blank validation template supplied with Task 04.
- `validation-results.csv`: Completed test table for `T01` through `T16`.
- `sample-output.txt`: Captured outputs from GCC 12.2.0 (standard build and ASan+UBSan build).
- `edge-case-summary.png`: Chart summarizing all 27 automated checks and out-of-stock billing totals.
- `.gitignore`: Leaves compiled binaries, temporary files, and sanitizer artifacts out of GitHub.

### Synthetic Edge-Case Fixtures

- Empty & header cases: `synthetic-zero-byte.csv` (0 bytes), `synthetic-empty.csv` (header only), `synthetic-whitespace.csv` (spaces/newlines only), `synthetic-bad-header.csv` (wrong column names).
- Length & buffer cases: `synthetic-name-127.csv` (exact max valid name: 127 chars), `synthetic-name-128.csv` (1 char over max: 128 chars), `synthetic-id-63.csv` (exact max valid `item_id`: 63 chars), `synthetic-id-64.csv` (1 char over max: 64 chars), `synthetic-long-line.csv` (560-char name, over 511-char line buffer).
- Out-of-stock cases: `synthetic-out-of-stock.csv` (exact match, stock + 1, stock 0, large shortfall), `synthetic-all-out-of-stock.csv` (every row over stock; billable subtotal is `0`).
- Data & snapshot cases: `synthetic-invalid.csv`, `synthetic-duplicate-id.csv`, `synthetic-overflow.csv`, `synthetic-corrupt-store.txt`, `synthetic-truncated-store.txt`, `synthetic-bad-magic-store.txt`, `synthetic-trailing-store.txt`.

## Tools Used

- Language: C (ISO C11 standard library only: `ctype.h`, `errno.h`, `limits.h`, `stdio.h`, `stdlib.h`, `string.h`)
- Tested compiler: GCC 12.2.0 (Debian Linux), flags `-std=c11 -Wall -Wextra -Werror -pedantic` (0 warnings)
- Memory/UB check: GCC AddressSanitizer + UndefinedBehaviorSanitizer (`-g -O1 -fsanitize=address,undefined`)
- Windows target: GCC 14.2.0 (MinGW-W64 `x86_64-ucrt-posix-seh`, PowerShell in VS Code)

## Original-to-Output Workflow

1. **Check Supplied Files:** Verified `mock-input.json` matches `practice-data.csv` outside C across all 24 rows with exact field order and integer numeric types.
2. **Build Program:** Compile `menu_cli.c` with strict C11 warnings-as-errors flags.
3. **Run Empty/Missing Checks (`T02`-`T06`):** Confirm missing files, 0-byte files, header-only files, blank-line files, and bad headers all exit cleanly with code `1`.
4. **Run Long-Name/Buffer Checks (`T07`-`T10`):** Confirm exact max sizes (127-char name, 63-char ID) pass and round-trip intact, while 128-char names, 64-char IDs, and lines above 511 chars get rejected with code `2` and no clipping.
5. **Run Out-of-Stock Checks (`T11`-`T13`):** Confirm `qty == stock` bills as `OK`, `qty > stock` and `stock == 0` are held back as `OVER_STOCK`, and an all-out-of-stock file prints `0 cents (0.00 units)` billable.
6. **Run Regression & Corruption Checks (`T14`-`T16`):** Verify bad CSV rows, duplicate IDs, integer multiply overflow, malformed menu inputs, and tampered snapshots are all rejected safely.
7. **Sanitizer Pass:** Re-run all 27 checks under AddressSanitizer and UndefinedBehaviorSanitizer with zero runtime findings.

## Build and Run Commands

### Windows (PowerShell in VS Code)

```powershell
$env:Path += ";C:\Program Files\CodeBlocks\MinGW\bin"
gcc -std=c11 -Wall -Wextra -Werror -pedantic -o menu_cli.exe menu_cli.c
powershell -ExecutionPolicy Bypass -File .\run_tests.ps1
```

### Linux / macOS

```bash
gcc -std=c11 -Wall -Wextra -Werror -pedantic -o menu_cli menu_cli.c
bash run_tests.sh ./menu_cli

# With AddressSanitizer + UndefinedBehaviorSanitizer
gcc -std=c11 -Wall -Wextra -Werror -pedantic -g -O1 -fsanitize=address,undefined -o menu_cli_san menu_cli.c
bash run_tests.sh ./menu_cli_san
```

## Test Results Summary

Full expected vs observed records live in `validation-results.csv` and `sample-output.txt`.

- **Standard build (GCC 12.2.0):** `27 passed, 0 failed`
- **ASan + UBSan build (GCC 12.2.0):** `27 passed, 0 failed`

| Test ID | Edge Case Group | Expected Exit | Status |
|---|---|---|---|
| T01 | Normal `practice-data.csv` (17 OK = 23361, 7 OV = 15349, raw = 38710 cents) | 0 | PASS (2 checks) |
| T02 | Missing file (`does-not-exist.csv`) | 1 | PASS |
| T03 | Zero-byte empty file (`synthetic-zero-byte.csv`) | 1 | PASS |
| T04 | Header-only empty CSV (`synthetic-empty.csv`) | 1 | PASS |
| T05 | Whitespace-only CSV (`synthetic-whitespace.csv`) | 1 | PASS |
| T06 | Wrong CSV header (`synthetic-bad-header.csv`) | 1 | PASS |
| T07 | Exact max name (127 chars) + save/reload round-trip | 0 | PASS |
| T08 | Over-max name (128 chars) rejected without clipping | 2 | PASS |
| T09 | `item_id` bounds: 63 chars OK / 64 chars rejected | 0 / 2 | PASS |
| T10 | Over-max CSV line (560-char name, > 511 chars) | 2 | PASS |
| T11 | Out-of-stock mix (1 OK = 1000, 3 OV = 6550, raw = 7550 cents) | 0 | PASS (2 checks) |
| T12 | All rows out of stock (0 OK = 0 cents, 2 OV = 2450 cents) | 0 | PASS |
| T13 | In-menu flip on `ITEM-0001` (`qty 6->24 OK`, `6->25 OVER_STOCK`) | 0 | PASS (2 checks) |
| T14 | Bad CSV rows, duplicate `item_id`, multiply overflow | 2 | PASS (3 checks) |
| T15 | Bad menu choices & malformed quantities (incl. 520-char line) | 0 | PASS (2 checks) |
| T16 | Corrupt footer, truncated, bad magic, trailing data, menu reload | 1 / 0 | PASS (5 checks) |

## Assumptions and Limitations

- **Currency unit:** `data-dictionary.csv` lists `unit_price` as `105` with no currency symbol, so prices are treated as integer cents (`100` cents = `1.00` unit) with no currency symbol printed.
- **Zero rules:** `quantity` must be `>= 1`; `unit_price` and `stock` allow `0` (for example, `ITEM-0016` has `stock = 0`).
- **Simple unquoted CSV only:** Quoted fields containing commas are not supported, and `|` and `,` are rejected inside text fields.
- **JSON mock input:** `mock-input.json` was verified separately outside C. ISO C11 has no built-in JSON parser, so `menu_cli.c` reads CSV and snapshot files directly.
- **No learning-guide PDF uploaded for Task 04:** Built from `task-brief (3).pdf`, `submission-checklist (3).pdf`, and the Task 03 baseline.
- **Sanitizer note on Windows:** MinGW-W64 on Windows may not bundle AddressSanitizer libraries by default; run the standard `run_tests.ps1` build on Windows and use GCC on Linux/WSL for `-fsanitize=address,undefined`.
