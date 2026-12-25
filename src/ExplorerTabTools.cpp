#define UNICODE
#define _UNICODE
#define STRICT_TYPED_ITEMIDS
#include <windows.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shdispid.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <atomic>
#include <string>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
constexpr UINT Duplicate = WM_APP + 1, TrayEvent = WM_APP + 2, Merge = WM_APP + 3;
constexpr UINT CaptureDragFolder = WM_APP + 4;
constexpr UINT FocusChanged = WM_APP + 5, SelectionChanged = WM_APP + 6;
constexpr UINT ExplorerNewTab = 0xA21B, ExplorerCloseTab = 0xA021, ExplorerSelectTab = 0xA221;
HWND appWindow;
NOTIFYICONDATAW tray = {sizeof(tray)};
UINT taskbarCreated;
constexpr wchar_t appName[] = L"ExplorerTabTools";
constexpr wchar_t settingsKey[] = L"Software\\ExplorerTabTools";
constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr UINT exitCommand = 1, startupCommand = 2, mergeCommand = 3, uniqueCommand = 4;
constexpr UINT autoTabsCommand = 5, reuseTabCommand = 6, firstShortcut = 10;
constexpr wchar_t uniqueSetting[] = L"MergeUniqueFolders";
constexpr wchar_t autoTabsSetting[] = L"OpenWindowsAsTabs";
constexpr wchar_t reuseTabSetting[] = L"ReuseOpenFolderTab";
struct Shortcut { const wchar_t* label; UINT modifiers; };
constexpr Shortcut shortcuts[] = {
    {L"Ctrl+D", MOD_CONTROL},
    {L"Ctrl+Shift+D", MOD_CONTROL | MOD_SHIFT},
    {L"Ctrl+Shift+Alt+D", MOD_CONTROL | MOD_SHIFT | MOD_ALT}
};
std::atomic<DWORD> shortcutIndex{0};

bool settingEnabled(const wchar_t* name) {
    DWORD value = 0, bytes = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, settingsKey, name, RRF_RT_REG_DWORD,
                        nullptr, &value, &bytes) == ERROR_SUCCESS && value != 0;
}

bool saveSetting(const wchar_t* name, bool enabled) {
    DWORD value = enabled ? 1 : 0;
    return RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, name, REG_DWORD,
                           &value, sizeof(value)) == ERROR_SUCCESS;
}

bool startupEnabled() {
    DWORD bytes = 0;
    return RegGetValueW(HKEY_CURRENT_USER, runKey, appName, RRF_RT_REG_SZ,
                        nullptr, nullptr, &bytes) == ERROR_SUCCESS && bytes > sizeof(wchar_t);
}

bool setStartup(bool enable) {
    if (!enable) {
        LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, appName);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }
    wchar_t path[32768];
    DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return false;
    std::wstring command = L"\"" + std::wstring(path, length) + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, runKey, appName, REG_SZ,
                           command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

HWND nextTab(HWND frame, HWND previous = nullptr) {
    return FindWindowExW(frame, previous, L"ShellTabWindowClass", nullptr);
}

HWND activeTab(HWND frame) {
    for (HWND tab = nextTab(frame); tab; tab = nextTab(frame, tab))
        if (IsWindowVisible(tab)) return tab;
    return nullptr;
}

bool explorerFrame(HWND frame) {
    wchar_t name[64];
    return GetClassNameW(frame, name, ARRAYSIZE(name)) && !wcscmp(name, L"CabinetWClass");
}

std::set<HWND> tabsIn(HWND frame) {
    std::set<HWND> tabs;
    for (HWND tab = nextTab(frame); tab; tab = nextTab(frame, tab)) tabs.insert(tab);
    return tabs;
}

