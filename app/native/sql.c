// The system's SQLite behind three calls: a statement goes over with its values, all its rows come back at once.
#include <sqlite3.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { sqlite3 *db; uint8_t *out; size_t len, cap; } Sql;

static int grow(Sql *s, size_t more) {
    if (s->len + more <= s->cap) return 1;
    size_t cap = s->cap ? s->cap : 4096;
    while (cap < s->len + more) cap *= 2;
    uint8_t *to = realloc(s->out, cap);
    if (!to) return 0;
    s->out = to;
    s->cap = cap;
    return 1;
}

static int put(Sql *s, const void *from, size_t n) {
    if (!grow(s, n)) return 0;
    if (n) memcpy(s->out + s->len, from, n);
    s->len += n;
    return 1;
}

static int put_num(Sql *s, uint8_t tag, int64_t n) { return put(s, &tag, 1) && put(s, &n, 8); }

static int64_t complain(Sql *s, const char *why) {
    s->len = 0;
    put(s, why, strlen(why));
    return -(int64_t)s->len - 1;
}

int64_t sg_sql_open(const uint8_t *path, size_t len) {
    char file[4096];
    if (len >= sizeof file) return 0;
    memcpy(file, path, len);
    file[len] = 0;
    Sql *s = calloc(1, sizeof *s);
    if (!s) return 0;
    if (sqlite3_open_v2(file, &s->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        sqlite3_close(s->db);
        free(s);
        return 0;
    }
    sqlite3_busy_timeout(s->db, 5000);
    return (int64_t)(intptr_t)s;
}

// `spec` is the SQL, a NUL, and then the values: 'i' with eight bytes, or 't' with eight bytes of length and the text.
// The rows wait in the handle for sg_sql_take: 'r' for each row, then 'i', 't' or 'n' for each of its cells.
// Gives the size of the rows, or minus the size of an error message, less one.
int64_t sg_sql_run(int64_t handle, const uint8_t *spec, size_t len) {
    Sql *s = (Sql *)(intptr_t)handle;
    s->len = 0;
    const char *sql = (const char *)spec;
    const uint8_t *end = spec + len, *at = memchr(spec, 0, len);
    if (!at) return complain(s, "no end of the statement");
    at++;
    while (*sql) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(s->db, sql, -1, &st, &sql) != SQLITE_OK) return complain(s, sqlite3_errmsg(s->db));
        if (!st) continue;
        int want = sqlite3_bind_parameter_count(st);
        for (int i = 1; i <= want && end - at >= 9; i++) {
            uint8_t tag = *at++;
            int64_t n;
            memcpy(&n, at, 8);
            at += 8;
            if (tag == 'i') { sqlite3_bind_int64(st, i, n); continue; }
            if (n < 0 || n > end - at) break;
            sqlite3_bind_text64(st, i, (const char *)at, (sqlite3_uint64)n, SQLITE_STATIC, SQLITE_UTF8);
            at += n;
        }
        int rc, ok = 1;
        while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
            ok = put(s, "r", 1);
            for (int c = 0, n = sqlite3_column_count(st); ok && c < n; c++) {
                int type = sqlite3_column_type(st, c);
                if (type == SQLITE_NULL) { ok = put(s, "n", 1); continue; }
                if (type == SQLITE_INTEGER) { ok = put_num(s, 'i', sqlite3_column_int64(st, c)); continue; }
                const void *text = sqlite3_column_text(st, c);
                int size = sqlite3_column_bytes(st, c);
                ok = put_num(s, 't', size) && put(s, text, (size_t)size);
            }
        }
        if (!ok) { sqlite3_finalize(st); return complain(s, "out of memory"); }
        if (rc != SQLITE_DONE) { int64_t r = complain(s, sqlite3_errmsg(s->db)); sqlite3_finalize(st); return r; }
        sqlite3_finalize(st);
    }
    return (int64_t)s->len;
}

int64_t sg_sql_take(int64_t handle, uint8_t *out, size_t len) {
    Sql *s = (Sql *)(intptr_t)handle;
    size_t n = len < s->len ? len : s->len;
    if (n) memcpy(out, s->out, n);
    // One long answer should not hold on to its memory for good.
    if (s->cap > 1u << 18) { free(s->out); s->out = NULL; s->cap = 0; }
    s->len = 0;
    return (int64_t)n;
}

int64_t sg_sql_id(int64_t handle) { return sqlite3_last_insert_rowid(((Sql *)(intptr_t)handle)->db); }

int64_t sg_sql_close(int64_t handle) {
    Sql *s = (Sql *)(intptr_t)handle;
    sqlite3_close(s->db);
    free(s->out);
    free(s);
    return 0;
}
