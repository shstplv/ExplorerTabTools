#pragma once

#include <commctrl.h>
#include <gdiplus.h>
#include <uxtheme.h>
#include <shellscalingapi.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "shcore.lib")

namespace TrayMenu {
constexpr UINT_PTR themeTimer = 2;
constexpr int width = 386, height = 354;
constexpr int scalePercent = 90;
constexpr wchar_t className[] = L"ExplorerTabTools.Menu";
HWND panel, hovered;
bool keyboardFocus;
UINT dpi = 96;
int px(int n) { return MulDiv(n * scalePercent, dpi, 96 * 100); }

struct Palette {
    COLORREF surface, text, secondary, divider, hover, subtle, accent, onAccent, outline;
};
Palette colors;
bool light;

void readTheme() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON)) {
        COLORREF bg = GetSysColor(COLOR_WINDOW), fg = GetSysColor(COLOR_WINDOWTEXT);
        light = GetGValue(bg) >= 128;
        colors = {bg, fg, fg, fg, bg, bg, GetSysColor(COLOR_HIGHLIGHT), GetSysColor(COLOR_HIGHLIGHTTEXT), fg};
        return;
    }
    // В смешанной теме цвет панели задач задаёт системный режим Windows.
    DWORD value = 0, bytes = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &bytes);
    light = value != 0;
    colors = light
        ? Palette{RGB(250,250,251), RGB(26,27,30), RGB(80,84,92), RGB(224,225,229), RGB(235,236,239),
                  RGB(239,240,243), RGB(0,99,184), RGB(255,255,255), RGB(123,126,133)}
        : Palette{RGB(36,37,40), RGB(248,248,250), RGB(194,197,205), RGB(66,67,72), RGB(54,55,60),
                  RGB(48,49,54), RGB(106,199,255), RGB(18,38,54), RGB(163,166,175)};
}