bool visibleExplorer(HWND frame) {
    if (!explorerFrame(frame) || !IsWindowVisible(frame) || !nextTab(frame)) return false;
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(frame, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked;
}

BOOL CALLBACK collectFrame(HWND frame, LPARAM data) {
    if (visibleExplorer(frame)) reinterpret_cast<std::vector<HWND>*>(data)->push_back(frame);
    return TRUE;
}

std::vector<HWND> explorerFrames() {
    std::vector<HWND> frames;
    EnumWindows(collectFrame, reinterpret_cast<LPARAM>(&frames));
    return frames;
}

bool down(int key) {
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

HHOOK keyboardHook;

LRESULT CALLBACK keyboard(int code, WPARAM message, LPARAM data) {
    static bool capturedD = false, capturedM = false;
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, message, data);
    DWORD key = reinterpret_cast<KBDLLHOOKSTRUCT*>(data)->vkCode;
    // Новое нажатие Ctrl сбрасывает состояние, если отпускание D или M было пропущено.
    if ((key == VK_LCONTROL || key == VK_RCONTROL) &&
        (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && !down(VK_CONTROL)) {
        capturedD = capturedM = false;
    }
    if (key == 'D' || key == 'M') {
        bool& captured = key == 'D' ? capturedD : capturedM;
        if (captured) {
            if (message == WM_KEYUP || message == WM_SYSKEYUP) captured = false;
            return 1;
        }
        if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && down(VK_CONTROL) &&
            !down(VK_LWIN) && !down(VK_RWIN)) {
            UINT modifiers = MOD_CONTROL | (down(VK_SHIFT) ? MOD_SHIFT : 0) |
                             (down(VK_MENU) ? MOD_ALT : 0);
            HWND frame = GetForegroundWindow();
            bool match = key == 'D' ? modifiers == shortcuts[shortcutIndex.load()].modifiers
                                    : modifiers == (MOD_CONTROL | MOD_SHIFT);
            if (match && explorerFrame(frame)) {
                HWND source = key == 'D' ? activeTab(frame) : nullptr;
                captured = true;
                PostMessageW(appWindow, key == 'D' ? Duplicate : Merge,
                             reinterpret_cast<WPARAM>(frame), reinterpret_cast<LPARAM>(source));
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, message, data);
}

bool installKeyboardHook() {
    HHOOK next = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard, GetModuleHandleW(nullptr), 0);
    if (!next) return false;
    if (keyboardHook) UnhookWindowsHookEx(keyboardHook);
    keyboardHook = next;
    return true;
}

void CALLBACK foregroundChanged(HWINEVENTHOOK, DWORD, HWND frame, LONG, LONG, DWORD, DWORD time) {
    // Учитываем и первый уход из уже открытого Проводника после запуска.
    static bool wasExplorer = true;
    bool isExplorer = explorerFrame(frame);
    if (isExplorer || wasExplorer)
        PostMessageW(appWindow, FocusChanged, reinterpret_cast<WPARAM>(isExplorer ? frame : nullptr), time);
    wasExplorer = isExplorer;
    // После тайм-аута Windows может снять перехват без уведомления.
    if (frame == GetForegroundWindow() && isExplorer) installKeyboardHook();
}

DWORD WINAPI listen(void*) {
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    if (!installKeyboardHook()) {
        PostMessageW(appWindow, WM_CLOSE, 0, 0);
        MessageBoxW(nullptr, L"Не удалось включить горячие клавиши.", appName, MB_ICONERROR);
        return 1;
    }
    HWINEVENTHOOK foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, foregroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (foregroundHook) UnhookWinEvent(foregroundHook);
    UnhookWindowsHookEx(keyboardHook);
    return 0;
}

struct ShellTab {
    HWND handle;
    ComPtr<IShellBrowser> browser;
};

ShellTab shellTabAt(IShellWindows* windows, long position) {
    VARIANT index = {};
    index.vt = VT_I4;
    index.lVal = position;
    ComPtr<IDispatch> item;
    ComPtr<IServiceProvider> services;
    ShellTab tab{};
    if (FAILED(windows->Item(index, &item)) || !item || FAILED(item.As(&services)) ||
        FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&tab.browser))) ||
        FAILED(tab.browser->GetWindow(&tab.handle))) return {};
    return tab;
}

ComPtr<IShellBrowser> browserFor(IShellWindows* windows, HWND tab) {
    if (!tab) return {};
    long count = 0;
    windows->get_Count(&count);
    for (long i = 0; i < count; ++i) {
        auto entry = shellTabAt(windows, i);
        if (entry.handle == tab) return entry.browser;
    }
    return {};
}

ComPtr<IShellWindows> shellWindows() {
    ComPtr<IShellWindows> windows;
    CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    return windows;
}

struct FreePidl { void operator()(PIDLIST_ABSOLUTE value) const { CoTaskMemFree(value); } };
using FolderId = std::unique_ptr<ITEMIDLIST_ABSOLUTE, FreePidl>;

FolderId currentFolder(IShellBrowser* browser) {
    ComPtr<IShellView> view;
    ComPtr<IFolderView> folderView;
    ComPtr<IPersistFolder2> folder;
    PIDLIST_ABSOLUTE location = nullptr;
    if (!browser || FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view.As(&folderView)) || FAILED(folderView->GetFolder(IID_PPV_ARGS(&folder))) ||
        FAILED(folder->GetCurFolder(&location))) return {};
    return FolderId(location);
}

bool sameFolder(PCIDLIST_ABSOLUTE first, PCIDLIST_ABSOLUTE second) {
    if (ILIsEqual(first, second)) return true;
    ComPtr<IShellFolder> desktop;
    if (SUCCEEDED(SHGetDesktopFolder(&desktop)) &&
        desktop->CompareIDs(SHCIDS_CANONICALONLY, first, second) == S_OK) return true;
    // Проводник и оболочка могут выдавать разные PIDL для одного пути.
    // Для виртуальных папок остаётся только сравнение выше.
    PWSTR a = nullptr, b = nullptr;
    bool equal = SUCCEEDED(SHGetNameFromIDList(first, SIGDN_FILESYSPATH, &a)) &&
                 SUCCEEDED(SHGetNameFromIDList(second, SIGDN_FILESYSPATH, &b)) &&
                 a && b && *a && !wcscmp(a, b);
    CoTaskMemFree(a);
    CoTaskMemFree(b);
    return equal;
}

bool showsFolder(IShellBrowser* browser, PCIDLIST_ABSOLUTE expected) {
    auto current = currentFolder(browser);
    return current && sameFolder(current.get(), expected);
}

bool closeSelectedTab(HWND frame, HWND tab) {
    if (!IsWindowEnabled(frame) || activeTab(frame) != tab) return false;
    // Посылаем команду конкретной вкладке, включая последнюю во втором окне.
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(tab, WM_COMMAND, ExplorerCloseTab, 1, SMTO_ABORTIFHUNG,
                             1500, &result)) return false;
    ULONGLONG deadline = GetTickCount64() + 2500;
    while (IsWindow(tab) && GetTickCount64() < deadline) Sleep(25);
    return !IsWindow(tab);
}

