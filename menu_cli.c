/*
 * SWYNEX Technologies - C Programming Internship
 * Curriculum V2 / Task 03: Implement menu and validation (Inventory billing CLI - simulated)
 *
 * Built from Task 02 baseline (baseline_persist_cli.c):
 *   - Keeps ISO C11 standard library only (portable on Windows, Linux, macOS).
 *   - Keeps integer cents (long long) math with overflow checks (no float/double).
 *   - Keeps item_id as text and preserves all 5 documented fields:
 *     item_id, name, quantity, unit_price, stock
 *   - Keeps OVER_STOCK flagging (quantity > stock excluded from billable subtotal).
 *   - Keeps bounded buffers, checked file I/O, temp-file save, and END footer checks.
 *
 * New in Task 03 (Interactive menu loop and strict malformed quantity rejection):
 *   - Interactive line-buffered menu loop (fgets only, never scanf) with options 0-6:
 *     1 Show report, 2 Add record, 3 Update quantity, 4 Save snapshot,
 *     5 Reload snapshot, 6 Load CSV, 0 Exit.
 *   - Invalid menu entries (blank, letters, decimals, negatives, out-of-range,
 *     oversized lines) are rejected cleanly and re-prompt without looping infinitely.
 *   - Strict unsigned integer validation for quantities rejects blanks, zero,
 *     negatives, leading '+', decimals (2.5), letters (abc), trailing text (3pcs),
 *     internal spaces (3 4), oversized lines, and integer overflow.
 *   - Failed Add, Update, Reload, or CSV-Load operations leave existing in-memory
 *     records untouched.
 *   - Safe recompute_totals() checks running sums before accepting any add/update.
 *   - Handles EOF cleanly when running interactively or from piped test scripts.
 *
 * Compile:
 *   gcc -std=c11 -Wall -Wextra -Werror -pedantic -o menu_cli menu_cli.c
 *
 * Run:
 *   ./menu_cli                    (loads practice-data.csv, opens menu)
 *   ./menu_cli path/to/file.csv   (loads custom CSV file, opens menu)
 *   ./menu_cli --store file.txt   (loads snapshot file, opens menu)
 *
 * Exit codes:
 *   0 = Normal exit from menu (including clean EOF on stdin)
 *   1 = Startup file I/O, usage, or snapshot format/integrity error
 *   2 = Startup CSV validation or buffer bounds error
 */

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE_LEN     512
#define PATH_CAP         512
#define ITEM_ID_CAP      64
#define NAME_CAP         128
#define MAX_RECORDS      1024
#define EXPECTED_FIELDS  5
#define CSV_HEADER       "item_id,name,quantity,unit_price,stock"
#define STORE_MAGIC      "SWYNEX_INV_V1"
#define STORE_FIELDS     7
#define FOOTER_FIELDS    5
#define DEFAULT_CSV      "practice-data.csv"
#define DEFAULT_STORE    "inventory-store.txt"

typedef struct {
    char item_id[ITEM_ID_CAP];
    char name[NAME_CAP];
    long long quantity;
    long long unit_price_cents;
    long long stock;
    long long line_total_cents;
    int over_stock;
} InventoryRow;

typedef struct {
    InventoryRow rows[MAX_RECORDS];
    size_t count;
    size_t ok_rows;
    size_t over_stock_rows;
    long long billable_units;
    long long raw_units;
    long long billable_cents;
    long long held_back_cents;
    long long raw_total_cents;
} InventoryStore;

static void init_store(InventoryStore *store) {
    memset(store, 0, sizeof(*store));
}

static char *trim(char *s) {
    while (*s != '\0' && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

/* Strip trailing CR/LF. Returns 1 if a newline was present, 0 otherwise. */
static int strip_eol(char *line) {
    size_t len = strlen(line);
    if (len == 0) {
        return 1;
    }
    int found_nl = (line[len - 1] == '\n');
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        line[--len] = '\0';
    }
    return found_nl;
}

/* Discard characters up to and including the next newline after an oversized read. */
static void discard_rest_of_line(FILE *fp) {
    int ch;
    while ((ch = fgetc(fp)) != '\n' && ch != EOF) {
        /* discard */
    }
}

/*
 * Bounded stdin reader.
 * Returns:
 *   1 = valid bounded line read (trimmed pointer stored in *out_trimmed)
 *   0 = line exceeded buf_size - 1 chars (remainder discarded)
 *  -1 = EOF or read error
 */
static int read_stdin_line(char *buf, size_t buf_size, char **out_trimmed) {
    if (fgets(buf, (int)buf_size, stdin) == NULL) {
        return -1;
    }
    int has_nl = strip_eol(buf);
    if (!has_nl && !feof(stdin)) {
        discard_rest_of_line(stdin);
        return 0;
    }
    *out_trimmed = trim(buf);
    return 1;
}

/* Format integer cents as "whole.cc" using integer division and modulo only. */
static int format_cents(long long cents, char *buf, size_t buf_size) {
    long long whole = cents / 100;
    long long rem = cents % 100;
    if (rem < 0) {
        rem = -rem;
    }
    int n = snprintf(buf, buf_size, "%lld.%02lld", whole, rem);
    return (n >= 0 && (size_t)n < buf_size);
}

/* Safe bounded text copy that rejects truncation, control chars, and delimiters. */
static int copy_bounded_text(char *dst, size_t dst_cap, const char *src,
                             const char *field_name, int reject_csv_delims, const char **err) {
    static char err_buf[96];
    if (src == NULL || src[0] == '\0') {
        *err = "missing text value";
        return 0;
    }
    size_t len = strlen(src);
    if (len >= dst_cap) {
        snprintf(err_buf, sizeof(err_buf),
                 "%s exceeds max length (%lu chars)",
                 field_name, (unsigned long)(dst_cap - 1));
        *err = err_buf;
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7F) {
            *err = "control character is not allowed in text field";
            return 0;
        }
        if (reject_csv_delims && (c == '|' || c == ',')) {
            *err = "delimiter character ('|' or ',') is not allowed in text field";
            return 0;
        }
    }
    memcpy(dst, src, len + 1);
    return 1;
}

