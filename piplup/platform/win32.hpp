// piplup - the Windows platform layer. No API of its own: see platform.hpp.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_WIN32_IMPL)
#define PIP_WIN32_IMPL
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma comment(lib, "user32.lib")

static std::wstring pip__widen(const char* utf8) {
    std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide.data(), (int)wide.size());
    return wide;
}

static HWND pip__hwnd(uint32_t id) { return (HWND)pip__windows[id].native; }

static void pip__mouse_button(HWND window, uint32_t id, int button, bool down) {
    pip__on_key(id, button, down);
    const bool* held = pip__windows[id].key_held;
    // keep receiving movement when a drag leaves the window
    if (down) SetCapture(window);
    else if (!held[PIP_MOUSE_LEFT] && !held[PIP_MOUSE_RIGHT] && !held[PIP_MOUSE_MIDDLE]) ReleaseCapture();
}

// The pointer stays inside the window while it is in front.
static void pip__hold_pointer(uint32_t id) {
    HWND window = pip__hwnd(id);
    if (!pip__windows[id].mouse_captured || GetForegroundWindow() != window) return;
    RECT area;
    GetClientRect(window, &area);
    MapWindowPoints(window, nullptr, (POINT*)&area, 2);
    ClipCursor(&area);
}

static void pip__raw_input(uint32_t id, HRAWINPUT handle) {
    RAWINPUT input;
    UINT size = sizeof input;
    if (!pip__windows[id].mouse_captured || GetRawInputData(handle, RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) return;
    if (input.header.dwType != RIM_TYPEMOUSE) return;
    const RAWMOUSE& m = input.data.mouse;
    if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) { pip__on_mouse_raw(id, (float)m.lLastX, (float)m.lLastY); return; }
    // tablets and remote desktops say where the pointer is, not how far it went
    static POINT last = { -1, -1 };
    POINT now = { MulDiv(m.lLastX, GetSystemMetrics(SM_CXVIRTUALSCREEN), 65535), MulDiv(m.lLastY, GetSystemMetrics(SM_CYVIRTUALSCREEN), 65535) };
    if (last.x >= 0) pip__on_mouse_raw(id, (float)(now.x - last.x), (float)(now.y - last.y));
    last = now;
}

static LRESULT CALLBACK pip__window_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    uint32_t id = (uint32_t)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (id < pip__windows.size() && pip__hwnd(id) == window) switch (message) {
        case WM_CLOSE: pip__on_close(id); return 0;     // not destroyed here: the GPU still draws to it
        // virtual key codes are piplup's key codes
        case WM_KEYDOWN: case WM_SYSKEYDOWN: pip__on_key(id, (int)w, true); break;
        case WM_KEYUP:   case WM_SYSKEYUP:   pip__on_key(id, (int)w, false); break;
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: pip__mouse_button(window, id, PIP_MOUSE_LEFT, message == WM_LBUTTONDOWN); return 0;
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: pip__mouse_button(window, id, PIP_MOUSE_RIGHT, message == WM_RBUTTONDOWN); return 0;
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: pip__mouse_button(window, id, PIP_MOUSE_MIDDLE, message == WM_MBUTTONDOWN); return 0;
        case WM_MOUSEMOVE:  pip__on_mouse_move(id, (float)(short)LOWORD(l), (float)(short)HIWORD(l)); return 0;
        case WM_MOUSEWHEEL: pip__on_wheel(id, (float)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA); return 0;
        case WM_INPUT:      pip__raw_input(id, (HRAWINPUT)l); break;
        case WM_SETCURSOR:  if (LOWORD(l) == HTCLIENT && pip__windows[id].mouse_captured) { SetCursor(nullptr); return true; } break;
        case WM_SETFOCUS: case WM_SIZE: case WM_MOVE: pip__hold_pointer(id); break;
        case WM_KILLFOCUS:  if (pip__windows[id].mouse_captured) ClipCursor(nullptr); pip__on_focus_lost(id); break;
    }
    return DefWindowProcW(window, message, w, l);
}

static bool pip__platform_create_window(uint32_t id, const pip_config& config) {
    HINSTANCE app = GetModuleHandleW(nullptr);
    if (id == 0) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW window_class{ .lpfnWndProc = pip__window_proc, .hInstance = app,
                                .hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW), .lpszClassName = L"piplup" };
        RegisterClassW(&window_class);
    }
    RECT rect{ 0, 0, config.width, config.height };     // grown by the borders, so the inside is what was asked for
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, false);
    HWND window = CreateWindowW(L"piplup", pip__widen(config.title).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, app, nullptr);
    if (!window) return false;
    SetWindowLongPtrW(window, GWLP_USERDATA, id);
    pip__windows[id].native = window;
    if (config.fullscreen) { pip__windows[id].fullscreen = true; pip__platform_set_fullscreen(id, true); }
    return true;
}

