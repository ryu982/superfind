#include "updater.h"
#include "../res/resource.h"
#include <stdarg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <winver.h>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#define WM_APP_UPD_STATUS        (WM_APP + 62)
#define WM_APP_UPD_DONE          (WM_APP + 63)

#define IDC_UPD_PROGRESS         6101
#define IDC_UPD_STAGE_LBL        6102
#define IDC_UPD_SUB_LBL          6103
#define IDC_UPD_PCT_LBL          6104

typedef struct UpdaterJob {
    DWORD    parent_pid;
    bool     use_installer;
    bool     restart_after;
    bool     restart_in_tray;
    bool     show_progress;
    uint64_t expected_size;
    wchar_t  target_version[32];
    wchar_t  staged_path[MAX_PATH + 64];
    wchar_t  install_dir[MAX_PATH];
    wchar_t  target_exe[MAX_PATH];
    wchar_t  relaunch_args[1024];
    wchar_t  helper_exe[MAX_PATH + 64];
    wchar_t  job_file[MAX_PATH + 64];
} UpdaterJob;

typedef struct RelaunchArgsFile {
    bool    relaunch_requested;
    bool    show_window;
    wchar_t raw_args[1024];
} RelaunchArgsFile;

/* =========================================================================
 * AppData Paths & Timestamped Diagnostic Logger
 * ========================================================================= */

static void get_appdata_file(const wchar_t *name, wchar_t *out, size_t cap) {
    wchar_t dir[MAX_PATH] = {0};
    sw_get_appdata_dir(dir, SW_ARRAY_LEN(dir));
    _snwprintf(out, cap, L"%s\\%s", dir, name);
    out[cap - 1] = L'\0';
}

void updater_log_w(const wchar_t *fmt, ...) {
    if (!fmt) return;
    wchar_t log_path[MAX_PATH + 32];
    get_appdata_file(L"updater.log", log_path, SW_ARRAY_LEN(log_path));

    /* Rotate log if larger than 256 KB */
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(log_path, GetFileExInfoStandard, &fad)) {
        uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
        if (sz > 256ULL * 1024ULL) {
            wchar_t bak[MAX_PATH + 40];
            _snwprintf(bak, SW_ARRAY_LEN(bak), L"%s.1", log_path);
            MoveFileExW(log_path, bak, MOVEFILE_REPLACE_EXISTING);
        }
    }

    wchar_t msg[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(msg, SW_ARRAY_LEN(msg), fmt, ap);
    va_end(ap);
    msg[SW_ARRAY_LEN(msg) - 1] = L'\0';

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line_w[1200];
    _snwprintf(line_w, SW_ARRAY_LEN(line_w), L"[%04u-%02u-%02u %02u:%02u:%02u.%03u][PID:%lu] %s\r\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               GetCurrentProcessId(), msg);
    line_w[SW_ARRAY_LEN(line_w) - 1] = L'\0';

    char line_u8[2400];
    int n = WideCharToMultiByte(CP_UTF8, 0, line_w, -1, line_u8, (int)sizeof(line_u8), NULL, NULL);
    if (n <= 1) return;

    HANDLE h = CreateFileW(log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, line_u8, (DWORD)(n - 1), &written, NULL);
        CloseHandle(h);
    }
}

/* =========================================================================
 * UTF-8 Atomic JSON Read/Write Helpers (Handles Spaces, Backslashes, Korean)
 * ========================================================================= */

static void json_write_escaped_w(FILE *fp, const wchar_t *ws) {
    fputc('"', fp);
    if (ws && ws[0]) {
        int needed = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
        if (needed > 1) {
            char *u8 = (char *)malloc((size_t)needed);
            if (u8) {
                WideCharToMultiByte(CP_UTF8, 0, ws, -1, u8, needed, NULL, NULL);
                for (const char *p = u8; *p; p++) {
                    unsigned char c = (unsigned char)*p;
                    if (c == '\\')      fputs("\\\\", fp);
                    else if (c == '"')  fputs("\\\"", fp);
                    else if (c == '\r') fputs("\\r", fp);
                    else if (c == '\n') fputs("\\n", fp);
                    else if (c == '\t') fputs("\\t", fp);
                    else if (c >= 0x20) fputc(c, fp);
                }
                free(u8);
            }
        }
    }
    fputc('"', fp);
}

static char *read_entire_file_u8(const wchar_t *path) {
    FILE *fp = _wfopen(path, L"rb");
    if (!fp) return NULL;
    _fseeki64(fp, 0, SEEK_END);
    __int64 sz = _ftelli64(fp);
    if (sz <= 0 || sz > 1024 * 1024) {
        fclose(fp);
        return NULL;
    }
    _fseeki64(fp, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = '\0';
    return buf;
}

static bool write_atomic_commit(const wchar_t *tmp_path, const wchar_t *dst_path) {
    if (MoveFileExW(tmp_path, dst_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    DeleteFileW(tmp_path);
    return false;
}

static bool json_parse_flat_object(
    const char *json,
    void (*on_kv)(const char *key, const char *val_raw, bool is_str, const char *str_u8, void *ctx),
    void *ctx
) {
    if (!json) return false;
    const char *p = updater_json_skip_ws(json);
    if (*p != '{') return false;
    p++;

    while (*p) {
        p = updater_json_skip_ws(p);
        if (*p == '}') return true;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key[64] = {0};
        p = updater_json_parse_string_u8(p, key, sizeof(key));
        if (!p) break;
        p = updater_json_skip_ws(p);
        if (*p != ':') break;
        p = updater_json_skip_ws(p + 1);

        if (*p == '"') {
            char val_u8[2048] = {0};
            const char *next = updater_json_parse_string_u8(p, val_u8, sizeof(val_u8));
            if (!next) break;
            on_kv(key, p, true, val_u8, ctx);
            p = next;
        } else {
            const char *val_start = p;
            p = updater_json_skip_value(p);
            on_kv(key, val_start, false, NULL, ctx);
        }
    }
    return false;
}

/* =========================================================================
 * Real PE Version Inspection via Windows version.dll (VS_FIXEDFILEINFO)
 * ========================================================================= */

bool updater_read_pe_version(const wchar_t *exe_path, wchar_t *out_ver, size_t cap) {
    if (!exe_path || !exe_path[0] || !out_ver || cap < 16) return false;
    out_ver[0] = L'\0';

    DWORD handle = 0;
    DWORD info_sz = GetFileVersionInfoSizeW(exe_path, &handle);
    if (info_sz == 0) return false;

    void *buf = malloc(info_sz);
    if (!buf) return false;

    bool ok = false;
    if (GetFileVersionInfoW(exe_path, 0, info_sz, buf)) {
        VS_FIXEDFILEINFO *ffi = NULL;
        UINT ffi_len = 0;
        if (VerQueryValueW(buf, L"\\", (LPVOID *)&ffi, &ffi_len) && ffi && ffi_len >= sizeof(VS_FIXEDFILEINFO)) {
            DWORD ms = ffi->dwProductVersionMS ? ffi->dwProductVersionMS : ffi->dwFileVersionMS;
            DWORD ls = ffi->dwProductVersionMS ? ffi->dwProductVersionLS : ffi->dwFileVersionLS;
            _snwprintf(out_ver, cap, L"%u.%u.%u",
                       (unsigned)HIWORD(ms), (unsigned)LOWORD(ms), (unsigned)HIWORD(ls));
            out_ver[cap - 1] = L'\0';
            ok = true;
        }
    }
    free(buf);
    return ok;
}

static bool get_file_size_u64(const wchar_t *path, uint64_t *out_sz) {
    if (out_sz) *out_sz = 0;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) return false;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    if (out_sz) *out_sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    return true;
}

static bool verify_pe_mz(const wchar_t *path) {
    FILE *fp = _wfopen(path, L"rb");
    if (!fp) return false;
    BYTE hdr[2] = {0};
    bool ok = (fread(hdr, 1, 2, fp) == 2 && hdr[0] == 'M' && hdr[1] == 'Z');
    fclose(fp);
    return ok;
}

/* =========================================================================
 * Persistence: pending_update.json, relaunch_args.json, relaunch_session.json
 * ========================================================================= */

static void on_pending_kv(const char *key, const char *raw, bool is_str, const char *str_u8, void *ctx) {
    StagedUpdate *st = (StagedUpdate *)ctx;
    if (is_str && str_u8) {
        if (strcmp(key, "version") == 0)     sw_utf8_to_utf16(str_u8, -1, st->version,     SW_ARRAY_LEN(st->version));
        else if (strcmp(key, "staged_path") == 0) sw_utf8_to_utf16(str_u8, -1, st->file_path,   SW_ARRAY_LEN(st->file_path));
        else if (strcmp(key, "install_dir") == 0) sw_utf8_to_utf16(str_u8, -1, st->install_dir, SW_ARRAY_LEN(st->install_dir));
        else if (strcmp(key, "target_exe") == 0)  sw_utf8_to_utf16(str_u8, -1, st->target_exe,  SW_ARRAY_LEN(st->target_exe));
        else if (strcmp(key, "sha256") == 0)      sw_utf8_to_utf16(str_u8, -1, st->sha256,      SW_ARRAY_LEN(st->sha256));
    } else if (!is_str && raw) {
        if (strcmp(key, "use_installer") == 0) st->use_installer = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "expected_size") == 0) st->expected_size = _strtoui64(raw, NULL, 10);
    }
}