HWND openFolderTab(IShellWindows* windows, HWND frame, HWND selected, PCIDLIST_ABSOLUTE location) {
    const auto existing = tabsIn(frame);
    if (!selected || activeTab(frame) != selected ||
        !PostMessageW(selected, WM_COMMAND, ExplorerNewTab, 0)) return nullptr;

    ULONGLONG deadline = GetTickCount64() + 3500;
    HWND created = nullptr;
    ComPtr<IShellBrowser> target;
    do {
        Sleep(25);
        HWND current = activeTab(frame);
        if (!current || existing.count(current)) {
            if (created || (current && current != selected)) return nullptr;
            continue;
        }
        // При параллельном открытии вкладок не меняем неоднозначную цель.
        const auto tabs = tabsIn(frame);
        if (tabs.size() != existing.size() + 1 ||
            !std::includes(tabs.begin(), tabs.end(), existing.begin(), existing.end(), tabs.key_comp()) ||
            (created && created != current)) return nullptr;
        created = current;
        target = browserFor(windows, created);
        if (target && currentFolder(target.Get())) break;
    } while (GetTickCount64() < deadline);

    if (!target || activeTab(frame) != created) return nullptr;
    auto initial = currentFolder(target.Get());
    if (!initial) return nullptr;
    if (sameFolder(initial.get(), location)) return created;
    if (SUCCEEDED(target->BrowseObject(location, SBSP_ABSOLUTE | SBSP_SAMEBROWSER))) {
        deadline = GetTickCount64() + 5000;
        do {
            if (activeTab(frame) != created) return nullptr;
            if (showsFolder(target.Get(), location)) return created;
            Sleep(25);
        } while (GetTickCount64() < deadline);
    }
    if (showsFolder(target.Get(), initial.get()) && activeTab(frame) == created)
        closeSelectedTab(frame, created);
    return nullptr;
}

bool duplicateTab(HWND frame, HWND source) {
    // Окно зафиксировано в момент нажатия. Фокус может уйти до ответа Проводника.
    if (!explorerFrame(frame)) return false;
    auto windows = shellWindows();
    if (!windows) return false;
    // При открытии вкладки её HWND появляется раньше регистрации в IShellWindows.
    ULONGLONG deadline = GetTickCount64() + 1500;
    do {
        HWND current = activeTab(frame);
        if (!source) source = current;
        if (current && current != source) return false;
        if (source && current) {
            auto location = currentFolder(browserFor(windows.Get(), source).Get());
            if (location) return openFolderTab(windows.Get(), frame, source, location.get()) != nullptr;
        }
        Sleep(40);
    } while (IsWindow(frame) && GetTickCount64() < deadline);
    return false;
}

struct MergeTab { HWND original; FolderId location; HWND destination; };
struct FolderTab { HWND tab; FolderId location; };

HWND findFolderTab(const std::vector<FolderTab>& folders, PCIDLIST_ABSOLUTE location) {
    for (const auto& folder : folders)
        if (sameFolder(folder.location.get(), location)) return folder.tab;
    return nullptr;
}

bool closeMergedTab(IShellWindows* windows, HWND frame, HWND targetFrame, const MergeTab& tab) {
    return tab.destination && tab.original != tab.destination && GetParent(tab.destination) == targetFrame &&
           visibleExplorer(frame) &&
           showsFolder(browserFor(windows, tab.original).Get(), tab.location.get()) &&
           showsFolder(browserFor(windows, tab.destination).Get(), tab.location.get()) &&
           closeSelectedTab(frame, tab.original);
}

struct NewWindow {
    HWND frame;
    DWORD createdAt;
    ULONGLONG deadline;
    bool transparent;
};

struct TabDrag {
    HWND visual;
    HWND source;
    HWND tab;
    DWORD droppedAt;
    POINT dropPoint;
    FolderId location;
};

TabDrag drag{};
constexpr UINT_PTR autoTabsTimer = 1, watchTabsTimer = 3, revealTabTimer = 4;
HWINEVENTHOOK windowHook;
bool openAsTabs;
bool reuseOpenTab;
std::deque<NewWindow> pendingWindows;
std::set<HWND> readyFrames;

void beginTabDrag(HWND visual) {
    HWND source = GetForegroundWindow();
    if (!explorerFrame(source) || tabsIn(source).size() < 2) return;
    HWND tab = activeTab(source);
    if (!tab) return;
    drag = {visual, source, tab, 0, {}, {}};
    // Запоминаем папку до удаления вкладки. Вызовы COM выполняем вне обработчика WinEvent.
    PostMessageW(appWindow, CaptureDragFolder, reinterpret_cast<WPARAM>(tab), 0);
}

bool detachedTab(const NewWindow& entry, PCIDLIST_ABSOLUTE location) {
    // При отрыве Проводник закрывает исходную вкладку и создаёт новую с другим HWND.
    if (!drag.source || drag.visual || entry.createdAt - drag.droppedAt > 3000 ||
        !explorerFrame(drag.source) || GetParent(drag.tab) == drag.source) return false;
    RECT bounds{};
    bool atDropPoint = GetWindowRect(entry.frame, &bounds) &&
        abs(bounds.left - drag.dropPoint.x) <= GetSystemMetrics(SM_CXDRAG) &&
        abs(bounds.top - drag.dropPoint.y) <= GetSystemMetrics(SM_CYDRAG);
    if (drag.location ? !sameFolder(drag.location.get(), location) : !atDropPoint) return false;
    drag = {};
    return true;
}