/*
 * Strict unsigned integer parser for quantity, unit_price, stock, and menu choice.
 * Rejects blanks, '-', '+', decimals, letters, trailing text, internal spaces,
 * zero (when allow_zero == 0), and integer overflow.
 */
static int parse_strict_ll(const char *text, long long *out, int allow_zero, const char **err) {
    if (text == NULL || text[0] == '\0') {
        *err = "missing numeric value";
        return 0;
    }
    if (text[0] == '-') {
        *err = "negative value is not allowed";
        return 0;
    }
    if (text[0] == '+') {
        *err = "sign character '+' is not allowed (use digits only)";
        return 0;
    }

    for (const char *c = text; *c != '\0'; c++) {
        if (!isdigit((unsigned char)*c)) {
            *err = "not a pure integer (decimals, spaces, or letters rejected)";
            return 0;
        }
    }

    errno = 0;
    char *end = NULL;
    long long val = strtoll(text, &end, 10);
    if (errno == ERANGE || end == text || *end != '\0') {
        *err = "integer out of range (overflow)";
        return 0;
    }
    if (!allow_zero && val <= 0) {
        *err = "value must be greater than zero";
        return 0;
    }
    *out = val;
    return 1;
}

static int safe_add_ll(long long a, long long b, long long *out) {
    if (b > 0 && a > LLONG_MAX - b) {
        return 0;
    }
    *out = a + b;
    return 1;
}

/* Recompute all aggregate totals from rows[0..count-1] with overflow checks. */
static int recompute_totals(InventoryStore *store, const char **err) {
    size_t ok_rows = 0;
    size_t over_stock_rows = 0;
    long long billable_units = 0;
    long long raw_units = 0;
    long long billable_cents = 0;
    long long held_back_cents = 0;
    long long raw_total_cents = 0;

    for (size_t i = 0; i < store->count; i++) {
        InventoryRow *r = &store->rows[i];
        if (r->unit_price_cents > 0 && r->quantity > LLONG_MAX / r->unit_price_cents) {
            *err = "line total integer overflow";
            return 0;
        }
        r->line_total_cents = r->quantity * r->unit_price_cents;
        r->over_stock = (r->quantity > r->stock);

        if (!safe_add_ll(raw_total_cents, r->line_total_cents, &raw_total_cents) ||
            !safe_add_ll(raw_units, r->quantity, &raw_units)) {
            *err = "running raw total overflow";
            return 0;
        }
        if (r->over_stock) {
            if (!safe_add_ll(held_back_cents, r->line_total_cents, &held_back_cents)) {
                *err = "running held-back total overflow";
                return 0;
            }
            over_stock_rows++;
        } else {
            if (!safe_add_ll(billable_cents, r->line_total_cents, &billable_cents) ||
                !safe_add_ll(billable_units, r->quantity, &billable_units)) {
                *err = "running billable total overflow";
                return 0;
            }
            ok_rows++;
        }
    }

    store->ok_rows = ok_rows;
    store->over_stock_rows = over_stock_rows;
    store->billable_units = billable_units;
    store->raw_units = raw_units;
    store->billable_cents = billable_cents;
    store->held_back_cents = held_back_cents;
    store->raw_total_cents = raw_total_cents;
    return 1;
}