void updateTheme(bool add = false) {
    readTheme();
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT scale = taskbar ? GetDpiForWindow(taskbar) : GetDpiForSystem();
    int size = GetSystemMetricsForDpi(SM_CXSMICON, scale);
    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(light ? 3 : 2), IMAGE_ICON, size, size, LR_SHARED));
    if (icon) tray.hIcon = icon;
    if (add || !Shell_NotifyIconW(NIM_MODIFY, &tray)) Shell_NotifyIconW(NIM_ADD, &tray);
    if (panel) {
        BOOL dark = !light;
        DwmSetWindowAttribute(panel, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        RedrawWindow(panel, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}

// Настоящие кнопки Windows сохраняют фокус, названия и состояния для экранного диктора.
struct Item {
    UINT id;
    int x, y, w, h;
    const wchar_t* icon;
    const wchar_t* label;
    DWORD type = BS_PUSHBUTTON;
};
const Item items[] = {
    {mergeCommand,    7,   7, 372, 39, L"\uEB91", L"Объединить все окна"},
    {uniqueCommand,   7,  46, 372, 39, L"\uE8C8", L"Убирать дубли при объединении", BS_CHECKBOX},
    {autoTabsCommand, 7,  98, 372, 39, L"\uE8F4", L"Открывать окна во вкладках", BS_CHECKBOX},
    {reuseTabCommand, 7, 137, 372, 39, L"\uE8AB", L"Переключаться на открытую папку", BS_CHECKBOX},
    {startupCommand,  7, 176, 372, 39, L"\uE945", L"Автозапуск с Windows", BS_CHECKBOX},
    {firstShortcut,   17, 262,  82, 32, nullptr, shortcuts[0].label, BS_RADIOBUTTON},
    {firstShortcut+1,105, 262, 113, 32, nullptr, shortcuts[1].label, BS_RADIOBUTTON},
    {firstShortcut+2,224, 262, 145, 32, nullptr, shortcuts[2].label, BS_RADIOBUTTON},
    {exitCommand,     7, 313, 372, 35, L"\uE7E8", L"Выход"}
};

void syncControls() {
    const bool unique = settingEnabled(uniqueSetting);
    const auto frames = explorerFrames();
    EnableWindow(GetDlgItem(panel, mergeCommand), frames.size() > 1 ||
        (unique && !frames.empty() && tabsIn(frames.front()).size() > 1));
    CheckDlgButton(panel, uniqueCommand, unique);
    CheckDlgButton(panel, autoTabsCommand, openAsTabs);
    CheckDlgButton(panel, reuseTabCommand, reuseOpenTab);
    CheckDlgButton(panel, startupCommand, startupEnabled());
    CheckRadioButton(panel, firstShortcut, firstShortcut + ARRAYSIZE(shortcuts) - 1,
                     firstShortcut + shortcutIndex.load());
    RedrawWindow(panel, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

struct Canvas {
    HDC dc;
    RECT bounds;
    void fill(int x, int y, int w, int h, int radius, COLORREF color) {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::SolidBrush brush(Gdiplus::Color(GetRValue(color), GetGValue(color), GetBValue(color)));
        const int d = radius * 2;
        if (w == d && h == d) { g.FillEllipse(&brush, x, y, w, h); return; }
        Gdiplus::GraphicsPath path;
        path.AddArc(x, y, d, d, 180, 90);
        path.AddArc(x+w-d, y, d, d, 270, 90);
        path.AddArc(x+w-d, y+h-d, d, d, 0, 90);
        path.AddArc(x, y+h-d, d, d, 90, 90);
        path.CloseFigure();
        g.FillPath(&brush, &path);
    }
    void text(const wchar_t* s, int x, int y, int w, int h, int size, COLORREF color,
              UINT align = DT_LEFT, int weight = FW_NORMAL, bool glyph = false) {
        HFONT font = CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
            glyph ? L"Segoe Fluent Icons" : L"Segoe UI Variable Text");
        HGDIOBJ old = SelectObject(dc, font);
        SetTextColor(dc, color);
        RECT rect{x,y,x+w,y+h};
        DrawTextW(dc, s, -1, &rect, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, old);
        DeleteObject(font);
    }
    void background() {
        SetDCBrushColor(dc, colors.divider);
        for (int y : {91,221,306}) {
            RECT line{px(17), px(y), px(width-17), px(y)+1};
            FillRect(dc, &line, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        text(L"\uE765", px(17), px(226), px(22), px(33), 18, colors.secondary, DT_CENTER, FW_NORMAL, true);
        text(L"Дублировать вкладку", px(51), px(226), px(255), px(33), 14, colors.text);
    }
    void button(HWND hwnd, const Item& item) {
        int w = bounds.right, h = bounds.bottom;
        bool focus = keyboardFocus && GetFocus() == hwnd;
        bool checked = SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
        bool pressed = (SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
        bool enabled = IsWindowEnabled(hwnd);
        COLORREF bg = pressed ? colors.divider : hwnd == hovered ? colors.hover : colors.surface;
        if (item.type == BS_RADIOBUTTON)
            bg = checked ? colors.accent : bg == colors.surface ? colors.subtle : bg;
        if (focus) {
            fill(0,0,w,h,px(7),colors.accent);
            if (checked && item.type == BS_RADIOBUTTON)
                fill(1,1,w-2,h-2,px(7),colors.surface);
        }
        int inset = focus ? px(2) : 0;
        if (focus || bg != colors.surface)
            fill(inset,inset,w-inset*2,h-inset*2,px(6),bg);
        if (item.type == BS_RADIOBUTTON) {
            text(item.label,0,0,w,h,13,checked ? colors.onAccent : colors.text,DT_CENTER,FW_SEMIBOLD);
            return;
        }
        COLORREF muted = enabled ? colors.secondary : colors.outline;
        text(item.icon,px(10),0,px(22),h,17,muted,DT_CENTER,FW_NORMAL,true);
        text(item.label,px(44),0,w-px(item.id == mergeCommand ? 158 : 106),h,14,
             enabled ? colors.text : muted);
        if (item.id == mergeCommand)
            text(L"Ctrl+Shift+M",w-px(110),0,px(99),h,13,muted,DT_RIGHT);
        if (item.type != BS_CHECKBOX) return;
        int r = px(10), tw = px(37), x = w - px(11) - tw, y = h/2 - r;
        int dot = px(6);
        fill(x,y,tw,2*r,r,checked ? colors.accent : colors.outline);
        if (!checked) fill(x+1,y+1,tw-2,2*r-2,r-1,bg);
        int cx = checked ? x+tw-r : x+r;
        fill(cx-dot,h/2-dot,2*dot,2*dot,dot,checked ? colors.onAccent : colors.secondary);
    }
};

void paint(HWND hwnd, HDC target, const Item* item) {
    PAINTSTRUCT ps{};
    if (!target) target = BeginPaint(hwnd, &ps);
    RECT rect;
    GetClientRect(hwnd, &rect);
    HDC dc = nullptr;
    HPAINTBUFFER buffer = BeginBufferedPaint(target, &rect, BPBF_COMPATIBLEBITMAP, nullptr, &dc);
    if (!buffer) dc = target;
    SetBkMode(dc, TRANSPARENT);
    SetDCBrushColor(dc, colors.surface);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    Canvas canvas{dc,rect};
    if (item) canvas.button(hwnd, *item);
    else canvas.background();
    if (buffer) EndBufferedPaint(buffer, TRUE);
    if (ps.hdc) EndPaint(hwnd, &ps);
}

LRESULT CALLBACK buttonProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT:
        paint(hwnd, reinterpret_cast<HDC>(w), reinterpret_cast<const Item*>(ref));
        return 0;
    case WM_MOUSEMOVE:
        if (hovered != hwnd) {
            hovered = hwnd;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (hovered == hwnd) hovered = nullptr;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_LBUTTONDOWN:
        keyboardFocus = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case BM_SETSTATE:
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}

LRESULT CALLBACK panelProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT:
        paint(hwnd, reinterpret_cast<HDC>(w), nullptr);
        return 0;
    case WM_COMMAND: {
        if (HIWORD(w) != BN_CLICKED || !l || !IsWindowEnabled(reinterpret_cast<HWND>(l))) return 0;
        UINT id = LOWORD(w);
        if (id == exitCommand || id == mergeCommand) DestroyWindow(hwnd);
        runTrayCommand(id);
        if (panel) syncControls();
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    case WM_CANCELMODE:
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    case WM_DESTROY:
        panel = hovered = nullptr;
        keyboardFocus = false;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

bool handleKey(const MSG& msg) {
    if (!panel || msg.message != WM_KEYDOWN ||
        (msg.hwnd != panel && !IsChild(panel, msg.hwnd))) return false;
    const WPARAM key = msg.wParam;
    if (key == VK_ESCAPE) {
        DestroyWindow(panel);
        return true;
    }
    HWND focus = GetFocus();
    if (key == VK_RETURN && IsChild(panel, focus)) {
        if (!(msg.lParam & (1L << 30))) SendMessageW(focus, BM_CLICK, 0, 0);
        return true;
    }
    if (key != VK_UP && key != VK_DOWN && key != VK_LEFT && key != VK_RIGHT && key != VK_TAB)
        return false;
    bool back = key == VK_UP || key == VK_LEFT || (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
    keyboardFocus = true;
    int id = GetDlgCtrlID(focus);
    // В группе переключателей Tab останавливается только на выбранном сочетании.
    if ((key == VK_LEFT || key == VK_RIGHT) && id >= int(firstShortcut) &&
        id < int(firstShortcut + ARRAYSIZE(shortcuts))) {
        constexpr int count = ARRAYSIZE(shortcuts);
        int index = (id - int(firstShortcut) + (back ? count - 1 : 1)) % count;
        HWND next = GetDlgItem(panel, firstShortcut + index);
        SetFocus(next);
        SendMessageW(next, BM_CLICK, 0, 0);
    } else {
        HWND next = GetNextDlgTabItem(panel, IsChild(panel, focus) ? focus : nullptr, back);
        if (next) SetFocus(next);
    }
    return true;
}

bool show(POINT point) {
    if (panel) { DestroyWindow(panel); return true; }
    HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    UINT dy;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dy))) dpi = GetDpiForSystem();
    const RECT& area = info.rcWork;
    // Меню целиком помещается в рабочую область даже на маленьком втором экране.
    dpi = (std::min)(dpi, UINT(MulDiv(area.right - area.left, 96 * 100, (width+14) * scalePercent)));
    dpi = (std::min)(dpi, UINT(MulDiv(area.bottom - area.top, 96 * 100, (height+14) * scalePercent)));
    int x = point.x - px(width)/2, y = point.y - px(height+8);
    if (y < area.top) y = point.y + px(8);
    x = std::clamp(x, int(area.left)+px(6), int(area.right)-px(width+6));
    y = std::clamp(y, int(area.top)+px(6), int(area.bottom)-px(height+6));
    WNDCLASSW wc{};
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = panelProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = className;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, className, appName,
        WS_POPUP | WS_CLIPCHILDREN, x,y,px(width),px(height), appWindow,nullptr,wc.hInstance,nullptr);
    if (!panel) return false;
    DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(panel, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    BOOL dark = !light;
    DwmSetWindowAttribute(panel, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    for (const Item& item : items) {
        HWND button = CreateWindowW(L"BUTTON", item.label, WS_VISIBLE | WS_CHILD | WS_TABSTOP | item.type,
            px(item.x), px(item.y), px(item.x+item.w)-px(item.x), px(item.y+item.h)-px(item.y), panel,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(item.id)),wc.hInstance,nullptr);
        if (!button || !SetWindowSubclass(button,buttonProc,1,reinterpret_cast<DWORD_PTR>(&item))) {
            DestroyWindow(panel);
            return false;
        }
    }
    syncControls();
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
    return true;
}
} // namespace TrayMenu