HWND autoTabsTarget() {
    // При одновременном запуске в EnumWindows уже могут быть окна, для которых ещё нет события.
    for (HWND frame : explorerFrames())
        if (readyFrames.count(frame) && IsWindowEnabled(frame)) return frame;
    return nullptr;
}

struct TabMatch {
    HWND frame;
    HWND tab;
    size_t position;
};

TabMatch existingTab(IShellWindows* windows, PCIDLIST_ABSOLUTE location) {
    // Один обход COM на все окна. Новые окна в очереди ещё не могут стать целью.
    std::map<HWND, std::vector<ShellTab>> byFrame;
    long count = 0;
    windows->get_Count(&count);
    for (long i = 0; i < count; ++i) {
        auto tab = shellTabAt(windows, i);
        if (!tab.handle) continue;
        HWND frame = GetParent(tab.handle);
        if (readyFrames.count(frame)) byFrame[frame].push_back(std::move(tab));
    }
    for (HWND frame : explorerFrames()) {
        if (!IsWindowEnabled(frame)) continue;
        const auto& tabs = byFrame[frame];
        HWND selected = activeTab(frame);
        TabMatch match{};
        for (size_t i = 0; i < tabs.size(); ++i) {
            const auto& tab = tabs[i];
            if (match.tab && tab.handle != selected) continue;
            if (!showsFolder(tab.browser.Get(), location)) continue;
            match = {frame, tab.handle, i + 1};
            if (tab.handle == selected) break;
        }
        if (match.tab) return match;
    }
    return {};
}

bool selectTabAt(HWND frame, size_t position) {
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(frame, WM_COMMAND, ExplorerSelectTab, static_cast<LPARAM>(position),
                               SMTO_ABORTIFHUNG, 1500, &result) != 0;
}

bool selectExistingTab(const TabMatch& match) {
    if (GetParent(match.tab) != match.frame) return false;
    if (activeTab(match.frame) == match.tab) return true;
    // После перетаскивания порядок в панели может отличаться от порядка регистрации COM.
    if (!selectTabAt(match.frame, match.position)) return false;
    if (activeTab(match.frame) == match.tab) return true;
    const size_t count = tabsIn(match.frame).size();
    for (size_t i = 1; i <= count; ++i) {
        if (i == match.position) continue;
        if (GetParent(match.tab) != match.frame || !selectTabAt(match.frame, i)) return false;
        if (activeTab(match.frame) == match.tab) return true;
    }
    return false;
}

void activateFolderWindow(HWND source, HWND target) {
    if (IsIconic(target)) ShowWindowAsync(target, SW_RESTORE);
    if (SetForegroundWindow(target) || GetForegroundWindow() != source) return;

    // У окон Проводника могут быть разные очереди ввода. Объединяем их только на время активации.
    DWORD sourceThread = GetWindowThreadProcessId(source, nullptr);
    DWORD targetThread = GetWindowThreadProcessId(target, nullptr);
    DWORD currentThread = GetCurrentThreadId();
    if (!sourceThread || !targetThread || !AttachThreadInput(currentThread, sourceThread, TRUE)) return;
    if (sourceThread == targetThread || AttachThreadInput(currentThread, targetThread, TRUE)) {
        if (GetForegroundWindow() == source) SetActiveWindow(target);
        if (sourceThread != targetThread) AttachThreadInput(currentThread, targetThread, FALSE);
    }
    AttachThreadInput(currentThread, sourceThread, FALSE);
}

// Папка уже открыта в неактивной вкладке: «Показать в папке» выводит окно вперёд и выделяет
// в ней файл, но вкладку не переключает и нового окна не создаёт. Поэтому, пока Проводник
// не в фокусе, следим за выделением в его вкладках.
class SelectionSink : public IDispatch {
public:
    explicit SelectionSink(HWND handle) : tab(handle) {}
    STDMETHODIMP QueryInterface(REFIID id, void** object) override {
        if (!object) return E_POINTER;
        if (id != IID_IUnknown && id != IID_IDispatch && id != DIID_DShellFolderViewEvents) {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        *object = static_cast<IDispatch*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&references); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG left = InterlockedDecrement(&references);
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP GetTypeInfoCount(UINT* count) override { *count = 0; return S_OK; }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    STDMETHODIMP Invoke(DISPID id, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override {
        if (id == DISPID_SELECTIONCHANGED)
            PostMessageW(appWindow, SelectionChanged, reinterpret_cast<WPARAM>(tab), GetTickCount());
        return S_OK;
    }
private:
    ~SelectionSink() = default;
    LONG references = 1;
    HWND tab;
};

struct TabWatch {
    ComPtr<IConnectionPoint> point;
    DWORD cookie = 0;
};
std::vector<TabWatch> tabWatches;
HWND focusedFrame, shownTab;
DWORD focusedAt, shownAt;

void disconnectTabs() {
    // Unadvise может обрабатывать входящие сообщения COM.
    auto previous = std::exchange(tabWatches, {});
    for (auto& watch : previous) watch.point->Unadvise(watch.cookie);
}

void stopTabWatches() {
    KillTimer(appWindow, watchTabsTimer);
    KillTimer(appWindow, revealTabTimer);
    focusedFrame = shownTab = nullptr;
    disconnectTabs();
}

void watchBackgroundTabs() {
    disconnectTabs();
    if (!windowHook || !reuseOpenTab || readyFrames.empty()) return;
    auto windows = shellWindows();
    if (!windows) return;
    std::vector<TabWatch> watches;
    HWND foreground = GetForegroundWindow();
    long count = 0;
    windows->get_Count(&count);
    for (long i = 0; i < count; ++i) {
        auto tab = shellTabAt(windows.Get(), i);
        HWND frame = tab.handle ? GetParent(tab.handle) : nullptr;
        // В окне с фокусом выделение меняет сам пользователь.
        // WS_VISIBLE может быть установлен сразу у нескольких вкладок.
        if (!frame || frame == foreground || !readyFrames.count(frame) || activeTab(frame) == tab.handle) continue;
        ComPtr<IShellView> view;
        ComPtr<IDispatch> folder;
        ComPtr<IConnectionPointContainer> container;
        TabWatch watch{};
        if (FAILED(tab.browser->QueryActiveShellView(&view)) ||
            FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&folder))) || !folder ||
            FAILED(folder.As(&container)) ||
            FAILED(container->FindConnectionPoint(DIID_DShellFolderViewEvents, &watch.point))) continue;
        ComPtr<IDispatch> sink;
        sink.Attach(new SelectionSink(tab.handle));
        if (SUCCEEDED(watch.point->Advise(sink.Get(), &watch.cookie))) watches.push_back(std::move(watch));
    }
    tabWatches = std::move(watches);
    if (!windowHook || !reuseOpenTab) stopTabWatches();
}

