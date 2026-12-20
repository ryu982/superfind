#include "updater.h"
#include <winhttp.h>
#include <bcrypt.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

/* =========================================================================
 * SemVer Comparison ("v1.2.3" vs "1.1.0")
 * ========================================================================= */

static void parse_semver_w(const wchar_t *s, int *maj, int *min, int *pat) {
    *maj = 0; *min = 0; *pat = 0;
    if (!s) return;
    while (*s == L' ' || *s == L'v' || *s == L'V') s++;
    *maj = _wtoi(s);
    const wchar_t *dot1 = wcschr(s, L'.');
    if (dot1) {
        *min = _wtoi(dot1 + 1);
        const wchar_t *dot2 = wcschr(dot1 + 1, L'.');
        if (dot2) *pat = _wtoi(dot2 + 1);
    }
}

int updater_compare_versions(const wchar_t *remote_ver, const wchar_t *local_ver) {
    int rmaj, rmin, rpat, lmaj, lmin, lpat;
    parse_semver_w(remote_ver, &rmaj, &rmin, &rpat);
    parse_semver_w(local_ver,  &lmaj, &lmin, &lpat);
    if (rmaj != lmaj) return (rmaj > lmaj) ? 1 : -1;
    if (rmin != lmin) return (rmin > lmin) ? 1 : -1;
    if (rpat != lpat) return (rpat > lpat) ? 1 : -1;
    return 0;
}

/* =========================================================================
 * Installation Mode Detection (Installed vs Portable)
 * ========================================================================= */

static void get_exe_dir(wchar_t *out_dir, size_t cap) {
    wchar_t exe[MAX_PATH] = {0};
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (slash) *slash = L'\0';
    wcsncpy(out_dir, exe, cap - 1);
    out_dir[cap - 1] = L'\0';
}

bool updater_is_installed_copy(wchar_t *out_install_dir, size_t dir_cap) {
    wchar_t dir[MAX_PATH] = {0};
    get_exe_dir(dir, SW_ARRAY_LEN(dir));
    if (out_install_dir && dir_cap > 0) {
        wcsncpy(out_install_dir, dir, dir_cap - 1);
        out_install_dir[dir_cap - 1] = L'\0';
    }

    /* Check if Uninstall.exe sits beside SuperFind.exe */
    wchar_t uninst[MAX_PATH + 32];
    _snwprintf(uninst, SW_ARRAY_LEN(uninst), L"%s\\Uninstall.exe", dir);
    if (GetFileAttributesW(uninst) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }

    /* Fallback: check Uninstall registry InstallLocation matches current directory */
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SuperFind",
                      0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS) {
        wchar_t reg_loc[MAX_PATH] = {0};
        DWORD type = 0, cb = sizeof(reg_loc) - sizeof(wchar_t);
        LSTATUS st = RegQueryValueExW(hKey, L"InstallLocation", NULL, &type, (LPBYTE)reg_loc, &cb);
        RegCloseKey(hKey);
        if (st == ERROR_SUCCESS && type == REG_SZ && reg_loc[0]) {
            size_t len = wcslen(reg_loc);
            while (len > 3 && (reg_loc[len - 1] == L'\\' || reg_loc[len - 1] == L'/')) reg_loc[--len] = L'\0';
            if (_wcsicmp(reg_loc, dir) == 0) return true;
        }
    }
    return false;
}

/* =========================================================================
 * Minimal Safe JSON Parser (Scoped to GitHub Releases API Response)
 * ========================================================================= */