bool updater_save_pending(const StagedUpdate *staged) {
    if (!staged || !staged->ready || !staged->version[0] || !staged->file_path[0]) return false;
    wchar_t dst[MAX_PATH + 32], tmp[MAX_PATH + 48];
    get_appdata_file(L"pending_update.json", dst, SW_ARRAY_LEN(dst));
    _snwprintf(tmp, SW_ARRAY_LEN(tmp), L"%s.tmp", dst);

    FILE *fp = _wfopen(tmp, L"wb");
    if (!fp) return false;
    fputs("{\n  \"version\": ", fp);       json_write_escaped_w(fp, staged->version);
    fputs(",\n  \"use_installer\": ", fp); fputs(staged->use_installer ? "true" : "false", fp);
    fputs(",\n  \"staged_path\": ", fp);   json_write_escaped_w(fp, staged->file_path);
    fputs(",\n  \"install_dir\": ", fp);   json_write_escaped_w(fp, staged->install_dir);
    fputs(",\n  \"target_exe\": ", fp);    json_write_escaped_w(fp, staged->target_exe);
    fprintf(fp, ",\n  \"expected_size\": %llu", (unsigned long long)staged->expected_size);
    fputs(",\n  \"sha256\": ", fp);        json_write_escaped_w(fp, staged->sha256);
    fputs("\n}\n", fp);
    fflush(fp);
    fclose(fp);
    return write_atomic_commit(tmp, dst);
}

bool updater_load_pending(StagedUpdate *out_staged) {
    if (!out_staged) return false;
    ZeroMemory(out_staged, sizeof(*out_staged));
    wchar_t path[MAX_PATH + 32];
    get_appdata_file(L"pending_update.json", path, SW_ARRAY_LEN(path));
    char *txt = read_entire_file_u8(path);
    if (!txt) return false;
    bool ok = json_parse_flat_object(txt, on_pending_kv, out_staged);
    free(txt);
    if (ok && out_staged->version[0] && out_staged->file_path[0]) {
        out_staged->ready = true;
        return true;
    }
    ZeroMemory(out_staged, sizeof(*out_staged));
    return false;
}

void updater_clear_pending(void) {
    wchar_t path[MAX_PATH + 32];
    get_appdata_file(L"pending_update.json", path, SW_ARRAY_LEN(path));
    DeleteFileW(path);
}

static void on_relaunch_kv(const char *key, const char *raw, bool is_str, const char *str_u8, void *ctx) {
    RelaunchArgsFile *r = (RelaunchArgsFile *)ctx;
    if (is_str && str_u8) {
        if (strcmp(key, "raw_args") == 0) sw_utf8_to_utf16(str_u8, -1, r->raw_args, SW_ARRAY_LEN(r->raw_args));
    } else if (!is_str && raw) {
        if (strcmp(key, "relaunch_requested") == 0) r->relaunch_requested = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "show_window") == 0)  r->show_window = (strncmp(raw, "true", 4) == 0);
    }
}

static bool save_relaunch_args_file(const wchar_t *raw_cmdline) {
    wchar_t dst[MAX_PATH + 32], tmp[MAX_PATH + 48];
    get_appdata_file(L"relaunch_args.json", dst, SW_ARRAY_LEN(dst));
    _snwprintf(tmp, SW_ARRAY_LEN(tmp), L"%s.tmp", dst);

    FILE *fp = _wfopen(tmp, L"wb");
    if (!fp) return false;
    fputs("{\n  \"relaunch_requested\": true,\n  \"show_window\": true,\n  \"raw_args\": ", fp);
    json_write_escaped_w(fp, raw_cmdline ? raw_cmdline : L"");
    fputs("\n}\n", fp);
    fflush(fp);
    fclose(fp);
    return write_atomic_commit(tmp, dst);
}

static bool consume_relaunch_args_file(RelaunchArgsFile *out) {
    if (!out) return false;
    ZeroMemory(out, sizeof(*out));
    wchar_t path[MAX_PATH + 32];
    get_appdata_file(L"relaunch_args.json", path, SW_ARRAY_LEN(path));
    char *txt = read_entire_file_u8(path);
    if (!txt) return false;
    bool ok = json_parse_flat_object(txt, on_relaunch_kv, out);
    free(txt);
    DeleteFileW(path);
    return ok && out->relaunch_requested;
}

static void on_session_kv(const char *key, const char *raw, bool is_str, const char *str_u8, void *ctx) {
    UpdateSessionState *st = (UpdateSessionState *)ctx;
    if (is_str && str_u8) {
        if (strcmp(key, "query") == 0) sw_utf8_to_utf16(str_u8, -1, st->query, SW_ARRAY_LEN(st->query));
    } else if (!is_str && raw) {
        if (strcmp(key, "selected_cat") == 0) st->selected_cat = (uint8_t)strtoul(raw, NULL, 10);
        else if (strcmp(key, "opt_virtual") == 0) st->opt_virtual = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "opt_case") == 0)    st->opt_case    = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "opt_path") == 0)    st->opt_path    = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "opt_regex") == 0)   st->opt_regex   = (strncmp(raw, "true", 4) == 0);
    }
}

