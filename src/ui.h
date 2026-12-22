#ifndef SUPERFIND_UI_H
#define SUPERFIND_UI_H

#include "common.h"

/* Launch the native Win32 SuperFind GUI application */
int ui_run_app(HINSTANCE hInstance, int nCmdShow, const wchar_t *raw_cmdline);

#endif /* SUPERFIND_UI_H */