static const char *json_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *json_parse_string_u8(const char *p, char *out, size_t out_cap) {
    if (*p != '"') return NULL;
    p++;
    size_t pos = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            if (!*p) break;
            char ch = *p++;
            if (ch == 'n') {
                if (out && pos + 2 < out_cap) { out[pos++] = '\r'; out[pos++] = '\n'; }
            } else if (ch == 'r') {
                /* skip; \n writes \r\n */
            } else if (ch == 't') {
                if (out && pos + 1 < out_cap) out[pos++] = '\t';
            } else if (ch == '"' || ch == '\\' || ch == '/') {
                if (out && pos + 1 < out_cap) out[pos++] = ch;
            } else if (ch == 'u') {
                /* Decode \uXXXX (BMP) to UTF-8 */
                unsigned int code = 0;
                int ok = 1;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    if (h >= '0' && h <= '9') code = (code << 4) | (unsigned int)(h - '0');
                    else if (h >= 'a' && h <= 'f') code = (code << 4) | (unsigned int)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') code = (code << 4) | (unsigned int)(h - 'A' + 10);
                    else { ok = 0; break; }
                }
                if (ok) {
                    p += 4;
                    if (out) {
                        if (code < 0x80u && pos + 1 < out_cap) {
                            out[pos++] = (char)code;
                        } else if (code < 0x800u && pos + 2 < out_cap) {
                            out[pos++] = (char)(0xC0u | (code >> 6));
                            out[pos++] = (char)(0x80u | (code & 0x3Fu));
                        } else if (pos + 3 < out_cap) {
                            out[pos++] = (char)(0xE0u | (code >> 12));
                            out[pos++] = (char)(0x80u | ((code >> 6) & 0x3Fu));
                            out[pos++] = (char)(0x80u | (code & 0x3Fu));
                        }
                    }
                }
            }
        } else {
            if (out && pos + 1 < out_cap) out[pos++] = *p;
            p++;
        }
    }
    if (out && out_cap > 0) out[pos] = '\0';
    return (*p == '"') ? (p + 1) : NULL;
}

static const char *json_skip_value(const char *p) {
    p = json_skip_ws(p);
    if (!*p) return p;
    if (*p == '"') {
        const char *end = json_parse_string_u8(p, NULL, 0);
        return end ? end : p + strlen(p);
    }
    if (*p == '{' || *p == '[') {
        char open_c = *p;
        char close_c = (open_c == '{') ? '}' : ']';
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                const char *end = json_parse_string_u8(p, NULL, 0);
                if (!end) return p + strlen(p);
                p = end;
                continue;
            }
            if (*p == open_c) depth++;
            else if (*p == close_c) {
                depth--;
                p++;
                if (depth <= 0) return p;
                continue;
            }
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n' && *p != '\t') {
        p++;
    }
    return p;
}

static bool extract_sha256_hex(const char *digest_u8, wchar_t *out_w, size_t out_cap) {
    if (!digest_u8 || !digest_u8[0]) return false;
    const char *p = digest_u8;
    if (_strnicmp(p, "sha256:", 7) == 0) p += 7;
    if (strlen(p) != 64) return false;
    for (int i = 0; i < 64; i++) {
        char c = p[i];
        bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
    }
    sw_utf8_to_utf16(p, 64, out_w, (int)out_cap);
    return true;
}

static void parse_asset_object(const char *obj_start, UpdateReleaseInfo *info) {
    const char *p = json_skip_ws(obj_start);
    if (*p != '{') return;
    p++;

    char name_u8[256] = {0};
    char url_u8[1024] = {0};
    char dig_u8[128]  = {0};
    uint64_t size_val = 0;

    while (*p) {
        p = json_skip_ws(p);
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key[64] = {0};
        p = json_parse_string_u8(p, key, sizeof(key));
        if (!p) break;
        p = json_skip_ws(p);
        if (*p != ':') break;
        p = json_skip_ws(p + 1);

        if (strcmp(key, "name") == 0 && *p == '"') {
            p = json_parse_string_u8(p, name_u8, sizeof(name_u8));
        } else if (strcmp(key, "browser_download_url") == 0 && *p == '"') {
            p = json_parse_string_u8(p, url_u8, sizeof(url_u8));
        } else if (strcmp(key, "digest") == 0 && *p == '"') {
            p = json_parse_string_u8(p, dig_u8, sizeof(dig_u8));
        } else if (strcmp(key, "size") == 0 && (*p >= '0' && *p <= '9')) {
            size_val = _strtoui64(p, NULL, 10);
            p = json_skip_value(p);
        } else {
            p = json_skip_value(p);
        }
        if (!p) break;
    }

    if (!name_u8[0] || !url_u8[0]) return;
    size_t nlen = strlen(name_u8);
    bool is_exe = (nlen >= 4 && _stricmp(name_u8 + nlen - 4, ".exe") == 0);
    if (!is_exe) return;

    if (_strnicmp(name_u8, "SuperFind-Setup-", 16) == 0) {
        sw_utf8_to_utf16(name_u8, -1, info->installer_name, SW_ARRAY_LEN(info->installer_name));
        sw_utf8_to_utf16(url_u8,  -1, info->installer_url,  SW_ARRAY_LEN(info->installer_url));
        extract_sha256_hex(dig_u8, info->installer_sha256, SW_ARRAY_LEN(info->installer_sha256));
        info->installer_size = size_val;
    } else if (_stricmp(name_u8, "SuperFind.exe") == 0) {
        sw_utf8_to_utf16(name_u8, -1, info->portable_name, SW_ARRAY_LEN(info->portable_name));
        sw_utf8_to_utf16(url_u8,  -1, info->portable_url,  SW_ARRAY_LEN(info->portable_url));
        extract_sha256_hex(dig_u8, info->portable_sha256, SW_ARRAY_LEN(info->portable_sha256));
        info->portable_size = size_val;
    }
}