bool updater_save_session_state(const UpdateSessionState *st) {
    if (!st) return false;
    wchar_t dst[MAX_PATH + 32], tmp[MAX_PATH + 48];
    get_appdata_file(L"relaunch_session.json", dst, SW_ARRAY_LEN(dst));
    _snwprintf(tmp, SW_ARRAY_LEN(tmp), L"%s.tmp", dst);

    FILE *fp = _wfopen(tmp, L"wb");
    if (!fp) return false;
    fputs("{\n  \"query\": ", fp);          json_write_escaped_w(fp, st->query);
    fprintf(fp, ",\n  \"selected_cat\": %u", (unsigned)st->selected_cat);
    fprintf(fp, ",\n  \"opt_virtual\": %s",  st->opt_virtual ? "true" : "false");
    fprintf(fp, ",\n  \"opt_case\": %s",     st->opt_case    ? "true" : "false");
    fprintf(fp, ",\n  \"opt_path\": %s",     st->opt_path    ? "true" : "false");
    fprintf(fp, ",\n  \"opt_regex\": %s\n}\n", st->opt_regex ? "true" : "false");
    fflush(fp);
    fclose(fp);
    return write_atomic_commit(tmp, dst);
}

bool updater_consume_session_state(UpdateSessionState *out_st) {
    if (!out_st) return false;
    ZeroMemory(out_st, sizeof(*out_st));
    wchar_t path[MAX_PATH + 32];
    get_appdata_file(L"relaunch_session.json", path, SW_ARRAY_LEN(path));
    char *txt = read_entire_file_u8(path);
    if (!txt) return false;
    bool ok = json_parse_flat_object(txt, on_session_kv, out_st);
    free(txt);
    DeleteFileW(path);
    if (ok) {
        out_st->valid = true;
        return true;
    }
    return false;
}

/* =========================================================================
 * Job JSON Serialization & Parsing
 * ========================================================================= */

static void on_job_kv(const char *key, const char *raw, bool is_str, const char *str_u8, void *ctx) {
    UpdaterJob *j = (UpdaterJob *)ctx;
    if (is_str && str_u8) {
        if (strcmp(key, "target_version") == 0)    sw_utf8_to_utf16(str_u8, -1, j->target_version, SW_ARRAY_LEN(j->target_version));
        else if (strcmp(key, "staged_path") == 0)  sw_utf8_to_utf16(str_u8, -1, j->staged_path,    SW_ARRAY_LEN(j->staged_path));
        else if (strcmp(key, "install_dir") == 0)  sw_utf8_to_utf16(str_u8, -1, j->install_dir,    SW_ARRAY_LEN(j->install_dir));
        else if (strcmp(key, "target_exe") == 0)   sw_utf8_to_utf16(str_u8, -1, j->target_exe,     SW_ARRAY_LEN(j->target_exe));
        else if (strcmp(key, "relaunch_args") == 0) sw_utf8_to_utf16(str_u8, -1, j->relaunch_args, SW_ARRAY_LEN(j->relaunch_args));
        else if (strcmp(key, "helper_exe") == 0)   sw_utf8_to_utf16(str_u8, -1, j->helper_exe,     SW_ARRAY_LEN(j->helper_exe));
        else if (strcmp(key, "job_file") == 0)     sw_utf8_to_utf16(str_u8, -1, j->job_file,       SW_ARRAY_LEN(j->job_file));
    } else if (!is_str && raw) {
        if (strcmp(key, "parent_pid") == 0)          j->parent_pid      = (DWORD)strtoul(raw, NULL, 10);
        else if (strcmp(key, "use_installer") == 0)  j->use_installer   = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "restart_after") == 0)  j->restart_after   = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "restart_in_tray") == 0) j->restart_in_tray = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "show_progress") == 0)  j->show_progress   = (strncmp(raw, "true", 4) == 0);
        else if (strcmp(key, "expected_size") == 0)  j->expected_size   = _strtoui64(raw, NULL, 10);
    }
}

static bool save_job_json(const wchar_t *job_path, const UpdaterJob *j) {
    FILE *fp = _wfopen(job_path, L"wb");
    if (!fp) return false;
    fprintf(fp, "{\n  \"parent_pid\": %lu", (unsigned long)j->parent_pid);
    fprintf(fp, ",\n  \"use_installer\": %s",   j->use_installer   ? "true" : "false");
    fprintf(fp, ",\n  \"restart_after\": %s",   j->restart_after   ? "true" : "false");
    fprintf(fp, ",\n  \"restart_in_tray\": %s", j->restart_in_tray ? "true" : "false");
    fprintf(fp, ",\n  \"show_progress\": %s",   j->show_progress   ? "true" : "false");
    fprintf(fp, ",\n  \"expected_size\": %llu", (unsigned long long)j->expected_size);
    fputs(",\n  \"target_version\": ", fp); json_write_escaped_w(fp, j->target_version);
    fputs(",\n  \"staged_path\": ", fp);    json_write_escaped_w(fp, j->staged_path);
    fputs(",\n  \"install_dir\": ", fp);    json_write_escaped_w(fp, j->install_dir);
    fputs(",\n  \"target_exe\": ", fp);     json_write_escaped_w(fp, j->target_exe);
    fputs(",\n  \"relaunch_args\": ", fp);  json_write_escaped_w(fp, j->relaunch_args);
    fputs(",\n  \"helper_exe\": ", fp);     json_write_escaped_w(fp, j->helper_exe);
    fputs(",\n  \"job_file\": ", fp);       json_write_escaped_w(fp, j->job_file);
    fputs("\n}\n", fp);
    fflush(fp);
    fclose(fp);
    return true;
}

static bool load_job_json(const wchar_t *job_path, UpdaterJob *out) {
    ZeroMemory(out, sizeof(*out));
    char *txt = read_entire_file_u8(job_path);
    if (!txt) return false;
    bool ok = json_parse_flat_object(txt, on_job_kv, out);
    free(txt);
    return ok && out->target_exe[0] && out->staged_path[0] && out->target_version[0];
}

/* =========================================================================
 * Cleanup of Temp Helpers, Job JSONs, Portable .old Backups & Stale Packages
 * ========================================================================= */

