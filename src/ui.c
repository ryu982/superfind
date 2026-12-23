#include "ui.h"
#include "drives.h"
#include "index.h"
#include "search.h"
#include "watcher.h"
#include "settings.h"
#include "settings_ui.h"
#include "updater.h"
#include "../res/resource.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#define HOTKEY_ID_GLOBAL        1
#define TIMER_ID_SEARCH          1
#define TIMER_ID_WATCH_SYNC      2
#define TIMER_ID_LIVE_PULSE      3
#define TIMER_ID_AUTO_UPDATE     4
#define TIMER_ID_PERIODIC_UPDATE 5
#define TIMER_ID_UPDATER_CLEANUP 6
#define TIMER_ID_TRAY_RETRY      7
#define TIMER_ID_HOTKEY_GUARD    8

#define IDC_LIST_HEADER          1090
#define SWLVM_GETITEMCOUNT       (WM_APP + 50)
#define WM_APP_INIT_TRAY         (WM_APP + 20)
#define WM_APP_UPDATE_CHECK_DONE (WM_APP + 21)
#define WM_APP_UPDATE_PROGRESS   (WM_APP + 22)
#define WM_APP_UPDATE_APPLY_DONE (WM_APP + 23)
#define WM_APP_UPDATE_STAGED     (WM_APP + 24)
#define WM_APP_IPC_ACTIVATE      (WM_APP + 25)

/* Modern Clean Color Palette */
#define COL_BG_HEADER           RGB(246, 248, 252)
#define COL_BORDER_LINE         RGB(222, 227, 236)
#define COL_ACCENT_BLUE         RGB(15, 108, 214)
#define COL_ACCENT_BLUE_BG      RGB(228, 240, 255)
#define COL_VIRTUAL_TEAL        RGB(10, 135, 112)
#define COL_VIRTUAL_BG          RGB(223, 247, 241)
#define COL_PILL_OFF_BG         RGB(255, 255, 255)
#define COL_PILL_OFF_BORDER     RGB(208, 214, 224)
#define COL_PILL_OFF_TEXT       RGB(95, 104, 118)
#define COL_TEXT_MAIN           RGB(24, 28, 36)
#define COL_TEXT_SUB            RGB(92, 100, 114)
#define COL_ROW_ALT             RGB(249, 251, 254)
#define COL_ROW_HOVER           RGB(238, 246, 255)
#define COL_ROW_SEL_BG          RGB(213, 232, 255)
#define COL_ROW_SEL_BORDER      RGB(145, 190, 245)
#define COL_HIGHLIGHT_TEXT      RGB(185, 38, 12)
#define COL_HIGHLIGHT_BG        RGB(255, 241, 194)

#define ICON_CACHE_SLOTS        512
#define VLIST_COL_COUNT         5

typedef struct IconCacheSlot {
    char  ext[16];
    int   icon_idx;
    HICON hicon;
    bool  used;
} IconCacheSlot;

typedef struct IndexJobCancel {
    volatile LONG cancelled;
    volatile LONG ref_count;
} IndexJobCancel;

typedef struct SearchDelivery {
    SearchResult *res;
    FileIndex    *idx_ref;
    LONG          token;
} SearchDelivery;

typedef struct AppState {
    HINSTANCE       hInst;
    HWND            hwndMain;
    HWND            hwndEdit;
    HWND            hwndClearBtn;
    HWND            hwndAddDirBtn;
    HWND            hwndReindexBtn;
    HWND            hwndList;
    HWND            hwndHeader;
    HWND            hwndStatus;

    HWND            hwndCatBtns[IDC_CAT_COUNT];
    HWND            hwndOptVirtual;
    HWND            hwndOptCase;
    HWND            hwndOptPath;
    HWND            hwndOptRegex;

    HWND            hwndMenuBtns[IDC_MENU_BTN_COUNT];
    HWND            hwndZoomOutBtn;
    HWND            hwndZoomPctBtn;
    HWND            hwndZoomInBtn;
    int             menuBarHeight;
    int             activeMenuIdx;

    HWND            hwndDriveBtns[MAX_DRIVE_SOURCES];
    uint32_t        drive_btn_count;

    UINT            dpi;
    HFONT           fontRegular;
    HFONT           fontBold;
    HFONT           fontSearch;
    HFONT           fontSmall;
    HBRUSH          brHeaderBg;
    HBRUSH          brMenuBg;
    HICON           hAppIcon;

    HIMAGELIST      sysImgList;
    HIMAGELIST      sysImgListLarge;
    int             folderIconIdx;
    int             localDriveIconIdx;
    int             virtualDriveIconIdx;
    int             defaultFileIconIdx;
    HICON           hFolderIcon;
    HICON           hLocalDriveIcon;
    HICON           hVirtualDriveIcon;
    HICON           hDefaultFileIcon;
    bool            iconUsingLarge;
    IconCacheSlot   iconCache[ICON_CACHE_SLOTS];

    /* Pure C Virtual ListView State (Zero comctl32 SysListView32 UIA hangs!) */
    int             baseColWidths[VLIST_COL_COUNT];
    int             colWidths[VLIST_COL_COUNT];
    int             headerHeight;
    int             rowHeight;
    int             topRow;
    int             selectedRow;
    int             hoverRow;
    int             scrollX;
    bool            trackingMouse;

    /* Core Data: Lock-Free Paged Snapshot + Tiny Pointer-Only Lock (~10ns) */
    DriveManager    driveMgr;
    SRWLOCK         ptrLock;
    FileIndex      *activeIndex;
    SearchResult   *currentResult;
    LiveWatcher    *watcher;

    /* Search UI State */
    uint8_t         selectedCat;
    bool            optVirtualOnly;
    bool            optMatchCase;
    bool            optMatchPath;
    bool            optRegex;
    SortColumn      sortCol;
    bool            sortAsc;

    /* Persistent Background Search Thread */
    CRITICAL_SECTION    searchQueueLock;
    CONDITION_VARIABLE  searchQueueCv;
    HANDLE              searchThread;
    SearchParams        pendingParams;
    bool                hasPendingSearch;
    bool                shuttingDown;
    volatile LONG       searchToken;

    /* Asynchronous Background Indexing Tracking */
    IndexJobCancel *currentJobCancel;
    volatile LONG   activeJobGen;
    volatile LONG   isIndexing;
    volatile LONG   isStreamingLive;
    CRITICAL_SECTION statusTextLock;
    wchar_t         indexingStatus[180];

    /* System Tray, Menu & Settings */
    HMENU           hMenuBar;
    AppSettings     settings;
    NOTIFYICONDATAW nid;
    bool            trayAdded;
    int             trayRetryCount;
    UINT            msgTaskbarCreated;
    bool            hotkeyRegistered;
    HHOOK           hLowLevelKeyHook;
    bool            llHotkeyHeld;
    DWORD           llHotkeyLastTick;
    bool            endingSession;
    bool            settingsOpen;
    bool            comInitialized;
    UINT            livePulseMs;
    volatile LONG   updateBusy;
    StagedUpdate    stagedUpdate;
    bool            silentPatchLaunched;
    bool            updatingShutdown;
    bool            relaunchFocus;
    wchar_t         startupQueryArg[512];
    HANDLE          hSingleInstanceMutex;
    HANDLE          hIpcThread;
    HANDLE          hIpcStopEvent;
    volatile LONG   ipcStopped;
    WNDPROC         origEditProc;
} AppState;

static AppState g_app;

static inline int ui_zoom_pct(void) {
    int z = (int)g_app.settings.ui_zoom_pct;
    return (z >= 70 && z <= 200) ? z : 100;
}

static inline int dpi_scale(int px) {
    int d = (int)(g_app.dpi ? g_app.dpi : 96);
    int v = MulDiv(MulDiv(px, d, 96), ui_zoom_pct(), 100);
    return (px > 0 && v < 1) ? 1 : v;
}

static IndexJobCancel *job_cancel_create(void) {
    IndexJobCancel *c = (IndexJobCancel *)calloc(1, sizeof(IndexJobCancel));
    if (c) c->ref_count = 1;
    return c;
}

static IndexJobCancel *job_cancel_retain(IndexJobCancel *c) {
    if (c) InterlockedIncrement(&c->ref_count);
    return c;
}

static void job_cancel_release(IndexJobCancel *c) {
    if (c && InterlockedDecrement(&c->ref_count) == 0) free(c);
}

static FileIndex *retain_active_index_for_worker(AppState *app) {
    AcquireSRWLockShared(&app->ptrLock);
    FileIndex *idx = index_retain(app->activeIndex);
    ReleaseSRWLockShared(&app->ptrLock);
    return idx;
}

static void set_indexing_status(AppState *app, const wchar_t *text) {
    EnterCriticalSection(&app->statusTextLock);
    wcsncpy(app->indexingStatus, text ? text : L"", SW_ARRAY_LEN(app->indexingStatus) - 1);
    app->indexingStatus[SW_ARRAY_LEN(app->indexingStatus) - 1] = L'\0';
    LeaveCriticalSection(&app->statusTextLock);
}

static void get_indexing_status(AppState *app, wchar_t *out, size_t cap) {
    EnterCriticalSection(&app->statusTextLock);
    wcsncpy(out, app->indexingStatus, cap - 1);
    out[cap - 1] = L'\0';
    LeaveCriticalSection(&app->statusTextLock);
}

/* Forward declarations */
static void trigger_search(AppState *app);
static void rebuild_drive_buttons(AppState *app);
static void layout_main_window(AppState *app);
static void vlist_sync_scrollbars(AppState *app);
static void vlist_ensure_visible(AppState *app, int row);
static void vlist_select_row(AppState *app, int row);
static void launch_async_index_job(AppState *app, bool is_initial_bootstrap, bool force_rescan, bool use_current_dm);
static void action_open_selected(AppState *app);
static void action_open_containing_folder(AppState *app);
static void action_copy_full_path(AppState *app);
static void action_copy_file_hdrop(AppState *app);
static void action_show_properties(AppState *app);
static void action_delete_to_recycle(AppState *app);
static void action_show_help(AppState *app);
static void action_show_about(AppState *app);
static void action_open_settings(AppState *app);
static void sync_menu_checkmarks(AppState *app);
static void apply_global_hotkey(AppState *app, bool warn_on_fail);
static void show_item_context_menu(AppState *app, POINT ptScreen);
static void apply_ui_zoom(AppState *app, int new_pct, bool save_ini, bool force_refresh);
static void open_top_menu_popup(AppState *app, int menu_idx);
static HMENU build_main_menubar(void);

/* =========================================================================
 * Zero-I/O Scalable System File Icon Cache (Small 16px + Large 32px)
 * ========================================================================= */

static void ensure_com_init(AppState *app) {
    if (!app->comInitialized) {
        if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
            app->comInitialized = true;
        }
    }
}

static HIMAGELIST active_icon_imglist(const AppState *app) {
    if (app->iconUsingLarge && app->sysImgListLarge) return app->sysImgListLarge;
    return app->sysImgList;
}

static void icon_cache_release_hicons(AppState *app) {
    if (app->hFolderIcon)       { DestroyIcon(app->hFolderIcon);       app->hFolderIcon = NULL; }
    if (app->hLocalDriveIcon)   { DestroyIcon(app->hLocalDriveIcon);   app->hLocalDriveIcon = NULL; }
    if (app->hVirtualDriveIcon) { DestroyIcon(app->hVirtualDriveIcon); app->hVirtualDriveIcon = NULL; }
    if (app->hDefaultFileIcon)  { DestroyIcon(app->hDefaultFileIcon);  app->hDefaultFileIcon = NULL; }
    for (int i = 0; i < ICON_CACHE_SLOTS; i++) {
        if (app->iconCache[i].hicon) {
            DestroyIcon(app->iconCache[i].hicon);
            app->iconCache[i].hicon = NULL;
        }
    }
}

static void icon_cache_refresh_resolution(AppState *app) {
    if (!app->sysImgList) return;
    bool want_large = (dpi_scale(16) > 18) && (app->sysImgListLarge != NULL);
    if (app->hFolderIcon && want_large == app->iconUsingLarge) return;

    icon_cache_release_hicons(app);
    app->iconUsingLarge = want_large;
    HIMAGELIST src = active_icon_imglist(app);
    if (!src) return;

    app->hFolderIcon       = ImageList_GetIcon(src, app->folderIconIdx,       ILD_TRANSPARENT);
    app->hLocalDriveIcon   = ImageList_GetIcon(src, app->localDriveIconIdx,   ILD_TRANSPARENT);
    app->hVirtualDriveIcon = ImageList_GetIcon(src, app->virtualDriveIconIdx, ILD_TRANSPARENT);
    app->hDefaultFileIcon  = ImageList_GetIcon(src, app->defaultFileIconIdx,  ILD_TRANSPARENT);
    for (int i = 0; i < ICON_CACHE_SLOTS; i++) {
        if (app->iconCache[i].used) {
            app->iconCache[i].hicon = ImageList_GetIcon(src, app->iconCache[i].icon_idx, ILD_TRANSPARENT);
        }
    }
}

static void icon_cache_init(AppState *app) {
    if (app->sysImgList) return;
    ensure_com_init(app);

    /* Use a plain directory name (NOT "C:\\", which returns the C: drive icon!) to obtain the Windows folder icon */
    SHFILEINFOW sfi;
    ZeroMemory(&sfi, sizeof(sfi));
    app->sysImgList = (HIMAGELIST)SHGetFileInfoW(
        L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES
    );
    app->folderIconIdx = sfi.iIcon;

    ZeroMemory(&sfi, sizeof(sfi));
    app->sysImgListLarge = (HIMAGELIST)SHGetFileInfoW(
        L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES
    );

    /* Prefer the official Windows Shell stock yellow folder icon (SIID_FOLDER) */
    SHSTOCKICONINFO sii;
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &sii)) &&
        sii.iSysImageIndex >= 0) {
        app->folderIconIdx = sii.iSysImageIndex;
    }

    /* Stock drive icons for top-level drive root rows (C:, G:, W:) */
    app->localDriveIconIdx   = app->folderIconIdx;
    app->virtualDriveIconIdx = app->folderIconIdx;
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DRIVEFIXED, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &sii)) &&
        sii.iSysImageIndex >= 0) {
        app->localDriveIconIdx = sii.iSysImageIndex;
    }
    ZeroMemory(&sii, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (SUCCEEDED(SHGetStockIconInfo(SIID_DRIVENET, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &sii)) &&
        sii.iSysImageIndex >= 0) {
        app->virtualDriveIconIdx = sii.iSysImageIndex;
    }

    ZeroMemory(&sfi, sizeof(sfi));
    SHGetFileInfoW(
        L"file.dat", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES
    );
    app->defaultFileIconIdx = sfi.iIcon;

    icon_cache_refresh_resolution(app);
}