static bool parse_github_release_json(const char *json, UpdateReleaseInfo *info) {
    const char *p = json_skip_ws(json);
    if (*p != '{') return false;
    p++;

    bool is_draft = false;
    bool is_pre   = false;
    char tag_u8[64]    = {0};
    char html_u8[512]  = {0};
    char body_u8[2048] = {0};

    while (*p) {
        p = json_skip_ws(p);
        if (*p == '}') break;
        if (*p == ',') { p++; continue; }
        if (*p != '"') break;

        char key[64] = {0};
        p = json_parse_string_u8(p, key, sizeof(key));
        if (!p) break;
        p = json_skip_ws(p);
        if (*p != ':') break;
        p = json_skip_ws(p + 1);

        if (strcmp(key, "tag_name") == 0 && *p == '"') {
            p = json_parse_string_u8(p, tag_u8, sizeof(tag_u8));
        } else if (strcmp(key, "html_url") == 0 && *p == '"') {
            p = json_parse_string_u8(p, html_u8, sizeof(html_u8));
        } else if (strcmp(key, "body") == 0 && *p == '"') {
            p = json_parse_string_u8(p, body_u8, sizeof(body_u8));
        } else if (strcmp(key, "draft") == 0) {
            is_draft = (strncmp(p, "true", 4) == 0);
            p = json_skip_value(p);
        } else if (strcmp(key, "prerelease") == 0) {
            is_pre = (strncmp(p, "true", 4) == 0);
            p = json_skip_value(p);
        } else if (strcmp(key, "assets") == 0 && *p == '[') {
            p++;
            while (*p) {
                p = json_skip_ws(p);
                if (*p == ']') { p++; break; }
                if (*p == ',') { p++; continue; }
                if (*p == '{') {
                    parse_asset_object(p, info);
                }
                p = json_skip_value(p);
            }
        } else {
            p = json_skip_value(p);
        }
        if (!p) break;
    }

    if (is_draft || is_pre || !tag_u8[0]) return false;

    const char *ver_clean = tag_u8;
    while (*ver_clean == 'v' || *ver_clean == 'V') ver_clean++;
    sw_utf8_to_utf16(ver_clean, -1, info->latest_version, SW_ARRAY_LEN(info->latest_version));
    sw_utf8_to_utf16(html_u8,   -1, info->release_url,    SW_ARRAY_LEN(info->release_url));
    sw_utf8_to_utf16(body_u8,   -1, info->release_notes,  SW_ARRAY_LEN(info->release_notes));
    return info->latest_version[0] != L'\0';
}

/* =========================================================================
 * WinHTTP Session & GitHub Latest Release Check
 * ========================================================================= */

