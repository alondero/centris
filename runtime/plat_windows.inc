#include <commdlg.h>
#include <SDL_syswm.h>

static WCHAR *wide_from_utf8(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    WCHAR *w = (WCHAR *)calloc((size_t)(n > 0 ? n : 1), sizeof(WCHAR));
    if (!w) rt_fatal("out of memory for a dialog");
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static HWND dialog_owner(void) {
    SDL_Window *w = stage.window ? stage.window : SDL_GetKeyboardFocus();
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    return w && SDL_GetWindowWMInfo(w, &info) ? info.info.win.window : NULL;
}

static int native_file_dialog(int save, char *title, const char *initial, char *out, int outlen) {
    OPENFILENAMEA ofn;
    char chosen[MAX_PATH];
    snprintf(chosen, sizeof chosen, "%s", rt_path_base(initial));
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = dialog_owner();
    ofn.lpstrFilter = "All files\0*.*\0";
    ofn.lpstrFile = chosen;
    ofn.nMaxFile = sizeof chosen;
    ofn.lpstrInitialDir = data_dir;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameA(&ofn) : GetOpenFileNameA(&ofn))) return 0;
    snprintf(out, (size_t)outlen, "%s", chosen);
    return 1;
}

static int native_alert(int type, const char *title, const char *text, const char *const *buttons, int nbuttons, int default_button) {
    (void)buttons;
    UINT flags = MB_SETFOREGROUND | MB_TASKMODAL;
    flags |= nbuttons <= 1 ? MB_OK : nbuttons == 2 ? MB_OKCANCEL : MB_YESNOCANCEL;
    flags |= default_button == 2 ? MB_DEFBUTTON2 : default_button == 3 ? MB_DEFBUTTON3 : 0;
    flags |= type == 0 ? MB_ICONSTOP : type == 1 ? MB_ICONINFORMATION : type == 2 ? MB_ICONWARNING : 0;
    WCHAR *wide_title = wide_from_utf8(title), *wide_text = wide_from_utf8(text);
    int answer = MessageBoxW(dialog_owner(), wide_text, wide_title, flags);
    free(wide_title);
    free(wide_text);
    if (nbuttons <= 1) return 1;
    if (nbuttons == 2) return answer == IDCANCEL ? 2 : 1;
    return answer == IDYES ? 1 : answer == IDNO ? 2 : answer == IDCANCEL ? 3 : default_button;
}
