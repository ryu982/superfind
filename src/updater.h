#ifndef SUPERFIND_UPDATER_H
#define SUPERFIND_UPDATER_H

#include "common.h"
#include "version.h"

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
    bool    ready;
    bool    use_installer;
    wchar_t version[32];
    wchar_t file_path[MAX_PATH + 64];
    wchar_t install_dir[MAX_PATH];
} StagedUpdate;

/* Progress callback during download (0..100, bytes_done, bytes_total) */
typedef void (*UpdateProgressFn)(int percent, uint64_t bytes_done, uint64_t bytes_total, void *userdata);

/* Parse "v1.2.3" or "1.2.3" -> returns >0 if remote > local, 0 if equal, <0 if remote < local */
int updater_compare_versions(const wchar_t *remote_ver, const wchar_t *local_ver);

/* Detect whether current SuperFind.exe is an installed copy (has Uninstall.exe / Uninstall reg) */
bool updater_is_installed_copy(wchar_t *out_install_dir, size_t dir_cap);

/* Anti-loop safety guard: returns true if silent update to target_version was already attempted < 30 min ago */
bool updater_should_skip_silent_retry(const wchar_t *target_version);

/* Delete leftover %TEMP%\SuperFind-Update-*.exe files from prior silent updates */
void updater_cleanup_temp_files(void);

/* Query GitHub Releases latest API over HTTPS (WinHTTP, blocking — call on worker thread!) */
bool updater_check_latest(UpdateReleaseInfo *out_info, const wchar_t *current_ver_override);

/*
 * Phase 1 (Silent Background Staging):
 * Download the appropriate release asset (Setup installer if installed, portable SuperFind.exe otherwise),
 * verify PE header + GitHub SHA-256 digest (BCrypt CNG), and populate out_staged without disrupting UI.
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
 * Phase 2 (Silent In-Place Apply):
 * Launch the verified staged update in silent /UPDATE mode (or portable swap script).
 * Returns true if the updater process was launched and the caller should now exit cleanly.
 */
bool updater_launch_staged(
    const StagedUpdate *staged,
    bool                restart_after,
    bool                restart_in_tray,
    wchar_t            *err_msg,
    size_t              err_cap
);

/* Convenience combined download + immediate apply (used by manual check / tests) */
bool updater_download_and_apply(
    const UpdateReleaseInfo *info,
    bool                     restart_in_tray,
    UpdateProgressFn         progress_cb,
    void                    *userdata,
    wchar_t                 *err_msg,
    size_t                   err_cap
);

#endif /* SUPERFIND_UPDATER_H */