static int find_item_index(const InventoryStore *store, const char *item_id) {
    for (size_t i = 0; i < store->count; i++) {
        if (strcmp(store->rows[i].item_id, item_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Generic strict single-character delimiter splitter for exact field counts. */
static int split_exact_delim(char *line, char delim, char **fields, int expected, const char **err) {
    static char err_buf[64];
    int count = 0;
    char *p = line;

    while (1) {
        if (count >= expected) {
            snprintf(err_buf, sizeof(err_buf), "too many columns (expected %d)", expected);
            *err = err_buf;
            return 0;
        }
        fields[count++] = p;
        char *sep = strchr(p, delim);
        if (sep == NULL) {
            break;
        }
        *sep = '\0';
        p = sep + 1;
    }

    if (count < expected) {
        snprintf(err_buf, sizeof(err_buf), "too few columns (expected %d)", expected);
        *err = err_buf;
        return 0;
    }
    return 1;
}

/* Append a validated InventoryRow into a bounded InventoryStore with overflow checks. */
static int append_row(InventoryStore *store, const InventoryRow *row, const char **err) {
    if (store->count >= MAX_RECORDS) {
        *err = "record count exceeds MAX_RECORDS bound (1024)";
        return 0;
    }
    if (find_item_index(store, row->item_id) >= 0) {
        *err = "duplicate item_id is not allowed";
        return 0;
    }
    if (!safe_add_ll(store->raw_total_cents, row->line_total_cents, &store->raw_total_cents) ||
        !safe_add_ll(store->raw_units, row->quantity, &store->raw_units)) {
        *err = "running raw total overflow";
        return 0;
    }
    if (row->over_stock) {
        if (!safe_add_ll(store->held_back_cents, row->line_total_cents, &store->held_back_cents)) {
            *err = "running held-back total overflow";
            return 0;
        }
        store->over_stock_rows++;
    } else {
        if (!safe_add_ll(store->billable_cents, row->line_total_cents, &store->billable_cents) ||
            !safe_add_ll(store->billable_units, row->quantity, &store->billable_units)) {
            *err = "running billable total overflow";
            return 0;
        }
        store->ok_rows++;
    }
    store->rows[store->count++] = *row;
    return 1;
}

static int build_row_from_csv(char *fields[EXPECTED_FIELDS], InventoryRow *row, const char **err) {
    memset(row, 0, sizeof(*row));
    for (int i = 0; i < EXPECTED_FIELDS; i++) {
        fields[i] = trim(fields[i]);
    }
    if (!copy_bounded_text(row->item_id, sizeof(row->item_id), fields[0], "item_id", 1, err)) {
        return 0;
    }
    if (!copy_bounded_text(row->name, sizeof(row->name), fields[1], "name", 1, err)) {
        return 0;
    }
    if (!parse_strict_ll(fields[2], &row->quantity, 0, err)) {
        return 0;
    }
    if (!parse_strict_ll(fields[3], &row->unit_price_cents, 1, err)) {
        return 0;
    }
    if (!parse_strict_ll(fields[4], &row->stock, 1, err)) {
        return 0;
    }
    if (row->unit_price_cents > 0 && row->quantity > LLONG_MAX / row->unit_price_cents) {
        *err = "line total integer overflow";
        return 0;
    }
    row->line_total_cents = row->quantity * row->unit_price_cents;
    row->over_stock = (row->quantity > row->stock);
    return 1;
}

/* Load inventory rows from CSV into a bounded InventoryStore. */
static int load_csv_store(const char *path, InventoryStore *store, int *out_rejected) {
    init_store(store);
    *out_rejected = 0;

    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "ERROR: Cannot open CSV file '%s': %s\n", path, strerror(errno));
        return 1;
    }

    char line[MAX_LINE_LEN];
    int line_no = 0;

    if (fgets(line, sizeof(line), fp) == NULL) {
        if (ferror(fp)) {
            fprintf(stderr, "ERROR: Read failure on '%s': %s\n", path, strerror(errno));
        } else {
            fprintf(stderr, "ERROR: Input CSV file '%s' is empty (0 bytes).\n", path);
        }
        fclose(fp);
        return 1;
    }
    line_no++;

    int has_nl = strip_eol(line);
    if (!has_nl && !feof(fp)) {
        fprintf(stderr, "ERROR: CSV line %d exceeds bounded buffer (%d chars).\n",
                line_no, MAX_LINE_LEN - 1);
        fclose(fp);
        return 2;
    }

    char *hdr = trim(line);
    if ((unsigned char)hdr[0] == 0xEF &&
        (unsigned char)hdr[1] == 0xBB &&
        (unsigned char)hdr[2] == 0xBF) {
        hdr += 3;
    }
    if (hdr[0] == '\0') {
        fprintf(stderr, "ERROR: Input CSV file '%s' starts with a blank header line.\n", path);
        fclose(fp);
        return 1;
    }
    if (strcmp(hdr, CSV_HEADER) != 0) {
        fprintf(stderr, "ERROR: Unexpected CSV header on line 1.\n");
        fprintf(stderr, "  Expected: %s\n", CSV_HEADER);
        fprintf(stderr, "  Found:    %s\n", hdr);
        fclose(fp);
        return 1;
    }

    int data_rows = 0;
    int rejected = 0;
    int bounds_hit = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        line_no++;
        has_nl = strip_eol(line);
        if (!has_nl && !feof(fp)) {
            fprintf(stderr, "ROW ERROR [line %d]: Line exceeds bounded buffer (%d chars).\n",
                    line_no, MAX_LINE_LEN - 1);
            discard_rest_of_line(fp);
            rejected++;
            data_rows++;
            bounds_hit = 1;
            continue;
        }

        char *clean = trim(line);
        if (clean[0] == '\0') {
            continue;
        }

        data_rows++;
        char *fields[EXPECTED_FIELDS];
        const char *err = NULL;
        if (!split_exact_delim(clean, ',', fields, EXPECTED_FIELDS, &err)) {
            fprintf(stderr, "ROW ERROR [line %d]: %s.\n", line_no, err);
            rejected++;
            continue;
        }

        InventoryRow row;
        if (!build_row_from_csv(fields, &row, &err)) {
            const char *id_hint = (fields[0] != NULL && fields[0][0] != '\0') ? fields[0] : "<missing-id>";
            fprintf(stderr, "ROW ERROR [line %d] (%s): %s.\n", line_no, id_hint, err);
            rejected++;
            continue;
        }

        if (!append_row(store, &row, &err)) {
            fprintf(stderr, "ROW ERROR [line %d] (%s): %s.\n", line_no, row.item_id, err);
            rejected++;
            bounds_hit = 1;
            continue;
        }
    }

    if (ferror(fp)) {
        fprintf(stderr, "ERROR: Read error while processing CSV '%s'.\n", path);
        fclose(fp);
        return 1;
    }
    if (fclose(fp) != 0) {
        fprintf(stderr, "ERROR: Failed to close CSV '%s': %s\n", path, strerror(errno));
        return 1;
    }

    if (data_rows == 0) {
        fprintf(stderr, "ERROR: Input CSV file '%s' has a header but 0 data rows.\n", path);
        return 1;
    }

    *out_rejected = rejected;
    if (rejected > 0 || bounds_hit) {
        return 2;
    }
    return 0;
}

/* Safely replace dest_path with tmp_path using backup fallback (pure ISO C11). */
static int safe_replace_file(const char *tmp_path, const char *dest_path) {
    if (rename(tmp_path, dest_path) == 0) {
        return 1;
    }

    char bak_path[PATH_CAP];
    int n = snprintf(bak_path, sizeof(bak_path), "%s.bak", dest_path);
    if (n < 0 || (size_t)n >= sizeof(bak_path)) {
        fprintf(stderr, "ERROR: Backup path exceeds bounded PATH_CAP (%d).\n", PATH_CAP - 1);
        return 0;
    }

    remove(bak_path);

    int moved_old = 0;
    if (rename(dest_path, bak_path) == 0) {
        moved_old = 1;
    } else if (errno != ENOENT) {
        fprintf(stderr, "ERROR: Cannot move existing store '%s' to backup: %s\n",
                dest_path, strerror(errno));
        return 0;
    }

    if (rename(tmp_path, dest_path) != 0) {
        fprintf(stderr, "ERROR: Cannot install new store '%s': %s\n",
                dest_path, strerror(errno));
        if (moved_old && rename(bak_path, dest_path) != 0) {
            fprintf(stderr, "ERROR: Failed to restore backup '%s': %s\n",
                    bak_path, strerror(errno));
        }
        return 0;
    }

    if (moved_old && remove(bak_path) != 0) {
        fprintf(stderr, "WARNING: Could not remove temporary backup '%s': %s\n",
                bak_path, strerror(errno));
    }
    return 1;
}

/* Save InventoryStore to snapshot file via checked temp-file write + safe replace. */
static int save_store_file(const char *dest_path, const InventoryStore *store) {
    char tmp_path[PATH_CAP];
    int pn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dest_path);
    if (pn < 0 || (size_t)pn >= sizeof(tmp_path)) {
        fprintf(stderr, "ERROR: Temp path for '%s' exceeds PATH_CAP (%d).\n",
                dest_path, PATH_CAP - 1);
        return 1;
    }

    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        fprintf(stderr, "ERROR: Cannot open temp store '%s' for writing: %s\n",
                tmp_path, strerror(errno));
        return 1;
    }

    char line[MAX_LINE_LEN];
    int n = snprintf(line, sizeof(line), "%s\n", STORE_MAGIC);
    if (n < 0 || (size_t)n >= sizeof(line) || fputs(line, fp) == EOF) {
        fprintf(stderr, "ERROR: Failed writing snapshot header to '%s'.\n", tmp_path);
        fclose(fp);
        remove(tmp_path);
        return 1;
    }

    for (size_t i = 0; i < store->count; i++) {
        const InventoryRow *r = &store->rows[i];
        n = snprintf(line, sizeof(line), "%s|%s|%lld|%lld|%lld|%lld|%d\n",
                     r->item_id,
                     r->name,
                     r->quantity,
                     r->unit_price_cents,
                     r->stock,
                     r->line_total_cents,
                     r->over_stock ? 1 : 0);
        if (n < 0 || (size_t)n >= sizeof(line)) {
            fprintf(stderr, "ERROR: Serialized record %lu exceeds bounded buffer (%d bytes).\n",
                    (unsigned long)(i + 1), MAX_LINE_LEN - 1);
            fclose(fp);
            remove(tmp_path);
            return 2;
        }
        if (fputs(line, fp) == EOF) {
            fprintf(stderr, "ERROR: Write failed on record %lu in '%s'.\n",
                    (unsigned long)(i + 1), tmp_path);
            fclose(fp);
            remove(tmp_path);
            return 1;
        }
    }

    n = snprintf(line, sizeof(line), "END|%lu|%lld|%lld|%lld\n",
                 (unsigned long)store->count,
                 store->billable_cents,
                 store->held_back_cents,
                 store->raw_total_cents);
    if (n < 0 || (size_t)n >= sizeof(line) || fputs(line, fp) == EOF) {
        fprintf(stderr, "ERROR: Failed writing integrity footer to '%s'.\n", tmp_path);
        fclose(fp);
        remove(tmp_path);
        return 1;
    }

    if (fflush(fp) != 0) {
        fprintf(stderr, "ERROR: fflush failed on '%s': %s\n", tmp_path, strerror(errno));
        fclose(fp);
        remove(tmp_path);
        return 1;
    }
    if (ferror(fp)) {
        fprintf(stderr, "ERROR: Stream error flagged on '%s'.\n", tmp_path);
        fclose(fp);
        remove(tmp_path);
        return 1;
    }
    if (fclose(fp) != 0) {
        fprintf(stderr, "ERROR: fclose failed on '%s': %s\n", tmp_path, strerror(errno));
        remove(tmp_path);
        return 1;
    }

    if (!safe_replace_file(tmp_path, dest_path)) {
        remove(tmp_path);
        return 1;
    }
    return 0;
}

