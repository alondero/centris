static const WCHAR PREFS_CLASS[] = L"CentrisPreferences";
static int prefs_wanted;

static void prefs_paint(HWND h) {
    PAINTSTRUCT ps;
    RECT cr;
    HDC dc = BeginPaint(h, &ps);
    GetClientRect(h, &cr);
    Canvas panel = canvas_new(cr.right, cr.bottom);
    if (panel.px) {
        prefs_draw(&panel, (double)cr.right / PREFS_WIDTH);
        for (int i = 0; i < panel.w * panel.h; i++)
            panel.px[i] = ui_mix(ui_theme.surface, panel.px[i] & 0xFFFFFF, (panel.px[i] >> 24) / 255.0);
        BITMAPINFO bi;
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = panel.w;
        bi.bmiHeader.biHeight = -panel.h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        SetDIBitsToDevice(dc, 0, 0, (DWORD)panel.w, (DWORD)panel.h, 0, 0, 0, (UINT)panel.h, panel.px, &bi, DIB_RGB_COLORS);
    }
    canvas_free(&panel);
    EndPaint(h, &ps);
}

static bool prefs_take_key(WPARAM vk) {
    switch (vk) {
    case VK_UP: return prefs_key(PREFS_KEY_UP);
    case VK_DOWN: return prefs_key(PREFS_KEY_DOWN);
    case VK_LEFT: return prefs_key(PREFS_KEY_LEFT);
    case VK_RIGHT: return prefs_key(PREFS_KEY_RIGHT);
    case VK_TAB: return prefs_key(GetKeyState(VK_SHIFT) & 0x8000 ? PREFS_KEY_PREVIOUS_PAGE : PREFS_KEY_NEXT_PAGE);
    case VK_SPACE:
    case VK_RETURN: return prefs_key(PREFS_KEY_PRESS);
    case VK_ESCAPE: return prefs_key(PREFS_KEY_CLOSE);
    default: return false;
    }
}

static LRESULT CALLBACK prefs_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    RECT cr;
    GetClientRect(h, &cr);
    double size = cr.right > 0 && cr.bottom > 0 ? (double)cr.right / PREFS_WIDTH : 1;
    double x = GET_X_LPARAM(lp) / size, y = GET_Y_LPARAM(lp) / size;
    bool redraw = false;
    switch (msg) {
    case WM_PAINT: prefs_paint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: prefs_close(); return 0;
    case WM_MOUSEMOVE: redraw = prefs_pointer(POINTER_MOVED, x, y); break;
    case WM_LBUTTONDOWN:
        SetCapture(h);
        redraw = prefs_pointer(POINTER_PRESSED, x, y);
        break;
    case WM_LBUTTONUP:
        ReleaseCapture();
        redraw = prefs_pointer(POINTER_RELEASED, x, y);
        break;
    case WM_MOUSEWHEEL: redraw = prefs_wheel(-GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA); break;
    case WM_KEYDOWN: redraw = prefs_take_key(wp); break;
    default: return DefWindowProcW(h, msg, wp, lp);
    }
    if (redraw) InvalidateRect(h, NULL, FALSE);
    return 0;
}

static HWND prefs_window(void) {
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = prefs_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = PREFS_CLASS;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = app_icon_big;
    RegisterClassW(&wc);
    WCHAR name[256], title[300];
    mac_to_wide(rt_game.name, name, 256);
    _snwprintf(title, 299, L"%ls Preferences", name);
    title[299] = 0;
    enum { ONE_AND_A_HALF_FROM = 3 };
    int w = PREFS_WIDTH, h = PREFS_HEIGHT;
    if (scale >= ONE_AND_A_HALF_FROM) {
        w = w * 3 / 2;
        h = h * 3 / 2;
    }
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r = {0, 0, w, h};
    AdjustWindowRectEx(&r, style, FALSE, 0);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    int x = (work_area.left + work_area.right - ww) / 2, y = (work_area.top + work_area.bottom - wh) / 2;
    return CreateWindowExW(0, PREFS_CLASS, title, style | WS_VISIBLE, x, y, ww, wh, main_hwnd(), NULL, wc.hInstance, NULL);
}

static void prefs_show(void) {
    enum { LOOK_IN_MS = 50 };
    prefs_wanted = 0;
    if (prefs_is_open() || settings_count() == 0) return;
    HWND panel = prefs_window();
    if (!panel) return;
    bool was_enabled[MAXHOST] = {false};
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].hwnd) was_enabled[i] = !EnableWindow(hosts[i].hwnd, FALSE);
    program_prefs_read();
    prefs_open();
    while (prefs_is_open()) {
        MsgWaitForMultipleObjects(0, NULL, FALSE, LOOK_IN_MS, QS_ALLINPUT);
        MSG m;
        while (prefs_is_open() && PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) ExitProcess(0);
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        script_tick();
        sound_idle();
    }
    for (int i = 0; i < MAXHOST; i++)
        if (hosts[i].hwnd && was_enabled[i]) EnableWindow(hosts[i].hwnd, TRUE);
    DestroyWindow(panel);
    if (main_hwnd()) SetActiveWindow(main_hwnd());
    program_prefs_apply();
    prefs_wanted = 0;
    button = 0;
}