static void delete_matching_in_dir(const wchar_t *dir, const wchar_t *pattern, const wchar_t *keep_full_path) {
    wchar_t pat[MAX_PATH + 64];
    _snwprintf(pat, SW_ARRAY_LEN(pat), L"%s%s", dir, pattern);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            wchar_t full[MAX_PATH + 64];
            _snwprintf(full, SW_ARRAY_LEN(full), L"%s%s", dir, fd.cFileName);
            if (keep_full_path && keep_full_path[0] && _wcsicmp(full, keep_full_path) == 0) {
                continue;
            }
            SetFileAttributesW(full, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(full);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void updater_cleanup_temp_files(void) {
    /* If pending_update.json refers to an already-installed version, clear it; otherwise keep its staged payload */
    wchar_t keep_staged[MAX_PATH + 64] = {0};
    StagedUpdate pend;
    if (updater_load_pending(&pend)) {
        if (updater_compare_versions(pend.version, SF_VERSION_STR_W) <= 0) {
            updater_clear_pending();
            updater_clear_attempt_stamp();
        } else {
            wcsncpy(keep_staged, pend.file_path, SW_ARRAY_LEN(keep_staged) - 1);
        }
    }

    /* Clean portable <cur_exe>.old backup if present */
    wchar_t cur_exe[MAX_PATH] = {0};
    if (GetModuleFileNameW(NULL, cur_exe, MAX_PATH)) {
        wchar_t old_bak[MAX_PATH + 16];
        _snwprintf(old_bak, SW_ARRAY_LEN(old_bak), L"%s.old", cur_exe);
        if (GetFileAttributesW(old_bak) != INVALID_FILE_ATTRIBUTES) {
            SetFileAttributesW(old_bak, FILE_ATTRIBUTE_NORMAL);
            if (DeleteFileW(old_bak)) {
                updater_log_w(L"Cleaned portable backup: %s", old_bak);
            }
        }
    }

    /* Clean %TEMP%\SuperFind_Updater_*.exe, SuperFind_UpdateJob_*.json, SuperFind-Update-*.exe */
    wchar_t temp_dir[MAX_PATH] = {0};
    if (!GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir)) return;

    delete_matching_in_dir(temp_dir, L"SuperFind_Updater_*.exe",     NULL);
    delete_matching_in_dir(temp_dir, L"SuperFind_UpdateJob_*.json",  NULL);
    delete_matching_in_dir(temp_dir, L"SuperFind-Update-*.exe",      keep_staged);
    delete_matching_in_dir(temp_dir, L"SuperFind-SelfUpdate.cmd",    NULL);
}

/* =========================================================================
 * Fast-Path Startup Hooks (Job Arg Extraction, Re-Click Guard, Startup Patch)
 * ========================================================================= */

bool updater_extract_job_arg(const wchar_t *raw_cmdline, wchar_t *out_job_path, size_t cap) {
    (void)raw_cmdline;
    if (!out_job_path || cap == 0) return false;
    out_job_path[0] = L'\0';

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;

    bool found = false;
    for (int i = 1; i + 1 < argc; i++) {
        if (_wcsicmp(argv[i], L"--apply-update-job") == 0 && argv[i + 1][0]) {
            wcsncpy(out_job_path, argv[i + 1], cap - 1);
            out_job_path[cap - 1] = L'\0';
            found = true;
            break;
        }
    }
    LocalFree(argv);
    return found;
}

bool updater_is_active_running(void) {
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, SF_UPDATER_MUTEX_NAME);
    if (h) {
        CloseHandle(h);
        return true;
    }
    return false;
}

bool updater_handle_active_update_reclick(const wchar_t *raw_cmdline) {
    if (!updater_is_active_running()) return false;

    updater_log_w(L"Active updater mutex detected on re-click! Recording relaunch_args.json (args='%s')",
                  raw_cmdline ? raw_cmdline : L"");
    save_relaunch_args_file(raw_cmdline);

    /* Raise topmost native progress window (retry briefly in case helper just created mutex) */
    for (int i = 0; i < 20; i++) {
        HWND hProg = FindWindowW(SF_UPDATER_WND_CLASS, NULL);
        if (hProg) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hProg, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            ShowWindow(hProg, SW_RESTORE);
            ShowWindow(hProg, SW_SHOW);
            SetForegroundWindow(hProg);
            PostMessageW(hProg, WM_APP_UPD_RELAUNCH_REQ, 0, 0);
            break;
        }
        Sleep(50);
    }
    return true;
}