static HICON icon_cache_get_hicon(AppState *app, const char *ext_u8, uint16_t ext_len, bool is_dir) {
    if (is_dir) return app->hFolderIcon;
    if (ext_len == 0 || ext_len >= 15) return app->hDefaultFileIcon;

    char low[16];
    uint32_t h = 2166136261u;
    for (uint16_t i = 0; i < ext_len; i++) {
        unsigned char c = sw_ascii_lower((unsigned char)ext_u8[i]);
        low[i] = (char)c;
        h ^= c;
        h *= 16777619u;
    }
    low[ext_len] = '\0';

    uint32_t slot = h & (ICON_CACHE_SLOTS - 1u);
    for (uint32_t probe = 0; probe < 16; probe++) {
        IconCacheSlot *s = &app->iconCache[(slot + probe) & (ICON_CACHE_SLOTS - 1u)];
        if (!s->used) {
            wchar_t dummy[32], wext[16];
            sw_utf8_to_utf16(low, ext_len, wext, 16);
            _snwprintf(dummy, SW_ARRAY_LEN(dummy), L"dummy.%s", wext);

            SHFILEINFOW sfi;
            ZeroMemory(&sfi, sizeof(sfi));
            int idx = app->defaultFileIconIdx;
            if (SHGetFileInfoW(dummy, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                               SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
                idx = sfi.iIcon;
            }
            strcpy(s->ext, low);
            s->icon_idx = idx;
            HIMAGELIST src = active_icon_imglist(app);
            s->hicon = src ? ImageList_GetIcon(src, idx, ILD_TRANSPARENT) : NULL;
            s->used = true;
            return s->hicon ? s->hicon : app->hDefaultFileIcon;
        }
        if (strcmp(s->ext, low) == 0) {
            if (!s->hicon) {
                HIMAGELIST src = active_icon_imglist(app);
                if (src) s->hicon = ImageList_GetIcon(src, s->icon_idx, ILD_TRANSPARENT);
            }
            return s->hicon ? s->hicon : app->hDefaultFileIcon;
        }
    }
    return app->hDefaultFileIcon;
}

/* =========================================================================
 * Fonts & Lock-Free Status Bar
 * ========================================================================= */

static void recreate_fonts(AppState *app) {
    if (app->fontRegular) DeleteObject(app->fontRegular);
    if (app->fontBold)    DeleteObject(app->fontBold);
    if (app->fontSearch)  DeleteObject(app->fontSearch);
    if (app->fontSmall)   DeleteObject(app->fontSmall);

    int hReg    = -dpi_scale(13);
    int hSearch = -dpi_scale(16);
    int hSmall  = -dpi_scale(12);

    app->fontRegular = CreateFontW(hReg, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    app->fontBold    = CreateFontW(hReg, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    app->fontSearch  = CreateFontW(hSearch, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");
    app->fontSmall   = CreateFontW(hSmall, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"맑은 고딕");

    app->rowHeight     = dpi_scale(24);
    app->headerHeight  = dpi_scale(26);
    app->menuBarHeight = dpi_scale(28);
}

static void update_status_bar(AppState *app) {
    if (!app->hwndStatus) return;

    wchar_t part0[256] = {0};
    wchar_t part1[256] = {0};
    wchar_t part2[128] = {0};
    wchar_t idx_stat[180] = {0};
    get_indexing_status(app, idx_stat, SW_ARRAY_LEN(idx_stat));

    bool indexing = (InterlockedCompareExchange(&app->isIndexing, 0, 0) != 0);

    if (app->currentResult) {
        const SearchResult *r = app->currentResult;
        if (indexing && idx_stat[0]) {
            _snwprintf(part0, SW_ARRAY_LEN(part0),
                       L"결과 %u개 (가상 %u개) · %.1f ms  |  %s",
                       r->count, r->virtual_matched, r->elapsed_ms, idx_stat);
        } else {
            _snwprintf(part0, SW_ARRAY_LEN(part0),
                       L"결과 %u개 (파일 %u · 폴더 %u · 가상드라이브 %u) — %.1f ms",
                       r->count, r->total_files_matched, r->total_dirs_matched,
                       r->virtual_matched, r->elapsed_ms);
        }
    } else if (idx_stat[0]) {
        wcsncpy(part0, idx_stat, SW_ARRAY_LEN(part0) - 1);
    } else {
        wcscpy(part0, L"준비됨 (백그라운드 색인 대기)");
    }

    if (app->activeIndex) {
        uint32_t virt_drives = 0, local_drives = 0;
        for (uint32_t i = 0; i < app->driveMgr.count; i++) {
            if (app->driveMgr.sources[i].is_virtual) virt_drives++;
            else local_drives++;
        }
        LONG tf = InterlockedCompareExchange(&app->activeIndex->total_files, 0, 0);
        LONG td = InterlockedCompareExchange(&app->activeIndex->total_dirs, 0, 0);
        _snwprintf(part1, SW_ARRAY_LEN(part1),
                   L"%s: 파일 %ld · 폴더 %ld (로컬 %u, 가상 %u)",
                   indexing ? L"백그라운드 색인 중" : L"전체 색인",
                   tf, td, local_drives, virt_drives);
    } else {
        wcscpy(part1, L"드라이브 및 색인 준비 중...");
    }

    wchar_t hk_label[80] = {0};
    if (!app->settings.hotkey_enabled || app->settings.hotkey_vk == 0) {
        wcscpy(hk_label, L"단축키 꺼짐");
    } else {
        wchar_t raw_hk[64] = {0};
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, raw_hk, SW_ARRAY_LEN(raw_hk));
        if (app->hotkeyRegistered) {
            wcsncpy(hk_label, raw_hk, SW_ARRAY_LEN(hk_label) - 1);
        } else if (app->hLowLevelKeyHook) {
            _snwprintf(hk_label, SW_ARRAY_LEN(hk_label), L"%s (후크)", raw_hk);
        } else {
            wcscpy(hk_label, L"단축키 충돌");
        }
    }

    _snwprintf(part2, SW_ARRAY_LEN(part2), L"%s · %s",
               sw_is_elevated() ? L"MFT+분산크롤러" : L"저부하 분산모드",
               hk_label);

    SendMessageW(app->hwndStatus, SB_SETTEXTW, 0, (LPARAM)part0);
    SendMessageW(app->hwndStatus, SB_SETTEXTW, 1, (LPARAM)part1);
    SendMessageW(app->hwndStatus, SB_SETTEXTW, 2, (LPARAM)part2);
}

/* =========================================================================
 * Persistent Background Search Thread (Includes Sorting — Zero UI Blocking!)
 * ========================================================================= */

static void trigger_search(AppState *app) {
    if (!app->activeIndex) return;

    SearchParams sp;
    ZeroMemory(&sp, sizeof(sp));
    if (app->hwndEdit) {
        GetWindowTextW(app->hwndEdit, sp.query_text, SW_ARRAY_LEN(sp.query_text));
    }
    sp.drive_mask      = drives_get_active_mask(&app->driveMgr, app->optVirtualOnly);
    sp.virtual_only    = app->optVirtualOnly;
    sp.match_case      = app->optMatchCase;
    sp.match_path      = app->optMatchPath;
    sp.use_regex       = app->optRegex;
    sp.hide_hidden     = !app->settings.show_hidden_files;
    sp.category_filter = app->selectedCat;
    sp.sort_col        = app->sortCol;
    sp.sort_ascending  = app->sortAsc;

    InterlockedIncrement(&app->searchToken);

    EnterCriticalSection(&app->searchQueueLock);
    app->pendingParams = sp;
    app->hasPendingSearch = true;
    WakeConditionVariable(&app->searchQueueCv);
    LeaveCriticalSection(&app->searchQueueLock);
}

static DWORD WINAPI search_thread_proc(LPVOID param) {
    AppState *app = (AppState *)param;

    for (;;) {
        SearchParams sp;
        LONG token = 0;

        EnterCriticalSection(&app->searchQueueLock);
        while (!app->hasPendingSearch && !app->shuttingDown) {
            SleepConditionVariableCS(&app->searchQueueCv, &app->searchQueueLock, INFINITE);
        }
        if (app->shuttingDown) {
            LeaveCriticalSection(&app->searchQueueLock);
            break;
        }
        sp = app->pendingParams;
        app->hasPendingSearch = false;
        token = InterlockedCompareExchange(&app->searchToken, 0, 0);
        LeaveCriticalSection(&app->searchQueueLock);

        FileIndex *idx = retain_active_index_for_worker(app);
        if (!idx) continue;

        SearchResult *res = search_execute(idx, &sp, &app->searchToken, token);
        if (res) {
            SearchDelivery *deliv = (SearchDelivery *)malloc(sizeof(SearchDelivery));
            if (deliv) {
                deliv->res = res;
                deliv->idx_ref = idx;
                deliv->token = token;
                if (!PostMessageW(app->hwndMain, WM_APP_SEARCH_DONE, 0, (LPARAM)deliv)) {
                    search_result_destroy(res);
                    index_release(idx);
                    free(deliv);
                }
            } else {
                search_result_destroy(res);
                index_release(idx);
            }
        } else {
            index_release(idx);
        }
    }
    return 0;
}

/* =========================================================================
 * Asynchronous Background Bootstrap & Distributed Indexing
 * ========================================================================= */

typedef struct AsyncIndexJob {
    AppState       *app;
    IndexJobCancel *cancel;
    LONG            gen;
    bool            is_initial_bootstrap;
    bool            force_rescan;
    DriveManager    dm_override;
    bool            use_dm_override;
    bool            index_virtual_drives;
    uint32_t        workers_per_drive;
    wchar_t         exclude_dirs[512];
} AsyncIndexJob;

typedef struct IndexAttachMsg {
    FileIndex *idx;
    LONG       gen;
    bool       streaming_active;
} IndexAttachMsg;

static void on_bg_index_progress(uint32_t files, uint32_t dirs, const wchar_t *drive_badge, void *userdata) {
    AsyncIndexJob *job = (AsyncIndexJob *)userdata;
    if (InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) != 0) return;

    wchar_t buf[180];
    _snwprintf(buf, SW_ARRAY_LEN(buf), L"백그라운드 색인 중... 파일 %u개 · 폴더 %u개 (%s)",
               files, dirs, drive_badge ? drive_badge : L"");
    set_indexing_status(job->app, buf);
    if (job->app->hwndMain) {
        PostMessageW(job->app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);
    }
}

static bool post_index_attach(AppState *app, FileIndex *idx, LONG gen, bool streaming_active) {
    IndexAttachMsg *msg = (IndexAttachMsg *)malloc(sizeof(IndexAttachMsg));
    if (!msg) return false;
    msg->idx = index_retain(idx);
    msg->gen = gen;
    msg->streaming_active = streaming_active;
    if (!PostMessageW(app->hwndMain, WM_APP_INDEX_ATTACH, 0, (LPARAM)msg)) {
        index_release(msg->idx);
        free(msg);
        return false;
    }
    return true;
}

static DWORD WINAPI bg_index_job_proc(LPVOID param) {
    AsyncIndexJob *job = (AsyncIndexJob *)param;
    AppState *app = job->app;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    DriveManager dm;
    if (job->use_dm_override) {
        dm = job->dm_override;
    } else {
        set_indexing_status(app, L"백그라운드에서 드라이브 및 가상 볼륨 확인 중...");
        PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);
        drives_init(&dm);

        if (InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) != 0) goto cleanup;

        DriveManager *dm_copy = (DriveManager *)malloc(sizeof(DriveManager));
        if (dm_copy) {
            *dm_copy = dm;
            if (!PostMessageW(app->hwndMain, WM_APP_DRIVES_READY, (WPARAM)job->gen, (LPARAM)dm_copy)) {
                free(dm_copy);
            }
        }
    }

    wchar_t db_path[MAX_PATH];
    index_get_default_db_path(db_path, SW_ARRAY_LEN(db_path));

    if (job->is_initial_bootstrap && !job->force_rescan) {
        set_indexing_status(app, L"백그라운드에서 캐시 색인 로드 중...");
        PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);

        FileIndex *cached = index_load_db(db_path);
        if (cached && InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) == 0) {
            bool drives_match = (cached->drive_count == dm.count);
            if (drives_match) {
                for (uint32_t i = 0; i < dm.count; i++) {
                    if (_wcsicmp(cached->drives[i].root_path, dm.sources[i].root_path) != 0) {
                        drives_match = false;
                        break;
                    }
                }
            }
            if (drives_match) {
                post_index_attach(app, cached, job->gen, false);
                index_release(cached);
                set_indexing_status(app, L"");
                PostMessageW(app->hwndMain, WM_APP_INDEX_DONE, (WPARAM)job->gen, 0);
                goto cleanup;
            } else {
                post_index_attach(app, cached, job->gen, false);
                index_release(cached);
            }
        } else if (cached) {
            index_release(cached);
            goto cleanup;
        }
    }

    FileIndex *existing = retain_active_index_for_worker(app);
    bool stream_live = (existing == NULL);
    if (existing) index_release(existing);

    FileIndex *target = index_create();
    if (!target) goto cleanup;

    index_prepare_roots(target, &dm);

    if (stream_live) {
        post_index_attach(app, target, job->gen, true);
    }

    set_indexing_status(app, L"백그라운드 분산 인덱싱 진행 중...");
    PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);

    IndexOptions iopts;
    iopts.background_throttled = true;
    iopts.index_virtual_drives = job->index_virtual_drives;
    iopts.workers_per_drive    = job->workers_per_drive;
    iopts.exclude_dirs         = job->exclude_dirs;

    bool ok = index_populate_all_ex(
        target,
        &dm,
        &iopts,
        &job->cancel->cancelled,
        on_bg_index_progress,
        job
    );

    if (ok && InterlockedCompareExchange(&job->cancel->cancelled, 0, 0) == 0) {
        set_indexing_status(app, L"색인 캐시 저장 중...");
        PostMessageW(app->hwndMain, WM_APP_INDEX_PROGRESS, (WPARAM)job->gen, 0);
        index_save_db(target, db_path);

        if (!stream_live) {
            post_index_attach(app, target, job->gen, false);
        }
        set_indexing_status(app, L"");
        PostMessageW(app->hwndMain, WM_APP_INDEX_DONE, (WPARAM)job->gen, 0);
    }

    index_release(target);

cleanup:
    job_cancel_release(job->cancel);
    free(job);
    return 0;
}

static void launch_async_index_job(AppState *app, bool is_initial_bootstrap, bool force_rescan, bool use_current_dm) {
    if (app->currentJobCancel) {
        InterlockedExchange(&app->currentJobCancel->cancelled, 1);
        job_cancel_release(app->currentJobCancel);
        app->currentJobCancel = NULL;
    }

    IndexJobCancel *c = job_cancel_create();
    if (!c) return;
    app->currentJobCancel = c;

    LONG gen = InterlockedIncrement(&app->activeJobGen);
    InterlockedExchange(&app->isIndexing, 1);

    AsyncIndexJob *job = (AsyncIndexJob *)calloc(1, sizeof(AsyncIndexJob));
    if (!job) return;
    job->app = app;
    job->cancel = job_cancel_retain(c);
    job->gen = gen;
    job->is_initial_bootstrap = is_initial_bootstrap;
    job->force_rescan = force_rescan;
    job->use_dm_override = use_current_dm;
    job->index_virtual_drives = app->settings.index_virtual_drives;
    job->workers_per_drive    = app->settings.workers_per_drive;
    wcsncpy(job->exclude_dirs, app->settings.exclude_dirs, SW_ARRAY_LEN(job->exclude_dirs) - 1);
    if (use_current_dm) job->dm_override = app->driveMgr;

    HANDLE h = CreateThread(NULL, 0, bg_index_job_proc, job, 0, NULL);
    if (h) {
        CloseHandle(h);
    } else {
        job_cancel_release(job->cancel);
        free(job);
    }
    update_status_bar(app);
}

/* =========================================================================
 * File Operations (Lock-Free Path Lookup)
 * ========================================================================= */

static bool get_selected_entry_path(AppState *app, wchar_t *out_full, size_t cap, bool *out_is_dir) {
    int sel = app->selectedRow;
    if (sel < 0 || !app->currentResult || (uint32_t)sel >= app->currentResult->count || !app->activeIndex) {
        return false;
    }

    FileIndex *idx = app->activeIndex;
    uint32_t eidx = app->currentResult->indices[sel];
    if (eidx >= index_published_count(idx)) return false;

    if (out_is_dir) {
        *out_is_dir = (index_entry_at(idx, eidx)->flags & ENTRY_FLAG_DIR) != 0;
    }
    return index_get_full_path_w(idx, eidx, out_full, (int)cap) > 0;
}

static void action_open_selected(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;
    ensure_com_init(app);

    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.hwnd = app->hwndMain;
    sei.lpFile = path;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        sei.lpVerb = L"open";
        ShellExecuteExW(&sei);
    }
}

static void action_open_containing_folder(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;
    ensure_com_init(app);

    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
        ILFree(pidl);
    } else {
        wchar_t args[2200];
        _snwprintf(args, SW_ARRAY_LEN(args), L"/select,\"%s\"", path);
        ShellExecuteW(app->hwndMain, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
    }
}

static void copy_text_to_clipboard(HWND hwnd, const wchar_t *text) {
    if (!text) return;
    size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void *p = GlobalLock(hMem);
        if (p) {
            memcpy(p, text, bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

static void action_copy_full_path(AppState *app) {
    wchar_t path[2048];
    if (get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) {
        copy_text_to_clipboard(app->hwndMain, path);
    }
}

static void action_copy_name_only(AppState *app) {
    wchar_t path[2048];
    if (get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) {
        const wchar_t *slash = wcsrchr(path, L'\\');
        copy_text_to_clipboard(app->hwndMain, (slash && slash[1]) ? (slash + 1) : path);
    }
}

static void action_copy_file_hdrop(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;

    size_t plen = wcslen(path);
    size_t total_bytes = sizeof(DROPFILES) + (plen + 2) * sizeof(wchar_t);

    if (!OpenClipboard(app->hwndMain)) return;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, total_bytes);
    if (hMem) {
        DROPFILES *df = (DROPFILES *)GlobalLock(hMem);
        if (df) {
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            wchar_t *dst = (wchar_t *)((BYTE *)df + sizeof(DROPFILES));
            memcpy(dst, path, (plen + 1) * sizeof(wchar_t));
            dst[plen + 1] = L'\0';
            GlobalUnlock(hMem);
            SetClipboardData(CF_HDROP, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

static void action_show_properties(AppState *app) {
    wchar_t path[2048];
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path), NULL)) return;
    ensure_com_init(app);

    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = app->hwndMain;
    sei.lpVerb = L"properties";
    sei.lpFile = path;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

static void action_delete_to_recycle(AppState *app) {
    wchar_t path[2048];
    ZeroMemory(path, sizeof(path));
    if (!get_selected_entry_path(app, path, SW_ARRAY_LEN(path) - 2, NULL)) return;

    size_t len = wcslen(path);
    path[len + 1] = L'\0';

    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    op.hwnd = app->hwndMain;
    op.wFunc = FO_DELETE;
    op.pFrom = path;
    op.fFlags = FOF_ALLOWUNDO;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        SetTimer(app->hwndMain, TIMER_ID_WATCH_SYNC, 150, NULL);
    }
}

static void action_add_custom_directory(AppState *app) {
    ensure_com_init(app);
    wchar_t chosen[MAX_PATH] = {0};
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = app->hwndMain;
    bi.lpszTitle = L"검색에 추가할 가상 드라이브 폴더 또는 네트워크 경로를 선택하세요:";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI | BIF_EDITBOX;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        if (SHGetPathFromIDListW(pidl, chosen) && chosen[0]) {
            if (drives_add_custom_path(&app->driveMgr, chosen)) {
                rebuild_drive_buttons(app);
                layout_main_window(app);
                launch_async_index_job(app, false, true, true);
            } else {
                MessageBoxW(app->hwndMain, L"이미 등록되어 있거나 접근할 수 없는 경로입니다.", L"SuperFind", MB_ICONINFORMATION);
            }
        }
        CoTaskMemFree(pidl);
    }
}

static void action_export_csv(AppState *app) {
    if (!app->currentResult || app->currentResult->count == 0 || !app->activeIndex) {
        MessageBoxW(app->hwndMain, L"내보낼 검색 결과가 없습니다.", L"SuperFind", MB_ICONINFORMATION);
        return;
    }

    wchar_t file_buf[MAX_PATH] = L"search_results.csv";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->hwndMain;
    ofn.lpstrFilter = L"CSV 파일 (*.csv)\0*.csv\0모든 파일 (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (!GetSaveFileNameW(&ofn)) return;

    FILE *fp = _wfopen(file_buf, L"wb");
    if (!fp) {
        MessageBoxW(app->hwndMain, L"파일을 저장할 수 없습니다.", L"SuperFind", MB_ICONERROR);
        return;
    }

    fwrite("\xEF\xBB\xBF", 1, 3, fp);
    fprintf(fp, "\"이름\",\"경로\",\"크기(Bytes)\",\"수정한 날짜\",\"드라이브 구분\"\r\n");

    FileIndex *idx = app->activeIndex;
    uint32_t pub = index_published_count(idx);
    for (uint32_t i = 0; i < app->currentResult->count; i++) {
        uint32_t eidx = app->currentResult->indices[i];
        if (eidx >= pub) continue;
        const FileEntry *fe = index_entry_at(idx, eidx);
        const char *name = index_name_at(idx, fe->name_offset);
        char parent_u8[2048];
        index_get_parent_path_utf8(idx, eidx, parent_u8, sizeof(parent_u8));
        wchar_t dt_w[64];
        char dt_u8[64];
        sw_format_filetime(fe->mtime, dt_w, SW_ARRAY_LEN(dt_w));
        sw_utf16_to_utf8(dt_w, -1, dt_u8, sizeof(dt_u8));
        const char *kind = (fe->flags & ENTRY_FLAG_VIRTUAL) ? "가상 드라이브" : "로컬 디스크";

        fprintf(fp, "\"%s\",\"%s\",%llu,\"%s\",\"%s\"\r\n",
                name, parent_u8, (unsigned long long)fe->size, dt_u8, kind);
    }
    fclose(fp);
    MessageBoxW(app->hwndMain, L"CSV 내보내기가 완료되었습니다.", L"SuperFind", MB_ICONINFORMATION);
}

static void action_relaunch_as_admin(AppState *app) {
    if (sw_is_elevated()) {
        MessageBoxW(app->hwndMain, L"이미 관리자 권한(NTFS MFT 초고속 모드)으로 실행 중입니다.", L"SuperFind", MB_ICONINFORMATION);
        return;
    }
    wchar_t exe_path[MAX_PATH];
    GetModuleFileNameW(NULL, exe_path, MAX_PATH);
    HINSTANCE h = ShellExecuteW(app->hwndMain, L"runas", exe_path, NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)h > 32) {
        DestroyWindow(app->hwndMain);
    }
}

static void action_show_help(AppState *app) {
    wchar_t hk_str[64] = L"사용 안 함";
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
    }

    wchar_t msg[2048];
    _snwprintf(msg, SW_ARRAY_LEN(msg),
        L"[SuperFind 초고속 검색 문법]\n"
        L"• 공백 (AND 검색):  보고서 2026 pdf\n"
        L"• | (OR 검색):  jpg | png | webp\n"
        L"• ! (제외 검색):  config !temp !node_modules\n"
        L"• \"...\" (정확한 구문):  \"최종 기획안\"\n"
        L"• 와일드카드:  *.c   test_??.log\n"
        L"• 가상드라이브 전용:  virtual:   (또는 로컬만: local:)\n"
        L"• 특정 드라이브:  G:  또는  W:\\문서\n"
        L"• 확장자 필터:  ext:pdf;docx;xlsx;hwp\n"
        L"• 종류 필터:  folder:  file:  doc:  pic:  video:  audio:  zip:  code:\n"
        L"• 크기 필터:  size:>100mb   size:10kb..5mb   size:0\n"
        L"• 날짜 필터:  dm:today   dm:week   dm:month   dm:>2026-01-01\n"
        L"• 정규식:  regex:^src_.*\\.(c|h)$\n\n"
        L"[주요 단축키]\n"
        L"• %s : 어디서나 SuperFind 창 호출 (환경설정에서 변경 가능)\n"
        L"• Ctrl + '+' / '-' / '0' (또는 Ctrl + 마우스 휠) : 메뉴·리본·아이콘·글자 확대/축소/100%%\n"
        L"• Ctrl + , : 환경설정 열기\n"
        L"• Enter : 파일/폴더 열기\n"
        L"• Ctrl + Enter : 파일이 있는 폴더 열기 및 선택\n"
        L"• Ctrl + Shift + C : 전체 경로 복사\n"
        L"• Ctrl + C : 파일을 클립보드에 복사\n"
        L"• Alt + Enter : 파일 속성 보기\n"
        L"• Ctrl + Q : 완전히 종료\n"
        L"• F5 : 백그라운드 전체 드라이브 재색인",
        hk_str
    );
    MessageBoxW(app->hwndMain, msg, L"SuperFind 검색 문법 및 단축키 안내", MB_ICONINFORMATION);
}

static void action_show_about(AppState *app) {
    wchar_t hk_str[64] = L"사용 안 함";
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
    }
    wchar_t msg[512];
    _snwprintf(msg, SW_ARRAY_LEN(msg),
        L"SuperFind v%s (Pure C11 / Win32 Native)\n\n"
        L"• 로컬 NTFS(MFT) 및 가상 드라이브(Google Drive, NAVER WORKS, SUBST 등) 초고속 검색\n"
        L"• 락 프리 페이지 아레나 & 저부하 백그라운드 분산 인덱싱\n"
        L"• GitHub Releases 자동 업데이트 확인 지원\n"
        L"• 현재 전역 호출 단축키: %s\n"
        L"• 환경설정 단축키: Ctrl + ,",
        SF_VERSION_STR_W, hk_str
    );
    MessageBoxW(app->hwndMain, msg, L"SuperFind 정보", MB_ICONINFORMATION);
}

/* =========================================================================
 * Background GitHub Releases Auto-Updater (WinHTTP + CNG SHA-256)
 * Runs completely off the UI thread with delay-loaded DLLs (0ms boot cost!)
 * ========================================================================= */

typedef struct UpdateCheckJob {
    AppState *app;
    bool      manual;
} UpdateCheckJob;

typedef struct UpdateApplyJob {
    AppState         *app;
    UpdateReleaseInfo info;
    bool              restart_in_tray;
} UpdateApplyJob;

typedef struct UpdateApplyResult {
    bool         ok;
    bool         restart_in_tray;
    StagedUpdate staged;
    wchar_t      error_msg[256];
} UpdateApplyResult;

/* =========================================================================
 * Single-Instance Named Pipe IPC (Immediately Stopped on Update Shutdown!)
 * ========================================================================= */

