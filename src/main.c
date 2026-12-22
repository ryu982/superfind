#include "common.h"
#include "updater.h"
#include "ui.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    sw_common_init();

    /* 1. Native Self-Updater Helper Mode (--apply-update-job "<job.json>")
     * Runs immediately BEFORE single-instance IPC, settings, or main UI initialization! */
    wchar_t job_path[MAX_PATH * 2] = {0};
    if (updater_extract_job_arg(lpCmdLine, job_path, SW_ARRAY_LEN(job_path))) {
        return updater_run_helper_mode(hInstance, job_path);
    }

    /* 2. Active Updater Mutex Guard — BEFORE Single-Instance Mutex & Named Pipe IPC!
     * Prevents launching an old copy or colliding with installer during rapid re-clicks. */
    if (updater_handle_active_update_reclick(lpCmdLine)) {
        return 0;
    }

    /* 3. Startup Pending Submarine Patch (e.g. Portable start with staged pending_update.json) */
    if (updater_try_apply_pending_on_startup(lpCmdLine)) {
        return 0;
    }

    return ui_run_app(hInstance, nCmdShow, lpCmdLine);
}