/* Reload snapshot file with bounded buffers and verify header, rows, and END footer. */
static int load_store_file(const char *path, InventoryStore *store) {
    init_store(store);

    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "ERROR: Cannot open store file '%s': %s\n", path, strerror(errno));
        return 1;
    }

    char line[MAX_LINE_LEN];
    int line_no = 0;

    if (fgets(line, sizeof(line), fp) == NULL) {
        if (ferror(fp)) {
            fprintf(stderr, "ERROR: Read error on store header '%s'.\n", path);
        } else {
            fprintf(stderr, "ERROR: Store file '%s' is empty (0 bytes).\n", path);
        }
        fclose(fp);
        return 1;
    }
    line_no++;

    int has_nl = strip_eol(line);
    if (!has_nl && !feof(fp)) {
        fprintf(stderr, "ERROR: Store header line exceeds bounded buffer (%d chars).\n",
                MAX_LINE_LEN - 1);
        fclose(fp);
        return 1;
    }
    if (strcmp(line, STORE_MAGIC) != 0) {
        fprintf(stderr, "ERROR: Invalid store magic header in '%s'.\n", path);
        fprintf(stderr, "  Expected: %s\n", STORE_MAGIC);
        fprintf(stderr, "  Found:    %s\n", line);
        fclose(fp);
        return 1;
    }

    int saw_footer = 0;
    long long f_count = 0, f_billable = 0, f_held = 0, f_raw = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        line_no++;
        has_nl = strip_eol(line);
        if (!has_nl && !feof(fp)) {
            fprintf(stderr, "ERROR: Store line %d exceeds bounded buffer (%d chars).\n",
                    line_no, MAX_LINE_LEN - 1);
            fclose(fp);
            return 1;
        }
        if (line[0] == '\0') {
            fprintf(stderr, "ERROR: Unexpected blank line at line %d in store '%s'.\n",
                    line_no, path);
            fclose(fp);
            return 1;
        }
        if (saw_footer) {
            fprintf(stderr, "ERROR: Unexpected trailing data after END footer at line %d.\n",
                    line_no);
            fclose(fp);
            return 1;
        }

        if (strncmp(line, "END|", 4) == 0) {
            char *ff[FOOTER_FIELDS];
            const char *err = NULL;
            if (!split_exact_delim(line, '|', ff, FOOTER_FIELDS, &err)) {
                fprintf(stderr, "ERROR: Corrupt END footer at line %d: %s.\n", line_no, err);
                fclose(fp);
                return 1;
            }
            if (!parse_strict_ll(ff[1], &f_count, 1, &err) ||
                !parse_strict_ll(ff[2], &f_billable, 1, &err) ||
                !parse_strict_ll(ff[3], &f_held, 1, &err) ||
                !parse_strict_ll(ff[4], &f_raw, 1, &err)) {
                fprintf(stderr, "ERROR: Invalid numeric field in END footer at line %d: %s.\n",
                        line_no, err);
                fclose(fp);
                return 1;
            }
            saw_footer = 1;
            continue;
        }

        char *fields[STORE_FIELDS];
        const char *err = NULL;
        if (!split_exact_delim(line, '|', fields, STORE_FIELDS, &err)) {
            fprintf(stderr, "ERROR: Corrupt store record at line %d: %s.\n", line_no, err);
            fclose(fp);
            return 1;
        }

        InventoryRow row;
        memset(&row, 0, sizeof(row));
        long long stored_line_total = 0;
        long long stored_flag = 0;

        if (!copy_bounded_text(row.item_id, sizeof(row.item_id), fields[0], "item_id", 1, &err) ||
            !copy_bounded_text(row.name, sizeof(row.name), fields[1], "name", 1, &err) ||
            !parse_strict_ll(fields[2], &row.quantity, 0, &err) ||
            !parse_strict_ll(fields[3], &row.unit_price_cents, 1, &err) ||
            !parse_strict_ll(fields[4], &row.stock, 1, &err) ||
            !parse_strict_ll(fields[5], &stored_line_total, 1, &err) ||
            !parse_strict_ll(fields[6], &stored_flag, 1, &err)) {
            fprintf(stderr, "ERROR: Invalid store record field at line %d: %s.\n", line_no, err);
            fclose(fp);
            return 1;
        }

        if (stored_flag != 0 && stored_flag != 1) {
            fprintf(stderr, "ERROR: Invalid over_stock flag '%lld' at line %d.\n", stored_flag, line_no);
            fclose(fp);
            return 1;
        }
        if (row.unit_price_cents > 0 && row.quantity > LLONG_MAX / row.unit_price_cents) {
            fprintf(stderr, "ERROR: Line total overflow in store record at line %d.\n", line_no);
            fclose(fp);
            return 1;
        }

        row.line_total_cents = row.quantity * row.unit_price_cents;
        row.over_stock = (row.quantity > row.stock);

        if (row.line_total_cents != stored_line_total || row.over_stock != (int)stored_flag) {
            fprintf(stderr, "ERROR: Record integrity mismatch at line %d (%s).\n",
                    line_no, row.item_id);
            fclose(fp);
            return 1;
        }

        if (!append_row(store, &row, &err)) {
            fprintf(stderr, "ERROR: Store bounds/overflow violation at line %d (%s): %s.\n",
                    line_no, row.item_id, err);
            fclose(fp);
            return 1;
        }
    }

    if (ferror(fp)) {
        fprintf(stderr, "ERROR: Read error while loading store '%s'.\n", path);
        fclose(fp);
        return 1;
    }
    if (fclose(fp) != 0) {
        fprintf(stderr, "ERROR: Failed to close store '%s': %s\n", path, strerror(errno));
        return 1;
    }

    if (!saw_footer) {
        fprintf(stderr, "ERROR: Truncated store file '%s' (missing END integrity footer).\n", path);
        return 1;
    }
    if (f_count != (long long)store->count ||
        f_billable != store->billable_cents ||
        f_held != store->held_back_cents ||
        f_raw != store->raw_total_cents) {
        fprintf(stderr, "ERROR: Store integrity check FAILED for '%s'.\n", path);
        fprintf(stderr, "  Footer expected: count=%lld billable=%lld held=%lld raw=%lld\n",
                f_count, f_billable, f_held, f_raw);
        fprintf(stderr, "  Actual reloaded: count=%lu billable=%lld held=%lld raw=%lld\n",
                (unsigned long)store->count, store->billable_cents,
                store->held_back_cents, store->raw_total_cents);
        return 1;
    }
    return 0;
}

