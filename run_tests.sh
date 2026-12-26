#!/usr/bin/env bash
set -u

BIN="${1:-./menu_cli}"
if [ ! -x "$BIN" ]; then
  echo "Building $BIN..."
  if [[ "$BIN" == *san* ]]; then
    gcc -std=c11 -Wall -Wextra -Werror -pedantic -g -O1 -fsanitize=address,undefined -o "$BIN" menu_cli.c || exit 1
  else
    gcc -std=c11 -Wall -Wextra -Werror -pedantic -o "$BIN" menu_cli.c || exit 1
  fi
fi

PASS=0
FAIL=0

check_case() {
  local tid="$1"
  local label="$2"
  local exp_rc="$3"
  local exp_text="$4"
  local input_data="$5"
  shift 5

  local out_file="test-out-stdout.txt"
  local err_file="test-out-stderr.txt"
  printf "%b" "$input_data" | "$BIN" "$@" >"$out_file" 2>"$err_file"
  local got_rc=$?

  local combined
  combined="$(cat "$out_file" "$err_file")"
  local ok=1
  if [ "$got_rc" -ne "$exp_rc" ]; then
    ok=0
  fi
  if [ -n "$exp_text" ] && ! printf "%s" "$combined" | grep -Fq -- "$exp_text"; then
    ok=0
  fi

  if [ "$ok" -eq 1 ]; then
    PASS=$((PASS + 1))
    echo "[PASS] $tid | rc=$got_rc | $label"
  else
    FAIL=$((FAIL + 1))
    echo "[FAIL] $tid | expected rc=$exp_rc got rc=$got_rc | expected text='$exp_text' | $label"
    cat "$err_file"
  fi
  rm -f "$out_file" "$err_file"
}

echo "=== SWYNEX Task 04 Edge-Case Suite ($BIN) ==="
echo "Compiler: $(gcc --version | head -n 1)"

# T01: Normal practice-data.csv + save + reload + exit
check_case "T01" "Normal practice-data.csv (24 rows, report + save + reload)" 0 "23361 cents (233.61 units)" "1\n4\ntest-out-t01.txt\n5\ntest-out-t01.txt\n0\n"
check_case "T01b" "Normal practice-data.csv raw total check" 0 "38710 cents (387.10 units, units qty: 142)" "1\n0\n"

# T02-T06: Empty & missing file cases
check_case "T02" "Missing CSV file (does-not-exist.csv)" 1 "No such file or directory" "" does-not-exist.csv
check_case "T03" "Zero-byte empty file (synthetic-zero-byte.csv)" 1 "is empty (0 bytes)" "" synthetic-zero-byte.csv
check_case "T04" "Header-only empty CSV (synthetic-empty.csv)" 1 "header but 0 data rows" "" synthetic-empty.csv
check_case "T05" "Whitespace-only CSV (synthetic-whitespace.csv)" 1 "starts with a blank header line" "" synthetic-whitespace.csv
check_case "T06" "Wrong CSV header (synthetic-bad-header.csv)" 1 "Unexpected CSV header on line 1" "" synthetic-bad-header.csv

# T07-T10: Long names, long IDs, long lines (bounded buffers)
NAME127="$(printf 'N%.0s' $(seq 1 127))"
check_case "T07" "Max valid name length 127 chars + save/reload round-trip" 0 "$NAME127" "1\n4\ntest-out-t07.txt\n5\ntest-out-t07.txt\n0\n" synthetic-name-127.csv
check_case "T08" "Over-max name length 128 chars rejected (no truncation)" 2 "name exceeds max length (127 chars)" "" synthetic-name-128.csv
check_case "T09a" "Max valid item_id length 63 chars accepted" 0 "200 cents (2.00 units)" "1\n0\n" synthetic-id-63.csv
check_case "T09b" "Over-max item_id length 64 chars rejected" 2 "item_id exceeds max length (63 chars)" "" synthetic-id-64.csv
check_case "T10" "Over-max CSV line > 511 chars rejected safely" 2 "Line exceeds bounded buffer (511 chars)" "" synthetic-long-line.csv

# T11-T13: Out-of-stock requests
check_case "T11a" "Out-of-stock mix: billable subtotal (1 OK = 1000 cents)" 0 "1000 cents (10.00 units)" "1\n0\n" synthetic-out-of-stock.csv
check_case "T11b" "Out-of-stock mix: held-back (3 OVER_STOCK = 6550 cents)" 0 "6550 cents (65.50 units)" "1\n0\n" synthetic-out-of-stock.csv
check_case "T12" "All rows out of stock: billable subtotal is 0 cents" 0 "0 cents (0.00 units)" "1\n0\n" synthetic-all-out-of-stock.csv
check_case "T13a" "Menu update exact stock boundary (ITEM-0001 qty 6->24 stays OK)" 0 "UPDATED: ITEM-0001 qty 6 -> 24 | line_cents=2520 | status=OK" "3\nITEM-0001\n24\n0\n"
check_case "T13b" "Menu update 1 over stock (ITEM-0001 qty 6->25 flips OVER_STOCK)" 0 "UPDATED: ITEM-0001 qty 6 -> 25 | line_cents=2625 | status=OVER_STOCK" "3\nITEM-0001\n25\n0\n"

# T14: Constraint, duplicate ID, overflow
check_case "T14a" "Invalid CSV (6 bad rows rejected)" 2 "ROW ERROR [line 8] (SYN-0007)" "" synthetic-invalid.csv
check_case "T14b" "Duplicate item_id rejected in CSV" 2 "duplicate item_id is not allowed" "" synthetic-duplicate-id.csv
check_case "T14c" "Line total integer overflow rejected" 2 "line total integer overflow" "" synthetic-overflow.csv

# T15: Malformed quantities & invalid menu choices
LONG520="$(printf '9%.0s' $(seq 1 520))"
check_case "T15a" "Menu invalid choice rejected + clean exit" 0 "MENU ERROR: invalid choice 'abc'" "abc\n9\n-1\n1.5\n0\n"
check_case "T15b" "Menu malformed quantities rejected (0, -3, 2.5, abc, 3 4, overflow, 520 chars)" 0 "INPUT REJECTED (quantity): line exceeds max length (511 chars)" "3\nITEM-0001\n0\n3\nITEM-0001\n-3\n3\nITEM-0001\n2.5\n3\nITEM-0001\nabc\n3\nITEM-0001\n3 4\n3\nITEM-0001\n99999999999999999999999\n3\nITEM-0001\n${LONG520}\n0\n"

# T16: Corrupt/tampered snapshot edge cases
check_case "T16a" "Corrupt END footer rejected on --store" 1 "Store integrity check FAILED" "" --store synthetic-corrupt-store.txt
check_case "T16b" "Truncated snapshot missing END footer rejected" 1 "missing END integrity footer" "" --store synthetic-truncated-store.txt
check_case "T16c" "Wrong snapshot magic header rejected" 1 "Invalid store magic header" "" --store synthetic-bad-magic-store.txt
check_case "T16d" "Trailing garbage after END footer rejected" 1 "Unexpected trailing data after END footer" "" --store synthetic-trailing-store.txt
check_case "T16e" "In-menu option 5 rejects corrupt snapshot and keeps 24 records" 0 "Records loaded: 24" "5\nsynthetic-corrupt-store.txt\n0\n"

rm -f test-out-t01.txt test-out-t07.txt
echo "=== Summary: $PASS passed, $FAIL failed ==="
if [ "$FAIL" -ne 0 ]; then
  exit 1
fi