static HINTERNET open_winhttp_session(void) {
    wchar_t ua[64];
    _snwprintf(ua, SW_ARRAY_LEN(ua), L"SuperFind/%s", SF_VERSION_STR_W);
    HINTERNET h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h) {
        h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (h) {
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(h, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
    }
    return h;
}

static bool is_allowed_github_host(const wchar_t *host) {
    if (!host || !host[0]) return false;
    static const wchar_t *const allowed[] = {
        L"github.com",
        L"api.github.com",
        L"objects.githubusercontent.com",
        L"release-assets.githubusercontent.com",
        L"github-releases.githubusercontent.com"
    };
    for (size_t i = 0; i < SW_ARRAY_LEN(allowed); i++) {
        if (_wcsicmp(host, allowed[i]) == 0) return true;
    }
    return false;
}

bool updater_check_latest(UpdateReleaseInfo *out_info, const wchar_t *current_ver_override) {
    if (!out_info) return false;
    ZeroMemory(out_info, sizeof(*out_info));
    out_info->status = UPDATE_STATUS_NET_ERROR;

    const wchar_t *cur_ver = (current_ver_override && current_ver_override[0]) ? current_ver_override : SF_VERSION_STR_W;
    wcsncpy(out_info->current_version, cur_ver, SW_ARRAY_LEN(out_info->current_version) - 1);
    out_info->is_installed_mode = updater_is_installed_copy(NULL, 0);

    HINTERNET hSession = open_winhttp_session();
    if (!hSession) {
        wcscpy(out_info->error_msg, L"WinHTTP 세션을 초기화할 수 없습니다.");
        return false;
    }
    WinHttpSetTimeouts(hSession, 5000, 6000, 10000, 15000);

    HINTERNET hConn = WinHttpConnect(hSession, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConn) {
        WinHttpCloseHandle(hSession);
        wcscpy(out_info->error_msg, L"GitHub 서버에 연결할 수 없습니다.");
        return false;
    }

    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", SF_GITHUB_API_PATH_W, NULL,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        WINHTTP_FLAG_SECURE);
    if (!hReq) {
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        wcscpy(out_info->error_msg, L"HTTP 요청을 생성할 수 없습니다.");
        return false;
    }

    WinHttpAddRequestHeaders(hReq,
                             L"Accept: application/vnd.github+json\r\n"
                             L"X-GitHub-Api-Version: 2022-11-28\r\n",
                             (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

    bool ok = false;
    char *json_buf = NULL;
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, NULL)) {
        DWORD status_code = 0;
        DWORD sc_len = sizeof(status_code);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_len, WINHTTP_NO_HEADER_INDEX);

        if (status_code == 200) {
            size_t cap = 32768;
            size_t len = 0;
            json_buf = (char *)malloc(cap);
            if (json_buf) {
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
                    if (len + avail + 1 > 512 * 1024) break;
                    if (len + avail + 1 > cap) {
                        size_t ncap = cap * 2;
                        while (ncap < len + avail + 1) ncap *= 2;
                        char *nb = (char *)realloc(json_buf, ncap);
                        if (!nb) break;
                        json_buf = nb;
                        cap = ncap;
                    }
                    DWORD got = 0;
                    if (!WinHttpReadData(hReq, json_buf + len, avail, &got) || got == 0) break;
                    len += got;
                }
                json_buf[len] = '\0';
                if (len > 16 && parse_github_release_json(json_buf, out_info)) {
                    ok = true;
                } else {
                    wcscpy(out_info->error_msg, L"릴리스 정보를 해석할 수 없습니다.");
                }
            }
        } else {
            _snwprintf(out_info->error_msg, SW_ARRAY_LEN(out_info->error_msg),
                       L"GitHub 응답 오류 (HTTP %lu)", status_code);
        }
    } else {
        wcscpy(out_info->error_msg, L"네트워크 연결을 확인해 주세요.");
    }

    free(json_buf);
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSession);

    if (!ok) return false;

    if (updater_compare_versions(out_info->latest_version, out_info->current_version) > 0) {
        /* Require matching downloadable asset */
        bool has_asset = out_info->is_installed_mode
                             ? (out_info->installer_url[0] != L'\0')
                             : (out_info->portable_url[0] != L'\0' || out_info->installer_url[0] != L'\0');
        out_info->status = has_asset ? UPDATE_STATUS_AVAILABLE : UPDATE_STATUS_UP_TO_DATE;
    } else {
        out_info->status = UPDATE_STATUS_UP_TO_DATE;
    }
    return true;
}

/* =========================================================================
 * Windows CNG SHA-256 Verification (Zero External Libraries!)
 * ========================================================================= */