bool updater_launch_staged_helper(
    const StagedUpdate *staged,
    bool                restart_after,
    bool                restart_in_tray,
    bool                show_progress,
    const wchar_t      *extra_relaunch_args,
    wchar_t            *err_msg,
    size_t              err_cap
) {
    if (err_msg && err_cap > 0) err_msg[0] = L'\0';
    if (!staged || !staged->ready || !staged->file_path[0]) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"적용할 업데이트 파일이 준비되지 않았습니다.", err_cap - 1);
        return false;
    }
    if (GetFileAttributesW(staged->file_path) == INVALID_FILE_ATTRIBUTES) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"스테이징된 업데이트 파일이 존재하지 않습니다.", err_cap - 1);
        return false;
    }

    wchar_t cur_exe[MAX_PATH] = {0};
    if (!GetModuleFileNameW(NULL, cur_exe, MAX_PATH)) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"현재 실행 파일 경로를 확인할 수 없습니다.", err_cap - 1);
        return false;
    }

    wchar_t temp_dir[MAX_PATH] = {0};
    if (!GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir)) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"임시 폴더 경로를 확인할 수 없습니다.", err_cap - 1);
        return false;
    }

    DWORD pid = GetCurrentProcessId();
    wchar_t helper_exe[MAX_PATH + 64];
    wchar_t job_file[MAX_PATH + 64];
    _snwprintf(helper_exe, SW_ARRAY_LEN(helper_exe), L"%sSuperFind_Updater_%lu.exe",   temp_dir, (unsigned long)pid);
    _snwprintf(job_file,   SW_ARRAY_LEN(job_file),   L"%sSuperFind_UpdateJob_%lu.json", temp_dir, (unsigned long)pid);

    /* Copy running SuperFind.exe itself as a 100% native Win32 self-updater helper */
    if (!CopyFileW(cur_exe, helper_exe, FALSE)) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"네이티브 업데이터 헬퍼를 복사할 수 없습니다.", err_cap - 1);
        updater_log_w(L"ERROR: CopyFileW(%s -> %s) failed (err=%lu)", cur_exe, helper_exe, GetLastError());
        return false;
    }

    UpdaterJob job;
    ZeroMemory(&job, sizeof(job));
    job.parent_pid      = pid;
    job.use_installer   = staged->use_installer;
    job.restart_after   = restart_after;
    job.restart_in_tray = restart_in_tray;
    job.show_progress   = show_progress;
    job.expected_size   = staged->expected_size;
    wcsncpy(job.target_version, staged->version, SW_ARRAY_LEN(job.target_version) - 1);
    wcsncpy(job.staged_path,    staged->file_path, SW_ARRAY_LEN(job.staged_path) - 1);
    if (staged->install_dir[0]) {
        wcsncpy(job.install_dir, staged->install_dir, SW_ARRAY_LEN(job.install_dir) - 1);
    } else {
        wcsncpy(job.install_dir, cur_exe, SW_ARRAY_LEN(job.install_dir) - 1);
        wchar_t *sl = wcsrchr(job.install_dir, L'\\');
        if (sl) *sl = L'\0';
    }
    if (staged->target_exe[0]) {
        wcsncpy(job.target_exe, staged->target_exe, SW_ARRAY_LEN(job.target_exe) - 1);
    } else {
        wcsncpy(job.target_exe, cur_exe, SW_ARRAY_LEN(job.target_exe) - 1);
    }
    if (extra_relaunch_args && extra_relaunch_args[0]) {
        wcsncpy(job.relaunch_args, extra_relaunch_args, SW_ARRAY_LEN(job.relaunch_args) - 1);
    }
    wcsncpy(job.helper_exe, helper_exe, SW_ARRAY_LEN(job.helper_exe) - 1);
    wcsncpy(job.job_file,   job_file,   SW_ARRAY_LEN(job.job_file) - 1);

    if (!save_job_json(job_file, &job)) {
        DeleteFileW(helper_exe);
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"업데이트 작업 파일(job.json)을 기록할 수 없습니다.", err_cap - 1);
        return false;
    }

    updater_record_attempt(staged->version);

    wchar_t cmd[MAX_PATH * 2 + 160];
    _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" --apply-update-job \"%s\"", helper_exe, job_file);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    /* Launch with bInheritHandles=FALSE and cwd=%TEMP% so helper never locks install_dir */
    if (!CreateProcessW(helper_exe, cmd, NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi)) {
        DWORD le = GetLastError();
        DeleteFileW(job_file);
        DeleteFileW(helper_exe);
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"네이티브 업데이터 헬퍼 실행에 실패했습니다.", err_cap - 1);
        updater_log_w(L"ERROR: CreateProcessW helper failed (err=%lu)", le);
        return false;
    }

    updater_log_w(L"Launched native helper PID=%lu for v%s (installer=%d, restart=%d, progress=%d)",
                  (unsigned long)pi.dwProcessId, staged->version,
                  staged->use_installer ? 1 : 0, restart_after ? 1 : 0, show_progress ? 1 : 0);

    /* Wait briefly until helper acquires SF_UPDATER_MUTEX_NAME (closes the race gap before parent exits!) */
    for (int i = 0; i < 60; i++) {
        if (updater_is_active_running()) break;
        if (WaitForSingleObject(pi.hProcess, 25) == WAIT_OBJECT_0) break;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool updater_try_apply_pending_on_startup(const wchar_t *raw_cmdline) {
    if (raw_cmdline && sw_wcs_icontains(raw_cmdline, L"--no-startup-update")) {
        return false;
    }

    StagedUpdate pend;
    if (!updater_load_pending(&pend)) return false;

    /* Already running target version or newer -> clear stale pending file */
    if (updater_compare_versions(pend.version, SF_VERSION_STR_W) <= 0) {
        updater_clear_pending();
        updater_clear_attempt_stamp();
        return false;
    }

    wchar_t cur_exe[MAX_PATH] = {0};
    if (!GetModuleFileNameW(NULL, cur_exe, MAX_PATH)) return false;

    /* Only auto-apply if pending update targets THIS executable path */
    if (pend.target_exe[0] && _wcsicmp(pend.target_exe, cur_exe) != 0) {
        return false;
    }

    /* Validate staged binary still exists & has valid MZ header */
    if (GetFileAttributesW(pend.file_path) == INVALID_FILE_ATTRIBUTES || !verify_pe_mz(pend.file_path)) {
        updater_log_w(L"Startup pending file missing or invalid (%s) -> clearing pending_update.json", pend.file_path);
        updater_clear_pending();
        return false;
    }

    if (updater_should_skip_silent_retry(pend.version)) {
        updater_log_w(L"Skipping startup pending update v%s due to 30-min anti-loop cooldown", pend.version);
        return false;
    }

    bool start_in_tray = (raw_cmdline && sw_wcs_icontains(raw_cmdline, L"--tray") && !sw_wcs_icontains(raw_cmdline, L"--show"));
    wchar_t err[256] = {0};
    updater_log_w(L"Applying pending update v%s on startup (portable=%d, args='%s')",
                  pend.version, pend.use_installer ? 0 : 1, raw_cmdline ? raw_cmdline : L"");

    if (updater_launch_staged_helper(&pend, true, start_in_tray, true, raw_cmdline, err, SW_ARRAY_LEN(err))) {
        return true;
    }
    updater_log_w(L"Failed to launch helper on startup: %s", err);
    return false;
}

/* =========================================================================
 * Native Win32 Topmost Progress Window + Worker Engine (Helper Mode)
 * ========================================================================= */

typedef struct HelperUiState {
    HINSTANCE   hInst;
    HANDLE      hMutex;
    HWND        hwnd;
    HWND        hwndProgress;
    HWND        hwndStage;
    HWND        hwndSub;
    HWND        hwndPct;
    HFONT       fontTitle;
    HFONT       fontReg;
    HFONT       fontSmall;
    HFONT       fontBold;
    HBRUSH      brBg;
    HICON       hIcon;
    UINT        dpi;

    UpdaterJob  job;
    volatile LONG relaunchFromReclick;
    volatile LONG workerFinished;
    int         exitCode;
    wchar_t     stageText[256];
    wchar_t     subText[256];
    int         progressPct;
    CRITICAL_SECTION textLock;
} HelperUiState;

static HelperUiState g_upd;

static inline int udpi(int px) {
    return MulDiv(px, (int)(g_upd.dpi ? g_upd.dpi : 96), 96);
}

static void helper_post_status(int pct, const wchar_t *stage, const wchar_t *sub) {
    EnterCriticalSection(&g_upd.textLock);
    g_upd.progressPct = pct;
    if (stage) {
        wcsncpy(g_upd.stageText, stage, SW_ARRAY_LEN(g_upd.stageText) - 1);
        g_upd.stageText[SW_ARRAY_LEN(g_upd.stageText) - 1] = L'\0';
    }
    if (sub) {
        wcsncpy(g_upd.subText, sub, SW_ARRAY_LEN(g_upd.subText) - 1);
        g_upd.subText[SW_ARRAY_LEN(g_upd.subText) - 1] = L'\0';
    }
    LeaveCriticalSection(&g_upd.textLock);

    if (g_upd.hwnd) {
        PostMessageW(g_upd.hwnd, WM_APP_UPD_STATUS, 0, 0);
    }
}

static void helper_release_mutex_now(void) {
    if (g_upd.hMutex) {
        ReleaseMutex(g_upd.hMutex);
        CloseHandle(g_upd.hMutex);
        g_upd.hMutex = NULL;
        updater_log_w(L"Released %s", SF_UPDATER_MUTEX_NAME);
    }
}

static void wait_for_parent_exit_and_handles(DWORD parent_pid) {
    if (parent_pid != 0 && parent_pid != GetCurrentProcessId()) {
        HANDLE hParent = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
        if (hParent) {
            updater_log_w(L"Waiting for parent PID=%lu to exit...", (unsigned long)parent_pid);
            DWORD w = WaitForSingleObject(hParent, 15000);
            if (w == WAIT_TIMEOUT) {
                updater_log_w(L"Parent PID=%lu did not exit within 15s; requesting clean close", (unsigned long)parent_pid);
                HWND hMain = FindWindowW(L"SuperFindMainWndClass", NULL);
                if (hMain) PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(IDM_TRAY_EXIT, 0), 0);
                WaitForSingleObject(hParent, 5000);
            }
            CloseHandle(hParent);
        }
    }

    /* Also wait if any SuperFindMainWndClass window is still tearing down */
    for (int i = 0; i < 20; i++) {
        HWND hMain = FindWindowW(L"SuperFindMainWndClass", NULL);
        if (!hMain) break;
        DWORD wpid = 0;
        GetWindowThreadProcessId(hMain, &wpid);
        if (wpid && wpid != GetCurrentProcessId()) {
            HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, wpid);
            if (hp) {
                WaitForSingleObject(hp, 500);
                CloseHandle(hp);
            } else {
                Sleep(100);
            }
        } else {
            break;
        }
    }

    /* Mandatory 500ms kernel & AV mini-filter handle release wait */
    updater_log_w(L"Parent exited; waiting 500ms for kernel handle release...");
    Sleep(500);
}

static bool has_msi_extension(const wchar_t *path) {
    size_t n = wcslen(path);
    return (n >= 4 && _wcsicmp(path + n - 4, L".msi") == 0);
}