static void print_store_report(const char *source_label, const InventoryStore *store) {
    printf("\n=============================================================================\n");
    printf("INVENTORY BILLING CLI - TASK 03 MENU REPORT (INTEGER CENTS)\n");
    printf("Source: %s\n", source_label);
    printf("Bounds: MAX_RECORDS=%d, ITEM_ID_CAP=%d, NAME_CAP=%d, MAX_LINE_LEN=%d\n",
           MAX_RECORDS, ITEM_ID_CAP, NAME_CAP, MAX_LINE_LEN);
    printf("Note:   unit_price is integer cents (100 cents = 1.00 unit); no currency symbol.\n");
    printf("=============================================================================\n\n");
    printf("%-10s | %-12s | %4s | %10s | %5s | %10s | %-10s\n",
           "ITEM_ID", "NAME", "QTY", "UNIT_CENTS", "STOCK", "LINE_CENTS", "STATUS");
    printf("-----------+--------------+------+------------+-------+------------+-----------\n");

    for (size_t i = 0; i < store->count; i++) {
        const InventoryRow *r = &store->rows[i];
        printf("%-10s | %-12s | %4lld | %10lld | %5lld | %10lld | %-10s\n",
               r->item_id, r->name, r->quantity, r->unit_price_cents,
               r->stock, r->line_total_cents, r->over_stock ? "OVER_STOCK" : "OK");
    }

    char bill_str[32], held_str[32], raw_str[32];
    if (!format_cents(store->billable_cents, bill_str, sizeof(bill_str)) ||
        !format_cents(store->held_back_cents, held_str, sizeof(held_str)) ||
        !format_cents(store->raw_total_cents, raw_str, sizeof(raw_str))) {
        fprintf(stderr, "ERROR: Failed formatting cent totals.\n");
        return;
    }

    printf("\n-----------------------------------------------------------------------------\n");
    printf("SUMMARY\n");
    printf("  Records loaded        : %lu\n", (unsigned long)store->count);
    printf("  Billable rows (OK)    : %lu (units: %lld)\n",
           (unsigned long)store->ok_rows, store->billable_units);
    printf("  Over-stock rows       : %lu (quantity > stock, held back from billing)\n",
           (unsigned long)store->over_stock_rows);
    printf("  Billable subtotal     : %lld cents (%s units)\n", store->billable_cents, bill_str);
    printf("  Held-back (over-stock): %lld cents (%s units)\n", store->held_back_cents, held_str);
    printf("  Raw all-valid total   : %lld cents (%s units, units qty: %lld)\n",
           store->raw_total_cents, raw_str, store->raw_units);
    printf("-----------------------------------------------------------------------------\n");

    if (store->over_stock_rows > 0) {
        printf("NOTE: %lu row(s) exceeded available stock and were excluded from the\n",
               (unsigned long)store->over_stock_rows);
        printf("      billable subtotal. Review those rows before finalizing an invoice.\n");
    }
}