void checkShownTab() {
    // Копирование и переименование тоже меняют выделение, но не выводят окно вперёд.
    constexpr DWORD maximumGap = 1000;
    if (reuseOpenTab && shownTab && focusedFrame && GetParent(shownTab) == focusedFrame &&
        (shownAt - focusedAt <= maximumGap || focusedAt - shownAt <= maximumGap))
        SetTimer(appWindow, revealTabTimer, 10, nullptr);
}

void revealShownTab() {
    HWND tab = std::exchange(shownTab, nullptr);
    if (!windowHook || !reuseOpenTab || GetTickCount() - focusedAt > 1200 ||
        GetTickCount() - shownAt > 1200) return;
    HWND frame = tab ? GetParent(tab) : nullptr;
    if (!frame || frame != focusedFrame || frame != GetForegroundWindow() || !readyFrames.count(frame) ||
        !IsWindowEnabled(frame) || activeTab(frame) == tab) return;
    auto windows = shellWindows();
    if (!windows) return;
    TabMatch match{frame, tab, 0};
    ComPtr<IShellBrowser> browser;
    long count = 0;
    windows->get_Count(&count);
    for (long i = 0; i < count && !browser; ++i) {
        auto entry = shellTabAt(windows.Get(), i);
        if (!entry.handle || GetParent(entry.handle) != frame) continue;
        ++match.position;
        if (entry.handle == tab) browser = entry.browser;
    }
    ComPtr<IShellView> view;
    ComPtr<IFolderView> folder;
    int selected = 0;
    if (!browser || FAILED(browser->QueryActiveShellView(&view)) || FAILED(view.As(&folder)) ||
        FAILED(folder->ItemCount(SVGIO_SELECTION, &selected)) || !selected) return;
    if (reuseOpenTab && windowHook && frame == GetForegroundWindow() && focusedFrame == frame &&
        GetTickCount() - focusedAt <= 1200 && GetParent(tab) == frame)
        selectExistingTab(match);
}