static void pip__platform_destroy_window(uint32_t id) {
    HWND window = pip__hwnd(id);
    if (pip__windows[id].mouse_captured) ClipCursor(nullptr);
    pip__windows[id].native = nullptr;      // so its last messages are ignored
    DestroyWindow(window);
}
static void pip__platform_show_window(uint32_t id) { ShowWindow(pip__hwnd(id), SW_SHOW); }
static void pip__platform_set_title(uint32_t id, const char* title) { SetWindowTextW(pip__hwnd(id), pip__widen(title).c_str()); }
static void pip__platform_capture_mouse(uint32_t id, bool on) {
    RAWINPUTDEVICE mouse{ .usUsagePage = 1, .usUsage = 2, .dwFlags = on ? 0u : RIDEV_REMOVE, .hwndTarget = on ? pip__hwnd(id) : nullptr };
    if (!RegisterRawInputDevices(&mouse, 1, sizeof mouse) && on) pip__error("pip_capture_mouse: Windows did not hand over the mouse");
    if (on) pip__hold_pointer(id);
    else ClipCursor(nullptr);
    if (GetForegroundWindow() == pip__hwnd(id)) SetCursor(on ? nullptr : LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW));
}
static void pip__platform_set_fullscreen(uint32_t id, bool on) {
    static std::unordered_map<uint32_t, WINDOWPLACEMENT> before;        // where each window was
    HWND window = pip__hwnd(id);
    LONG_PTR visible = GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE;
    if (on) {
        before[id] = { .length = sizeof(WINDOWPLACEMENT) };
        GetWindowPlacement(window, &before[id]);
        MONITORINFO monitor{ .cbSize = sizeof monitor };
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& r = monitor.rcMonitor;
        SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | visible);
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        SetWindowLongPtrW(window, GWL_STYLE, WS_OVERLAPPEDWINDOW | visible);
        WINDOWPLACEMENT& placement = before[id];
        if (!visible) placement.showCmd = SW_HIDE;
        SetWindowPlacement(window, &placement);
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    }
}
static void pip__platform_window_size(uint32_t id, int* width, int* height) {
    RECT rect{};
    GetClientRect(pip__hwnd(id), &rect);
    *width = rect.right;
    *height = rect.bottom;
}
static void pip__platform_wait() { WaitMessage(); }
static void pip__platform_pump() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

static bool pip__platform_read_file(const char* path, std::vector<uint8_t>& data) {
    FILE* file = _wfopen(pip__widen(path).c_str(), L"rb");
    if (!file) return false;
    _fseeki64(file, 0, SEEK_END);
    int64_t size = _ftelli64(file);
    _fseeki64(file, 0, SEEK_SET);
    data.resize(size > 0 ? (size_t)size : 0);
    bool ok = size >= 0 && fread(data.data(), 1, data.size(), file) == data.size();
    fclose(file);
    return ok;
}

static bool pip__platform_write_file(const char* path, const void* data, size_t size) {
    FILE* file = _wfopen(pip__widen(path).c_str(), L"wb");
    if (!file) return false;
    bool ok = fwrite(data, 1, size, file) == size;
    return fclose(file) == 0 && ok;
}

static int pip__platform_run(const std::vector<std::string>& command, std::string& output) {
    std::string line;
    for (auto& part : command) line += (line.empty() ? "\"" : " \"") + part + "\"";      // file names cannot contain a quote
    std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, line.c_str(), -1, wide.data(), (int)wide.size());
    SECURITY_ATTRIBUTES inherit{ sizeof inherit, nullptr, true };
    HANDLE read, write;
    if (!CreatePipe(&read, &write, &inherit, 0)) return -1;
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW start{ .cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES, .hStdOutput = write, .hStdError = write };
    PROCESS_INFORMATION process;
    bool started = CreateProcessW(nullptr, wide.data(), nullptr, nullptr, true, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process);
    CloseHandle(write);
    DWORD code = (DWORD)-1, count;
    char text[4096];
    if (started) {
        while (ReadFile(read, text, sizeof text, &count, nullptr) && count) output.append(text, count);
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(read);
    return (int)code;
}

static std::string pip__platform_cache_folder() {
    wchar_t folder[1024];
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, 1024);
    if (!length || length >= 1024) return {};
    std::string utf8(WideCharToMultiByte(CP_UTF8, 0, folder, (int)length, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, folder, (int)length, utf8.data(), (int)utf8.size(), nullptr, nullptr);
    return utf8 + "\\piplup\\cache";
}

static std::vector<std::string> pip__platform_default_fonts() {
    char windows[MAX_PATH] = "C:\\Windows";
    GetWindowsDirectoryA(windows, sizeof windows);
    std::string fonts = std::string(windows) + "\\Fonts\\";
    return { fonts + "segoeui.ttf", fonts + "arial.ttf" };
}

#endif // PIP_WIN32_IMPL