/* Interactive prompt helpers. Return 1 = valid, 0 = rejected (return to menu), -1 = EOF. */
static int prompt_text(const char *prompt, char *dst, size_t dst_cap,
                       const char *field_name, int reject_delims) {
    char buf[MAX_LINE_LEN];
    char *clean = NULL;
    printf("%s", prompt);
    fflush(stdout);

    int rs = read_stdin_line(buf, sizeof(buf), &clean);
    if (rs < 0) {
        return -1;
    }
    if (rs == 0) {
        fprintf(stderr, "INPUT REJECTED (%s): line exceeds max length (%d chars). No changes made.\n",
                field_name, MAX_LINE_LEN - 1);
        return 0;
    }
    const char *err = NULL;
    if (!copy_bounded_text(dst, dst_cap, clean, field_name, reject_delims, &err)) {
        fprintf(stderr, "INPUT REJECTED (%s): '%s' - %s. No changes made.\n",
                field_name, clean, err);
        return 0;
    }
    return 1;
}

static int prompt_number(const char *prompt, const char *field_name,
                         int allow_zero, long long *out_val) {
    char buf[MAX_LINE_LEN];
    char *clean = NULL;
    printf("%s", prompt);
    fflush(stdout);

    int rs = read_stdin_line(buf, sizeof(buf), &clean);
    if (rs < 0) {
        return -1;
    }
    if (rs == 0) {
        fprintf(stderr, "INPUT REJECTED (%s): line exceeds max length (%d chars). No changes made.\n",
                field_name, MAX_LINE_LEN - 1);
        return 0;
    }
    const char *err = NULL;
    if (!parse_strict_ll(clean, out_val, allow_zero, &err)) {
        fprintf(stderr, "INPUT REJECTED (%s): '%s' - %s. No changes made.\n",
                field_name, clean, err);
        return 0;
    }
    return 1;
}

static int prompt_path_with_default(const char *prompt, const char *default_path,
                                    char *dst, size_t dst_cap) {
    char buf[MAX_LINE_LEN];
    char *clean = NULL;
    printf("%s", prompt);
    fflush(stdout);

    int rs = read_stdin_line(buf, sizeof(buf), &clean);
    if (rs < 0) {
        return -1;
    }
    if (rs == 0) {
        fprintf(stderr, "INPUT REJECTED (path): line exceeds max length (%d chars).\n",
                MAX_LINE_LEN - 1);
        return 0;
    }
    const char *chosen = (clean[0] == '\0') ? default_path : clean;
    const char *err = NULL;
    if (!copy_bounded_text(dst, dst_cap, chosen, "path", 0, &err)) {
        fprintf(stderr, "INPUT REJECTED (path): %s.\n", err);
        return 0;
    }
    return 1;
}