static bool run_installer_with_retries(const UpdaterJob *job, DWORD *out_last_exit) {
    if (out_last_exit) *out_last_exit = 1;
    wchar_t temp_dir[MAX_PATH] = {0};
    GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir);

    bool is_msi = has_msi_extension(job->staged_path);
    static const DWORD backoffs[4] = { 600, 1100, 1600, 2200 };

    for (int attempt = 1; attempt <= 4; attempt++) {
        wchar_t stage_buf[160];
        if (attempt == 1) {
            wcscpy(stage_buf, L"설치 및 파일 교체 중...");
        } else {
            _snwprintf(stage_buf, SW_ARRAY_LEN(stage_buf),
                       L"설치 및 파일 교체 재시도 중... (%d/4)", attempt);
        }
        helper_post_status(35 + attempt * 8, stage_buf, NULL);

        wchar_t cmd[MAX_PATH * 2 + 160];
        if (is_msi) {
            _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"msiexec.exe /i \"%s\" /qn /norestart", job->staged_path);
        } else {
            _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" /S /UPDATE /NOSTART /D=\"%s\"",
                       job->staged_path, job->install_dir);
        }

        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        ZeroMemory(&pi, sizeof(pi));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;

        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, temp_dir, &si, &pi)) {
            DWORD le = GetLastError();
            updater_log_w(L"Installer attempt %d/4 CreateProcessW failed (err=%lu)", attempt, le);
            if (out_last_exit) *out_last_exit = le;
            Sleep(backoffs[attempt - 1]);
            continue;
        }

        DWORD wr = WaitForSingleObject(pi.hProcess, 60000);
        DWORD ec = 1;
        if (wr == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi.hProcess, &ec);
        } else {
            TerminateProcess(pi.hProcess, 2);
            ec = 2;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        updater_log_w(L"Installer attempt %d/4 finished (exitCode=%lu, msi=%d)",
                      attempt, (unsigned long)ec, is_msi ? 1 : 0);
        if (out_last_exit) *out_last_exit = ec;

        if (ec == 0) return true;

        /* Retry on exitCode=2 (file lock), MSI 1618 (ERROR_INSTALL_ALREADY_RUNNING), or transient error */
        if (attempt < 4) {
            DWORD delay = (is_msi && ec == 1618u) ? (backoffs[attempt - 1] * 2u) : backoffs[attempt - 1];
            Sleep(delay);
        }
    }
    return false;
}

static bool run_portable_atomic_swap(const UpdaterJob *job) {
    uint64_t staged_sz = 0;
    if (!get_file_size_u64(job->staged_path, &staged_sz) || staged_sz < 100ULL * 1024ULL || !verify_pe_mz(job->staged_path)) {
        updater_log_w(L"Portable staged file invalid or missing: %s (size=%llu)",
                      job->staged_path, (unsigned long long)staged_sz);
        return false;
    }
    if (job->expected_size > 0 && staged_sz != job->expected_size) {
        updater_log_w(L"Portable staged size mismatch: actual=%llu expected=%llu",
                      (unsigned long long)staged_sz, (unsigned long long)job->expected_size);
        return false;
    }

    wchar_t old_path[MAX_PATH + 16];
    _snwprintf(old_path, SW_ARRAY_LEN(old_path), L"%s.old", job->target_exe);
    static const DWORD backoffs[4] = { 500, 900, 1400, 2000 };

    for (int attempt = 1; attempt <= 4; attempt++) {
        wchar_t stage_buf[160];
        if (attempt == 1) wcscpy(stage_buf, L"포터블 실행 파일 원자적 교체 중...");
        else _snwprintf(stage_buf, SW_ARRAY_LEN(stage_buf), L"포터블 파일 교체 재시도 중... (%d/4)", attempt);
        helper_post_status(35 + attempt * 8, stage_buf, NULL);

        SetFileAttributesW(old_path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(old_path);

        bool moved_old = false;
        if (GetFileAttributesW(job->target_exe) != INVALID_FILE_ATTRIBUTES) {
            if (!MoveFileExW(job->target_exe, old_path, MOVEFILE_REPLACE_EXISTING)) {
                updater_log_w(L"Portable attempt %d/4 MoveFileEx(.old) failed (err=%lu)", attempt, GetLastError());
                if (attempt < 4) Sleep(backoffs[attempt - 1]);
                continue;
            }
            moved_old = true;
        }

        bool copied = CopyFileW(job->staged_path, job->target_exe, FALSE) != FALSE;
        uint64_t new_sz = 0;
        bool size_ok = copied && get_file_size_u64(job->target_exe, &new_sz) && (new_sz == staged_sz);

        if (size_ok) {
            updater_log_w(L"Portable atomic swap succeeded (attempt %d/4, verified bytes=%llu)",
                          attempt, (unsigned long long)new_sz);
            DeleteFileW(job->staged_path);
            SetFileAttributesW(old_path, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(old_path); /* If locked momentarily, relaunched app deletes it after 2s */
            return true;
        }

        updater_log_w(L"Portable attempt %d/4 copy/verify failed (copied=%d, new_sz=%llu, staged_sz=%llu, err=%lu) -> rolling back .old",
                      attempt, copied ? 1 : 0, (unsigned long long)new_sz, (unsigned long long)staged_sz, GetLastError());
        if (moved_old) {
            MoveFileExW(old_path, job->target_exe, MOVEFILE_REPLACE_EXISTING);
        }
        if (attempt < 4) Sleep(backoffs[attempt - 1]);
    }
    return false;
}

static void launch_target_app(const wchar_t *target_exe, const wchar_t *args_str) {
    wchar_t work_dir[MAX_PATH] = {0};
    wcsncpy(work_dir, target_exe, SW_ARRAY_LEN(work_dir) - 1);
    wchar_t *sl = wcsrchr(work_dir, L'\\');
    if (sl) *sl = L'\0';

    wchar_t cmd[MAX_PATH + 1200];
    if (args_str && args_str[0]) {
        _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" %s", target_exe, args_str);
    } else {
        _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" --relaunch-focus", target_exe);
    }
    cmd[SW_ARRAY_LEN(cmd) - 1] = L'\0';

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    if (CreateProcessW(target_exe, cmd, NULL, NULL, FALSE, 0, NULL, work_dir, &si, &pi)) {
        updater_log_w(L"Relaunched updated SuperFind PID=%lu cmd='%s'", (unsigned long)pi.dwProcessId, cmd);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        updater_log_w(L"ERROR: CreateProcessW relaunch failed (err=%lu), trying ShellExecuteW", GetLastError());
        ShellExecuteW(NULL, L"open", target_exe, args_str ? args_str : L"--relaunch-focus", work_dir, SW_SHOWNORMAL);
    }
}

static void build_final_relaunch_args(
    const UpdaterJob       *job,
    const RelaunchArgsFile *reclick,
    bool                    reclick_hit,
    wchar_t                *out,
    size_t                  cap
) {
    out[0] = L'\0';
    const wchar_t *raw = reclick_hit ? reclick->raw_args : job->relaunch_args;
    bool want_focus = reclick_hit || !job->restart_in_tray || (raw && sw_wcs_icontains(raw, L"--show"));

    const wchar_t *prefix = want_focus ? L"--relaunch-focus" : L"--tray";
    if (!raw || !raw[0]) {
        wcsncpy(out, prefix, cap - 1);
        out[cap - 1] = L'\0';
        return;
    }

    /* Preserve exact user arguments (including quoted paths with spaces), adding --relaunch-focus if needed */
    bool already_has_focus = sw_wcs_icontains(raw, L"--relaunch-focus");
    bool already_has_tray  = sw_wcs_icontains(raw, L"--tray");
    if (want_focus && !already_has_focus) {
        _snwprintf(out, cap, L"--relaunch-focus %s", raw);
    } else if (!want_focus && !already_has_tray) {
        _snwprintf(out, cap, L"--tray %s", raw);
    } else {
        wcsncpy(out, raw, cap - 1);
    }
    out[cap - 1] = L'\0';
}