static void parse_cli_flags_and_query(
    const wchar_t *raw_cmdline,
    bool          *out_tray,
    bool          *out_show,
    bool          *out_relaunch_focus,
    wchar_t       *out_query,
    size_t         query_cap
) {
    if (out_tray) *out_tray = false;
    if (out_show) *out_show = false;
    if (out_relaunch_focus) *out_relaunch_focus = false;
    if (out_query && query_cap > 0) out_query[0] = L'\0';
    if (!raw_cmdline || !raw_cmdline[0]) return;

    size_t len = wcslen(raw_cmdline);
    wchar_t *full = (wchar_t *)malloc((len + 32u) * sizeof(wchar_t));
    if (!full) return;
    _snwprintf(full, len + 32u, L"SuperFind.exe %s", raw_cmdline);

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(full, &argc);
    free(full);
    if (!argv) return;

    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"--tray") == 0) {
            if (out_tray) *out_tray = true;
        } else if (_wcsicmp(argv[i], L"--show") == 0) {
            if (out_show) *out_show = true;
        } else if (_wcsicmp(argv[i], L"--relaunch-focus") == 0) {
            if (out_relaunch_focus) *out_relaunch_focus = true;
            if (out_show) *out_show = true;
        } else if (_wcsicmp(argv[i], L"--no-startup-update") == 0) {
            /* handled at startup */
        } else if (argv[i][0] != L'-' && out_query && query_cap > 0 && out_query[0] == L'\0') {
            wcsncpy(out_query, argv[i], query_cap - 1);
            out_query[query_cap - 1] = L'\0';
        }
    }
    LocalFree(argv);
}

static DWORD WINAPI ipc_server_thread_proc(LPVOID param) {
    AppState *app = (AppState *)param;
    HANDLE hEv = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!hEv) return 0;

    while (InterlockedCompareExchange(&app->ipcStopped, 0, 0) == 0) {
        HANDLE hPipe = CreateNamedPipeW(
            SF_SINGLE_INST_PIPE,
            PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            4, 0, 4096, 0, NULL
        );
        if (hPipe == INVALID_HANDLE_VALUE) {
            if (WaitForSingleObject(app->hIpcStopEvent, 150) == WAIT_OBJECT_0) break;
            continue;
        }

        OVERLAPPED ov;
        ZeroMemory(&ov, sizeof(ov));
        ResetEvent(hEv);
        ov.hEvent = hEv;

        BOOL connected = ConnectNamedPipe(hPipe, &ov);
        if (!connected) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE waits[2] = { app->hIpcStopEvent, hEv };
                DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (w == WAIT_OBJECT_0) {
                    CancelIoEx(hPipe, &ov);
                    CloseHandle(hPipe);
                    break;
                }
                connected = (w == WAIT_OBJECT_0 + 1);
            } else if (err == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            }
        }

        if (connected && InterlockedCompareExchange(&app->ipcStopped, 0, 0) == 0) {
            char buf[2048];
            ZeroMemory(buf, sizeof(buf));
            OVERLAPPED ovRead;
            ZeroMemory(&ovRead, sizeof(ovRead));
            ResetEvent(hEv);
            ovRead.hEvent = hEv;
            DWORD got = 0;
            BOOL rok = ReadFile(hPipe, buf, (DWORD)(sizeof(buf) - 1), &got, &ovRead);
            if (!rok && GetLastError() == ERROR_IO_PENDING) {
                HANDLE waits[2] = { app->hIpcStopEvent, hEv };
                if (WaitForMultipleObjects(2, waits, FALSE, 500) == WAIT_OBJECT_0 + 1) {
                    GetOverlappedResult(hPipe, &ovRead, &got, FALSE);
                } else {
                    CancelIoEx(hPipe, &ovRead);
                    got = 0;
                }
            }
            buf[got] = '\0';

            if (InterlockedCompareExchange(&app->ipcStopped, 0, 0) == 0 && app->hwndMain) {
                wchar_t *wargs = (wchar_t *)calloc(1024, sizeof(wchar_t));
                if (wargs) {
                    if (got > 0) sw_utf8_to_utf16(buf, (int)got, wargs, 1024);
                    if (!PostMessageW(app->hwndMain, WM_APP_IPC_ACTIVATE, 0, (LPARAM)wargs)) {
                        free(wargs);
                    }
                }
            }
        }

        DisconnectNamedPipe(hPipe);
        CloseHandle(hPipe);
    }

    CloseHandle(hEv);
    return 0;
}

static void ipc_start_server(AppState *app) {
    if (app->hIpcThread) return;
    InterlockedExchange(&app->ipcStopped, 0);
    app->hIpcStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (app->hIpcStopEvent) {
        app->hIpcThread = CreateThread(NULL, 0, ipc_server_thread_proc, app, 0, NULL);
    }
}

static void ipc_stop_server(AppState *app) {
    InterlockedExchange(&app->ipcStopped, 1);
    if (app->hIpcStopEvent) {
        SetEvent(app->hIpcStopEvent);
    }
    if (app->hIpcThread) {
        WaitForSingleObject(app->hIpcThread, 500);
        CloseHandle(app->hIpcThread);
        app->hIpcThread = NULL;
    }
    if (app->hIpcStopEvent) {
        CloseHandle(app->hIpcStopEvent);
        app->hIpcStopEvent = NULL;
    }
}

static bool ipc_send_to_existing_instance(const wchar_t *raw_cmdline) {
    HANDLE hPipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 3; attempt++) {
        hPipe = CreateFileW(SF_SINGLE_INST_PIPE, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (hPipe != INVALID_HANDLE_VALUE) break;
        if (GetLastError() == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(SF_SINGLE_INST_PIPE, 200);
        } else {
            return false;
        }
    }
    if (hPipe == INVALID_HANDLE_VALUE) return false;

    char u8[2048] = {0};
    int len = 0;
    if (raw_cmdline && raw_cmdline[0]) {
        len = WideCharToMultiByte(CP_UTF8, 0, raw_cmdline, -1, u8, (int)sizeof(u8) - 1, NULL, NULL);
        if (len > 0) len--; /* exclude NUL */
    }
    DWORD written = 0;
    WriteFile(hPipe, u8, (DWORD)(len > 0 ? len : 1), &written, NULL);
    FlushFileBuffers(hPipe);
    CloseHandle(hPipe);
    return true;
}

static DWORD WINAPI updater_delayed_cleanup_thread(LPVOID param) {
    (void)param;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    updater_cleanup_temp_files();
    return 0;
}

static DWORD WINAPI update_check_thread_proc(LPVOID param) {
    UpdateCheckJob *job = (UpdateCheckJob *)param;
    AppState *app = job->app;
    bool manual = job->manual;
    free(job);

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    UpdateReleaseInfo *res = (UpdateReleaseInfo *)calloc(1, sizeof(UpdateReleaseInfo));
    if (!res) {
        InterlockedExchange(&app->updateBusy, 0);
        return 0;
    }

    updater_check_latest(res, NULL);
    res->manual_trigger = manual;

    if (!manual) {
        /* Silent submarine auto-patch: download + SHA-256 verify + pending_update.json completely in background */
        if (res->status == UPDATE_STATUS_AVAILABLE && !updater_should_skip_silent_retry(res->latest_version)) {
            StagedUpdate *st = (StagedUpdate *)calloc(1, sizeof(StagedUpdate));
            if (st) {
                wchar_t err_buf[256] = {0};
                if (updater_download_and_stage(res, st, NULL, NULL, err_buf, SW_ARRAY_LEN(err_buf))) {
                    free(res);
                    if (!app->hwndMain || !PostMessageW(app->hwndMain, WM_APP_UPDATE_STAGED, 0, (LPARAM)st)) {
                        free(st);
                        InterlockedExchange(&app->updateBusy, 0);
                    }
                    return 0;
                }
                free(st);
            }
        }
        free(res);
        InterlockedExchange(&app->updateBusy, 0);
        return 0;
    }

    if (!app->hwndMain || !PostMessageW(app->hwndMain, WM_APP_UPDATE_CHECK_DONE, 0, (LPARAM)res)) {
        free(res);
        InterlockedExchange(&app->updateBusy, 0);
    }
    return 0;
}

static bool load_staged_from_disk_if_needed(AppState *app) {
    if (app->stagedUpdate.ready) return true;
    StagedUpdate pend;
    if (!updater_load_pending(&pend)) return false;
    if (updater_compare_versions(pend.version, SF_VERSION_STR_W) <= 0) {
        updater_clear_pending();
        return false;
    }
    wchar_t cur_exe[MAX_PATH] = {0};
    GetModuleFileNameW(NULL, cur_exe, MAX_PATH);
    if (pend.target_exe[0] && _wcsicmp(pend.target_exe, cur_exe) != 0) {
        return false;
    }
    if (GetFileAttributesW(pend.file_path) == INVALID_FILE_ATTRIBUTES) {
        updater_clear_pending();
        return false;
    }
    app->stagedUpdate = pend;
    return true;
}

static bool apply_staged_update_via_helper(
    AppState *app,
    bool      restart_after,
    bool      restart_in_tray,
    bool      show_progress
) {
    if (app->silentPatchLaunched) return false;
    if (!load_staged_from_disk_if_needed(app)) return false;

    /* 1. Immediately stop single-instance Named Pipe IPC so rapid re-clicks never hit the dying process! */
    app->updatingShutdown = true;
    ipc_stop_server(app);

    /* 2. Persist current search query & filter flags for --relaunch-focus session restoration */
    if (restart_after) {
        UpdateSessionState sess;
        ZeroMemory(&sess, sizeof(sess));
        if (app->hwndEdit) GetWindowTextW(app->hwndEdit, sess.query, SW_ARRAY_LEN(sess.query));
        sess.selected_cat = app->selectedCat;
        sess.opt_virtual  = app->optVirtualOnly;
        sess.opt_case     = app->optMatchCase;
        sess.opt_path     = app->optMatchPath;
        sess.opt_regex    = app->optRegex;
        updater_save_session_state(&sess);
    }

    /* 3. Launch 100% native self-helper (SuperFind_Updater_<pid>.exe --apply-update-job) & wait for active mutex */
    wchar_t err[256] = {0};
    if (updater_launch_staged_helper(&app->stagedUpdate, restart_after, restart_in_tray,
                                     show_progress, NULL, err, SW_ARRAY_LEN(err))) {
        app->silentPatchLaunched = true;
        /* 4. Release single-instance mutex NOW (helper already holds SF_UPDATER_MUTEX_NAME!) */
        if (app->hSingleInstanceMutex) {
            CloseHandle(app->hSingleInstanceMutex);
            app->hSingleInstanceMutex = NULL;
        }
        return true;
    }

    /* Launch failed -> clear invalid staged entry */
    ZeroMemory(&app->stagedUpdate, sizeof(app->stagedUpdate));
    updater_clear_pending();
    return false;
}

static void hide_to_tray_or_apply_update(AppState *app) {
    ShowWindow(app->hwndMain, SW_HIDE);
    if (!app->silentPatchLaunched && load_staged_from_disk_if_needed(app)) {
        if (apply_staged_update_via_helper(app, true, true, false)) {
            DestroyWindow(app->hwndMain);
        }
    }
}

static void start_update_check(AppState *app, bool manual) {
    if (InterlockedCompareExchange(&app->updateBusy, 1, 0) != 0) {
        if (manual) {
            MessageBoxW(app->hwndMain, L"이미 업데이트를 확인하거나 다운로드하는 중입니다.",
                        L"SuperFind 업데이트", MB_ICONINFORMATION);
        }
        return;
    }

    UpdateCheckJob *job = (UpdateCheckJob *)calloc(1, sizeof(UpdateCheckJob));
    if (!job) {
        InterlockedExchange(&app->updateBusy, 0);
        return;
    }
    job->app = app;
    job->manual = manual;

    if (manual) {
        set_indexing_status(app, L"GitHub 최신 버전 확인 중...");
        update_status_bar(app);
    }

    HANDLE h = CreateThread(NULL, 0, update_check_thread_proc, job, 0, NULL);
    if (h) {
        CloseHandle(h);
    } else {
        free(job);
        InterlockedExchange(&app->updateBusy, 0);
    }
}

static void on_update_dl_progress(int pct, uint64_t done, uint64_t total, void *userdata) {
    (void)done; (void)total;
    AppState *app = (AppState *)userdata;
    if (app && app->hwndMain) {
        PostMessageW(app->hwndMain, WM_APP_UPDATE_PROGRESS, (WPARAM)pct, 0);
    }
}

static DWORD WINAPI update_apply_thread_proc(LPVOID param) {
    UpdateApplyJob *job = (UpdateApplyJob *)param;
    AppState *app = job->app;

    UpdateApplyResult *ar = (UpdateApplyResult *)calloc(1, sizeof(UpdateApplyResult));
    if (ar) {
        ar->restart_in_tray = job->restart_in_tray;
        ar->ok = updater_download_and_stage(
            &job->info, &ar->staged,
            on_update_dl_progress, app,
            ar->error_msg, SW_ARRAY_LEN(ar->error_msg)
        );
        if (!app->hwndMain || !PostMessageW(app->hwndMain, WM_APP_UPDATE_APPLY_DONE, 0, (LPARAM)ar)) {
            free(ar);
            InterlockedExchange(&app->updateBusy, 0);
        }
    } else {
        InterlockedExchange(&app->updateBusy, 0);
    }
    free(job);
    return 0;
}

static void start_update_apply(AppState *app, const UpdateReleaseInfo *info) {
    UpdateApplyJob *job = (UpdateApplyJob *)calloc(1, sizeof(UpdateApplyJob));
    if (!job) {
        InterlockedExchange(&app->updateBusy, 0);
        return;
    }
    job->app = app;
    job->info = *info;
    job->restart_in_tray = !IsWindowVisible(app->hwndMain);

    wchar_t st[128];
    _snwprintf(st, SW_ARRAY_LEN(st), L"SuperFind v%s 업데이트 다운로드 중...", info->latest_version);
    set_indexing_status(app, st);
    update_status_bar(app);

    HANDLE h = CreateThread(NULL, 0, update_apply_thread_proc, job, 0, NULL);
    if (h) {
        CloseHandle(h);
    } else {
        free(job);
        InterlockedExchange(&app->updateBusy, 0);
    }
}

static LRESULT CALLBACK lowlevel_hotkey_proc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_app.hwndMain && !g_app.settingsOpen &&
        g_app.settings.hotkey_enabled && g_app.settings.hotkey_vk != 0) {
        const KBDLLHOOKSTRUCT *kbd = (const KBDLLHOOKSTRUCT *)lParam;
        if (kbd && kbd->vkCode == g_app.settings.hotkey_vk) {
            if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
                if (g_app.llHotkeyHeld) {
                    g_app.llHotkeyHeld = false;
                    g_app.llHotkeyLastTick = 0;
                    return 1;
                }
            } else if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                UINT mods = 0;
                if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
                if (GetAsyncKeyState(VK_SHIFT)   & 0x8000) mods |= MOD_SHIFT;
                if (GetAsyncKeyState(VK_MENU)    & 0x8000) mods |= MOD_ALT;
                if ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) mods |= MOD_WIN;
                if (mods == g_app.settings.hotkey_mods) {
                    /* Self-heal if a previous KEYUP was missed over a UAC/elevated window */
                    if (g_app.llHotkeyHeld && (DWORD)(kbd->time - g_app.llHotkeyLastTick) > 1200u) {
                        g_app.llHotkeyHeld = false;
                    }
                    g_app.llHotkeyLastTick = kbd->time;
                    if (!g_app.llHotkeyHeld) {
                        g_app.llHotkeyHeld = true;
                        PostMessageW(g_app.hwndMain, WM_HOTKEY, HOTKEY_ID_GLOBAL, 0);
                    }
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(g_app.hLowLevelKeyHook, nCode, wParam, lParam);
}

static void uninstall_ll_hotkey_hook(AppState *app) {
    if (app->hLowLevelKeyHook) {
        UnhookWindowsHookEx(app->hLowLevelKeyHook);
        app->hLowLevelKeyHook = NULL;
    }
    app->llHotkeyHeld = false;
    app->llHotkeyLastTick = 0;
}

static void apply_global_hotkey(AppState *app, bool warn_on_fail) {
    if (!app->hwndMain) return;
    UnregisterHotKey(app->hwndMain, HOTKEY_ID_GLOBAL);
    uninstall_ll_hotkey_hook(app);
    app->hotkeyRegistered = false;

    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        BOOL ok = RegisterHotKey(
            app->hwndMain,
            HOTKEY_ID_GLOBAL,
            app->settings.hotkey_mods | MOD_NOREPEAT,
            app->settings.hotkey_vk
        );
        app->hotkeyRegistered = (ok != FALSE);

        /* Automatic seamless fallback: if another app already claimed RegisterHotKey (e.g. Ctrl+Shift+F),
         * install a lightweight WH_KEYBOARD_LL hook so Ctrl+Shift+F ALWAYS works reliably! */
        if (!app->hotkeyRegistered) {
            app->hLowLevelKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, lowlevel_hotkey_proc, app->hInst, 0);
            if (!app->hLowLevelKeyHook && warn_on_fail) {
                wchar_t hk_str[64];
                settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
                wchar_t wmsg[256];
                _snwprintf(wmsg, SW_ARRAY_LEN(wmsg),
                           L"전역 단축키 '%s'를 등록할 수 없습니다.\n이미 다른 프로그램에서 사용 중인 단축키일 수 있습니다.",
                           hk_str);
                MessageBoxW(app->hwndMain, wmsg, L"단축키 등록 오류", MB_ICONWARNING);
            }
        }
    }

    if (app->trayAdded) {
        wchar_t hk_str[64] = L"단축키 없음";
        if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
            settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
        }
        _snwprintf(app->nid.szTip, SW_ARRAY_LEN(app->nid.szTip),
                   L"SuperFind — 초고속 파일 & 가상드라이브 검색 (%s)", hk_str);
        Shell_NotifyIconW(NIM_MODIFY, &app->nid);
    }
    update_status_bar(app);
}

