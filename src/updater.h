#ifndef SUPERFIND_UPDATER_H
#define SUPERFIND_UPDATER_H

#include "common.h"
#include "version.h"

/* Named kernel synchronization & single-instance IPC identifiers */
#define SF_UPDATER_MUTEX_NAME     L"Local\\SuperFind_ActiveUpdater_Mutex"
#define SF_SINGLE_INST_MUTEX      L"Local\\SuperFind_SingleInstance_Mutex_2026"
#define SF_SINGLE_INST_PIPE       L"\\\\.\\pipe\\SuperFind_SingleInstance_IPC"
#define SF_UPDATER_WND_CLASS      L"SuperFindUpdaterProgressWnd"
#define WM_APP_UPD_RELAUNCH_REQ   (WM_APP + 61)

typedef enum UpdateCheckStatus {
    UPDATE_STATUS_UP_TO_DATE = 0,
    UPDATE_STATUS_AVAILABLE  = 1,
    UPDATE_STATUS_NET_ERROR  = 2
} UpdateCheckStatus;

typedef struct UpdateReleaseInfo {
    UpdateCheckStatus status;
    bool              manual_trigger;
    bool              is_installed_mode;
    wchar_t           current_version[32];
    wchar_t           latest_version[32];
    wchar_t           release_url[256];
    wchar_t           release_notes[1024];

    wchar_t           installer_name[128];
    wchar_t           installer_url[512];
    wchar_t           installer_sha256[72];
    uint64_t          installer_size;

    wchar_t           portable_name[128];
    wchar_t           portable_url[512];
    wchar_t           portable_sha256[72];
    uint64_t          portable_size;

    wchar_t           error_msg[256];
} UpdateReleaseInfo;

typedef struct StagedUpdate {
    bool     ready;
    bool     use_installer;
    wchar_t  version[32];
    wchar_t  file_path[MAX_PATH + 64];
    wchar_t  install_dir[MAX_PATH];
    wchar_t  target_exe[MAX_PATH];
    uint64_t expected_size;
    wchar_t  sha256[72];
} StagedUpdate;

typedef struct UpdateSessionState {
    bool    valid;
    wchar_t query[512];
    uint8_t selected_cat;
    bool    opt_virtual;
    bool    opt_case;
    bool    opt_path;
    bool    opt_regex;
} UpdateSessionState;

/* Progress callback during download (0..100, bytes_done, bytes_total) */
typedef void (*UpdateProgressFn)(int percent, uint64_t bytes_done, uint64_t bytes_total, void *userdata);

/* Parse "v1.2.3" or "1.2.3" -> returns >0 if remote > local, 0 if equal, <0 if remote < local */
int updater_compare_versions(const wchar_t *remote_ver, const wchar_t *local_ver);

/* Detect whether current SuperFind.exe is an installed copy (has Uninstall.exe / Uninstall reg) */
bool updater_is_installed_copy(wchar_t *out_install_dir, size_t dir_cap);

/* Read actual PE product/file version via Windows version.dll (VS_FIXEDFILEINFO) */
bool updater_read_pe_version(const wchar_t *exe_path, wchar_t *out_ver, size_t cap);

/* Anti-loop safety guard: returns true if silent update to target_version was already attempted < 30 min ago */
bool updater_should_skip_silent_retry(const wchar_t *target_version);
void updater_record_attempt(const wchar_t *target_version);
void updater_clear_attempt_stamp(void);

/* Persist/load/clear pending_update.json and relaunch_session.json under %LOCALAPPDATA%\SuperFind */
bool updater_save_pending(const StagedUpdate *staged);
bool updater_load_pending(StagedUpdate *out_staged);
void updater_clear_pending(void);
bool updater_save_session_state(const UpdateSessionState *st);
bool updater_consume_session_state(UpdateSessionState *out_st);

/* Timestamped diagnostic logger -> %LOCALAPPDATA%\SuperFind\updater.log */
void updater_log_w(const wchar_t *fmt, ...);

/* Clean up leftover %TEMP%\SuperFind_Updater_*.exe, job JSONs, <cur_exe>.old, and stale temp packages */
void updater_cleanup_temp_files(void);

/* Query GitHub Releases latest API over HTTPS (WinHTTP, blocking — call on worker thread!) */
bool updater_check_latest(UpdateReleaseInfo *out_info, const wchar_t *current_ver_override);

/*
 * Phase 1 (Silent Background Staging):
 * Download the appropriate release asset (Setup installer if installed, portable SuperFind.exe otherwise),
 * verify PE header + GitHub SHA-256 digest (BCrypt CNG), persist pending_update.json, and populate out_staged.
 */
bool updater_download_and_stage(
    const UpdateReleaseInfo *info,
    StagedUpdate            *out_staged,
    UpdateProgressFn         progress_cb,
    void                    *userdata,
    wchar_t                 *err_msg,
    size_t                   err_cap
);

/*
 * Phase 2 (100% Native C11 Win32 Self-Helper Apply — ZERO .cmd/.ps1 scripts!):
 * Copies current SuperFind.exe to %TEMP%\SuperFind_Updater_<pid>.exe, writes job JSON,
 * launches --apply-update-job "<job.json>", and waits until the helper holds SF_UPDATER_MUTEX_NAME.
 */
bool updater_launch_staged_helper(
    const StagedUpdate *staged,
    bool                restart_after,
    bool                restart_in_tray,
    bool                show_progress,
    const wchar_t      *extra_relaunch_args,
    wchar_t            *err_msg,
    size_t              err_cap
);

/* Fast-path startup hooks (called at the very top of wWinMain before UI / Single-Instance IPC) */
bool updater_extract_job_arg(const wchar_t *raw_cmdline, wchar_t *out_job_path, size_t cap);
int  updater_run_helper_mode(HINSTANCE hInstance, const wchar_t *job_path);
bool updater_is_active_running(void);
bool updater_handle_active_update_reclick(const wchar_t *raw_cmdline);
bool updater_try_apply_pending_on_startup(const wchar_t *raw_cmdline);

/* Shared minimal UTF-8 JSON string helper used by both updater.c and updater_helper.c */
const char *updater_json_skip_ws(const char *p);
const char *updater_json_parse_string_u8(const char *p, char *out, size_t out_cap);
const char *updater_json_skip_value(const char *p);

#endif /* SUPERFIND_UPDATER_H */