static bool verify_file_sha256(const wchar_t *file_path, const wchar_t *expected_hex) {
    if (!expected_hex || wcslen(expected_hex) != 64) return true; /* No digest published -> skip */

    BCRYPT_ALG_HANDLE hAlg = NULL;
    BCRYPT_HASH_HANDLE hHash = NULL;
    PBYTE hash_obj = NULL;
    BYTE hash_val[32];
    FILE *fp = NULL;
    bool match = false;

    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, NULL, 0))) goto cleanup;

    DWORD obj_len = 0, cb_data = 0;
    if (!NT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, (PBYTE)&obj_len, sizeof(obj_len), &cb_data, 0))) goto cleanup;
    hash_obj = (PBYTE)malloc(obj_len);
    if (!hash_obj) goto cleanup;

    if (!NT_SUCCESS(BCryptCreateHash(hAlg, &hHash, hash_obj, obj_len, NULL, 0, 0))) goto cleanup;

    fp = _wfopen(file_path, L"rb");
    if (!fp) goto cleanup;

    BYTE chunk[65536];
    for (;;) {
        size_t n = fread(chunk, 1, sizeof(chunk), fp);
        if (n == 0) break;
        if (!NT_SUCCESS(BCryptHashData(hHash, chunk, (ULONG)n, 0))) goto cleanup;
    }
    if (!NT_SUCCESS(BCryptFinishHash(hHash, hash_val, sizeof(hash_val), 0))) goto cleanup;

    static const wchar_t hex_chars[] = L"0123456789abcdef";
    wchar_t actual_hex[65];
    for (int i = 0; i < 32; i++) {
        actual_hex[i * 2]     = hex_chars[(hash_val[i] >> 4) & 0xF];
        actual_hex[i * 2 + 1] = hex_chars[hash_val[i] & 0xF];
    }
    actual_hex[64] = L'\0';
    match = (_wcsicmp(actual_hex, expected_hex) == 0);

cleanup:
    if (fp) fclose(fp);
    if (hHash) BCryptDestroyHash(hHash);
    free(hash_obj);
    if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
    return match;
}

static bool verify_pe_header(const wchar_t *file_path) {
    FILE *fp = _wfopen(file_path, L"rb");
    if (!fp) return false;
    BYTE hdr[2] = {0};
    bool ok = (fread(hdr, 1, 2, fp) == 2 && hdr[0] == 'M' && hdr[1] == 'Z');
    if (ok) {
        fseek(fp, 0, SEEK_END);
        long sz = ftell(fp);
        if (sz < 100 * 1024) ok = false;
    }
    fclose(fp);
    return ok;
}

/* =========================================================================
 * HTTPS Asset Download + Seamless Upgrade Execution
 * ========================================================================= */