static DWORD WINAPI helper_worker_thread(LPVOID param) {
    (void)param;
    const UpdaterJob *job = &g_upd.job;

    /* Stage 1: Wait for existing SuperFind process exit + 500ms kernel handle release */
    helper_post_status(15, L"기존 SuperFind 프로세스 종료 대기 중...", NULL);
    wait_for_parent_exit_and_handles(job->parent_pid);

    /* Stage 2: Execute installer (/S /UPDATE /NOSTART) or Portable atomic .old swap */
    bool apply_ok = false;
    DWORD last_exit = 0;
    if (job->use_installer) {
        apply_ok = run_installer_with_retries(job, &last_exit);
    } else {
        apply_ok = run_portable_atomic_swap(job);
    }

    /* Stage 3: Mandatory Real PE Version Verification via Windows version.dll */
    helper_post_status(80, L"설치된 버전(PE) 검증 중...", NULL);
    wchar_t actual_ver[32] = {0};
    bool pe_ok = false;
    if (apply_ok && updater_read_pe_version(job->target_exe, actual_ver, SW_ARRAY_LEN(actual_ver))) {
        pe_ok = (updater_compare_versions(actual_ver, job->target_version) >= 0);
        updater_log_w(L"PE version verification (version.dll): target=%s actual=%s -> %s",
                      job->target_version, actual_ver, pe_ok ? L"PASS" : L"FAIL");
    } else {
        updater_log_w(L"PE version verification FAILED (apply_ok=%d, last_exit=%lu, target_exe=%s)",
                      apply_ok ? 1 : 0, (unsigned long)last_exit, job->target_exe);
    }

    if (!apply_ok || !pe_ok) {
        /* NO FALSE SUCCESS: Fallback to interactive /UPDATE installer window! */
        g_upd.exitCode = 1;
        if (job->use_installer && GetFileAttributesW(job->staged_path) != INVALID_FILE_ATTRIBUTES) {
            helper_post_status(85, L"무음 설치 확인 실패 — 일반 설치 창(/UPDATE)으로 전환합니다...",
                               L"설치 창에서 업데이트를 완료해 주세요.");
            updater_log_w(L"Falling back to interactive installer: \"%s\" /UPDATE /D=\"%s\"",
                          job->staged_path, job->install_dir);

            /* Release active updater mutex BEFORE handing off to interactive Setup GUI */
            helper_release_mutex_now();
            DeleteFileW(job->job_file);

            wchar_t fb_cmd[MAX_PATH * 2 + 128];
            _snwprintf(fb_cmd, SW_ARRAY_LEN(fb_cmd), L"\"%s\" /UPDATE /D=\"%s\"",
                       job->staged_path, job->install_dir);
            STARTUPINFOW si;
            PROCESS_INFORMATION pi;
            ZeroMemory(&si, sizeof(si));
            ZeroMemory(&pi, sizeof(pi));
            si.cb = sizeof(si);
            if (CreateProcessW(NULL, fb_cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            } else {
                ShellExecuteW(NULL, L"open", job->staged_path, L"/UPDATE", NULL, SW_SHOWNORMAL);
            }
            Sleep(800);
        } else {
            helper_post_status(0, L"업데이트 적용 또는 버전 검증에 실패했습니다.",
                               L"기존 버전은 안전하게 보존되었습니다.");
            helper_release_mutex_now();
            DeleteFileW(job->job_file);
            Sleep(1500);
        }
        InterlockedExchange(&g_upd.workerFinished, 1);
        if (g_upd.hwnd) PostMessageW(g_upd.hwnd, WM_APP_UPD_DONE, 0, 0);
        return 0;
    }

    /* Stage 4: Verified Success! Clean pending state, check re-click args, release mutex BEFORE relaunch */
    updater_clear_pending();
    updater_clear_attempt_stamp();
    DeleteFileW(job->job_file);
    if (job->use_installer && job->staged_path[0]) {
        DeleteFileW(job->staged_path);
    }

    RelaunchArgsFile reclick;
    bool reclick_file_hit = consume_relaunch_args_file(&reclick);
    bool reclick_hit = reclick_file_hit || (InterlockedCompareExchange(&g_upd.relaunchFromReclick, 0, 0) != 0);
    bool do_relaunch = job->restart_after || reclick_hit;

    wchar_t done_msg[160];
    if (do_relaunch) {
        _snwprintf(done_msg, SW_ARRAY_LEN(done_msg), L"업데이트 완료 (v%s)! 새 버전을 시작합니다...", actual_ver);
    } else {
        _snwprintf(done_msg, SW_ARRAY_LEN(done_msg), L"업데이트 완료 (v%s)! 창이 자동으로 닫힙니다.", actual_ver);
    }
    helper_post_status(100, done_msg, reclick_hit ? L"실행 요청을 이어받아 새 버전을 엽니다." : L"버전 검증 완료");
    updater_log_w(L"Update SUCCESS v%s (do_relaunch=%d, reclick_hit=%d)",
                  actual_ver, do_relaunch ? 1 : 0, reclick_hit ? 1 : 0);

    if (IsWindowVisible(g_upd.hwnd)) {
        Sleep(550);
    }

    /* CRITICAL: Release mutex BEFORE spawning updated SuperFind.exe so new process never hits updater guard! */
    helper_release_mutex_now();

    if (do_relaunch) {
        wchar_t final_args[1100];
        build_final_relaunch_args(job, &reclick, reclick_hit, final_args, SW_ARRAY_LEN(final_args));
        launch_target_app(job->target_exe, final_args);
    } else if (job->helper_exe[0]) {
        /* Pure exit without relaunch: schedule reboot fallback; next SuperFind launch also deletes it */
        MoveFileExW(job->helper_exe, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    }

    g_upd.exitCode = 0;
    InterlockedExchange(&g_upd.workerFinished, 1);
    if (g_upd.hwnd) PostMessageW(g_upd.hwnd, WM_APP_UPD_DONE, 0, 0);
    return 0;
}

static LRESULT CALLBACK helper_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_upd.hwnd = hwnd;
            DWORD pref = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));

            g_upd.hwndStage = CreateWindowExW(0, L"STATIC", L"업데이트 준비 중...",
                                              WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                              udpi(20), udpi(72), udpi(330), udpi(22),
                                              hwnd, (HMENU)IDC_UPD_STAGE_LBL, g_upd.hInst, NULL);
            SendMessageW(g_upd.hwndStage, WM_SETFONT, (WPARAM)g_upd.fontBold, TRUE);

            g_upd.hwndPct = CreateWindowExW(0, L"STATIC", L"0%",
                                            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_NOPREFIX,
                                            udpi(354), udpi(72), udpi(46), udpi(22),
                                            hwnd, (HMENU)IDC_UPD_PCT_LBL, g_upd.hInst, NULL);
            SendMessageW(g_upd.hwndPct, WM_SETFONT, (WPARAM)g_upd.fontBold, TRUE);

            g_upd.hwndProgress = CreateWindowExW(0, PROGRESS_CLASSW, NULL,
                                                 WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                                 udpi(20), udpi(98), udpi(380), udpi(18),
                                                 hwnd, (HMENU)IDC_UPD_PROGRESS, g_upd.hInst, NULL);
            SendMessageW(g_upd.hwndProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
            SendMessageW(g_upd.hwndProgress, PBM_SETPOS, 10, 0);

            g_upd.hwndSub = CreateWindowExW(0, L"STATIC",
                                            L"설정이 유지되며 완료 후 자동으로 진행됩니다.",
                                            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                            udpi(20), udpi(124), udpi(380), udpi(20),
                                            hwnd, (HMENU)IDC_UPD_SUB_LBL, g_upd.hInst, NULL);
            SendMessageW(g_upd.hwndSub, WM_SETFONT, (WPARAM)g_upd.fontSmall, TRUE);
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            RECT rcHead = { 0, 0, rc.right, udpi(58) };
            HBRUSH brWhite = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(hdc, &rcHead, brWhite);
            DeleteObject(brWhite);

            HPEN pen = CreatePen(PS_SOLID, 1, RGB(222, 227, 236));
            HGDIOBJ oldP = SelectObject(hdc, pen);
            MoveToEx(hdc, 0, udpi(58), NULL);
            LineTo(hdc, rc.right, udpi(58));
            SelectObject(hdc, oldP);
            DeleteObject(pen);

            if (g_upd.hIcon) {
                DrawIconEx(hdc, udpi(18), udpi(13), g_upd.hIcon, udpi(32), udpi(32), 0, NULL, DI_NORMAL);
            }

            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ oldF = SelectObject(hdc, g_upd.fontTitle);
            SetTextColor(hdc, RGB(15, 92, 192));
            wchar_t hdr[128];
            _snwprintf(hdr, SW_ARRAY_LEN(hdr), L"SuperFind v%s 업데이트 적용 중", g_upd.job.target_version);
            RECT rt = { udpi(60), udpi(10), rc.right - udpi(16), udpi(34) };
            DrawTextW(hdc, hdr, -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            SelectObject(hdc, g_upd.fontSmall);
            SetTextColor(hdc, RGB(92, 100, 114));
            RECT rs = { udpi(60), udpi(34), rc.right - udpi(16), udpi(52) };
            DrawTextW(hdc, L"잠시만 기다려 주세요 — 안전하게 새 버전으로 교체하고 있습니다.",
                      -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            SelectObject(hdc, oldF);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_upd.brBg);
            return 1;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, ((HWND)lParam == g_upd.hwndSub) ? RGB(92, 100, 114) : RGB(24, 28, 36));
            return (LRESULT)g_upd.brBg;
        }

        case WM_APP_UPD_STATUS: {
            int pct = 0;
            wchar_t st[256], sub[256];
            EnterCriticalSection(&g_upd.textLock);
            pct = g_upd.progressPct;
            wcsncpy(st,  g_upd.stageText, SW_ARRAY_LEN(st) - 1);  st[SW_ARRAY_LEN(st) - 1] = L'\0';
            wcsncpy(sub, g_upd.subText,   SW_ARRAY_LEN(sub) - 1); sub[SW_ARRAY_LEN(sub) - 1] = L'\0';
            LeaveCriticalSection(&g_upd.textLock);

            if (g_upd.hwndProgress) SendMessageW(g_upd.hwndProgress, PBM_SETPOS, (WPARAM)pct, 0);
            if (g_upd.hwndStage && st[0]) SetWindowTextW(g_upd.hwndStage, st);
            if (g_upd.hwndSub && sub[0])  SetWindowTextW(g_upd.hwndSub, sub);
            if (g_upd.hwndPct) {
                wchar_t pbuf[16];
                _snwprintf(pbuf, SW_ARRAY_LEN(pbuf), L"%d%%", pct);
                SetWindowTextW(g_upd.hwndPct, pbuf);
            }
            return 0;
        }

        case WM_APP_UPD_RELAUNCH_REQ:
            InterlockedExchange(&g_upd.relaunchFromReclick, 1);
            ShowWindow(hwnd, SW_RESTORE);
            ShowWindow(hwnd, SW_SHOW);
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            SetForegroundWindow(hwnd);
            if (g_upd.hwndSub) {
                SetWindowTextW(g_upd.hwndSub, L"실행 요청 감지됨 — 업데이트 완료 즉시 새 버전이 자동 실행됩니다.");
            }
            return 0;

        case WM_APP_UPD_DONE:
            DestroyWindow(hwnd);
            return 0;

        case WM_CLOSE:
            if (InterlockedCompareExchange(&g_upd.workerFinished, 0, 0) != 0) {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int updater_run_helper_mode(HINSTANCE hInstance, const wchar_t *job_path) {
    /* 1. Acquire named active-updater mutex IMMEDIATELY before ANY heavy initialization! */
    HANDLE hMutex = CreateMutexW(NULL, TRUE, SF_UPDATER_MUTEX_NAME);
    if (!hMutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(SF_UPDATER_WND_CLASS, NULL);
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            ShowWindow(existing, SW_SHOW);
            SetForegroundWindow(existing);
        }
        CloseHandle(hMutex);
        return 0;
    }

    ZeroMemory(&g_upd, sizeof(g_upd));
    g_upd.hInst = hInstance;
    g_upd.hMutex = hMutex;
    g_upd.exitCode = 1;
    InitializeCriticalSection(&g_upd.textLock);

    if (!load_job_json(job_path, &g_upd.job)) {
        updater_log_w(L"ERROR: Helper could not load job JSON: %s", job_path ? job_path : L"(null)");
        helper_release_mutex_now();
        DeleteCriticalSection(&g_upd.textLock);
        return 1;
    }

    updater_log_w(L"Helper started PID=%lu, mutex acquired, job='%s', target='%s', ver=v%s",
                  (unsigned long)GetCurrentProcessId(), job_path, g_upd.job.target_exe, g_upd.job.target_version);

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    HDC hdc = GetDC(NULL);
    g_upd.dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);

    g_upd.hIcon     = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    g_upd.brBg      = CreateSolidBrush(RGB(246, 248, 252));
    g_upd.fontTitle = CreateFontW(-udpi(15), 0, 0, 0, FW_BOLD,     FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_upd.fontBold  = CreateFontW(-udpi(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_upd.fontReg   = CreateFontW(-udpi(13), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    g_upd.fontSmall = CreateFontW(-udpi(11), 0, 0, 0, FW_NORMAL,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = helper_wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = g_upd.hIcon;
    wc.hIconSm = g_upd.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = SF_UPDATER_WND_CLASS;
    RegisterClassExW(&wc);

    int w = udpi(436);
    int h = udpi(192);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        SF_UPDATER_WND_CLASS,
        L"SuperFind 업데이트",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        x, y, w, h, NULL, NULL, hInstance, NULL
    );

    if (hwnd && g_upd.job.show_progress) {
        ShowWindow(hwnd, SW_SHOW);
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(hwnd);
        UpdateWindow(hwnd);
    }

    HANDLE hWorker = CreateThread(NULL, 0, helper_worker_thread, NULL, 0, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (hWorker) {
        WaitForSingleObject(hWorker, 5000);
        CloseHandle(hWorker);
    }

    helper_release_mutex_now();
    if (g_upd.fontTitle) DeleteObject(g_upd.fontTitle);
    if (g_upd.fontBold)  DeleteObject(g_upd.fontBold);
    if (g_upd.fontReg)   DeleteObject(g_upd.fontReg);
    if (g_upd.fontSmall) DeleteObject(g_upd.fontSmall);
    if (g_upd.brBg)      DeleteObject(g_upd.brBg);
    DeleteCriticalSection(&g_upd.textLock);
    return g_upd.exitCode;
}
