static HCURSOR made_pointer;
static uint32_t pointer_serial;

static HCURSOR pointer_from_image(const Pointer *p) {
    BITMAPV5HEADER header;
    memset(&header, 0, sizeof header);
    header.bV5Size = sizeof header;
    header.bV5Width = p->w;
    header.bV5Height = -p->h;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;
    void *bits = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP colour = CreateDIBSection(dc, (BITMAPINFO *)&header, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    HBITMAP mask = CreateBitmap(p->w, p->h, 1, 1, NULL);
    HCURSOR made = NULL;
    if (colour && mask && bits) {
        memcpy(bits, p->argb, (size_t)p->w * (size_t)p->h * 4);
        ICONINFO info = {FALSE, (DWORD)p->hot_x, (DWORD)p->hot_y, mask, colour};
        made = (HCURSOR)CreateIconIndirect(&info);
    }
    if (colour) DeleteObject(colour);
    if (mask) DeleteObject(mask);
    return made;
}

static HCURSOR system_pointer(PointerShape shape) {
    return LoadCursor(NULL, shape == POINTER_TEXT ? IDC_IBEAM : shape == POINTER_CROSS ? IDC_CROSS : shape == POINTER_WAIT ? IDC_WAIT : IDC_ARROW);
}

static HCURSOR pointer_handle(void) {
    const Pointer *p = pointer_now(scale);
    if (p->shape == POINTER_HIDDEN) return NULL;
    if (p->shape != POINTER_IMAGE || !p->argb) return system_pointer(p->shape);
    if (p->serial != pointer_serial) {
        HCURSOR old = made_pointer;
        made_pointer = pointer_from_image(p);
        pointer_serial = p->serial;
        SetCursor(made_pointer ? made_pointer : system_pointer(POINTER_ARROW));
        if (old) DestroyCursor(old);
    }
    return made_pointer ? made_pointer : system_pointer(POINTER_ARROW);
}

static void show_pointer(void) {
    static uint32_t shown;
    uint32_t serial = pointer_now(scale)->serial;
    if (serial == shown) return;
    POINT at;
    GetCursorPos(&at);
    HWND under = WindowFromPoint(at);
    if (!under || !host_of(under) || SendMessageW(under, WM_NCHITTEST, 0, MAKELPARAM(at.x, at.y)) != HTCLIENT) return;
    shown = serial;
    SetCursor(pointer_handle());
}