static int action_add_record(InventoryStore *store) {
    if (store->count >= MAX_RECORDS) {
        fprintf(stderr, "ADD REJECTED: store is full (MAX_RECORDS=%d).\n", MAX_RECORDS);
        return 1;
    }

    InventoryRow row;
    memset(&row, 0, sizeof(row));

    int r = prompt_text("Enter item_id (e.g. ITEM-0025): ",
                        row.item_id, sizeof(row.item_id), "item_id", 1);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }
    if (find_item_index(store, row.item_id) >= 0) {
        fprintf(stderr, "ADD REJECTED: item_id '%s' already exists. No changes made.\n",
                row.item_id);
        return 1;
    }

    r = prompt_text("Enter item name: ", row.name, sizeof(row.name), "name", 1);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }
    r = prompt_number("Enter quantity (whole number >= 1): ", "quantity", 0, &row.quantity);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }
    r = prompt_number("Enter unit_price in cents (whole number >= 0): ",
                      "unit_price", 1, &row.unit_price_cents);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }
    r = prompt_number("Enter stock (whole number >= 0): ", "stock", 1, &row.stock);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }

    if (row.unit_price_cents > 0 && row.quantity > LLONG_MAX / row.unit_price_cents) {
        fprintf(stderr, "ADD REJECTED (%s): line total integer overflow. No changes made.\n",
                row.item_id);
        return 1;
    }
    row.line_total_cents = row.quantity * row.unit_price_cents;
    row.over_stock = (row.quantity > row.stock);

    static InventoryStore candidate;
    candidate = *store;
    const char *err = NULL;
    if (!append_row(&candidate, &row, &err)) {
        fprintf(stderr, "ADD REJECTED (%s): %s. No changes made.\n", row.item_id, err);
        return 1;
    }
    *store = candidate;

    printf("ADDED: %s | %s | qty=%lld | unit_cents=%lld | stock=%lld | line_cents=%lld | %s\n",
           row.item_id, row.name, row.quantity, row.unit_price_cents,
           row.stock, row.line_total_cents, row.over_stock ? "OVER_STOCK" : "OK");
    if (row.over_stock) {
        printf("NOTE: Quantity exceeds stock; item is flagged OVER_STOCK (excluded from billable subtotal).\n");
    }
    return 1;
}

static int action_update_quantity(InventoryStore *store) {
    if (store->count == 0) {
        fprintf(stderr, "UPDATE REJECTED: no records loaded.\n");
        return 1;
    }

    char item_id[ITEM_ID_CAP];
    int r = prompt_text("Enter item_id to update (e.g. ITEM-0001): ",
                        item_id, sizeof(item_id), "item_id", 1);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }

    int idx = find_item_index(store, item_id);
    if (idx < 0) {
        fprintf(stderr, "UPDATE REJECTED: item_id '%s' not found. No changes made.\n", item_id);
        return 1;
    }

    const InventoryRow *cur = &store->rows[idx];
    printf("Current: %s | %s | qty=%lld | unit_cents=%lld | stock=%lld | status=%s\n",
           cur->item_id, cur->name, cur->quantity, cur->unit_price_cents,
           cur->stock, cur->over_stock ? "OVER_STOCK" : "OK");

    long long new_qty = 0;
    r = prompt_number("Enter new quantity (whole number >= 1): ", "quantity", 0, &new_qty);
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }

    static InventoryStore candidate;
    candidate = *store;
    candidate.rows[idx].quantity = new_qty;

    const char *err = NULL;
    if (!recompute_totals(&candidate, &err)) {
        fprintf(stderr, "UPDATE REJECTED (%s): %s. No changes made.\n", item_id, err);
        return 1;
    }

    long long old_qty = store->rows[idx].quantity;
    *store = candidate;

    const InventoryRow *upd = &store->rows[idx];
    printf("UPDATED: %s qty %lld -> %lld | line_cents=%lld | status=%s\n",
           upd->item_id, old_qty, upd->quantity, upd->line_total_cents,
           upd->over_stock ? "OVER_STOCK" : "OK");
    if (upd->over_stock) {
        printf("NOTE: Quantity exceeds stock (%lld > %lld); flagged OVER_STOCK.\n",
               upd->quantity, upd->stock);
    }
    return 1;
}

static int action_save_snapshot(const InventoryStore *store, char *store_path, size_t path_cap) {
    char target[PATH_CAP];
    char prompt[PATH_CAP + 48];
    snprintf(prompt, sizeof(prompt), "Snapshot path [Enter for '%s']: ", store_path);
    int r = prompt_path_with_default(prompt, store_path, target, sizeof(target));
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }

    int rc = save_store_file(target, store);
    if (rc != 0) {
        fprintf(stderr, "SAVE FAILED: snapshot '%s' was not updated.\n", target);
        return 1;
    }
    snprintf(store_path, path_cap, "%s", target);
    printf("SAVED: %lu records written to '%s' (SWYNEX_INV_V1 + END footer).\n",
           (unsigned long)store->count, store_path);
    return 1;
}

static int action_reload_snapshot(InventoryStore *store, char *source_label, size_t src_cap,
                                  char *store_path, size_t path_cap) {
    char target[PATH_CAP];
    char prompt[PATH_CAP + 48];
    snprintf(prompt, sizeof(prompt), "Snapshot path to load [Enter for '%s']: ", store_path);
    int r = prompt_path_with_default(prompt, store_path, target, sizeof(target));
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }

    static InventoryStore temp_store;
    int rc = load_store_file(target, &temp_store);
    if (rc != 0) {
        fprintf(stderr, "RELOAD FAILED: current in-memory records were kept unchanged.\n");
        return 1;
    }

    *store = temp_store;
    snprintf(store_path, path_cap, "%s", target);
    snprintf(source_label, src_cap, "%s", target);
    printf("RELOADED: %lu records from '%s' (integrity check PASS).\n",
           (unsigned long)store->count, target);
    return 1;
}