void finishNewWindow() {
    NewWindow entry = pendingWindows.front();
    pendingWindows.pop_front();
    bool exists = explorerFrame(entry.frame);
    if (windowHook && exists && IsWindowVisible(entry.frame)) readyFrames.insert(entry.frame);
    if (entry.transparent && exists) {
        // Если перенос не удался, исходное окно снова должно быть видно.
        SetLayeredWindowAttributes(entry.frame, 0, 255, LWA_ALPHA);
        LONG_PTR style = GetWindowLongPtrW(entry.frame, GWL_EXSTYLE);
        SetWindowLongPtrW(entry.frame, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
    }
    if (pendingWindows.empty()) KillTimer(appWindow, autoTabsTimer);
}

void CALLBACK windowChanged(HWINEVENTHOOK hook, DWORD event, HWND frame, LONG object, LONG child, DWORD, DWORD time) {
    if (hook != windowHook || object != OBJID_WINDOW || child != CHILDID_SELF || !frame) return;
    if (event == EVENT_OBJECT_DESTROY) {
        if (frame == drag.visual) {
            drag.visual = nullptr;
            drag.droppedAt = time;
            GetCursorPos(&drag.dropPoint);
        }
        readyFrames.erase(frame);
        return;
    }
    wchar_t name[64];
    if (!GetClassNameW(frame, name, ARRAYSIZE(name))) return;
    if (!wcscmp(name, L"DragVisualWindow") || (!drag.visual && !wcscmp(name, L"DragWindow"))) {
        if (event == EVENT_OBJECT_CREATE) beginTabDrag(frame);
        return;
    }
    if (wcscmp(name, L"CabinetWClass") || GetAncestor(frame, GA_ROOT) != frame || readyFrames.count(frame)) return;
    // Проводник может заранее создать скрытое окно. Ждём его показа, не задерживая очередь.
    if (event == EVENT_OBJECT_CREATE && !IsWindowVisible(frame)) return;
    for (const auto& entry : pendingWindows)
        if (entry.frame == frame) return;
    if (pendingWindows.empty() && !SetTimer(appWindow, autoTabsTimer, 60, nullptr)) {
        readyFrames.insert(frame);
        return;
    }
    pendingWindows.push_back({frame, time, 0, false});
    // Пока Проводник регистрирует новую папку, убираем вспышку второго окна.
    LONG_PTR style = GetWindowLongPtrW(frame, GWL_EXSTYLE);
    if ((style & WS_EX_LAYERED) || !autoTabsTarget()) return;
    SetLastError(ERROR_SUCCESS);
    if (!SetWindowLongPtrW(frame, GWL_EXSTYLE, style | WS_EX_LAYERED) && GetLastError()) return;
    pendingWindows.back().transparent = true;
    SetLayeredWindowAttributes(frame, 0, 0, LWA_ALPHA);
}

bool watchNewWindows(bool enable) {
    if (enable && !windowHook) {
        windowHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, nullptr,
            windowChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (!windowHook) return false;
        // Скрытые заготовки ещё не открывались. Окна других рабочих столов сохраняют WS_VISIBLE.
        for (HWND frame = FindWindowExW(nullptr, nullptr, L"CabinetWClass", nullptr); frame;
             frame = FindWindowExW(nullptr, frame, L"CabinetWClass", nullptr))
            if (IsWindowVisible(frame)) readyFrames.insert(frame);
    } else if (!enable && windowHook) {
        UnhookWinEvent(windowHook);
        windowHook = nullptr;
        stopTabWatches();
        drag = {};
        readyFrames.clear();
        while (!pendingWindows.empty()) finishNewWindow();
    }
    return !enable || windowHook;
}

bool toggleWindowSetting(const wchar_t* name, bool& option, bool otherOption) {
    bool enable = !option;
    if (!watchNewWindows(enable || otherOption)) return false;
    if (!saveSetting(name, enable)) {
        watchNewWindows(option || otherOption);
        return false;
    }
    option = enable;
    if (reuseOpenTab) SetTimer(appWindow, watchTabsTimer, 100, nullptr);
    else stopTabWatches();
    return true;
}

void copySelection(IShellBrowser* source, IShellBrowser* target) {
    // Сохраняем выделение для команды «Показать в папке».
    ComPtr<IShellView> view, destination;
    ComPtr<IFolderView2> folder;
    ComPtr<IShellItemArray> selection;
    DWORD count = 0;
    if (!source || !target || FAILED(source->QueryActiveShellView(&view)) ||
        FAILED(view.As(&folder)) || FAILED(folder->GetSelection(FALSE, &selection)) || !selection ||
        FAILED(selection->GetCount(&count)) || !count ||
        FAILED(target->QueryActiveShellView(&destination))) return;
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        PIDLIST_ABSOLUTE id = nullptr;
        if (FAILED(selection->GetItemAt(i, &item)) || FAILED(SHGetIDListFromObject(item.Get(), &id))) continue;
        FolderId location(id);
        SVSIF flags = SVSI_SELECT;
        if (i == 0) flags |= SVSI_DESELECTOTHERS | SVSI_FOCUSED | SVSI_ENSUREVISIBLE;
        destination->SelectItem(ILFindLastID(location.get()), flags);
    }
}

void processNewWindow() {
    if (pendingWindows.empty()) return;
    // Время обработки предыдущих окон не входит в ожидание регистрации этой папки.
    if (!pendingWindows.front().deadline) pendingWindows.front().deadline = GetTickCount64() + 5000;
    const auto entry = pendingWindows.front();
    HWND frame = entry.frame;
    if (!explorerFrame(frame) || GetTickCount64() >= entry.deadline) {
        finishNewWindow();
        return;
    }
    if (!visibleExplorer(frame) || !IsWindowEnabled(frame)) return;
    HWND target = autoTabsTarget();
    if (!target || tabsIn(frame).size() != 1) {
        finishNewWindow();
        return;
    }
    auto windows = shellWindows();
    if (!windows) return;
    HWND tab = activeTab(frame);
    auto source = browserFor(windows.Get(), tab);
    auto location = currentFolder(source.Get());
    if (!location || !windowHook || !visibleExplorer(target) || activeTab(frame) != tab) return;
    if (detachedTab(entry, location.get())) {
        finishNewWindow();
        return;
    }

    TabMatch match{};
    if (reuseOpenTab) match = existingTab(windows.Get(), location.get());
    if (!windowHook || pendingWindows.empty() || pendingWindows.front().frame != frame) return;
    if (!match.tab && !openAsTabs) {
        finishNewWindow();
        return;
    }
    if (match.tab) target = match.frame;
    if (GetForegroundWindow() == frame) activateFolderWindow(frame, target);
    HWND destination = nullptr;
    if (match.tab) {
        if (selectExistingTab(match)) destination = match.tab;
    } else {
        destination = openFolderTab(windows.Get(), target, activeTab(target), location.get());
    }
    if (destination && windowHook && tabsIn(frame).size() == 1) {
        auto browser = browserFor(windows.Get(), destination);
        if (activeTab(target) == destination && showsFolder(browser.Get(), location.get())) {
            copySelection(source.Get(), browser.Get());
            closeMergedTab(windows.Get(), frame, target, {tab, std::move(location), destination});
        }
    }
    if (!pendingWindows.empty() && pendingWindows.front().frame == frame) finishNewWindow();
}