static bool download_https_file(
    const wchar_t   *url,
    const wchar_t   *dst_path,
    uint64_t         expected_size,
    UpdateProgressFn progress_cb,
    void            *userdata,
    wchar_t         *err_msg,
    size_t           err_cap
) {
    URL_COMPONENTSW uc;
    ZeroMemory(&uc, sizeof(uc));
    wchar_t host[256] = {0};
    wchar_t path[1024] = {0};
    uc.dwStructSize      = sizeof(uc);
    uc.lpszHostName      = host;
    uc.dwHostNameLength  = SW_ARRAY_LEN(host);
    uc.lpszUrlPath       = path;
    uc.dwUrlPathLength   = SW_ARRAY_LEN(path);

    if (!WinHttpCrackUrl(url, 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS || !is_allowed_github_host(host)) {
        wcsncpy(err_msg, L"유효하지 않거나 허용되지 않은 다운로드 URL입니다.", err_cap - 1);
        return false;
    }

    HINTERNET hSession = open_winhttp_session();
    if (!hSession) {
        wcsncpy(err_msg, L"다운로드 세션을 초기화할 수 없습니다.", err_cap - 1);
        return false;
    }
    WinHttpSetTimeouts(hSession, 8000, 10000, 15000, 30000);

    HINTERNET hConn = WinHttpConnect(hSession, host, uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConn) {
        WinHttpCloseHandle(hSession);
        wcsncpy(err_msg, L"다운로드 서버에 연결할 수 없습니다.", err_cap - 1);
        return false;
    }

    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, NULL,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        WINHTTP_FLAG_SECURE);
    if (!hReq) {
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        wcsncpy(err_msg, L"다운로드 요청 생성에 실패했습니다.", err_cap - 1);
        return false;
    }

    bool ok = false;
    FILE *fp = NULL;
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, NULL)) {
        DWORD status_code = 0, sc_len = sizeof(status_code);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_len, WINHTTP_NO_HEADER_INDEX);

        if (status_code == 200) {
            wchar_t cl_buf[64] = {0};
            DWORD cl_len = sizeof(cl_buf);
            uint64_t total_sz = expected_size;
            if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH,
                                    WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_len, WINHTTP_NO_HEADER_INDEX)) {
                uint64_t parsed = _wcstoui64(cl_buf, NULL, 10);
                if (parsed > 0) total_sz = parsed;
            }

            fp = _wfopen(dst_path, L"wb");
            if (!fp) {
                wcsncpy(err_msg, L"임시 업데이트 파일을 생성할 수 없습니다.", err_cap - 1);
            } else {
                BYTE buf[32768];
                uint64_t done = 0;
                bool io_ok = true;
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(hReq, &avail)) { io_ok = false; break; }
                    if (avail == 0) break;
                    while (avail > 0) {
                        DWORD to_read = (avail < sizeof(buf)) ? avail : (DWORD)sizeof(buf);
                        DWORD got = 0;
                        if (!WinHttpReadData(hReq, buf, to_read, &got) || got == 0) { io_ok = false; break; }
                        if (fwrite(buf, 1, got, fp) != got) { io_ok = false; break; }
                        done += got;
                        avail -= got;
                        if (progress_cb) {
                            int pct = (total_sz > 0) ? (int)((done * 100ULL) / total_sz) : 0;
                            if (pct > 100) pct = 100;
                            progress_cb(pct, done, total_sz, userdata);
                        }
                    }
                    if (!io_ok) break;
                }
                fclose(fp);
                fp = NULL;
                if (io_ok && done > 0) {
                    ok = true;
                } else {
                    DeleteFileW(dst_path);
                    wcsncpy(err_msg, L"다운로드가 중단되었습니다.", err_cap - 1);
                }
            }
        } else {
            _snwprintf(err_msg, err_cap, L"다운로드 HTTP 오류 (%lu)", status_code);
        }
    } else {
        wcsncpy(err_msg, L"업데이트 파일 다운로드에 실패했습니다.", err_cap - 1);
    }

    if (fp) fclose(fp);
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSession);
    return ok;
}

/* =========================================================================
 * Anti-Loop Retry Stamp & Temp File Cleanup
 * ========================================================================= */

static uint64_t get_unix_seconds_now(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ui;
    ui.LowPart  = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    if (ui.QuadPart < 116444736000000000ULL) return 0;
    return (ui.QuadPart - 116444736000000000ULL) / 10000000ULL;
}

static void get_update_stamp_path(wchar_t *out, size_t cap) {
    wchar_t dir[MAX_PATH];
    sw_get_appdata_dir(dir, SW_ARRAY_LEN(dir));
    _snwprintf(out, cap, L"%s\\.update_stamp", dir);
}

static void record_update_attempt(const wchar_t *target_version) {
    if (!target_version || !target_version[0]) return;
    wchar_t stamp_path[MAX_PATH];
    get_update_stamp_path(stamp_path, SW_ARRAY_LEN(stamp_path));
    FILE *fp = _wfopen(stamp_path, L"wb");
    if (!fp) return;
    char ver_u8[64] = {0};
    sw_utf16_to_utf8(target_version, -1, ver_u8, sizeof(ver_u8));
    fprintf(fp, "%s %llu\n", ver_u8, (unsigned long long)get_unix_seconds_now());
    fclose(fp);
}

bool updater_should_skip_silent_retry(const wchar_t *target_version) {
    if (!target_version || !target_version[0]) return false;
    wchar_t stamp_path[MAX_PATH];
    get_update_stamp_path(stamp_path, SW_ARRAY_LEN(stamp_path));
    FILE *fp = _wfopen(stamp_path, L"rb");
    if (!fp) return false;
    char ver_u8[64] = {0};
    unsigned long long ts = 0;
    int scanned = fscanf(fp, "%63s %llu", ver_u8, &ts);
    fclose(fp);
    if (scanned != 2) return false;

    wchar_t stamped_w[64] = {0};
    sw_utf8_to_utf16(ver_u8, -1, stamped_w, SW_ARRAY_LEN(stamped_w));
    if (_wcsicmp(stamped_w, target_version) != 0) return false;

    uint64_t now = get_unix_seconds_now();
    return (now >= ts && (now - ts) < 1800ULL); /* 30-minute anti-loop cooldown */
}