static int action_load_csv(InventoryStore *store, char *source_label, size_t src_cap) {
    char target[PATH_CAP];
    int r = prompt_path_with_default("CSV path to load [Enter for 'practice-data.csv']: ",
                                     DEFAULT_CSV, target, sizeof(target));
    if (r <= 0) {
        return (r < 0) ? -1 : 1;
    }

    static InventoryStore temp_store;
    int rejected = 0;
    int rc = load_csv_store(target, &temp_store, &rejected);
    if (rc != 0) {
        if (rejected > 0) {
            fprintf(stderr, "CSV LOAD ABORTED: %d row(s) rejected. Current records kept unchanged.\n",
                    rejected);
        } else {
            fprintf(stderr, "CSV LOAD FAILED: current in-memory records were kept unchanged.\n");
        }
        return 1;
    }

    *store = temp_store;
    snprintf(source_label, src_cap, "%s", target);
    printf("LOADED CSV: %lu records from '%s' (0 rejected).\n",
           (unsigned long)store->count, target);
    return 1;
}

static void print_menu(const InventoryStore *store, const char *source_label,
                       const char *store_path) {
    printf("\n=============================================================================\n");
    printf("INVENTORY BILLING CLI - TASK 03 MENU\n");
    printf("Records loaded: %lu | Source: %s | Store: %s\n",
           (unsigned long)store->count, source_label, store_path);
    printf("=============================================================================\n");
    printf("  1. Show inventory and invoice totals report\n");
    printf("  2. Add a new inventory record (strict quantity & field checks)\n");
    printf("  3. Update quantity of an existing item (strict quantity check)\n");
    printf("  4. Save records to snapshot file (checked I/O + END footer)\n");
    printf("  5. Reload records from snapshot file (verify integrity)\n");
    printf("  6. Load records from a CSV file\n");
    printf("  0. Exit\n");
    printf("Enter choice (0-6): ");
    fflush(stdout);
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  %s                  (loads practice-data.csv, opens menu)\n", prog);
    fprintf(stderr, "  %s <in.csv>         (loads custom CSV file, opens menu)\n", prog);
    fprintf(stderr, "  %s --store <file>   (loads snapshot file, opens menu)\n", prog);
}

int main(int argc, char *argv[]) {
    static InventoryStore store;
    char source_label[PATH_CAP];
    char store_path[PATH_CAP];
    snprintf(store_path, sizeof(store_path), "%s", DEFAULT_STORE);

    int rc = 0;
    if (argc == 1) {
        int rejected = 0;
        snprintf(source_label, sizeof(source_label), "%s", DEFAULT_CSV);
        rc = load_csv_store(DEFAULT_CSV, &store, &rejected);
        if (rc != 0) {
            return rc;
        }
    } else if (argc == 2 && strcmp(argv[1], "--help") != 0 && strcmp(argv[1], "-h") != 0) {
        int rejected = 0;
        snprintf(source_label, sizeof(source_label), "%s", argv[1]);
        rc = load_csv_store(argv[1], &store, &rejected);
        if (rc != 0) {
            return rc;
        }
    } else if (argc == 3 && strcmp(argv[1], "--store") == 0) {
        snprintf(source_label, sizeof(source_label), "%s", argv[2]);
        snprintf(store_path, sizeof(store_path), "%s", argv[2]);
        rc = load_store_file(argv[2], &store);
        if (rc != 0) {
            return rc;
        }
    } else {
        print_usage(argv[0]);
        return (argc == 2) ? 0 : 1;
    }

    char input_buf[MAX_LINE_LEN];
    char *choice_text = NULL;
    int running = 1;

    while (running) {
        print_menu(&store, source_label, store_path);

        int rs = read_stdin_line(input_buf, sizeof(input_buf), &choice_text);
        if (rs < 0) {
            printf("\nEOF reached. Exiting cleanly.\n");
            break;
        }
        if (rs == 0) {
            fprintf(stderr, "MENU ERROR: choice line exceeds max length (%d chars). Enter 0-6.\n",
                    MAX_LINE_LEN - 1);
            continue;
        }

        long long choice = -1;
        const char *err = NULL;
        if (!parse_strict_ll(choice_text, &choice, 1, &err) || choice < 0 || choice > 6) {
            fprintf(stderr, "MENU ERROR: invalid choice '%s'. Enter a whole number from 0 to 6.\n",
                    choice_text);
            continue;
        }

        int cont = 1;
        switch ((int)choice) {
            case 1:
                print_store_report(source_label, &store);
                break;
            case 2:
                cont = action_add_record(&store);
                break;
            case 3:
                cont = action_update_quantity(&store);
                break;
            case 4:
                cont = action_save_snapshot(&store, store_path, sizeof(store_path));
                break;
            case 5:
                cont = action_reload_snapshot(&store, source_label, sizeof(source_label),
                                              store_path, sizeof(store_path));
                break;
            case 6:
                cont = action_load_csv(&store, source_label, sizeof(source_label));
                break;
            case 0:
                printf("Exiting Inventory Billing CLI. Goodbye.\n");
                running = 0;
                break;
            default:
                fprintf(stderr, "MENU ERROR: invalid choice '%s'. Enter 0-6.\n", choice_text);
                break;
        }
        if (cont < 0) {
            printf("\nEOF reached during prompt. Exiting cleanly.\n");
            break;
        }
    }

    return 0;
}