bool collectUniqueTargetTabs(IShellWindows* windows, HWND frame, std::vector<FolderTab>& folders) {
    HWND selected = activeTab(frame);
    if (!selected) return false;
    std::vector<HWND> order{selected};
    for (HWND tab = nextTab(frame); tab; tab = nextTab(frame, tab))
        if (tab != selected) order.push_back(tab);

    std::vector<MergeTab> duplicates;
    for (HWND tab : order) {
        auto location = currentFolder(browserFor(windows, tab).Get());
        if (!location) return false;
        HWND keeper = findFolderTab(folders, location.get());
        if (keeper) duplicates.push_back({tab, std::move(location), keeper});
        else folders.push_back({tab, std::move(location)});
    }

    // Проводник закрывает выбранную вкладку. Идём справа налево, чтобы номера не смещались.
    for (size_t index = order.size(); index && !duplicates.empty(); --index) {
        if (GetForegroundWindow() != frame || !IsWindowEnabled(frame) ||
            !selectTabAt(frame, index)) return false;
        HWND current = activeTab(frame);
        auto duplicate = std::find_if(duplicates.begin(), duplicates.end(),
            [current](const MergeTab& tab) { return tab.original == current; });
        if (duplicate == duplicates.end()) continue;
        if (!closeMergedTab(windows, frame, frame, *duplicate)) return false;
        duplicates.erase(duplicate);
    }
    return duplicates.empty();
}

bool mergeTabs(HWND targetFrame, const std::vector<HWND>& frames, bool uniqueFolders) {
    if (!visibleExplorer(targetFrame) || GetForegroundWindow() != targetFrame) return false;
    if (frames.size() < 2 && !uniqueFolders) return true;
    auto windows = shellWindows();
    if (!windows) return false;

    std::vector<FolderTab> folders;
    if (uniqueFolders && !collectUniqueTargetTabs(windows.Get(), targetFrame, folders)) return false;
    struct Source { HWND frame; std::vector<MergeTab> tabs; };
    std::vector<Source> sources;
    bool complete = true;
    for (HWND frame : frames) {
        if (frame == targetFrame) continue;
        Source source{frame, {}};
        for (HWND tab = nextTab(frame); tab; tab = nextTab(frame, tab)) {
            auto location = currentFolder(browserFor(windows.Get(), tab).Get());
            if (location) source.tabs.push_back({tab, std::move(location), nullptr});
            else complete = false;
        }
        sources.push_back(std::move(source));
    }

    // Закрытие вкладки может переключить фокус. Сначала создаём все копии.
    bool interrupted = false;
    for (auto& source : sources) {
        for (auto& tab : source.tabs) {
            if (uniqueFolders) tab.destination = findFolderTab(folders, tab.location.get());
            if (tab.destination) continue;
            tab.destination = openFolderTab(windows.Get(), targetFrame, activeTab(targetFrame), tab.location.get());
            if (!tab.destination) { interrupted = true; break; }
            if (uniqueFolders) {
                FolderId location(ILCloneFull(tab.location.get()));
                if (!location) { interrupted = true; break; }
                folders.push_back({tab.destination, std::move(location)});
            }
        }
        if (interrupted) break;
    }

    for (auto& source : sources) {
        while (!source.tabs.empty()) {
            HWND selected = activeTab(source.frame);
            // После закрытия предыдущей вкладки следующая может ещё не отображаться.
            ULONGLONG deadline = GetTickCount64() + 1500;
            while (!selected && IsWindow(source.frame) && GetTickCount64() < deadline) {
                Sleep(25);
                selected = activeTab(source.frame);
            }
            auto tab = std::find_if(source.tabs.begin(), source.tabs.end(),
                [selected](const MergeTab& entry) { return entry.original == selected; });
            if (tab == source.tabs.end() ||
                !closeMergedTab(windows.Get(), source.frame, targetFrame, *tab)) { complete = false; break; }
            source.tabs.erase(tab);
        }
    }
    return complete && !interrupted;
}

void warn(const wchar_t* message) {
    auto notice = tray;
    notice.uFlags = NIF_INFO;
    wcscpy_s(notice.szInfoTitle, appName);
    wcscpy_s(notice.szInfo, message);
    notice.dwInfoFlags = NIIF_WARNING;
    Shell_NotifyIconW(NIM_MODIFY, &notice);
}

void runTrayCommand(UINT id) {
    if (id == exitCommand) {
        PostMessageW(appWindow, WM_CLOSE, 0, 0);
        return;
    }
    if (id == mergeCommand) {
        auto frames = explorerFrames();
        if (!frames.empty() && visibleExplorer(frames.front())) {
            HWND frame = frames.front();
            if (IsIconic(frame)) ShowWindowAsync(frame, SW_RESTORE);
            SetForegroundWindow(frame);
            PostMessageW(appWindow, Merge, reinterpret_cast<WPARAM>(frame), 0);
        }
        return;
    }
    bool saved = true;
    if (id == uniqueCommand) saved = saveSetting(uniqueSetting, !settingEnabled(uniqueSetting));
    if (id == autoTabsCommand)
        saved = toggleWindowSetting(autoTabsSetting, openAsTabs, reuseOpenTab);
    if (id == reuseTabCommand)
        saved = toggleWindowSetting(reuseTabSetting, reuseOpenTab, openAsTabs);
    if (id == startupCommand) saved = setStartup(!startupEnabled());
    if (id >= firstShortcut && id < firstShortcut + ARRAYSIZE(shortcuts)) {
        DWORD index = id - firstShortcut;
        saved = RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, L"Shortcut", REG_DWORD,
                                &index, sizeof(index)) == ERROR_SUCCESS;
        if (saved) shortcutIndex.store(index);
    }
    if (!saved) MessageBoxW(appWindow, L"Не удалось сохранить настройку.", appName, MB_ICONWARNING);
}

