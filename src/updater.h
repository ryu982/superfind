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

/* Progress callback during download (0..100, bytes_done, bytes_total) */
typedef void (*UpdateProgressFn)(int percent, uint64_t bytes_done, uint64_t bytes_total, void *userdata);

/* Parse "v1.2.3" or "1.2.3" -> returns >0 if remote > local, 0 if equal, <0 if remote < local */
int updater_compare_versions(const wchar_t *remote_ver, const wchar_t *local_ver);

/* Detect whether current SuperFind.exe is an installed copy (has Uninstall.exe / Uninstall reg) */
bool updater_is_installed_copy(wchar_t *out_install_dir, size_t dir_cap);

/* Query GitHub Releases latest API over HTTPS (WinHTTP, blocking — call on worker thread!) */
bool updater_check_latest(UpdateReleaseInfo *out_info, const wchar_t *current_ver_override);

/*
 * Download the appropriate release asset (Setup installer if installed, portable SuperFind.exe otherwise),
 * verify PE header + GitHub SHA-256 digest (BCrypt CNG), and launch the in-place upgrade process.
 * Returns true if the upgrade process was launched and the caller should now exit cleanly.
 */
bool updater_download_and_apply(
    const UpdateReleaseInfo *info,
    bool                     restart_in_tray,
    UpdateProgressFn         progress_cb,
    void                    *userdata,
    wchar_t                 *err_msg,
    size_t                   err_cap
);

#endif /* SUPERFIND_UPDATER_H */