void updater_cleanup_temp_files(void) {
    wchar_t temp_dir[MAX_PATH] = {0};
    if (!GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir)) return;

    wchar_t pat[MAX_PATH + 48];
    _snwprintf(pat, SW_ARRAY_LEN(pat), L"%sSuperFind-Update-*.exe", temp_dir);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                wchar_t full[MAX_PATH + 64];
                _snwprintf(full, SW_ARRAY_LEN(full), L"%s%s", temp_dir, fd.cFileName);
                DeleteFileW(full); /* Silently ignores if currently running */
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

/* =========================================================================
 * Phase 1: Silent Background Download + Verification (Staged)
 * ========================================================================= */

bool updater_download_and_stage(
    const UpdateReleaseInfo *info,
    StagedUpdate            *out_staged,
    UpdateProgressFn         progress_cb,
    void                    *userdata,
    wchar_t                 *err_msg,
    size_t                   err_cap
) {
    if (!info || !out_staged || !err_msg || err_cap == 0) return false;
    ZeroMemory(out_staged, sizeof(*out_staged));
    err_msg[0] = L'\0';

    wchar_t install_dir[MAX_PATH] = {0};
    bool installed = updater_is_installed_copy(install_dir, SW_ARRAY_LEN(install_dir));

    /* Prefer Setup installer when installed; portable SuperFind.exe when running standalone */
    bool use_installer = (installed && info->installer_url[0] != L'\0') || (info->portable_url[0] == L'\0');
    const wchar_t *dl_url    = use_installer ? info->installer_url    : info->portable_url;
    const wchar_t *dl_sha256 = use_installer ? info->installer_sha256 : info->portable_sha256;
    uint64_t       dl_size   = use_installer ? info->installer_size   : info->portable_size;

    if (!dl_url || !dl_url[0]) {
        wcsncpy(err_msg, L"다운로드할 업데이트 파일 정보를 찾을 수 없습니다.", err_cap - 1);
        return false;
    }

    wchar_t dst_path[MAX_PATH + 64] = {0};
    if (use_installer) {
        wchar_t temp_dir[MAX_PATH] = {0};
        GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir);
        _snwprintf(dst_path, SW_ARRAY_LEN(dst_path), L"%sSuperFind-Update-%s.exe", temp_dir, info->latest_version);
    } else {
        wchar_t cur_exe[MAX_PATH] = {0};
        GetModuleFileNameW(NULL, cur_exe, MAX_PATH);
        _snwprintf(dst_path, SW_ARRAY_LEN(dst_path), L"%s.new", cur_exe);
    }

    if (!download_https_file(dl_url, dst_path, dl_size, progress_cb, userdata, err_msg, err_cap)) {
        return false;
    }
    if (!verify_pe_header(dst_path)) {
        DeleteFileW(dst_path);
        wcsncpy(err_msg, L"다운로드된 업데이트 파일 형식이 올바르지 않습니다.", err_cap - 1);
        return false;
    }
    if (!verify_file_sha256(dst_path, dl_sha256)) {
        DeleteFileW(dst_path);
        wcsncpy(err_msg, L"업데이트 파일 SHA-256 무결성 검증에 실패했습니다.", err_cap - 1);
        return false;
    }

    out_staged->ready         = true;
    out_staged->use_installer = use_installer;
    wcsncpy(out_staged->version,     info->latest_version, SW_ARRAY_LEN(out_staged->version) - 1);
    wcsncpy(out_staged->file_path,   dst_path,             SW_ARRAY_LEN(out_staged->file_path) - 1);
    wcsncpy(out_staged->install_dir, install_dir,          SW_ARRAY_LEN(out_staged->install_dir) - 1);
    return true;
}

/* =========================================================================
 * Phase 2: Silent In-Place Apply (/S /UPDATE or Self-Deleting Swap Script)
 * ========================================================================= */