#include "TrayMenu.h"


LRESULT CALLBACK events(HWND window, UINT msg, WPARAM w, LPARAM l) {
    // COM может обрабатывать оконные сообщения во время вызова Проводника.
    static bool busy = false;
    if (taskbarCreated && msg == taskbarCreated) {
        TrayMenu::updateTheme(true);
        return 0;
    }
    switch (msg) {
    case CaptureDragFolder: {
        HWND tab = reinterpret_cast<HWND>(w);
        if (tab && tab == drag.tab && GetParent(tab) == drag.source) {
            auto windows = shellWindows();
            if (windows) {
                auto location = currentFolder(browserFor(windows.Get(), tab).Get());
                if (tab == drag.tab) drag.location = std::move(location);
            }
        }
        return 0;
    }
    case WM_TIMER:
        if (w == TrayMenu::themeTimer) {
            KillTimer(window, TrayMenu::themeTimer);
            TrayMenu::updateTheme();
        } else if (w == autoTabsTimer && !busy) {
            busy = true;
            processNewWindow();
            busy = false;
        } else if ((w == watchTabsTimer || w == revealTabTimer) && !busy) {
            KillTimer(window, w);
            busy = true;
            if (w == watchTabsTimer) watchBackgroundTabs();
            else revealShownTab();
            busy = false;
        }
        return 0;
    case FocusChanged:
        if (!windowHook || !reuseOpenTab) return 0;
        focusedFrame = reinterpret_cast<HWND>(w);
        focusedAt = static_cast<DWORD>(l);
        if (!focusedFrame) shownTab = nullptr;
        checkShownTab();
        // После возврата в Проводник ещё ждём выделение, затем снимаем наблюдение с этого окна.
        SetTimer(window, watchTabsTimer, focusedFrame ? 1500 : 30, nullptr);
        return 0;
    case SelectionChanged:
        if (!windowHook || !reuseOpenTab) return 0;
        shownTab = reinterpret_cast<HWND>(w);
        shownAt = static_cast<DWORD>(l);
        checkShownTab();
        return 0;
    case Duplicate:
    case Merge: {
        if (busy) return 0;
        busy = true;
        HWND frame = reinterpret_cast<HWND>(w);
        bool ok = msg == Merge ? mergeTabs(frame, explorerFrames(), settingEnabled(uniqueSetting))
                               : duplicateTab(frame, reinterpret_cast<HWND>(l));
        busy = false;
        if (!ok) warn(msg == Merge ? L"Объединение не завершено. Проверьте оставшиеся вкладки."
                                   : L"Не удалось продублировать вкладку Проводника.");
        return 0;
    }
    case TrayEvent:
        if (l == WM_RBUTTONUP || l == WM_CONTEXTMENU) {
            POINT cursor;
            GetCursorPos(&cursor);
            if (!TrayMenu::show(cursor)) warn(L"Не удалось открыть меню.");
        }
        return 0;
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        // Windows рассылает несколько уведомлений, пока обновляет тему панели задач.
        if (tray.hWnd) SetTimer(window, TrayMenu::themeTimer, 120, nullptr);
        break;

    case WM_DESTROY:
        watchNewWindows(false);
        Shell_NotifyIconW(NIM_DELETE, &tray);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Имя мьютекса общее с прежними версиями и модом Windhawk, чтобы исключить двойную обработку клавиш.
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\DuplicateTab.CtrlD");
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    DWORD index = 0, bytes = sizeof(index);
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, L"Shortcut", RRF_RT_REG_DWORD,
                     nullptr, &index, &bytes) == ERROR_SUCCESS && index < ARRAYSIZE(shortcuts))
        shortcutIndex.store(index);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr))) return 1;
    WNDCLASSW wc = {};
    wc.hInstance = instance;
    wc.lpfnWndProc = events;
    wc.lpszClassName = L"ExplorerTabTools.Tray";
    if (!RegisterClassW(&wc)) return 1;
    appWindow = CreateWindowW(wc.lpszClassName, appName, WS_POPUP,
                              0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!appWindow) return 1;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    tray.hWnd = appWindow;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = TrayEvent;
    wcscpy_s(tray.szTip, appName);
    Gdiplus::GdiplusStartupInput graphics;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &graphics, nullptr) != Gdiplus::Ok) return 1;
    BufferedPaintInit();
    TrayMenu::updateTheme(true);
    openAsTabs = settingEnabled(autoTabsSetting);
    reuseOpenTab = settingEnabled(reuseTabSetting);
    if (!watchNewWindows(openAsTabs || reuseOpenTab)) {
        openAsTabs = reuseOpenTab = false;
        warn(L"Не удалось включить обработку новых окон Проводника.");
    }
    if (reuseOpenTab) SetTimer(appWindow, watchTabsTimer, 100, nullptr);
    DWORD threadId;
    HANDLE thread = CreateThread(nullptr, 0, listen, nullptr, 0, &threadId);
    if (!thread) return 1;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (TrayMenu::handleKey(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    PostThreadMessageW(threadId, WM_QUIT, 0, 0);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    CloseHandle(single);
    return 0;
}