static void sync_menu_checkmarks(AppState *app) {
    if (!app->hMenuBar) return;
    CheckMenuItem(app->hMenuBar, IDM_VIEW_TOPMOST,   MF_BYCOMMAND | (app->settings.always_on_top     ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_HIDDEN,    MF_BYCOMMAND | (app->settings.show_hidden_files ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_HIGHLIGHT, MF_BYCOMMAND | (app->settings.highlight_matches ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_VIRTUAL,   MF_BYCOMMAND | (app->optVirtualOnly             ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_FULLPATH,  MF_BYCOMMAND | (app->optMatchPath               ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_CASE,      MF_BYCOMMAND | (app->optMatchCase               ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_VIEW_REGEX,     MF_BYCOMMAND | (app->optRegex                   ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_SET_WATCHER,    MF_BYCOMMAND | (app->settings.watch_realtime    ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(app->hMenuBar, IDM_SET_MIN_TRAY,   MF_BYCOMMAND | (app->settings.minimize_to_tray  ? MF_CHECKED : MF_UNCHECKED));
}

static bool on_settings_applied(const AppSettings *new_s, bool index_changed, void *userdata) {
    AppState *app = (AppState *)userdata;

    /* Hotkey activation (RegisterHotKey + WH_KEYBOARD_LL fallback) happens when the Settings dialog closes */
    bool hidden_changed  = (app->settings.show_hidden_files != new_s->show_hidden_files);
    bool watcher_changed = (app->settings.watch_realtime    != new_s->watch_realtime);
    bool autostart_diff  = (app->settings.start_with_windows != new_s->start_with_windows) ||
                           (app->settings.start_minimized    != new_s->start_minimized);

    app->settings = *new_s;
    settings_save(&app->settings);

    if (autostart_diff) {
        settings_apply_autostart(app->settings.start_with_windows, app->settings.start_minimized);
    }

    if (app->settings.auto_check_updates) {
        SetTimer(app->hwndMain, TIMER_ID_PERIODIC_UPDATE, 6u * 3600u * 1000u, NULL);
    } else {
        KillTimer(app->hwndMain, TIMER_ID_PERIODIC_UPDATE);
    }

    SetWindowPos(
        app->hwndMain,
        app->settings.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
    );

    if (watcher_changed) {
        if (!app->settings.watch_realtime && app->watcher) {
            watcher_stop(app->watcher, 0);
            app->watcher = NULL;
        } else if (app->settings.watch_realtime && !app->watcher && app->activeIndex &&
                   InterlockedCompareExchange(&app->isIndexing, 0, 0) == 0) {
            app->watcher = watcher_start(app->activeIndex, app->hwndMain);
        }
    }

    sync_menu_checkmarks(app);
    InvalidateRect(app->hwndList, NULL, FALSE);
    if (hidden_changed) {
        trigger_search(app);
    }
    update_status_bar(app);

    if (index_changed) {
        if (MessageBoxW(GetActiveWindow(),
                        L"인덱싱 대상/제외 폴더 설정이 변경되었습니다.\n지금 백그라운드에서 재색인을 시작할까요?",
                        L"재색인 확인", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            launch_async_index_job(app, false, true, false);
        }
    }
    return true;
}

static void action_open_settings(AppState *app) {
    if (app->settingsOpen) return;
    app->settingsOpen = true;

    /* Temporarily suspend global hotkey & fallback hook so user can freely press current hotkey inside capture box */
    UnregisterHotKey(app->hwndMain, HOTKEY_ID_GLOBAL);
    app->hotkeyRegistered = false;
    uninstall_ll_hotkey_hook(app);

    UINT eff_dpi = (UINT)MulDiv((int)(app->dpi ? app->dpi : 96), ui_zoom_pct(), 100);
    settings_ui_show(app->hwndMain, app->hInst, eff_dpi, &app->settings, on_settings_applied, app);

    app->settingsOpen = false;
    apply_global_hotkey(app, false);
    sync_menu_checkmarks(app);
}

/* =========================================================================
 * Custom Pill Drawing & Pure C Native Virtual ListView (SuperFindListView)
 * Handles millions of rows at 120 FPS with ZERO SysListView32 UIA hangs!
 * ========================================================================= */

static void draw_pill_button(const DRAWITEMSTRUCT *dis, const wchar_t *text, bool active, bool is_virtual_style) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;

    FillRect(hdc, &rc, g_app.brHeaderBg);

    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    COLORREF fill_col   = COL_PILL_OFF_BG;
    COLORREF border_col = COL_PILL_OFF_BORDER;
    COLORREF text_col   = COL_PILL_OFF_TEXT;

    if (active) {
        if (is_virtual_style) {
            fill_col   = COL_VIRTUAL_BG;
            border_col = COL_VIRTUAL_TEAL;
            text_col   = COL_VIRTUAL_TEAL;
        } else {
            fill_col   = COL_ACCENT_BLUE_BG;
            border_col = COL_ACCENT_BLUE;
            text_col   = COL_ACCENT_BLUE;
        }
    }
    if (pressed) fill_col = RGB(210, 224, 245);

    HBRUSH hBr = CreateSolidBrush(fill_col);
    HPEN hPen = CreatePen(PS_SOLID, 1, border_col);
    HGDIOBJ oldBr = SelectObject(hdc, hBr);
    HGDIOBJ oldPen = SelectObject(hdc, hPen);

    int radius = dpi_scale(10);
    RoundRect(hdc, rc.left, rc.top + 1, rc.right, rc.bottom - 1, radius, radius);

    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(hBr);
    DeleteObject(hPen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, text_col);
    HGDIOBJ oldFont = SelectObject(hdc, active ? g_app.fontBold : g_app.fontSmall);
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
}

static void draw_highlighted_filename(
    HDC            hdc,
    RECT           rc,
    const wchar_t *filename,
    const wchar_t *highlight,
    bool           match_case,
    bool           row_selected
) {
    if (!filename[0] || rc.left >= rc.right) return;

    const wchar_t *hit = NULL;
    size_t hlen = highlight ? wcslen(highlight) : 0;
    if (hlen > 0) {
        hit = match_case ? wcsstr(filename, highlight) : StrStrIW(filename, highlight);
    }

    SetBkMode(hdc, TRANSPARENT);

    if (!hit) {
        SetTextColor(hdc, COL_TEXT_MAIN);
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontRegular);
        DrawTextW(hdc, filename, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(hdc, oldF);
        return;
    }

    int prefix_len = (int)(hit - filename);
    int match_len  = (int)hlen;
    const wchar_t *suffix = hit + match_len;

    RECT cur = rc;
    SIZE sz;

    if (prefix_len > 0 && cur.left < cur.right) {
        SetTextColor(hdc, COL_TEXT_MAIN);
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontRegular);
        GetTextExtentPoint32W(hdc, filename, prefix_len, &sz);
        DrawTextW(hdc, filename, prefix_len, &cur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        cur.left += sz.cx;
        SelectObject(hdc, oldF);
    }

    if (match_len > 0 && cur.left < cur.right) {
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontBold);
        GetTextExtentPoint32W(hdc, hit, match_len, &sz);
        if (!row_selected) {
            RECT hl_rc = cur;
            hl_rc.right = (cur.left + sz.cx < cur.right) ? (cur.left + sz.cx) : cur.right;
            hl_rc.top += dpi_scale(2);
            hl_rc.bottom -= dpi_scale(2);
            HBRUSH hHlBr = CreateSolidBrush(COL_HIGHLIGHT_BG);
            FillRect(hdc, &hl_rc, hHlBr);
            DeleteObject(hHlBr);
        }
        SetTextColor(hdc, COL_HIGHLIGHT_TEXT);
        DrawTextW(hdc, hit, match_len, &cur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        cur.left += sz.cx;
        SelectObject(hdc, oldF);
    }

    if (suffix[0] && cur.left < cur.right) {
        SetTextColor(hdc, COL_TEXT_MAIN);
        HGDIOBJ oldF = SelectObject(hdc, g_app.fontRegular);
        DrawTextW(hdc, suffix, -1, &cur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(hdc, oldF);
    }
}

static int vlist_total_col_width(const AppState *app) {
    int sum = 0;
    for (int c = 0; c < VLIST_COL_COUNT; c++) sum += app->colWidths[c];
    return sum;
}

static int vlist_visible_rows(const AppState *app) {
    if (!app->hwndList) return 1;
    RECT rc;
    GetClientRect(app->hwndList, &rc);
    int body_h = (rc.bottom - rc.top) - app->headerHeight;
    if (body_h <= 0 || app->rowHeight <= 0) return 1;
    int vis = body_h / app->rowHeight;
    return vis > 0 ? vis : 1;
}

static void vlist_sync_header_pos(AppState *app) {
    if (!app->hwndList || !app->hwndHeader) return;
    RECT rc;
    GetClientRect(app->hwndList, &rc);
    int cw = rc.right - rc.left;
    int total_w = vlist_total_col_width(app);
    int hdr_w = (total_w > cw + app->scrollX) ? total_w : (cw + app->scrollX);
    MoveWindow(app->hwndHeader, -app->scrollX, 0, hdr_w, app->headerHeight, TRUE);
}

static void vlist_sync_scrollbars(AppState *app) {
    if (!app->hwndList) return;
    RECT rc;
    GetClientRect(app->hwndList, &rc);
    int cw = rc.right - rc.left;
    int vis = vlist_visible_rows(app);
    int total = app->currentResult ? (int)app->currentResult->count : 0;

    int max_top = total - vis;
    if (max_top < 0) max_top = 0;
    if (app->topRow > max_top) app->topRow = max_top;
    if (app->topRow < 0) app->topRow = 0;

    SCROLLINFO si;
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = (total > 0) ? (total - 1) : 0;
    si.nPage = (UINT)vis;
    si.nPos = app->topRow;
    SetScrollInfo(app->hwndList, SB_VERT, &si, TRUE);

    int total_w = vlist_total_col_width(app);
    int max_sx = total_w - cw;
    if (max_sx < 0) max_sx = 0;
    if (app->scrollX > max_sx) app->scrollX = max_sx;
    if (app->scrollX < 0) app->scrollX = 0;

    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = (total_w > 0) ? (total_w - 1) : 0;
    si.nPage = (UINT)(cw > 0 ? cw : 1);
    si.nPos = app->scrollX;
    SetScrollInfo(app->hwndList, SB_HORZ, &si, TRUE);

    vlist_sync_header_pos(app);
}

static void vlist_ensure_visible(AppState *app, int row) {
    if (row < 0) return;
    int vis = vlist_visible_rows(app);
    bool moved = false;
    if (row < app->topRow) {
        app->topRow = row;
        moved = true;
    } else if (row >= app->topRow + vis) {
        app->topRow = row - vis + 1;
        moved = true;
    }
    if (moved) {
        vlist_sync_scrollbars(app);
    }
}

static void vlist_select_row(AppState *app, int row) {
    int total = app->currentResult ? (int)app->currentResult->count : 0;
    if (total <= 0) {
        app->selectedRow = -1;
        return;
    }
    if (row < 0) row = 0;
    if (row >= total) row = total - 1;
    app->selectedRow = row;
    vlist_ensure_visible(app, row);
    InvalidateRect(app->hwndList, NULL, FALSE);
}

static void vlist_update_sort_arrow(AppState *app) {
    if (!app->hwndHeader) return;
    int target = -1;
    switch (app->sortCol) {
        case SORT_COL_NAME:  target = 0; break;
        case SORT_COL_PATH:  target = 1; break;
        case SORT_COL_SIZE:  target = 2; break;
        case SORT_COL_MTIME: target = 3; break;
        case SORT_COL_DRIVE: target = 4; break;
        default: target = -1; break;
    }
    for (int i = 0; i < VLIST_COL_COUNT; i++) {
        HDITEMW hdi;
        ZeroMemory(&hdi, sizeof(hdi));
        hdi.mask = HDI_FORMAT;
        if (Header_GetItem(app->hwndHeader, i, &hdi)) {
            hdi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (i == target) hdi.fmt |= (app->sortAsc ? HDF_SORTUP : HDF_SORTDOWN);
            Header_SetItem(app->hwndHeader, i, &hdi);
        }
    }
}

static void vlist_paint(AppState *app, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdcScreen = BeginPaint(hwnd, &ps);

    RECT rcClient;
    GetClientRect(hwnd, &rcClient);
    int cw = rcClient.right - rcClient.left;
    int ch = rcClient.bottom - rcClient.top;
    int body_y = app->headerHeight;
    int body_h = ch - body_y;

    if (cw <= 0 || body_h <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }

    /* Flicker-free offscreen double-buffer for visible rows only (~0.4ms!) */
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hBmp = CreateCompatibleBitmap(hdcScreen, cw, body_h);
    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);

    RECT rcBody = { 0, 0, cw, body_h };
    HBRUSH brWhite = CreateSolidBrush(RGB(255, 255, 255));
    HBRUSH brAlt   = CreateSolidBrush(COL_ROW_ALT);
    HBRUSH brHover = CreateSolidBrush(COL_ROW_HOVER);
    HBRUSH brSel   = CreateSolidBrush(COL_ROW_SEL_BG);
    HPEN   penSep  = CreatePen(PS_SOLID, 1, RGB(240, 243, 248));
    HPEN   penSel  = CreatePen(PS_SOLID, 1, COL_ROW_SEL_BORDER);

    FillRect(hdcMem, &rcBody, brWhite);

    const FileIndex *idx = app->activeIndex;
    const SearchResult *res = app->currentResult;
    uint32_t pub = idx ? index_published_count(idx) : 0;
    int total = res ? (int)res->count : 0;
    int rh = app->rowHeight > 0 ? app->rowHeight : 24;
    int vis = (body_h + rh - 1) / rh + 1;

    SetBkMode(hdcMem, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(hdcMem, app->fontRegular);
    HGDIOBJ oldPen  = SelectObject(hdcMem, penSep);

    if (total == 0) {
        wchar_t empty_msg[180];
        if (!idx || InterlockedCompareExchange(&app->isIndexing, 0, 0) != 0) {
            get_indexing_status(app, empty_msg, SW_ARRAY_LEN(empty_msg));
            if (!empty_msg[0]) wcscpy(empty_msg, L"백그라운드에서 드라이브 및 가상 볼륨을 색인하는 중입니다...");
        } else {
            wcscpy(empty_msg, L"일치하는 파일이나 폴더가 없습니다.");
        }
        RECT rcEmpty = { dpi_scale(20), dpi_scale(24), cw - dpi_scale(20), dpi_scale(70) };
        SetTextColor(hdcMem, COL_TEXT_SUB);
        DrawTextW(hdcMem, empty_msg, -1, &rcEmpty, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else if (idx) {
        if (!app->sysImgList) {
            icon_cache_init(app);
        }
        int col_x[VLIST_COL_COUNT];
        col_x[0] = -app->scrollX;
        for (int c = 1; c < VLIST_COL_COUNT; c++) {
            col_x[c] = col_x[c - 1] + app->colWidths[c - 1];
        }

        int icon_sz = dpi_scale(16);
        int cell_pad = dpi_scale(6);

        for (int r = 0; r < vis; r++) {
            int row = app->topRow + r;
            if (row >= total) break;

            int y = r * rh;
            RECT rcRow = { 0, y, cw, y + rh };
            bool is_sel = (row == app->selectedRow);
            bool is_hov = (!is_sel && row == app->hoverRow);

            if (is_sel) {
                FillRect(hdcMem, &rcRow, brSel);
                SelectObject(hdcMem, penSel);
                MoveToEx(hdcMem, 0, y, NULL); LineTo(hdcMem, cw, y);
                MoveToEx(hdcMem, 0, y + rh - 1, NULL); LineTo(hdcMem, cw, y + rh - 1);
                SelectObject(hdcMem, penSep);
            } else if (is_hov) {
                FillRect(hdcMem, &rcRow, brHover);
            } else if (row & 1) {
                FillRect(hdcMem, &rcRow, brAlt);
            }

            uint32_t eidx = res->indices[row];
            if (eidx >= pub) continue;

            const FileEntry *fe = index_entry_at(idx, eidx);
            const char *name_u8 = index_name_at(idx, fe->name_offset);
            bool is_dir = (fe->flags & ENTRY_FLAG_DIR) != 0;

            /* Col 0: Scalable System File/Folder Icon + Highlighted Filename */
            if (col_x[0] + app->colWidths[0] > 0 && col_x[0] < cw) {
                int ix = col_x[0] + cell_pad;
                int iy = y + (rh - icon_sz) / 2;
                if (app->sysImgList) {
                    HICON hIc = NULL;
                    if (is_dir && fe->parent_idx == INDEX_NONE) {
                        bool is_virt_root = (fe->flags & ENTRY_FLAG_VIRTUAL) != 0 ||
                                            (fe->drive_id < idx->drive_count && idx->drives[fe->drive_id].is_virtual);
                        hIc = is_virt_root ? app->hVirtualDriveIcon : app->hLocalDriveIcon;
                    } else {
                        hIc = icon_cache_get_hicon(app, name_u8 + fe->ext_offset,
                                                   (uint16_t)(fe->name_len - fe->ext_offset), is_dir);
                    }
                    if (hIc) {
                        DrawIconEx(hdcMem, ix, iy, hIc, icon_sz, icon_sz, 0, NULL, DI_NORMAL);
                    }
                }

                wchar_t wname[512];
                sw_utf8_to_utf16(name_u8, fe->name_len, wname, SW_ARRAY_LEN(wname));
                RECT rcName = { ix + icon_sz + dpi_scale(6), y, col_x[0] + app->colWidths[0] - cell_pad, y + rh };
                const wchar_t *hl = app->settings.highlight_matches ? res->highlight_term : NULL;
                draw_highlighted_filename(hdcMem, rcName, wname, hl, app->optMatchCase, is_sel);
            }

            /* Col 1: Parent Path */
            if (col_x[1] + app->colWidths[1] > 0 && col_x[1] < cw) {
                wchar_t wpath[1024];
                index_get_parent_path_w(idx, eidx, wpath, SW_ARRAY_LEN(wpath));
                RECT rcCol = { col_x[1] + cell_pad, y, col_x[1] + app->colWidths[1] - cell_pad, y + rh };
                SetTextColor(hdcMem, COL_TEXT_SUB);
                SelectObject(hdcMem, app->fontRegular);
                DrawTextW(hdcMem, wpath, -1, &rcCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }

            /* Col 2: File Size (Right-aligned) */
            if (col_x[2] + app->colWidths[2] > 0 && col_x[2] < cw) {
                wchar_t wsz[48];
                sw_format_size(fe->size, is_dir, (fe->flags & ENTRY_FLAG_META_LOADED) != 0, wsz, SW_ARRAY_LEN(wsz));
                if (wsz[0]) {
                    RECT rcCol = { col_x[2] + cell_pad, y, col_x[2] + app->colWidths[2] - cell_pad, y + rh };
                    SetTextColor(hdcMem, COL_TEXT_SUB);
                    SelectObject(hdcMem, app->fontRegular);
                    DrawTextW(hdcMem, wsz, -1, &rcCol, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
            }

            /* Col 3: Modified Timestamp */
            if (col_x[3] + app->colWidths[3] > 0 && col_x[3] < cw) {
                wchar_t wdt[48];
                sw_format_filetime(fe->mtime, wdt, SW_ARRAY_LEN(wdt));
                if (wdt[0]) {
                    RECT rcCol = { col_x[3] + cell_pad, y, col_x[3] + app->colWidths[3] - cell_pad, y + rh };
                    SetTextColor(hdcMem, COL_TEXT_SUB);
                    SelectObject(hdcMem, app->fontRegular);
                    DrawTextW(hdcMem, wdt, -1, &rcCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
            }

            /* Col 4: Drive / Virtual Badge */
            if (col_x[4] + app->colWidths[4] > 0 && col_x[4] < cw && fe->drive_id < idx->drive_count) {
                const DriveSource *ds = &idx->drives[fe->drive_id];
                wchar_t wdrv[96];
                bool is_virt = (fe->flags & ENTRY_FLAG_VIRTUAL) != 0 || ds->is_virtual;
                if (fe->flags & ENTRY_FLAG_CLOUD_OFFLINE) {
                    _snwprintf(wdrv, SW_ARRAY_LEN(wdrv), L"%s [가상·클라우드]", ds->root_no_slash);
                } else if (is_virt) {
                    _snwprintf(wdrv, SW_ARRAY_LEN(wdrv), L"%s [가상] %s", ds->root_no_slash, ds->label);
                } else {
                    _snwprintf(wdrv, SW_ARRAY_LEN(wdrv), L"%s [로컬] %s", ds->root_no_slash, ds->label);
                }
                RECT rcCol = { col_x[4] + cell_pad, y, col_x[4] + app->colWidths[4] - cell_pad, y + rh };
                SetTextColor(hdcMem, is_virt ? COL_VIRTUAL_TEAL : COL_TEXT_SUB);
                SelectObject(hdcMem, is_virt ? app->fontBold : app->fontRegular);
                DrawTextW(hdcMem, wdrv, -1, &rcCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
    }

    BitBlt(hdcScreen, 0, body_y, cw, body_h, hdcMem, 0, 0, SRCCOPY);

    SelectObject(hdcMem, oldFont);
    SelectObject(hdcMem, oldPen);
    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    DeleteObject(brWhite);
    DeleteObject(brAlt);
    DeleteObject(brHover);
    DeleteObject(brSel);
    DeleteObject(penSep);
    DeleteObject(penSel);

    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK vlist_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = &g_app;

    switch (msg) {
        case WM_GETOBJECT:
            /* Never allow external UIA providers to enumerate millions of rows synchronously */
            return 0;

        case SWLVM_GETITEMCOUNT:
            return app->currentResult ? (LRESULT)app->currentResult->count : 0;

        case WM_CREATE: {
            app->hwndList = hwnd;
            app->topRow = 0;
            app->selectedRow = -1;
            app->hoverRow = -1;
            app->scrollX = 0;

            app->hwndHeader = CreateWindowExW(
                0, WC_HEADERW, NULL,
                WS_CHILD | WS_VISIBLE | HDS_BUTTONS | HDS_FULLDRAG | HDS_HORZ,
                0, 0, 1000, app->headerHeight,
                hwnd, (HMENU)IDC_LIST_HEADER, app->hInst, NULL
            );
            SendMessageW(app->hwndHeader, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            struct { const wchar_t *title; int width; int fmt; } cols[VLIST_COL_COUNT] = {
                { L"이름",            310, HDF_LEFT  },
                { L"경로",            420, HDF_LEFT  },
                { L"크기",            100, HDF_RIGHT },
                { L"수정한 날짜",     140, HDF_LEFT  },
                { L"드라이브 / 구분", 175, HDF_LEFT  }
            };
            for (int c = 0; c < VLIST_COL_COUNT; c++) {
                app->baseColWidths[c] = cols[c].width;
                app->colWidths[c] = dpi_scale(cols[c].width);
                HDITEMW hdi;
                ZeroMemory(&hdi, sizeof(hdi));
                hdi.mask = HDI_TEXT | HDI_WIDTH | HDI_FORMAT;
                hdi.pszText = (LPWSTR)cols[c].title;
                hdi.cxy = app->colWidths[c];
                hdi.fmt = cols[c].fmt | HDF_STRING;
                Header_InsertItem(app->hwndHeader, c, &hdi);
            }
            return 0;
        }

        case WM_SIZE:
            vlist_sync_scrollbars(app);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            vlist_paint(app, hwnd);
            return 0;

        case WM_VSCROLL: {
            SCROLLINFO si;
            ZeroMemory(&si, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &si);

            int new_top = app->topRow;
            int vis = vlist_visible_rows(app);
            switch (LOWORD(wParam)) {
                case SB_LINEUP:        new_top -= 1; break;
                case SB_LINEDOWN:      new_top += 1; break;
                case SB_PAGEUP:        new_top -= vis; break;
                case SB_PAGEDOWN:      new_top += vis; break;
                case SB_TOP:           new_top = 0; break;
                case SB_BOTTOM:        new_top = si.nMax; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: new_top = si.nTrackPos; break;
            }
            if (new_top != app->topRow) {
                app->topRow = new_top;
                vlist_sync_scrollbars(app);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_HSCROLL: {
            SCROLLINFO si;
            ZeroMemory(&si, sizeof(si));
            si.cbSize = sizeof(si);
            si.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_HORZ, &si);

            int new_sx = app->scrollX;
            switch (LOWORD(wParam)) {
                case SB_LINELEFT:      new_sx -= dpi_scale(30); break;
                case SB_LINERIGHT:     new_sx += dpi_scale(30); break;
                case SB_PAGELEFT:      new_sx -= (int)si.nPage; break;
                case SB_PAGERIGHT:     new_sx += (int)si.nPage; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: new_sx = si.nTrackPos; break;
            }
            if (new_sx != app->scrollX) {
                app->scrollX = new_sx;
                vlist_sync_scrollbars(app);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
                int step = (delta > 0) ? 10 : -10;
                apply_ui_zoom(app, ui_zoom_pct() + step, true, false);
                return 0;
            }
            int lines = -(delta / WHEEL_DELTA) * 3;
            app->topRow += lines;
            vlist_sync_scrollbars(app);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            SetFocus(hwnd);
            int y = (short)HIWORD(lParam);
            if (y >= app->headerHeight && app->rowHeight > 0 && app->currentResult) {
                int row = app->topRow + (y - app->headerHeight) / app->rowHeight;
                if (row >= 0 && (uint32_t)row < app->currentResult->count) {
                    app->selectedRow = row;
                    InvalidateRect(hwnd, NULL, FALSE);
                    if (msg == WM_LBUTTONDOWN && app->settings.single_click_open) {
                        action_open_selected(app);
                    }
                }
            }
            if (msg == WM_RBUTTONDOWN) {
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
                ClientToScreen(hwnd, &pt);
                show_item_context_menu(app, pt);
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            int y = (short)HIWORD(lParam);
            if (y >= app->headerHeight && app->rowHeight > 0 && app->currentResult) {
                int row = app->topRow + (y - app->headerHeight) / app->rowHeight;
                if (row >= 0 && (uint32_t)row < app->currentResult->count) {
                    app->selectedRow = row;
                    action_open_selected(app);
                }
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!app->trackingMouse) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                app->trackingMouse = true;
            }
            int y = (short)HIWORD(lParam);
            int new_hov = -1;
            if (y >= app->headerHeight && app->rowHeight > 0 && app->currentResult) {
                int r = app->topRow + (y - app->headerHeight) / app->rowHeight;
                if (r >= 0 && (uint32_t)r < app->currentResult->count) new_hov = r;
            }
            if (new_hov != app->hoverRow) {
                app->hoverRow = new_hov;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            app->trackingMouse = false;
            if (app->hoverRow != -1) {
                app->hoverRow = -1;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_NOTIFY: {
            NMHDR *nm = (NMHDR *)lParam;
            if (nm->hwndFrom == app->hwndHeader) {
                if (nm->code == HDN_ITEMCHANGEDW || nm->code == HDN_TRACKW) {
                    NMHEADERW *nh = (NMHEADERW *)lParam;
                    if (nh->iItem >= 0 && nh->iItem < VLIST_COL_COUNT && nh->pitem && (nh->pitem->mask & HDI_WIDTH)) {
                        int w = nh->pitem->cxy;
                        if (w < dpi_scale(40)) w = dpi_scale(40);
                        app->colWidths[nh->iItem] = w;
                        int eff_den = MulDiv((int)(app->dpi ? app->dpi : 96), ui_zoom_pct(), 100);
                        if (eff_den > 0) app->baseColWidths[nh->iItem] = MulDiv(w, 96, eff_den);
                        vlist_sync_scrollbars(app);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                    return 0;
                }
                if (nm->code == HDN_ITEMCLICKW) {
                    NMHEADERW *nh = (NMHEADERW *)lParam;
                    SortColumn clicked = SORT_COL_NAME;
                    switch (nh->iItem) {
                        case 0: clicked = SORT_COL_NAME;  break;
                        case 1: clicked = SORT_COL_PATH;  break;
                        case 2: clicked = SORT_COL_SIZE;  break;
                        case 3: clicked = SORT_COL_MTIME; break;
                        case 4: clicked = SORT_COL_DRIVE; break;
                    }
                    if (app->sortCol == clicked) app->sortAsc = !app->sortAsc;
                    else {
                        app->sortCol = clicked;
                        app->sortAsc = (clicked != SORT_COL_SIZE && clicked != SORT_COL_MTIME);
                    }
                    vlist_update_sort_arrow(app);
                    trigger_search(app);
                    return 0;
                }
            }
            break;
        }

        case WM_KEYDOWN: {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT)   & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU)    & 0x8000) != 0;
            int vis = vlist_visible_rows(app);
            int total = app->currentResult ? (int)app->currentResult->count : 0;

            switch (wParam) {
                case VK_UP:     vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow - 1); return 0;
                case VK_DOWN:   vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow + 1); return 0;
                case VK_PRIOR:  vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow - vis); return 0;
                case VK_NEXT:   vlist_select_row(app, (app->selectedRow < 0) ? 0 : app->selectedRow + vis); return 0;
                case VK_HOME:   vlist_select_row(app, 0); return 0;
                case VK_END:    if (total > 0) vlist_select_row(app, total - 1); return 0;
                case VK_RETURN:
                    if (alt) action_show_properties(app);
                    else if (ctrl) action_open_containing_folder(app);
                    else action_open_selected(app);
                    return 0;
                case VK_DELETE: action_delete_to_recycle(app); return 0;
                case VK_F5:     launch_async_index_job(app, false, true, false); return 0;
                case VK_F1:     action_show_help(app); return 0;
                case 'C':
                    if (ctrl && shift) { action_copy_full_path(app); return 0; }
                    if (ctrl && !shift) { action_copy_file_hdrop(app); return 0; }
                    break;
                case 'F':
                    if (ctrl) {
                        SetFocus(app->hwndEdit);
                        SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                        return 0;
                    }
                    break;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * Header Controls & Layout
 * ========================================================================= */

static const wchar_t *const g_menu_labels[IDC_MENU_BTN_COUNT] = {
    L"파일(F)", L"편집(E)", L"보기(V)", L"색인(I)", L"설정(S)", L"도움말(H)"
};

static const wchar_t *const g_cat_labels[IDC_CAT_COUNT] = {
    L"전체", L"폴더", L"문서", L"이미지", L"동영상", L"오디오", L"압축", L"코드"
};

static void draw_menu_bar_button(const DRAWITEMSTRUCT *dis, const wchar_t *text, bool active, bool is_zoom_btn) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;

    FillRect(hdc, &rc, g_app.brMenuBg);
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    if (active || pressed || is_zoom_btn) {
        COLORREF bg = (active || pressed) ? COL_ACCENT_BLUE_BG : RGB(244, 246, 250);
        COLORREF bd = (active || pressed) ? COL_ACCENT_BLUE    : RGB(214, 220, 232);
        HBRUSH hBr  = CreateSolidBrush(bg);
        HPEN   hPen = CreatePen(PS_SOLID, 1, bd);
        HGDIOBJ oldB = SelectObject(hdc, hBr);
        HGDIOBJ oldP = SelectObject(hdc, hPen);
        int rad = dpi_scale(6);
        RoundRect(hdc, rc.left + 1, rc.top + dpi_scale(2), rc.right - 1, rc.bottom - dpi_scale(2), rad, rad);
        SelectObject(hdc, oldB);
        SelectObject(hdc, oldP);
        DeleteObject(hBr);
        DeleteObject(hPen);
    }

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, (active || pressed) ? COL_ACCENT_BLUE : COL_TEXT_MAIN);
    HGDIOBJ oldF = SelectObject(hdc, is_zoom_btn ? g_app.fontBold : g_app.fontRegular);
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldF);
}

static void open_top_menu_popup(AppState *app, int menu_idx) {
    if (!app->hMenuBar || menu_idx < 0 || menu_idx >= IDC_MENU_BTN_COUNT) return;
    HMENU hSub = GetSubMenu(app->hMenuBar, menu_idx);
    if (!hSub) return;

    RECT rcBtn = { 0 };
    if (app->hwndMenuBtns[menu_idx]) {
        GetWindowRect(app->hwndMenuBtns[menu_idx], &rcBtn);
    } else {
        GetWindowRect(app->hwndMain, &rcBtn);
    }

    app->activeMenuIdx = menu_idx;
    if (app->hwndMenuBtns[menu_idx]) InvalidateRect(app->hwndMenuBtns[menu_idx], NULL, FALSE);
    TrackPopupMenuEx(hSub, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
                     rcBtn.left, rcBtn.bottom, app->hwndMain, NULL);
    app->activeMenuIdx = -1;
    if (app->hwndMenuBtns[menu_idx]) InvalidateRect(app->hwndMenuBtns[menu_idx], NULL, FALSE);
}

static void apply_ui_zoom(AppState *app, int new_pct, bool save_ini, bool force_refresh) {
    if (new_pct < 70)  new_pct = 70;
    if (new_pct > 200) new_pct = 200;
    if (!force_refresh && (uint32_t)new_pct == app->settings.ui_zoom_pct && app->fontRegular != NULL) {
        return;
    }

    app->settings.ui_zoom_pct = (uint32_t)new_pct;
    recreate_fonts(app);

    /* Rebuild popup HMENUs so Windows invalidates cached WM_MEASUREITEM sizes and scales dropdown menus */
    if (app->hMenuBar) {
        DestroyMenu(app->hMenuBar);
        app->hMenuBar = build_main_menubar();
        sync_menu_checkmarks(app);
    }
    if (app->hwndZoomPctBtn) {
        wchar_t zbuf[16];
        _snwprintf(zbuf, SW_ARRAY_LEN(zbuf), L"%d%%", new_pct);
        SetWindowTextW(app->hwndZoomPctBtn, zbuf);
    }

    if (app->hwndEdit)       SendMessageW(app->hwndEdit,       WM_SETFONT, (WPARAM)app->fontSearch,  TRUE);
    if (app->hwndClearBtn)   SendMessageW(app->hwndClearBtn,   WM_SETFONT, (WPARAM)app->fontRegular, TRUE);
    if (app->hwndAddDirBtn)  SendMessageW(app->hwndAddDirBtn,  WM_SETFONT, (WPARAM)app->fontSmall,   TRUE);
    if (app->hwndReindexBtn) SendMessageW(app->hwndReindexBtn, WM_SETFONT, (WPARAM)app->fontSmall,   TRUE);
    if (app->hwndHeader)     SendMessageW(app->hwndHeader,     WM_SETFONT, (WPARAM)app->fontSmall,   TRUE);
    if (app->hwndStatus) {
        SendMessageW(app->hwndStatus, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);
        SendMessageW(app->hwndStatus, SB_SETMINHEIGHT, (WPARAM)dpi_scale(22), 0);
        SendMessageW(app->hwndStatus, WM_SIZE, 0, 0);
    }
    for (uint32_t i = 0; i < app->drive_btn_count; i++) {
        if (app->hwndDriveBtns[i]) SendMessageW(app->hwndDriveBtns[i], WM_SETFONT, (WPARAM)app->fontSmall, TRUE);
    }

    if (app->sysImgList) {
        icon_cache_refresh_resolution(app);
    }

    if (app->hwndHeader) {
        for (int c = 0; c < VLIST_COL_COUNT; c++) {
            int bw = app->baseColWidths[c] > 0 ? app->baseColWidths[c] : 120;
            app->colWidths[c] = dpi_scale(bw);
            HDITEMW hdi;
            ZeroMemory(&hdi, sizeof(hdi));
            hdi.mask = HDI_WIDTH;
            hdi.cxy = app->colWidths[c];
            Header_SetItem(app->hwndHeader, c, &hdi);
        }
    }

    layout_main_window(app);
    vlist_sync_scrollbars(app);
    RedrawWindow(app->hwndMain, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);

    if (save_ini) {
        settings_save(&app->settings);
    }
}

static void rebuild_drive_buttons(AppState *app) {
    for (uint32_t i = 0; i < app->drive_btn_count; i++) {
        if (app->hwndDriveBtns[i]) {
            DestroyWindow(app->hwndDriveBtns[i]);
            app->hwndDriveBtns[i] = NULL;
        }
    }
    app->drive_btn_count = 0;

    for (uint32_t i = 0; i < app->driveMgr.count && i < MAX_DRIVE_SOURCES; i++) {
        const DriveSource *ds = &app->driveMgr.sources[i];
        HWND btn = CreateWindowExW(
            0, L"BUTTON", ds->badge_text,
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, 100, 24,
            app->hwndMain,
            (HMENU)(UINT_PTR)(IDC_DRIVE_BTN_BASE + i),
            app->hInst, NULL
        );
        if (btn) {
            SendMessageW(btn, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);
            app->hwndDriveBtns[app->drive_btn_count++] = btn;
        }
    }
}

static int measure_pill_width(HWND hwnd, HFONT font, const wchar_t *text, int pad_px) {
    HDC hdc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(hdc, font);
    SIZE sz = {0};
    GetTextExtentPoint32W(hdc, text, (int)wcslen(text), &sz);
    SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    return sz.cx + dpi_scale(pad_px);
}

static void layout_main_window(AppState *app) {
    if (!app->hwndMain) return;
    RECT rc;
    GetClientRect(app->hwndMain, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return;

    SendMessageW(app->hwndStatus, SB_SETMINHEIGHT, (WPARAM)dpi_scale(22), 0);
    SendMessageW(app->hwndStatus, WM_SIZE, 0, 0);
    RECT rcStatus = {0};
    GetWindowRect(app->hwndStatus, &rcStatus);
    int status_h = rcStatus.bottom - rcStatus.top;

    int parts[3];
    parts[0] = (int)(cw * 0.46);
    parts[1] = (int)(cw * 0.76);
    parts[2] = -1;
    SendMessageW(app->hwndStatus, SB_SETPARTS, 3, (LPARAM)parts);

    /* Row 0: Scalable Integrated Menu Bar + Quick Zoom Controls */
    int pad = dpi_scale(10);
    int gap = dpi_scale(6);
    int mb_h = app->menuBarHeight > 0 ? app->menuBarHeight : dpi_scale(28);
    int mx = dpi_scale(6);
    for (int i = 0; i < IDC_MENU_BTN_COUNT; i++) {
        if (!app->hwndMenuBtns[i]) continue;
        int mw = measure_pill_width(app->hwndMain, app->fontRegular, g_menu_labels[i], 18);
        MoveWindow(app->hwndMenuBtns[i], mx, 0, mw, mb_h, TRUE);
        mx += mw + dpi_scale(2);
    }

    int zbtn_w = dpi_scale(26);
    int zpct_w = measure_pill_width(app->hwndMain, app->fontBold, L"200%", 14);
    int zrx = cw - pad;
    if (app->hwndZoomInBtn) {
        zrx -= zbtn_w;
        MoveWindow(app->hwndZoomInBtn, zrx, 0, zbtn_w, mb_h, TRUE);
        zrx -= dpi_scale(3);
    }
    if (app->hwndZoomPctBtn) {
        zrx -= zpct_w;
        MoveWindow(app->hwndZoomPctBtn, zrx, 0, zpct_w, mb_h, TRUE);
        zrx -= dpi_scale(3);
    }
    if (app->hwndZoomOutBtn) {
        zrx -= zbtn_w;
        MoveWindow(app->hwndZoomOutBtn, zrx, 0, zbtn_w, mb_h, TRUE);
    }

    /* Row 1: Search Edit + Action Buttons (dynamically measured for crisp scaling up to 200%) */
    int row1_y = mb_h + dpi_scale(8);
    int row1_h = dpi_scale(32);

    int btn_reidx_w = measure_pill_width(app->hwndMain, app->fontSmall, L"↻ 재색인", 22);
    int btn_add_w   = measure_pill_width(app->hwndMain, app->fontSmall, L"+ 경로 추가", 22);
    int btn_clr_w   = dpi_scale(34);

    int right_x = cw - pad;
    right_x -= btn_reidx_w;
    MoveWindow(app->hwndReindexBtn, right_x, row1_y, btn_reidx_w, row1_h, TRUE);

    right_x -= (gap + btn_add_w);
    MoveWindow(app->hwndAddDirBtn, right_x, row1_y, btn_add_w, row1_h, TRUE);

    right_x -= (gap + btn_clr_w);
    MoveWindow(app->hwndClearBtn, right_x, row1_y, btn_clr_w, row1_h, TRUE);

    int edit_w = right_x - gap - pad;
    if (edit_w < dpi_scale(80)) edit_w = dpi_scale(80);
    MoveWindow(app->hwndEdit, pad, row1_y, edit_w, row1_h, TRUE);

    /* Row 2: Category Filter Pills + Option Pills (auto-wraps cleanly at high zoom / narrow width!) */
    int row2_y = row1_y + row1_h + dpi_scale(7);
    int pill_h = dpi_scale(25);
    int cat_ws[IDC_CAT_COUNT];
    int total_cat_w = 0;
    for (int i = 0; i < IDC_CAT_COUNT; i++) {
        cat_ws[i] = measure_pill_width(app->hwndMain, app->fontBold, g_cat_labels[i], 20);
        total_cat_w += cat_ws[i] + dpi_scale(4);
    }

    struct { HWND hwnd; const wchar_t *txt; int w; } opts[4] = {
        { app->hwndOptRegex,   L"정규식 (.*)",    0 },
        { app->hwndOptPath,    L"전체 경로",      0 },
        { app->hwndOptCase,    L"대소문자 (Aa)",  0 },
        { app->hwndOptVirtual, L"★ 가상드라이브만", 0 }
    };
    int total_opt_w = 0;
    for (int i = 0; i < 4; i++) {
        opts[i].w = measure_pill_width(app->hwndMain, app->fontBold, opts[i].txt, 20);
        total_opt_w += opts[i].w + dpi_scale(5);
    }

    int x = pad;
    int cur_y = row2_y;
    for (int i = 0; i < IDC_CAT_COUNT; i++) {
        if (x > pad && x + cat_ws[i] > cw - pad) {
            x = pad;
            cur_y += pill_h + dpi_scale(5);
        }
        MoveWindow(app->hwndCatBtns[i], x, cur_y, cat_ws[i], pill_h, TRUE);
        x += cat_ws[i] + dpi_scale(4);
    }

    bool same_row_opts = (cur_y == row2_y) && (pad + total_cat_w + dpi_scale(8) + total_opt_w + pad <= cw);
    int opt_y = same_row_opts ? row2_y : (cur_y + pill_h + dpi_scale(5));
    if (same_row_opts) {
        int rx = cw - pad;
        for (int i = 0; i < 4; i++) {
            rx -= opts[i].w;
            MoveWindow(opts[i].hwnd, rx, opt_y, opts[i].w, pill_h, TRUE);
            rx -= dpi_scale(5);
        }
    } else {
        int ox = pad;
        for (int i = 3; i >= 0; i--) {
            if (ox > pad && ox + opts[i].w > cw - pad) {
                ox = pad;
                opt_y += pill_h + dpi_scale(5);
            }
            MoveWindow(opts[i].hwnd, ox, opt_y, opts[i].w, pill_h, TRUE);
            ox += opts[i].w + dpi_scale(5);
        }
    }

    /* Row 3: Drive Filter Badges (auto-wraps cleanly) */
    int row3_y = opt_y + pill_h + dpi_scale(6);
    int dx = pad;
    for (uint32_t i = 0; i < app->drive_btn_count; i++) {
        const wchar_t *btxt = app->driveMgr.sources[i].badge_text;
        int dw = measure_pill_width(app->hwndMain, app->fontBold, btxt, 24);
        if (dx > pad && dx + dw > cw - pad) {
            dx = pad;
            row3_y += pill_h + dpi_scale(5);
        }
        MoveWindow(app->hwndDriveBtns[i], dx, row3_y, dw, pill_h, TRUE);
        dx += dw + dpi_scale(5);
    }

    int header_bottom = row3_y + pill_h + dpi_scale(8);
    int list_h = ch - header_bottom - status_h;
    if (list_h < 50) list_h = 50;
    MoveWindow(app->hwndList, 0, header_bottom, cw, list_h, TRUE);
}

/* =========================================================================
 * Subclassed Search Edit Box
 * ========================================================================= */

static LRESULT CALLBACK search_edit_subclass_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_DOWN || wParam == VK_NEXT) {
            if (g_app.currentResult && g_app.currentResult->count > 0) {
                SetFocus(g_app.hwndList);
                int next = (g_app.selectedRow < 0) ? 0 : g_app.selectedRow + 1;
                vlist_select_row(&g_app, next);
            }
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (g_app.currentResult && g_app.currentResult->count > 0) {
                if (g_app.selectedRow < 0) g_app.selectedRow = 0;
                if (GetKeyState(VK_CONTROL) & 0x8000) action_open_containing_folder(&g_app);
                else action_open_selected(&g_app);
            }
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            wchar_t buf[16];
            GetWindowTextW(hwnd, buf, SW_ARRAY_LEN(buf));
            if (buf[0]) SetWindowTextW(hwnd, L"");
            else hide_to_tray_or_apply_update(&g_app);
            return 0;
        }
    } else if (msg == WM_CHAR) {
        if (wParam == L'\r' || wParam == 27) return 0;
    }
    return CallWindowProcW(g_app.origEditProc, hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * System Tray & Context Menus
 * ========================================================================= */

static void show_and_focus_window(AppState *app) {
    HWND hwnd = app->hwndMain;
    if (!hwnd) return;

    /* Reliably break Windows 11 foreground-lock when restoring from system tray via Ctrl+Shift+F */
    HWND fg = GetForegroundWindow();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD myTid = GetCurrentThreadId();
    bool attached = false;
    if (fgTid && fgTid != myTid) {
        attached = AttachThreadInput(fgTid, myTid, TRUE) != FALSE;
    }

    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    else ShowWindow(hwnd, SW_SHOW);

    /* Pulse TOPMOST to guarantee window rises above all other apps cleanly */
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    if (!app->settings.always_on_top) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(app->hwndEdit);
    SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);

    if (attached) {
        AttachThreadInput(fgTid, myTid, FALSE);
    }
}

static void setup_tray_icon(AppState *app) {
    ZeroMemory(&app->nid, sizeof(app->nid));
    app->nid.cbSize = sizeof(app->nid);
    app->nid.hWnd = app->hwndMain;
    app->nid.uID = 1;
    app->nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    app->nid.uCallbackMessage = WM_APP_TRAY_ICON;
    app->nid.hIcon = app->hAppIcon ? app->hAppIcon : LoadIconW(NULL, IDI_APPLICATION);
    wchar_t hk_str[64] = L"Ctrl+Shift+F";
    if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
        settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
    } else {
        wcscpy(hk_str, L"단축키 꺼짐");
    }
    _snwprintf(app->nid.szTip, SW_ARRAY_LEN(app->nid.szTip),
               L"SuperFind — 초고속 파일 & 가상드라이브 검색 (%s)", hk_str);
    app->trayAdded = Shell_NotifyIconW(NIM_ADD, &app->nid) != FALSE;
    if (app->trayAdded) {
        KillTimer(app->hwndMain, TIMER_ID_TRAY_RETRY);
        app->trayRetryCount = 0;
    } else if (app->trayRetryCount < 15) {
        app->trayRetryCount++;
        SetTimer(app->hwndMain, TIMER_ID_TRAY_RETRY, 2000, NULL);
    }
}

static void append_zoom_menu_item(HMENU hm, UINT id, const wchar_t *text) {
    AppendMenuW(hm, MF_OWNERDRAW, id, text);
}

static void append_zoom_menu_sep(HMENU hm) {
    AppendMenuW(hm, MF_OWNERDRAW | MF_SEPARATOR, 0, NULL);
}

static void show_item_context_menu(AppState *app, POINT ptScreen) {
    if (app->selectedRow < 0 || !app->currentResult || (uint32_t)app->selectedRow >= app->currentResult->count) return;

    HMENU hMenu = CreatePopupMenu();
    append_zoom_menu_item(hMenu, IDM_OPEN_ITEM,      L"열기(&O)\tEnter");
    append_zoom_menu_item(hMenu, IDM_OPEN_FOLDER,    L"파일 위치 열기(&F)\tCtrl+Enter");
    append_zoom_menu_sep(hMenu);
    append_zoom_menu_item(hMenu, IDM_COPY_FULLPATH,  L"전체 경로 복사(&P)\tCtrl+Shift+C");
    append_zoom_menu_item(hMenu, IDM_COPY_NAME,      L"파일 이름만 복사(&N)");
    append_zoom_menu_item(hMenu, IDM_COPY_FILE,      L"파일 클립보드 복사(&C)\tCtrl+C");
    append_zoom_menu_sep(hMenu);
    append_zoom_menu_item(hMenu, IDM_DELETE_RECYCLE, L"휴지통으로 삭제(&D)\tDel");
    append_zoom_menu_item(hMenu, IDM_PROPERTIES,     L"속성(&R)\tAlt+Enter");

    SetMenuDefaultItem(hMenu, IDM_OPEN_ITEM, FALSE);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, ptScreen.x, ptScreen.y, 0, app->hwndMain, NULL);
    DestroyMenu(hMenu);
}

static HMENU build_main_menubar(void) {
    HMENU bar = CreateMenu();

    HMENU mFile = CreatePopupMenu();
    append_zoom_menu_item(mFile, IDM_OPEN_ITEM,     L"열기(&O)\tEnter");
    append_zoom_menu_item(mFile, IDM_OPEN_FOLDER,   L"파일 위치 열기(&F)\tCtrl+Enter");
    append_zoom_menu_sep(mFile);
    append_zoom_menu_item(mFile, IDM_EXPORT_CSV,    L"검색 결과 CSV로 내보내기(&E)...");
    if (!sw_is_elevated()) {
        append_zoom_menu_item(mFile, IDM_TOGGLE_ADMIN, L"관리자 권한으로 다시 실행 (NTFS MFT 초고속 모드)(&A)");
    }
    append_zoom_menu_sep(mFile);
    append_zoom_menu_item(mFile, IDM_HIDE_TO_TRAY,  L"시스템 트레이로 숨기기(&H)\tEsc");
    append_zoom_menu_item(mFile, IDM_TRAY_EXIT,     L"완전히 종료(&X)\tCtrl+Q");

    HMENU mEdit = CreatePopupMenu();
    append_zoom_menu_item(mEdit, IDM_COPY_FULLPATH, L"전체 경로 복사(&P)\tCtrl+Shift+C");
    append_zoom_menu_item(mEdit, IDM_COPY_NAME,     L"파일 이름만 복사(&N)");
    append_zoom_menu_item(mEdit, IDM_COPY_FILE,     L"파일 클립보드 복사(&C)\tCtrl+C");
    append_zoom_menu_sep(mEdit);
    append_zoom_menu_item(mEdit, IDM_FOCUS_SEARCH,  L"검색창으로 이동(&L)\tCtrl+F");
    append_zoom_menu_item(mEdit, IDM_CLEAR_SEARCH,  L"검색어 지우기(&D)");

    HMENU mView = CreatePopupMenu();
    append_zoom_menu_item(mView, IDM_VIEW_ZOOM_IN,    L"화면 확대(&I)\tCtrl++");
    append_zoom_menu_item(mView, IDM_VIEW_ZOOM_OUT,   L"화면 축소(&O)\tCtrl+-");
    append_zoom_menu_item(mView, IDM_VIEW_ZOOM_RESET, L"기본 크기 100%(&0)\tCtrl+0");
    append_zoom_menu_sep(mView);
    append_zoom_menu_item(mView, IDM_VIEW_TOPMOST,    L"항상 창 맨 위에 고정(&T)");
    append_zoom_menu_item(mView, IDM_VIEW_HIDDEN,     L"숨김 파일 표시(&H)");
    append_zoom_menu_item(mView, IDM_VIEW_HIGHLIGHT,  L"검색어 하이라이트 표시(&L)");
    append_zoom_menu_sep(mView);
    append_zoom_menu_item(mView, IDM_VIEW_VIRTUAL,    L"가상 드라이브만 보기(&V)");
    append_zoom_menu_item(mView, IDM_VIEW_FULLPATH,   L"전체 경로 검색(&P)");
    append_zoom_menu_item(mView, IDM_VIEW_CASE,       L"대소문자 구분(&C)");
    append_zoom_menu_item(mView, IDM_VIEW_REGEX,      L"정규식 모드(&R)");

    HMENU mIdx = CreatePopupMenu();
    append_zoom_menu_item(mIdx, IDM_REINDEX_ALL,    L"백그라운드 전체 드라이브 재색인(&R)\tF5");
    append_zoom_menu_item(mIdx, IDM_ADD_CUSTOM_DIR, L"가상/네트워크 폴더 경로 추가(&A)...");

    HMENU mSettings = CreatePopupMenu();
    append_zoom_menu_item(mSettings, IDM_OPEN_SETTINGS, L"환경설정(&P)...\tCtrl+,");
    append_zoom_menu_sep(mSettings);
    append_zoom_menu_item(mSettings, IDM_SET_WATCHER,   L"실시간 파일 변경 감시 활성화(&W)");
    append_zoom_menu_item(mSettings, IDM_SET_MIN_TRAY,  L"창 닫기 시 트레이로 최소화(&M)");

    HMENU mHelp = CreatePopupMenu();
    append_zoom_menu_item(mHelp, IDM_HELP_SYNTAX,   L"검색 문법 및 단축키 안내(&H)\tF1");
    if (g_app.stagedUpdate.ready) {
        append_zoom_menu_item(mHelp, IDM_APPLY_UPDATE_NOW, L"업데이트 적용 및 재실행(&R)");
    }
    append_zoom_menu_item(mHelp, IDM_CHECK_UPDATE,  L"업데이트 확인(&U)...");
    append_zoom_menu_sep(mHelp);
    append_zoom_menu_item(mHelp, IDM_HELP_ABOUT,    L"SuperFind 정보(&A)");

    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mFile,     L"파일(&F)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mEdit,     L"편집(&E)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mView,     L"보기(&V)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mIdx,      L"색인(&I)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mSettings, L"설정(&S)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mHelp,     L"도움말(&H)");
    return bar;
}

/* =========================================================================
 * Main Window Procedure (ZERO Blocking I/O on UI Thread!)
 * ========================================================================= */

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppState *app = &g_app;

    /* Automatically restore system tray icon if explorer.exe restarts */
    if (app->msgTaskbarCreated != 0 && msg == app->msgTaskbarCreated) {
        app->trayAdded = false;
        app->trayRetryCount = 0;
        setup_tray_icon(app);
        return 0;
    }

    switch (msg) {
        case WM_CREATE: {
            app->hwndMain = hwnd;
            app->msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
            if (app->msgTaskbarCreated != 0) {
                /* Allow TaskbarCreated from non-elevated explorer.exe even when SuperFind runs elevated (MFT mode) */
                ChangeWindowMessageFilterEx(hwnd, app->msgTaskbarCreated, MSGFLT_ALLOW, NULL);
            }

            /* 1. Register global hotkey & start background indexer FIRST for minimum cold-boot latency! */
            app->optVirtualOnly = app->settings.default_virtual_only;
            app->optMatchCase   = app->settings.default_match_case;
            app->optMatchPath   = app->settings.default_match_path;
            app->sortCol = SORT_COL_DEFAULT;
            app->sortAsc = true;

            apply_global_hotkey(app, false);
            app->searchThread = CreateThread(NULL, 0, search_thread_proc, app, 0, NULL);
            set_indexing_status(app, L"백그라운드 초기화 중...");
            launch_async_index_job(app, true, false, false);

            /* 2. Create lightweight native controls (icon cache & COM are deferred lazily until first paint!) */
            HDC hdc = GetDC(hwnd);
            app->dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
            ReleaseDC(hwnd, hdc);

            app->brHeaderBg = CreateSolidBrush(COL_BG_HEADER);
            app->brMenuBg   = CreateSolidBrush(RGB(255, 255, 255));
            app->activeMenuIdx = -1;
            recreate_fonts(app);

            DWORD cornerPref = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

            /* Integrated Scalable Top Menu Bar Buttons + Quick Zoom Controls */
            for (int i = 0; i < IDC_MENU_BTN_COUNT; i++) {
                app->hwndMenuBtns[i] = CreateWindowExW(
                    0, L"BUTTON", g_menu_labels[i], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                    0, 0, 60, 28, hwnd, (HMENU)(UINT_PTR)(IDC_MENU_BTN_BASE + i), app->hInst, NULL
                );
            }
            wchar_t init_zoom[16];
            _snwprintf(init_zoom, SW_ARRAY_LEN(init_zoom), L"%d%%", ui_zoom_pct());
            app->hwndZoomOutBtn = CreateWindowExW(0, L"BUTTON", L"−", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 26, 28, hwnd, (HMENU)IDC_ZOOM_OUT_BTN, app->hInst, NULL);
            app->hwndZoomPctBtn = CreateWindowExW(0, L"BUTTON", init_zoom, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 48, 28, hwnd, (HMENU)IDC_ZOOM_PCT_BTN, app->hInst, NULL);
            app->hwndZoomInBtn  = CreateWindowExW(0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 26, 28, hwnd, (HMENU)IDC_ZOOM_IN_BTN, app->hInst, NULL);

            app->hwndEdit = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                0, 0, 400, 32, hwnd, (HMENU)IDC_SEARCH_EDIT, app->hInst, NULL
            );
            SendMessageW(app->hwndEdit, WM_SETFONT, (WPARAM)app->fontSearch, TRUE);
            SendMessageW(app->hwndEdit, EM_SETCUEBANNER, TRUE,
                         (LPARAM)L"검색어 입력... (예: 보고서 pdf  |  virtual:  |  G:\\  |  ext:xlsx;hwp  |  size:>10mb)");
            app->origEditProc = (WNDPROC)SetWindowLongPtrW(app->hwndEdit, GWLP_WNDPROC, (LONG_PTR)search_edit_subclass_proc);

            app->hwndClearBtn = CreateWindowExW(0, L"BUTTON", L"✕", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                                0, 0, 32, 32, hwnd, (HMENU)IDC_CLEAR_BTN, app->hInst, NULL);
            SendMessageW(app->hwndClearBtn, WM_SETFONT, (WPARAM)app->fontRegular, TRUE);

            app->hwndAddDirBtn = CreateWindowExW(0, L"BUTTON", L"+ 경로 추가", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                                 0, 0, 90, 32, hwnd, (HMENU)IDC_ADD_FOLDER_BTN, app->hInst, NULL);
            SendMessageW(app->hwndAddDirBtn, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            app->hwndReindexBtn = CreateWindowExW(0, L"BUTTON", L"↻ 재색인", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                                  0, 0, 76, 32, hwnd, (HMENU)IDC_REINDEX_BTN, app->hInst, NULL);
            SendMessageW(app->hwndReindexBtn, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            for (int i = 0; i < IDC_CAT_COUNT; i++) {
                app->hwndCatBtns[i] = CreateWindowExW(
                    0, L"BUTTON", g_cat_labels[i], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                    0, 0, 60, 24, hwnd, (HMENU)(UINT_PTR)(IDC_CAT_BASE + i), app->hInst, NULL
                );
            }
            app->hwndOptVirtual = CreateWindowExW(0, L"BUTTON", L"★ 가상드라이브만", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 110, 24, hwnd, (HMENU)IDC_OPT_VIRTUAL, app->hInst, NULL);
            app->hwndOptCase    = CreateWindowExW(0, L"BUTTON", L"대소문자 (Aa)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 90, 24, hwnd, (HMENU)IDC_OPT_CASE, app->hInst, NULL);
            app->hwndOptPath    = CreateWindowExW(0, L"BUTTON", L"전체 경로", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 80, 24, hwnd, (HMENU)IDC_OPT_PATH, app->hInst, NULL);
            app->hwndOptRegex   = CreateWindowExW(0, L"BUTTON", L"정규식 (.*)", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                  0, 0, 80, 24, hwnd, (HMENU)IDC_OPT_REGEX, app->hInst, NULL);

            /* Pure C Custom Virtual ListView (Zero SysListView32 UIA hangs!) */
            app->hwndList = CreateWindowExW(
                0, L"SuperFindListView", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | WS_CLIPCHILDREN,
                0, 0, 800, 500, hwnd, (HMENU)IDC_RESULT_LIST, app->hInst, NULL
            );

            app->hwndStatus = CreateWindowExW(
                0, STATUSCLASSNAMEW, L"",
                WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                0, 0, 0, 0, hwnd, (HMENU)IDC_STATUS_BAR, app->hInst, NULL
            );
            SendMessageW(app->hwndStatus, WM_SETFONT, (WPARAM)app->fontSmall, TRUE);

            /* Restore saved search session if relaunched after update (--relaunch-focus) */
            if (app->relaunchFocus) {
                UpdateSessionState sess;
                if (updater_consume_session_state(&sess) && sess.valid) {
                    if (sess.selected_cat < IDC_CAT_COUNT) app->selectedCat = sess.selected_cat;
                    app->optVirtualOnly = sess.opt_virtual;
                    app->optMatchCase   = sess.opt_case;
                    app->optMatchPath   = sess.opt_path;
                    app->optRegex       = sess.opt_regex;
                    if (sess.query[0] && !app->startupQueryArg[0]) {
                        SetWindowTextW(app->hwndEdit, sess.query);
                    }
                }
            }
            if (app->startupQueryArg[0]) {
                SetWindowTextW(app->hwndEdit, app->startupQueryArg);
            }

            /* Load any verified pending_update.json staged on disk so [Apply & Restart] / Exit picks it up */
            if (load_staged_from_disk_if_needed(app)) {
                if (app->hMenuBar) {
                    DestroyMenu(app->hMenuBar);
                    app->hMenuBar = build_main_menubar();
                }
            }

            sync_menu_checkmarks(app);
            update_status_bar(app);
            PostMessageW(hwnd, WM_APP_INIT_TRAY, 0, 0);
            /* Delayed 2-second cleanup of temp updater helpers & portable .old backups */
            SetTimer(hwnd, TIMER_ID_UPDATER_CLEANUP, 2000, NULL);
            /* Periodic guard ensures Ctrl+Shift+F hotkey stays active (upgrades fallback -> RegisterHotKey when free) */
            SetTimer(hwnd, TIMER_ID_HOTKEY_GUARD, 15000, NULL);
            if (app->settings.auto_check_updates) {
                SetTimer(hwnd, TIMER_ID_AUTO_UPDATE, 3000, NULL);
                SetTimer(hwnd, TIMER_ID_PERIODIC_UPDATE, 6u * 3600u * 1000u, NULL);
            }
            SetFocus(app->hwndEdit);
            return 0;
        }

        case WM_APP_INIT_TRAY:
            if (!app->trayAdded) {
                setup_tray_icon(app);
            }
            return 0;

        case WM_APP_IPC_ACTIVATE: {
            wchar_t *raw_args = (wchar_t *)lParam;
            if (!app->updatingShutdown) {
                wchar_t q[512] = {0};
                parse_cli_flags_and_query(raw_args, NULL, NULL, NULL, q, SW_ARRAY_LEN(q));
                if (q[0] && app->hwndEdit) {
                    SetWindowTextW(app->hwndEdit, q);
                }
                show_and_focus_window(app);
            }
            free(raw_args);
            return 0;
        }

        case WM_APP_UPDATE_STAGED: {
            StagedUpdate *st = (StagedUpdate *)lParam;
            InterlockedExchange(&app->updateBusy, 0);
            if (!st) return 0;
            app->stagedUpdate = *st;
            free(st);

            if (app->hMenuBar) {
                DestroyMenu(app->hMenuBar);
                app->hMenuBar = build_main_menubar();
                sync_menu_checkmarks(app);
            }

            /* If window is currently hidden in tray (not actively in use), apply silently right away! */
            if (!IsWindowVisible(hwnd) && !app->settingsOpen) {
                if (apply_staged_update_via_helper(app, true, true, false)) {
                    DestroyWindow(hwnd);
                }
                return 0;
            }

            /* Window is open: do NOT interrupt typing; quietly show status hint and enable [Apply & Restart] */
            if (InterlockedCompareExchange(&app->isIndexing, 0, 0) == 0) {
                wchar_t hint[180];
                _snwprintf(hint, SW_ARRAY_LEN(hint),
                           L"새 버전 v%s 준비됨 — 종료(Ctrl+Q) 또는 도움말→업데이트 적용 및 재실행",
                           app->stagedUpdate.version);
                set_indexing_status(app, hint);
                update_status_bar(app);
            }
            return 0;
        }

        case WM_APP_UPDATE_CHECK_DONE: {
            UpdateReleaseInfo *info = (UpdateReleaseInfo *)lParam;
            if (!info) {
                InterlockedExchange(&app->updateBusy, 0);
                return 0;
            }
            if (info->manual_trigger && InterlockedCompareExchange(&app->isIndexing, 0, 0) == 0) {
                set_indexing_status(app, L"");
                update_status_bar(app);
            }

            if (info->status == UPDATE_STATUS_AVAILABLE) {
                wchar_t notes_snip[420] = {0};
                if (info->release_notes[0]) {
                    wcsncpy(notes_snip, info->release_notes, 380);
                    notes_snip[380] = L'\0';
                    if (wcslen(info->release_notes) > 380) {
                        wcscat_s(notes_snip, SW_ARRAY_LEN(notes_snip), L"\n...");
                    }
                }
                wchar_t prompt[1024];
                if (notes_snip[0]) {
                    _snwprintf(
                        prompt, SW_ARRAY_LEN(prompt),
                        L"SuperFind 새 버전이 GitHub에 배포되었습니다!\n\n"
                        L"• 현재 버전: v%s\n"
                        L"• 최신 버전: v%s\n\n"
                        L"%s\n\n"
                        L"지금 자동으로 다운로드하여 업데이트하시겠습니까?\n"
                        L"(업데이트 완료 후 SuperFind가 자동으로 다시 실행됩니다.)",
                        info->current_version, info->latest_version, notes_snip
                    );
                } else {
                    _snwprintf(
                        prompt, SW_ARRAY_LEN(prompt),
                        L"SuperFind 새 버전이 GitHub에 배포되었습니다!\n\n"
                        L"• 현재 버전: v%s\n"
                        L"• 최신 버전: v%s\n\n"
                        L"지금 자동으로 다운로드하여 업데이트하시겠습니까?\n"
                        L"(업데이트 완료 후 SuperFind가 자동으로 다시 실행됩니다.)",
                        info->current_version, info->latest_version
                    );
                }

                UINT mb_flags = MB_YESNO | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST;
                HWND owner = IsWindowVisible(hwnd) ? hwnd : NULL;
                int ans = MessageBoxW(owner, prompt, L"SuperFind 업데이트 안내", mb_flags);
                if (ans == IDYES) {
                    /* If already staged & verified for this version, apply instantaneously via native helper! */
                    if (app->stagedUpdate.ready && _wcsicmp(app->stagedUpdate.version, info->latest_version) == 0) {
                        bool in_tray = !IsWindowVisible(hwnd);
                        if (apply_staged_update_via_helper(app, true, in_tray, true)) {
                            free(info);
                            DestroyWindow(hwnd);
                            return 0;
                        }
                    }
                    /* Keep updateBusy = 1 while download/apply runs */
                    start_update_apply(app, info);
                    free(info);
                    return 0;
                }
            } else if (info->manual_trigger) {
                if (info->status == UPDATE_STATUS_UP_TO_DATE) {
                    wchar_t umsg[256];
                    _snwprintf(umsg, SW_ARRAY_LEN(umsg),
                               L"현재 최신 버전(v%s)을 사용 중입니다.", info->current_version);
                    MessageBoxW(hwnd, umsg, L"SuperFind 업데이트 확인", MB_ICONINFORMATION);
                } else {
                    wchar_t umsg[384];
                    _snwprintf(umsg, SW_ARRAY_LEN(umsg),
                               L"업데이트를 확인할 수 없습니다.\n\n사유: %s",
                               info->error_msg[0] ? info->error_msg : L"네트워크 오류");
                    MessageBoxW(hwnd, umsg, L"SuperFind 업데이트 확인", MB_ICONWARNING);
                }
            }

            free(info);
            InterlockedExchange(&app->updateBusy, 0);
            return 0;
        }

        case WM_APP_UPDATE_PROGRESS: {
            int pct = (int)wParam;
            wchar_t st[128];
            _snwprintf(st, SW_ARRAY_LEN(st), L"SuperFind 업데이트 다운로드 및 검증 중... (%d%%)", pct);
            set_indexing_status(app, st);
            update_status_bar(app);
            return 0;
        }

        case WM_APP_UPDATE_APPLY_DONE: {
            UpdateApplyResult *ar = (UpdateApplyResult *)lParam;
            if (ar) {
                if (ar->ok && ar->staged.ready) {
                    app->stagedUpdate = ar->staged;
                    bool in_tray = ar->restart_in_tray;
                    free(ar);
                    if (apply_staged_update_via_helper(app, true, in_tray, true)) {
                        DestroyWindow(hwnd);
                        return 0;
                    }
                    MessageBoxW(IsWindowVisible(hwnd) ? hwnd : NULL,
                                L"업데이트 헬퍼를 시작하지 못했습니다.",
                                L"SuperFind 업데이트 오류", MB_ICONERROR | MB_TOPMOST);
                } else {
                    wchar_t umsg[384];
                    _snwprintf(umsg, SW_ARRAY_LEN(umsg),
                               L"자동 업데이트를 완료할 수 없습니다.\n\n사유: %s",
                               ar->error_msg[0] ? ar->error_msg : L"알 수 없는 오류");
                    MessageBoxW(IsWindowVisible(hwnd) ? hwnd : NULL, umsg,
                                L"SuperFind 업데이트 오류", MB_ICONERROR | MB_TOPMOST);
                    free(ar);
                }
            }
            if (InterlockedCompareExchange(&app->isIndexing, 0, 0) == 0) {
                set_indexing_status(app, L"");
                update_status_bar(app);
            }
            InterlockedExchange(&app->updateBusy, 0);
            return 0;
        }

        case WM_SIZE:
            layout_main_window(app);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_DPICHANGED: {
            app->dpi = HIWORD(wParam);
            const RECT *suggested = (const RECT *)lParam;
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            recreate_fonts(app);
            apply_ui_zoom(app, ui_zoom_pct(), false, true);
            return 0;
        }

        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wParam;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, app->brHeaderBg);

            /* Crisp white top menu bar strip + bottom hairline border */
            int mb_h = app->menuBarHeight > 0 ? app->menuBarHeight : dpi_scale(28);
            RECT rcMenuStrip = { 0, 0, rc.right, mb_h };
            FillRect(hdc, &rcMenuStrip, app->brMenuBg);

            HPEN pen = CreatePen(PS_SOLID, 1, COL_BORDER_LINE);
            HGDIOBJ oldP = SelectObject(hdc, pen);
            MoveToEx(hdc, 0, mb_h, NULL);
            LineTo(hdc, rc.right, mb_h);

            RECT rcList;
            GetWindowRect(app->hwndList, &rcList);
            MapWindowPoints(HWND_DESKTOP, hwnd, (LPPOINT)&rcList, 2);
            MoveToEx(hdc, 0, rcList.top - 1, NULL);
            LineTo(hdc, rc.right, rcList.top - 1);
            SelectObject(hdc, oldP);
            DeleteObject(pen);
            return 1;
        }

        case WM_MEASUREITEM: {
            MEASUREITEMSTRUCT *mis = (MEASUREITEMSTRUCT *)lParam;
            if (mis->CtlType == ODT_MENU) {
                const wchar_t *txt = (const wchar_t *)mis->itemData;
                if (!txt) {
                    mis->itemWidth  = dpi_scale(80);
                    mis->itemHeight = dpi_scale(9);
                    return TRUE;
                }
                HDC hdc = GetDC(hwnd);
                HGDIOBJ oldF = SelectObject(hdc, app->fontRegular);
                const wchar_t *tab = wcschr(txt, L'\t');
                SIZE szL = {0}, szR = {0};
                if (tab) {
                    GetTextExtentPoint32W(hdc, txt, (int)(tab - txt), &szL);
                    GetTextExtentPoint32W(hdc, tab + 1, (int)wcslen(tab + 1), &szR);
                } else {
                    GetTextExtentPoint32W(hdc, txt, (int)wcslen(txt), &szL);
                }
                SelectObject(hdc, oldF);
                ReleaseDC(hwnd, hdc);

                mis->itemWidth  = (UINT)(dpi_scale(32) + szL.cx + (szR.cx > 0 ? dpi_scale(28) + szR.cx : 0) + dpi_scale(14));
                mis->itemHeight = (UINT)dpi_scale(26);
                return TRUE;
            }
            break;
        }

        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lParam;
            if (dis->CtlType == ODT_MENU) {
                HDC hdc = dis->hDC;
                RECT rc = dis->rcItem;
                const wchar_t *txt = (const wchar_t *)dis->itemData;

                if (!txt) {
                    HBRUSH brW = CreateSolidBrush(RGB(255, 255, 255));
                    FillRect(hdc, &rc, brW);
                    DeleteObject(brW);
                    int cy = (rc.top + rc.bottom) / 2;
                    HPEN hp = CreatePen(PS_SOLID, 1, COL_BORDER_LINE);
                    HGDIOBJ oldP = SelectObject(hdc, hp);
                    MoveToEx(hdc, rc.left + dpi_scale(8), cy, NULL);
                    LineTo(hdc, rc.right - dpi_scale(8), cy);
                    SelectObject(hdc, oldP);
                    DeleteObject(hp);
                    return TRUE;
                }

                bool selected = (dis->itemState & ODS_SELECTED) != 0;
                bool checked  = (dis->itemState & ODS_CHECKED) != 0;
                HBRUSH brBg = CreateSolidBrush(selected ? COL_ACCENT_BLUE_BG : RGB(255, 255, 255));
                FillRect(hdc, &rc, brBg);
                DeleteObject(brBg);

                SetBkMode(hdc, TRANSPARENT);
                HGDIOBJ oldF = SelectObject(hdc, app->fontRegular);
                if (checked) {
                    RECT rcChk = { rc.left + dpi_scale(6), rc.top, rc.left + dpi_scale(26), rc.bottom };
                    SetTextColor(hdc, COL_ACCENT_BLUE);
                    DrawTextW(hdc, L"✓", -1, &rcChk, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }

                const wchar_t *tab = wcschr(txt, L'\t');
                wchar_t left_buf[128] = {0};
                if (tab) {
                    size_t n = (size_t)(tab - txt);
                    if (n >= SW_ARRAY_LEN(left_buf)) n = SW_ARRAY_LEN(left_buf) - 1;
                    wcsncpy(left_buf, txt, n);
                } else {
                    wcsncpy(left_buf, txt, SW_ARRAY_LEN(left_buf) - 1);
                }

                RECT rcTxt = { rc.left + dpi_scale(28), rc.top, rc.right - dpi_scale(12), rc.bottom };
                SetTextColor(hdc, selected ? COL_ACCENT_BLUE : COL_TEXT_MAIN);
                DrawTextW(hdc, left_buf, -1, &rcTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                if (tab && tab[1]) {
                    SetTextColor(hdc, selected ? COL_ACCENT_BLUE : COL_TEXT_SUB);
                    DrawTextW(hdc, tab + 1, -1, &rcTxt, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                SelectObject(hdc, oldF);
                return TRUE;
            }

            UINT id = dis->CtlID;
            if (id >= IDC_MENU_BTN_BASE && id < IDC_MENU_BTN_BASE + IDC_MENU_BTN_COUNT) {
                int midx = (int)(id - IDC_MENU_BTN_BASE);
                draw_menu_bar_button(dis, g_menu_labels[midx], app->activeMenuIdx == midx, false);
                return TRUE;
            }
            if (id == IDC_ZOOM_OUT_BTN) {
                draw_menu_bar_button(dis, L"−", false, true);
                return TRUE;
            }
            if (id == IDC_ZOOM_IN_BTN) {
                draw_menu_bar_button(dis, L"+", false, true);
                return TRUE;
            }
            if (id == IDC_ZOOM_PCT_BTN) {
                wchar_t zbuf[16];
                _snwprintf(zbuf, SW_ARRAY_LEN(zbuf), L"%d%%", ui_zoom_pct());
                draw_menu_bar_button(dis, zbuf, ui_zoom_pct() != 100, true);
                return TRUE;
            }
            if (id >= IDC_CAT_BASE && id < IDC_CAT_BASE + IDC_CAT_COUNT) {
                uint8_t cat = (uint8_t)(id - IDC_CAT_BASE);
                draw_pill_button(dis, g_cat_labels[cat], app->selectedCat == cat, false);
                return TRUE;
            }
            if (id == IDC_OPT_VIRTUAL) { draw_pill_button(dis, L"★ 가상드라이브만", app->optVirtualOnly, true);  return TRUE; }
            if (id == IDC_OPT_CASE)    { draw_pill_button(dis, L"대소문자 (Aa)",   app->optMatchCase,   false); return TRUE; }
            if (id == IDC_OPT_PATH)    { draw_pill_button(dis, L"전체 경로",       app->optMatchPath,   false); return TRUE; }
            if (id == IDC_OPT_REGEX)   { draw_pill_button(dis, L"정규식 (.*)",     app->optRegex,       false); return TRUE; }
            if (id >= IDC_DRIVE_BTN_BASE && id <= IDC_DRIVE_BTN_MAX) {
                uint32_t didx = id - IDC_DRIVE_BTN_BASE;
                if (didx < app->driveMgr.count) {
                    const DriveSource *ds = &app->driveMgr.sources[didx];
                    draw_pill_button(dis, ds->badge_text, ds->enabled, ds->is_virtual);
                }
                return TRUE;
            }
            break;
        }

        case WM_COMMAND: {
            UINT id = LOWORD(wParam);
            UINT code = HIWORD(wParam);

            if (id == IDC_SEARCH_EDIT && code == EN_CHANGE) {
                UINT delay = app->settings.search_debounce_ms;
                if (delay == 0) {
                    KillTimer(hwnd, TIMER_ID_SEARCH);
                    trigger_search(app);
                } else {
                    SetTimer(hwnd, TIMER_ID_SEARCH, delay, NULL);
                }
                return 0;
            }
            if (id >= IDC_MENU_BTN_BASE && id < IDC_MENU_BTN_BASE + IDC_MENU_BTN_COUNT) {
                open_top_menu_popup(app, (int)(id - IDC_MENU_BTN_BASE));
                return 0;
            }
            if (id == IDC_ZOOM_IN_BTN || id == IDM_VIEW_ZOOM_IN) {
                apply_ui_zoom(app, ui_zoom_pct() + 10, true, false);
                return 0;
            }
            if (id == IDC_ZOOM_OUT_BTN || id == IDM_VIEW_ZOOM_OUT) {
                apply_ui_zoom(app, ui_zoom_pct() - 10, true, false);
                return 0;
            }
            if (id == IDC_ZOOM_PCT_BTN || id == IDM_VIEW_ZOOM_RESET) {
                apply_ui_zoom(app, 100, true, false);
                return 0;
            }
            if (id == IDC_CLEAR_BTN || id == IDM_CLEAR_SEARCH) {
                SetWindowTextW(app->hwndEdit, L"");
                SetFocus(app->hwndEdit);
                return 0;
            }
            if (id == IDC_REINDEX_BTN || id == IDM_REINDEX_ALL || id == IDM_TRAY_REINDEX) {
                launch_async_index_job(app, false, true, false);
                return 0;
            }
            if (id == IDC_ADD_FOLDER_BTN || id == IDM_ADD_CUSTOM_DIR) {
                action_add_custom_directory(app);
                return 0;
            }
            if (id >= IDC_CAT_BASE && id < IDC_CAT_BASE + IDC_CAT_COUNT) {
                app->selectedCat = (uint8_t)(id - IDC_CAT_BASE);
                for (int i = 0; i < IDC_CAT_COUNT; i++) InvalidateRect(app->hwndCatBtns[i], NULL, FALSE);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_VIRTUAL || id == IDM_VIEW_VIRTUAL) {
                app->optVirtualOnly = !app->optVirtualOnly;
                InvalidateRect(app->hwndOptVirtual, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_CASE || id == IDM_VIEW_CASE) {
                app->optMatchCase = !app->optMatchCase;
                InvalidateRect(app->hwndOptCase, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_PATH || id == IDM_VIEW_FULLPATH) {
                app->optMatchPath = !app->optMatchPath;
                InvalidateRect(app->hwndOptPath, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id == IDC_OPT_REGEX || id == IDM_VIEW_REGEX) {
                app->optRegex = !app->optRegex;
                InvalidateRect(app->hwndOptRegex, NULL, FALSE);
                sync_menu_checkmarks(app);
                trigger_search(app);
                return 0;
            }
            if (id >= IDC_DRIVE_BTN_BASE && id <= IDC_DRIVE_BTN_MAX) {
                uint32_t didx = id - IDC_DRIVE_BTN_BASE;
                if (didx < app->driveMgr.count) {
                    app->driveMgr.sources[didx].enabled = !app->driveMgr.sources[didx].enabled;
                    InvalidateRect(app->hwndDriveBtns[didx], NULL, FALSE);
                    trigger_search(app);
                }
                return 0;
            }

            switch (id) {
                case IDM_OPEN_ITEM:      action_open_selected(app); break;
                case IDM_OPEN_FOLDER:    action_open_containing_folder(app); break;
                case IDM_COPY_FULLPATH:  action_copy_full_path(app); break;
                case IDM_COPY_NAME:      action_copy_name_only(app); break;
                case IDM_COPY_FILE:      action_copy_file_hdrop(app); break;
                case IDM_PROPERTIES:     action_show_properties(app); break;
                case IDM_DELETE_RECYCLE: action_delete_to_recycle(app); break;
                case IDM_EXPORT_CSV:     action_export_csv(app); break;
                case IDM_TOGGLE_ADMIN:   action_relaunch_as_admin(app); break;
                case IDM_HIDE_TO_TRAY:   hide_to_tray_or_apply_update(app); break;
                case IDM_FOCUS_SEARCH:
                    SetFocus(app->hwndEdit);
                    SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                    break;
                case IDM_VIEW_TOPMOST:
                    app->settings.always_on_top = !app->settings.always_on_top;
                    SetWindowPos(hwnd, app->settings.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    break;
                case IDM_VIEW_HIDDEN:
                    app->settings.show_hidden_files = !app->settings.show_hidden_files;
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    trigger_search(app);
                    break;
                case IDM_VIEW_HIGHLIGHT:
                    app->settings.highlight_matches = !app->settings.highlight_matches;
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    InvalidateRect(app->hwndList, NULL, FALSE);
                    break;
                case IDM_SET_WATCHER:
                    app->settings.watch_realtime = !app->settings.watch_realtime;
                    settings_save(&app->settings);
                    if (!app->settings.watch_realtime && app->watcher) {
                        watcher_stop(app->watcher, 0);
                        app->watcher = NULL;
                    } else if (app->settings.watch_realtime && !app->watcher && app->activeIndex) {
                        app->watcher = watcher_start(app->activeIndex, hwnd);
                    }
                    sync_menu_checkmarks(app);
                    break;
                case IDM_SET_MIN_TRAY:
                    app->settings.minimize_to_tray = !app->settings.minimize_to_tray;
                    settings_save(&app->settings);
                    sync_menu_checkmarks(app);
                    break;
                case IDM_OPEN_SETTINGS:
                case IDM_TRAY_SETTINGS:
                    show_and_focus_window(app);
                    action_open_settings(app);
                    break;
                case IDM_HELP_SYNTAX:    action_show_help(app); break;
                case IDM_APPLY_UPDATE_NOW:
                    if (apply_staged_update_via_helper(app, true, false, true)) {
                        DestroyWindow(hwnd);
                    }
                    break;
                case IDM_CHECK_UPDATE:   start_update_check(app, true); break;
                case IDM_HELP_ABOUT:     action_show_about(app); break;
                case IDM_TRAY_SHOW:      show_and_focus_window(app); break;
                case IDM_TRAY_EXIT:      DestroyWindow(hwnd); break;
            }
            return 0;
        }

        case WM_TIMER:
            if (wParam == TIMER_ID_SEARCH) {
                KillTimer(hwnd, TIMER_ID_SEARCH);
                trigger_search(app);
                return 0;
            }
            if (wParam == TIMER_ID_WATCH_SYNC) {
                KillTimer(hwnd, TIMER_ID_WATCH_SYNC);
                trigger_search(app);
                return 0;
            }
            if (wParam == TIMER_ID_TRAY_RETRY) {
                KillTimer(hwnd, TIMER_ID_TRAY_RETRY);
                if (!app->trayAdded) {
                    setup_tray_icon(app);
                }
                return 0;
            }
            if (wParam == TIMER_ID_HOTKEY_GUARD) {
                if (!app->settingsOpen && app->settings.hotkey_enabled && app->settings.hotkey_vk != 0 && !app->hotkeyRegistered) {
                    /* Try upgrading to native RegisterHotKey; keep WH_KEYBOARD_LL fallback active if still claimed */
                    BOOL ok = RegisterHotKey(hwnd, HOTKEY_ID_GLOBAL,
                                             app->settings.hotkey_mods | MOD_NOREPEAT,
                                             app->settings.hotkey_vk);
                    if (ok) {
                        app->hotkeyRegistered = true;
                        uninstall_ll_hotkey_hook(app);
                        update_status_bar(app);
                    } else if (!app->hLowLevelKeyHook) {
                        app->hLowLevelKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, lowlevel_hotkey_proc, app->hInst, 0);
                        if (app->hLowLevelKeyHook) {
                            update_status_bar(app);
                        }
                    }
                }
                return 0;
            }
            if (wParam == TIMER_ID_UPDATER_CLEANUP) {
                KillTimer(hwnd, TIMER_ID_UPDATER_CLEANUP);
                HANDLE hc = CreateThread(NULL, 0, updater_delayed_cleanup_thread, NULL, 0, NULL);
                if (hc) CloseHandle(hc);
                return 0;
            }
            if (wParam == TIMER_ID_AUTO_UPDATE) {
                KillTimer(hwnd, TIMER_ID_AUTO_UPDATE);
                if (app->settings.auto_check_updates && !app->stagedUpdate.ready) {
                    start_update_check(app, false);
                }
                return 0;
            }
            if (wParam == TIMER_ID_PERIODIC_UPDATE) {
                if (app->settings.auto_check_updates && !app->stagedUpdate.ready) {
                    start_update_check(app, false);
                }
                return 0;
            }
            if (wParam == TIMER_ID_LIVE_PULSE) {
                if (InterlockedCompareExchange(&app->isStreamingLive, 0, 0) != 0) {
                    trigger_search(app);
                    uint32_t pub = app->activeIndex ? index_published_count(app->activeIndex) : 0;
                    UINT desired = (pub < 20000u) ? 100u : ((pub < 200000u) ? 250u : 600u);
                    if (desired != app->livePulseMs) {
                        app->livePulseMs = desired;
                        SetTimer(hwnd, TIMER_ID_LIVE_PULSE, desired, NULL);
                    }
                } else {
                    KillTimer(hwnd, TIMER_ID_LIVE_PULSE);
                    app->livePulseMs = 0;
                }
                return 0;
            }
            break;

        case WM_CONTEXTMENU: {
            HWND target = (HWND)wParam;
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            for (uint32_t i = 0; i < app->drive_btn_count; i++) {
                if (target == app->hwndDriveBtns[i] && app->driveMgr.sources[i].kind == DRIVE_KIND_CUSTOM) {
                    HMENU hm = CreatePopupMenu();
                    append_zoom_menu_item(hm, 1, L"이 지정 경로 제거(&R)");
                    GetCursorPos(&pt);
                    int cmd = TrackPopupMenu(hm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                    DestroyMenu(hm);
                    if (cmd == 1) {
                        drives_remove_custom_path(&app->driveMgr, app->driveMgr.sources[i].root_path);
                        rebuild_drive_buttons(app);
                        layout_main_window(app);
                        launch_async_index_job(app, false, true, true);
                    }
                    return 0;
                }
            }
            break;
        }

        case WM_APP_DRIVES_READY: {
            DriveManager *dm_new = (DriveManager *)lParam;
            if (dm_new) {
                if ((LONG)wParam == InterlockedCompareExchange(&app->activeJobGen, 0, 0)) {
                    app->driveMgr = *dm_new;
                    rebuild_drive_buttons(app);
                    layout_main_window(app);
                    update_status_bar(app);
                }
                free(dm_new);
            }
            return 0;
        }

        case WM_APP_INDEX_PROGRESS:
            if ((LONG)wParam == InterlockedCompareExchange(&app->activeJobGen, 0, 0)) {
                update_status_bar(app);
            }
            return 0;

        case WM_APP_INDEX_ATTACH: {
            IndexAttachMsg *msg_a = (IndexAttachMsg *)lParam;
            if (!msg_a) return 0;

            if (msg_a->gen != InterlockedCompareExchange(&app->activeJobGen, 0, 0)) {
                index_release(msg_a->idx);
                free(msg_a);
                return 0;
            }

            if (app->watcher) {
                watcher_stop(app->watcher, 0);
                app->watcher = NULL;
            }

            if (app->currentResult) {
                search_result_destroy(app->currentResult);
                app->currentResult = NULL;
            }
            app->topRow = 0;
            app->selectedRow = -1;
            vlist_sync_scrollbars(app);

            AcquireSRWLockExclusive(&app->ptrLock);
            FileIndex *old_idx = app->activeIndex;
            app->activeIndex = msg_a->idx;
            ReleaseSRWLockExclusive(&app->ptrLock);

            if (old_idx) index_release(old_idx);

            InterlockedExchange(&app->isStreamingLive, msg_a->streaming_active ? 1 : 0);
            if (msg_a->streaming_active) {
                app->livePulseMs = 100u;
                SetTimer(hwnd, TIMER_ID_LIVE_PULSE, 100u, NULL);
            } else {
                KillTimer(hwnd, TIMER_ID_LIVE_PULSE);
                app->livePulseMs = 0;
            }

            free(msg_a);
            trigger_search(app);
            update_status_bar(app);
            InvalidateRect(app->hwndList, NULL, FALSE);
            return 0;
        }

        case WM_APP_INDEX_DONE: {
            if ((LONG)wParam != InterlockedCompareExchange(&app->activeJobGen, 0, 0)) return 0;
            InterlockedExchange(&app->isIndexing, 0);
            InterlockedExchange(&app->isStreamingLive, 0);
            KillTimer(hwnd, TIMER_ID_LIVE_PULSE);

            if (app->watcher) {
                watcher_stop(app->watcher, 0);
                app->watcher = NULL;
            }
            if (app->activeIndex && app->settings.watch_realtime) {
                app->watcher = watcher_start(app->activeIndex, hwnd);
            }

            trigger_search(app);
            update_status_bar(app);
            return 0;
        }

        case WM_APP_SEARCH_DONE: {
            SearchDelivery *deliv = (SearchDelivery *)lParam;
            if (!deliv) return 0;

            bool valid = (deliv->token == InterlockedCompareExchange(&app->searchToken, 0, 0)) &&
                         (deliv->idx_ref == app->activeIndex);
            if (!valid) {
                search_result_destroy(deliv->res);
                index_release(deliv->idx_ref);
                free(deliv);
                return 0;
            }

            if (app->currentResult) search_result_destroy(app->currentResult);
            app->currentResult = deliv->res;
            index_release(deliv->idx_ref);
            free(deliv);

            if (app->selectedRow >= (int)app->currentResult->count) {
                app->selectedRow = (app->currentResult->count > 0) ? 0 : -1;
            }
            vlist_sync_scrollbars(app);
            InvalidateRect(app->hwndList, NULL, FALSE);
            update_status_bar(app);
            return 0;
        }

        case WM_APP_WATCHER_DIRTY:
            SetTimer(hwnd, TIMER_ID_WATCH_SYNC, 450, NULL);
            return 0;

        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) {
                launch_async_index_job(app, false, false, false);
            }
            break;

        case WM_HOTKEY:
            if (wParam == HOTKEY_ID_GLOBAL) {
                if (IsWindowVisible(hwnd) && GetForegroundWindow() == hwnd) hide_to_tray_or_apply_update(app);
                else show_and_focus_window(app);
                return 0;
            }
            break;

        case WM_SYSKEYDOWN:
            if (wParam == 'D') {
                SetFocus(app->hwndEdit);
                SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                return 0;
            }
            if (wParam == 'F') { open_top_menu_popup(app, 0); return 0; }
            if (wParam == 'E') { open_top_menu_popup(app, 1); return 0; }
            if (wParam == 'V') { open_top_menu_popup(app, 2); return 0; }
            if (wParam == 'I') { open_top_menu_popup(app, 3); return 0; }
            if (wParam == 'S') { open_top_menu_popup(app, 4); return 0; }
            if (wParam == 'H') { open_top_menu_popup(app, 5); return 0; }
            break;

        case WM_KEYDOWN:
            if (wParam == VK_F5) { launch_async_index_job(app, false, true, false); return 0; }
            if (wParam == VK_F1) { action_show_help(app); return 0; }
            if (wParam == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SetFocus(app->hwndEdit);
                SendMessageW(app->hwndEdit, EM_SETSEL, 0, -1);
                return 0;
            }
            break;

        case WM_APP_TRAY_ICON:
            if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                show_and_focus_window(app);
                return 0;
            }
            if (lParam == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);
                wchar_t hk_str[64] = L"";
                wchar_t show_lbl[128];
                if (app->settings.hotkey_enabled && app->settings.hotkey_vk != 0) {
                    settings_format_hotkey(app->settings.hotkey_mods, app->settings.hotkey_vk, hk_str, SW_ARRAY_LEN(hk_str));
                    _snwprintf(show_lbl, SW_ARRAY_LEN(show_lbl), L"SuperFind 열기 (%s)", hk_str);
                } else {
                    wcscpy(show_lbl, L"SuperFind 열기");
                }
                HMENU tm = CreatePopupMenu();
                AppendMenuW(tm, MF_STRING, IDM_TRAY_SHOW,     show_lbl);
                AppendMenuW(tm, MF_STRING, IDM_TRAY_SETTINGS, L"환경설정... (Ctrl+,)");
                AppendMenuW(tm, MF_STRING, IDM_TRAY_REINDEX,  L"백그라운드 전체 재색인");
                if (app->stagedUpdate.ready) {
                    wchar_t upd_lbl[96];
                    _snwprintf(upd_lbl, SW_ARRAY_LEN(upd_lbl), L"업데이트 적용 및 재실행 (v%s)", app->stagedUpdate.version);
                    AppendMenuW(tm, MF_STRING, IDM_APPLY_UPDATE_NOW, upd_lbl);
                }
                AppendMenuW(tm, MF_STRING, IDM_CHECK_UPDATE,  L"업데이트 확인...");
                AppendMenuW(tm, MF_SEPARATOR, 0, NULL);
                AppendMenuW(tm, MF_STRING, IDM_TRAY_EXIT,     L"종료 (Ctrl+Q)");
                SetMenuDefaultItem(tm, IDM_TRAY_SHOW, FALSE);
                TrackPopupMenu(tm, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
                DestroyMenu(tm);
                return 0;
            }
            break;

        case WM_QUERYENDSESSION:
            return TRUE;

        case WM_ENDSESSION:
            if (wParam) {
                app->endingSession = true;
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_CLOSE:
            if (app->settings.minimize_to_tray && !(GetKeyState(VK_SHIFT) & 0x8000)) {
                if (!app->trayAdded) setup_tray_icon(app);
                /* Always keep resident in tray on Close (X) even if Explorer tray icon is still initializing */
                hide_to_tray_or_apply_update(app);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY: {
            /* If user explicitly exits (Ctrl+Q / Close / Exit) while a verified update is staged,
             * immediately stop IPC and launch topmost native progress helper (skip during OS shutdown!) */
            if (!app->endingSession && !app->silentPatchLaunched && load_staged_from_disk_if_needed(app)) {
                apply_staged_update_via_helper(app, false, true, true);
            }
            ipc_stop_server(app);
            if (app->hotkeyRegistered) UnregisterHotKey(hwnd, HOTKEY_ID_GLOBAL);
            uninstall_ll_hotkey_hook(app);
            if (app->trayAdded) {
                Shell_NotifyIconW(NIM_DELETE, &app->nid);
                app->trayAdded = false;
            }

            if (app->currentJobCancel) {
                InterlockedExchange(&app->currentJobCancel->cancelled, 1);
                job_cancel_release(app->currentJobCancel);
                app->currentJobCancel = NULL;
            }

            if (app->watcher) {
                watcher_stop(app->watcher, 250);
                app->watcher = NULL;
            }

            EnterCriticalSection(&app->searchQueueLock);
            app->shuttingDown = true;
            WakeAllConditionVariable(&app->searchQueueCv);
            LeaveCriticalSection(&app->searchQueueLock);

            if (app->searchThread) {
                WaitForSingleObject(app->searchThread, 500);
                CloseHandle(app->searchThread);
                app->searchThread = NULL;
            }

            AcquireSRWLockExclusive(&app->ptrLock);
            FileIndex *old_idx = app->activeIndex;
            app->activeIndex = NULL;
            ReleaseSRWLockExclusive(&app->ptrLock);

            if (old_idx) index_release(old_idx);

            if (app->currentResult) {
                search_result_destroy(app->currentResult);
                app->currentResult = NULL;
            }

            icon_cache_release_hicons(app);
            if (app->hMenuBar)    { DestroyMenu(app->hMenuBar); app->hMenuBar = NULL; }
            if (app->fontRegular) DeleteObject(app->fontRegular);
            if (app->fontBold)    DeleteObject(app->fontBold);
            if (app->fontSearch)  DeleteObject(app->fontSearch);
            if (app->fontSmall)   DeleteObject(app->fontSmall);
            if (app->brHeaderBg)  DeleteObject(app->brHeaderBg);
            if (app->brMenuBg)    DeleteObject(app->brMenuBg);

            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* =========================================================================
 * Application Entry Point
 * ========================================================================= */

int ui_run_app(HINSTANCE hInstance, int nCmdShow, const wchar_t *raw_cmdline) {
    bool start_in_tray  = false;
    bool force_show     = false;
    bool relaunch_focus = false;
    wchar_t cli_query[512] = {0};
    parse_cli_flags_and_query(raw_cmdline, &start_in_tray, &force_show, &relaunch_focus,
                              cli_query, SW_ARRAY_LEN(cli_query));

    HANDLE hMutex = CreateMutexW(NULL, FALSE, SF_SINGLE_INST_MUTEX);
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!ipc_send_to_existing_instance(raw_cmdline)) {
            /* Existing instance may have just stopped IPC for update shutdown — check active updater mutex! */
            for (int retry = 0; retry < 20; retry++) {
                if (updater_handle_active_update_reclick(raw_cmdline)) {
                    CloseHandle(hMutex);
                    return 0;
                }
                if (ipc_send_to_existing_instance(raw_cmdline)) {
                    CloseHandle(hMutex);
                    return 0;
                }
                Sleep(50);
            }
            /* Fallback activate window if still present */
            HWND existing = FindWindowW(L"SuperFindMainWndClass", NULL);
            if (existing) {
                ShowWindow(existing, SW_RESTORE);
                ShowWindow(existing, SW_SHOW);
                SetForegroundWindow(existing);
                PostMessageW(existing, WM_COMMAND, MAKEWPARAM(IDM_TRAY_SHOW, 0), 0);
                CloseHandle(hMutex);
                return 0;
            }
            /* Old instance fully exited without update -> retry mutex acquisition once cleanly */
            CloseHandle(hMutex);
            hMutex = CreateMutexW(NULL, FALSE, SF_SINGLE_INST_MUTEX);
            if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
                CloseHandle(hMutex);
                return 0;
            }
        } else {
            CloseHandle(hMutex);
            return 0;
        }
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);

    ZeroMemory(&g_app, sizeof(g_app));
    g_app.hInst = hInstance;
    g_app.hSingleInstanceMutex = hMutex;
    g_app.relaunchFocus = relaunch_focus;
    if (cli_query[0]) {
        wcsncpy(g_app.startupQueryArg, cli_query, SW_ARRAY_LEN(g_app.startupQueryArg) - 1);
    }
    settings_load(&g_app.settings);
    ipc_start_server(&g_app);
    InitializeSRWLock(&g_app.ptrLock);
    InitializeCriticalSectionAndSpinCount(&g_app.searchQueueLock, 2000);
    InitializeCriticalSectionAndSpinCount(&g_app.statusTextLock, 1000);
    InitializeConditionVariable(&g_app.searchQueueCv);

    g_app.hAppIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));

    /* Register Custom Pure C Virtual ListView Control */
    WNDCLASSEXW vlc;
    ZeroMemory(&vlc, sizeof(vlc));
    vlc.cbSize = sizeof(vlc);
    vlc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    vlc.lpfnWndProc = vlist_wnd_proc;
    vlc.hInstance = hInstance;
    vlc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    vlc.hbrBackground = NULL;
    vlc.lpszClassName = L"SuperFindListView";
    RegisterClassExW(&vlc);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = g_app.hAppIcon ? g_app.hAppIcon : LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"SuperFindMainWndClass";

    if (!RegisterClassExW(&wc)) {
        ipc_stop_server(&g_app);
        if (g_app.hSingleInstanceMutex) { CloseHandle(g_app.hSingleInstanceMutex); g_app.hSingleInstanceMutex = NULL; }
        if (g_app.comInitialized) CoUninitialize();
        return 1;
    }

    g_app.hMenuBar = build_main_menubar();
    DWORD main_ex_style = g_app.settings.always_on_top ? WS_EX_TOPMOST : 0;
    HWND hwnd = CreateWindowExW(
        main_ex_style,
        L"SuperFindMainWndClass",
        L"SuperFind — 초고속 파일 & 가상드라이브 검색",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1180, 740,
        NULL,
        NULL,
        hInstance,
        NULL
    );

    if (!hwnd) {
        ipc_stop_server(&g_app);
        if (g_app.hSingleInstanceMutex) { CloseHandle(g_app.hSingleInstanceMutex); g_app.hSingleInstanceMutex = NULL; }
        if (g_app.comInitialized) CoUninitialize();
        return 1;
    }

    if (force_show || (!start_in_tray && !g_app.settings.start_minimized)) {
        ShowWindow(hwnd, (force_show || relaunch_focus) ? SW_SHOWNORMAL : nCmdShow);
        UpdateWindow(hwnd);
        if (relaunch_focus) {
            SetForegroundWindow(hwnd);
        }
    }

    /* Register Win32 Accelerator Table so Ctrl+, / Ctrl+F / Ctrl+Q / Ctrl++ / Ctrl+- / Ctrl+0 / F5 / F1 work reliably */
    ACCEL accels[] = {
        { FVIRTKEY | FCONTROL,           VK_OEM_COMMA, IDM_OPEN_SETTINGS   },
        { FVIRTKEY | FCONTROL,           'F',          IDM_FOCUS_SEARCH    },
        { FVIRTKEY | FCONTROL,           'Q',          IDM_TRAY_EXIT       },
        { FVIRTKEY | FCONTROL,           VK_OEM_PLUS,  IDM_VIEW_ZOOM_IN    },
        { FVIRTKEY | FCONTROL | FSHIFT,  VK_OEM_PLUS,  IDM_VIEW_ZOOM_IN    },
        { FVIRTKEY | FCONTROL,           VK_ADD,       IDM_VIEW_ZOOM_IN    },
        { FVIRTKEY | FCONTROL,           VK_OEM_MINUS, IDM_VIEW_ZOOM_OUT   },
        { FVIRTKEY | FCONTROL | FSHIFT,  VK_OEM_MINUS, IDM_VIEW_ZOOM_OUT   },
        { FVIRTKEY | FCONTROL,           VK_SUBTRACT,  IDM_VIEW_ZOOM_OUT   },
        { FVIRTKEY | FCONTROL,           '0',          IDM_VIEW_ZOOM_RESET },
        { FVIRTKEY | FCONTROL,           VK_NUMPAD0,   IDM_VIEW_ZOOM_RESET },
        { FVIRTKEY,                      VK_F5,        IDM_REINDEX_ALL     },
        { FVIRTKEY,                      VK_F1,        IDM_HELP_SYNTAX     }
    };
    HACCEL hAccel = CreateAcceleratorTableW(accels, (int)SW_ARRAY_LEN(accels));

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (hAccel && TranslateAcceleratorW(hwnd, hAccel, &msg)) {
            continue;
        }
        if (msg.message == WM_KEYDOWN) {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT)   & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU)    & 0x8000) != 0;

            if (msg.wParam == VK_OEM_COMMA && ctrl && !shift && !alt) {
                action_open_settings(&g_app);
                continue;
            }
            if (msg.wParam == 'Q' && ctrl && !shift && !alt) {
                DestroyWindow(hwnd);
                continue;
            }
            if (ctrl && !alt) {
                if (msg.wParam == VK_OEM_PLUS || msg.wParam == VK_ADD) {
                    apply_ui_zoom(&g_app, ui_zoom_pct() + 10, true, false);
                    continue;
                }
                if (msg.wParam == VK_OEM_MINUS || msg.wParam == VK_SUBTRACT) {
                    apply_ui_zoom(&g_app, ui_zoom_pct() - 10, true, false);
                    continue;
                }
                if ((msg.wParam == '0' || msg.wParam == VK_NUMPAD0) && !shift) {
                    apply_ui_zoom(&g_app, 100, true, false);
                    continue;
                }
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (hAccel) DestroyAcceleratorTable(hAccel);

    ipc_stop_server(&g_app);
    DeleteCriticalSection(&g_app.searchQueueLock);
    DeleteCriticalSection(&g_app.statusTextLock);
    if (g_app.hSingleInstanceMutex) { CloseHandle(g_app.hSingleInstanceMutex); g_app.hSingleInstanceMutex = NULL; }
    if (g_app.comInitialized) CoUninitialize();
    return (int)msg.wParam;
}