bool updater_launch_staged(
    const StagedUpdate *staged,
    bool                restart_after,
    bool                restart_in_tray,
    wchar_t            *err_msg,
    size_t              err_cap
) {
    if (!staged || !staged->ready || !staged->file_path[0]) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"적용할 업데이트 파일이 준비되지 않았습니다.", err_cap - 1);
        return false;
    }
    if (err_msg && err_cap > 0) err_msg[0] = L'\0';

    if (GetFileAttributesW(staged->file_path) == INVALID_FILE_ATTRIBUTES) {
        if (err_msg && err_cap > 0) wcsncpy(err_msg, L"임시 업데이트 파일이 존재하지 않습니다.", err_cap - 1);
        return false;
    }

    record_update_attempt(staged->version);

    if (staged->use_installer) {
        wchar_t temp_dir[MAX_PATH] = {0};
        GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir);

        const wchar_t *launch_flag = !restart_after ? L" /NOSTART" : (restart_in_tray ? L" /TRAY" : L"");
        wchar_t cmd[MAX_PATH * 2 + 160];
        if (staged->install_dir[0]) {
            _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" /S /UPDATE /D=\"%s\"%s",
                       staged->file_path, staged->install_dir, launch_flag);
        } else {
            _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"\"%s\" /S /UPDATE%s",
                       staged->file_path, launch_flag);
        }

        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        ZeroMemory(&pi, sizeof(pi));
        si.cb = sizeof(si);
        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, temp_dir, &si, &pi)) {
            if (err_msg && err_cap > 0) wcsncpy(err_msg, L"업데이트 설치 프로그램을 실행할 수 없습니다.", err_cap - 1);
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    } else {
        wchar_t cur_exe[MAX_PATH] = {0};
        GetModuleFileNameW(NULL, cur_exe, MAX_PATH);

        wchar_t temp_dir[MAX_PATH] = {0};
        GetTempPathW(SW_ARRAY_LEN(temp_dir), temp_dir);
        wchar_t bat_path[MAX_PATH + 48];
        _snwprintf(bat_path, SW_ARRAY_LEN(bat_path), L"%sSuperFind-SelfUpdate.cmd", temp_dir);

        char new_u8[1024], cur_u8[1024];
        sw_utf16_to_utf8(staged->file_path, -1, new_u8, sizeof(new_u8));
        sw_utf16_to_utf8(cur_exe,           -1, cur_u8, sizeof(cur_u8));

        FILE *bfp = _wfopen(bat_path, L"wb");
        if (!bfp) {
            if (err_msg && err_cap > 0) wcsncpy(err_msg, L"임시 업데이트 스크립트를 생성할 수 없습니다.", err_cap - 1);
            return false;
        }
        fprintf(bfp,
                "@echo off\r\n"
                "chcp 65001 >nul\r\n"
                "for /l %%%%i in (1,1,40) do (\r\n"
                "  move /y \"%s\" \"%s\" >nul 2>nul && goto done\r\n"
                "  ping -n 2 127.0.0.1 >nul\r\n"
                ")\r\n"
                ":done\r\n",
                new_u8, cur_u8);
        if (restart_after) {
            fprintf(bfp, "start \"\" \"%s\" %s\r\n", cur_u8, restart_in_tray ? "--tray" : "--show");
        }
        fprintf(bfp, "(goto) 2>nul & del /f /q \"%%~f0\"\r\n");
        fclose(bfp);

        wchar_t cmd[MAX_PATH + 96];
        _snwprintf(cmd, SW_ARRAY_LEN(cmd), L"cmd.exe /c \"%s\"", bat_path);

        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        ZeroMemory(&pi, sizeof(pi));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;

        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, temp_dir, &si, &pi)) {
            DeleteFileW(bat_path);
            if (err_msg && err_cap > 0) wcsncpy(err_msg, L"포터블 자동 교체 프로세스를 실행할 수 없습니다.", err_cap - 1);
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
}

bool updater_download_and_apply(
    const UpdateReleaseInfo *info,
    bool                     restart_in_tray,
    UpdateProgressFn         progress_cb,
    void                    *userdata,
    wchar_t                 *err_msg,
    size_t                   err_cap
) {
    StagedUpdate staged;
    if (!updater_download_and_stage(info, &staged, progress_cb, userdata, err_msg, err_cap)) {
        return false;
    }
    return updater_launch_staged(&staged, true, restart_in_tray, err_msg, err_cap);
}
