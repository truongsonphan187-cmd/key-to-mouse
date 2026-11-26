#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <atomic>
#include <optional>

#include "mouse_keys.h"
#include "resource.h"
#include "settings.h"

namespace {
constexpr wchar_t windowClass[] = L"Mey.KeyboardMouse.Tray";
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT keyMessage = WM_APP + 2;
constexpr UINT toggleMessage = WM_APP + 3;
constexpr UINT foregroundMessage = WM_APP + 4;
constexpr UINT motionMessage = WM_APP + 5;
constexpr UINT_PTR motionTimer = 1;
constexpr UINT_PTR gameTimer = 2;
constexpr UINT_PTR releaseTimer = 3;
constexpr UINT_PTR trayTimer = 4;
constexpr UINT toggleCommand = 101;
constexpr UINT settingsCommand = 102;
constexpr UINT exitCommand = 103;
constexpr LONG motionIntervalMs = 8;

INPUT MouseInput(DWORD flags, int delta = 0) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    input.mi.mouseData = static_cast<DWORD>(delta);
    return input;
}

class MouseOutput {
public:
    void MoveBy(int x, int y) {
        POINT cursor{};
        if (GetCursorPos(&cursor)) SetCursorPos(cursor.x + x, cursor.y + y);
    }

    void Scroll(int x, int y) {
        INPUT inputs[2];
        UINT count = 0;
        if (y) inputs[count++] = MouseInput(MOUSEEVENTF_WHEEL, WHEEL_DELTA * y);
        if (x) inputs[count++] = MouseInput(MOUSEEVENTF_HWHEEL, WHEEL_DELTA * x);
        if (count) SendInput(count, inputs, sizeof(INPUT));
    }

    void SetLeftButton(bool down) {
        if (down) {
            if (!leftDown_) leftDown_ = Send(MOUSEEVENTF_LEFTDOWN);
            releaseLeft_ = false;
        } else if (leftDown_) {
            releaseLeft_ = true;
            FlushReleases();
        }
    }

    void RightClick() {
        FlushReleases();
        if (releaseRight_) return;
        INPUT inputs[]{MouseInput(MOUSEEVENTF_RIGHTDOWN), MouseInput(MOUSEEVENTF_RIGHTUP)};
        releaseRight_ = SendInput(2, inputs, sizeof(INPUT)) == 1;
    }

    void FlushReleases() {
        if (releaseLeft_ && Send(MOUSEEVENTF_LEFTUP)) leftDown_ = releaseLeft_ = false;
        if (releaseRight_ && Send(MOUSEEVENTF_RIGHTUP)) releaseRight_ = false;
    }

    bool NeedsRelease() const { return releaseLeft_ || releaseRight_; }

private:
    static bool Send(DWORD flags) {
        auto input = MouseInput(flags);
        return SendInput(1, &input, sizeof(input)) == 1;
    }

    bool leftDown_ = false;
    bool releaseLeft_ = false;
    bool releaseRight_ = false;
};

std::optional<MouseKey> MappedKey(const KBDLLHOOKSTRUCT& key) {
    const bool extended = (key.flags & LLKHF_EXTENDED) != 0;
    switch (key.vkCode) {
    case VK_LEFT: if (extended) return MouseKey::Left; break;
    case VK_RIGHT: if (extended) return MouseKey::Right; break;
    case VK_UP: if (extended) return MouseKey::Up; break;
    case VK_DOWN: if (extended) return MouseKey::Down; break;
    case VK_RSHIFT: return MouseKey::RightShift;
    case VK_SHIFT: if (key.scanCode == 0x36) return MouseKey::RightShift; break;
    case VK_RCONTROL: return MouseKey::RightControl;
    case VK_CONTROL: if (extended) return MouseKey::RightControl; break;
    }
    return std::nullopt;
}

bool IsHeld(int virtualKey) { return (GetAsyncKeyState(virtualKey) & 0x8000) != 0; }

std::wstring ForegroundImage(HWND window) {
    DWORD processId = 0;
    if (!window || !GetWindowThreadProcessId(window, &processId)) return {};
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    const BOOL found = QueryFullProcessImageNameW(process, 0, path.data(), &length);
    CloseHandle(process);
    path.resize(found ? length : 0);
    return path;
}

class TrayApp {
public:
    explicit TrayApp(HINSTANCE instance) : instance_(instance), settings_(LoadSettings()) {}

    bool Start() {
        WNDCLASSW window{};
        window.lpfnWndProc = WindowProc;
        window.hInstance = instance_;
        window.lpszClassName = windowClass;
        if (!RegisterClassW(&window)) return false;
        hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, L"Mey", WS_POPUP,
                                0, 0, 0, 0, nullptr, nullptr, instance_, this);
        if (!hwnd_) return false;

        iconOff_ = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_MEY));
        iconOn_ = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_MEY_ACTIVE));
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        mouse_.SetTuning(settings_.mouse);
        instanceForHook_ = this;
        keyboardHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, instance_, 0);
        if (!keyboardHook_) {
            DestroyWindow(hwnd_);
            return false;
        }
        const int virtualKeys[]{VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_RSHIFT, VK_RCONTROL};
        for (std::size_t i = 0; i < std::size(virtualKeys); ++i) {
            if (IsHeld(virtualKeys[i])) capture_.StartWithHeldKey(static_cast<MouseKey>(i));
        }
        mHeld_ = IsHeld('M');
        foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                         nullptr, ForegroundProc, 0, 0, WINEVENT_OUTOFCONTEXT);
        motionClock_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                               TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (motionClock_ && !RegisterWaitForSingleObject(&motionWait_, motionClock_, MotionClockElapsed,
                                                        this, INFINITE, WT_EXECUTEDEFAULT)) {
            CloseHandle(motionClock_);
            motionClock_ = nullptr;
        }
        RestoreIcon();
        return true;
    }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* app = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return app ? app->Dispatch(window, message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
    }

    static LRESULT CALLBACK KeyboardProc(int code, WPARAM message, LPARAM lParam) {
        if (code == HC_ACTION && instanceForHook_ &&
            instanceForHook_->HandleKey(*reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam))) return 1;
        return CallNextHookEx(nullptr, code, message, lParam);
    }

    static void CALLBACK ForegroundProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
        auto* app = instanceForHook_;
        if (app && app->enabled_) PostMessageW(app->hwnd_, foregroundMessage, 0, 0);
    }

    static void CALLBACK MotionClockElapsed(void* context, BOOLEAN) {
        auto* app = static_cast<TrayApp*>(context);
        if (!app->motionTickPending_.exchange(true) && !PostMessageW(app->hwnd_, motionMessage, 0, 0)) {
            app->motionTickPending_ = false;
        }
    }

    bool HandleKey(const KBDLLHOOKSTRUCT& key) {
        const bool down = (key.flags & LLKHF_UP) == 0;
        if (key.vkCode == 'M') {
            if (down && !mHeld_) {
                hotkeyCaptured_ = IsHeld(VK_LCONTROL) && IsHeld(VK_LMENU) &&
                                  !IsHeld(VK_RCONTROL) && !IsHeld(VK_RMENU) &&
                                  !IsHeld(VK_SHIFT) && !IsHeld(VK_LWIN) && !IsHeld(VK_RWIN) &&
                                  PostMessageW(hwnd_, toggleMessage, 0, 0);
            }
            mHeld_ = down;
            const bool swallow = hotkeyCaptured_;
            if (!down) hotkeyCaptured_ = false;
            return swallow;
        }

        const auto mapped = MappedKey(key);
        if (!mapped) return false;
        const auto decision = capture_.Apply(*mapped, down, enabled_);
        if (decision.send) {
            const WPARAM event = static_cast<WPARAM>(*mapped) * 2 + down;
            PostMessageW(hwnd_, keyMessage, event, generation_);
        }
        return decision.swallow;
    }

    LRESULT Dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (taskbarCreated_ && message == taskbarCreated_) {
            RestoreIcon();
            return 0;
        }

        switch (message) {
        case trayMessage:
            if (LOWORD(lParam) == WM_CONTEXTMENU) ShowMenu();
            if (LOWORD(lParam) == NIN_SELECT || LOWORD(lParam) == NIN_KEYSELECT) Toggle();
            return 0;
        case toggleMessage:
            Toggle();
            return 0;
        case foregroundMessage:
            CheckForGame(true);
            return 0;
        case keyMessage:
            if (lParam != generation_ || wParam / 2 >= static_cast<WPARAM>(MouseKey::Count) || !CheckForGame(false)) return 0;
            mouse_.Change(static_cast<MouseKey>(wParam / 2), wParam % 2 != 0, MouseKeys::Clock::now(), output_);
            UpdateTimers();
            return 0;
        case motionMessage:
            motionTickPending_ = false;
            if (preciseMotionRunning_ && CheckForGame(false)) mouse_.Tick(MouseKeys::Clock::now(), output_);
            return 0;
        case WM_TIMER:
            if (wParam == trayTimer) RestoreIcon();
            if (wParam == gameTimer) CheckForGame(true);
            if (wParam == motionTimer && motionTimerRunning_ && CheckForGame(false)) {
                mouse_.Tick(MouseKeys::Clock::now(), output_);
            }
            if (wParam == releaseTimer) {
                output_.FlushReleases();
                UpdateTimers();
            }
            return 0;
        case WM_ENDSESSION:
            if (wParam) DestroyWindow(window);
            return 0;
        case WM_DESTROY: {
            Disable(false);
            output_.FlushReleases();
            if (motionWait_) UnregisterWaitEx(motionWait_, INVALID_HANDLE_VALUE);
            if (motionClock_) CloseHandle(motionClock_);
            if (foregroundHook_) UnhookWinEvent(foregroundHook_);
            if (keyboardHook_) UnhookWindowsHookEx(keyboardHook_);
            instanceForHook_ = nullptr;
            auto icon = TrayIcon();
            Shell_NotifyIconW(NIM_DELETE, &icon);
            PostQuitMessage(0);
            return 0;
        }
        default:
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }

    bool ForegroundIsGame(bool refresh) {
        const HWND window = GetForegroundWindow();
        if (window != checkedWindow_) {
            checkedWindow_ = window;
            knownGame_ = IsGameExecutable(ForegroundImage(window), settings_.games);
            refresh = true;
        }
        if (knownGame_) return true;
        if (refresh) {
            QUERY_USER_NOTIFICATION_STATE state{};
            fullscreenGame_ = SUCCEEDED(SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN;
        }
        return fullscreenGame_;
    }

    bool CheckForGame(bool refresh) {
        if (enabled_ && ForegroundIsGame(refresh)) Disable(true);
        return enabled_;
    }

    void Toggle() {
        if (enabled_) {
            Disable(false);
            return;
        }
        if (ForegroundIsGame(true)) {
            disabledByGame_ = true;
            UpdateIcon();
            return;
        }
        enabled_ = SetTimer(hwnd_, gameTimer, 250, nullptr) != 0;
        disabledByGame_ = false;
        UpdateIcon();
    }

    void Disable(bool byGame) {
        if (!enabled_) return;
        enabled_ = false;
        disabledByGame_ = byGame;
        ++generation_;
        capture_.Stop();
        mouse_.Stop(output_);
        KillTimer(hwnd_, gameTimer);
        UpdateTimers();
        UpdateIcon();
    }

    void UpdateTimers() {
        const bool moving = enabled_ && mouse_.IsMoving();
        if (moving && !preciseMotionRunning_ && motionClock_) {
            LARGE_INTEGER due{};
            due.QuadPart = -10'000LL * motionIntervalMs;
            preciseMotionRunning_ = SetWaitableTimer(motionClock_, &due, motionIntervalMs, nullptr, nullptr, FALSE) != FALSE;
        }
        if (!moving && preciseMotionRunning_) {
            CancelWaitableTimer(motionClock_);
            preciseMotionRunning_ = false;
        }

        UpdateTimer(motionTimer, 10, enabled_ && mouse_.HasDirection() && !preciseMotionRunning_, motionTimerRunning_);
        UpdateTimer(releaseTimer, 100, output_.NeedsRelease(), releaseTimerRunning_);
    }

    void UpdateTimer(UINT_PTR id, UINT delay, bool needed, bool& running) {
        if (needed && !running) running = SetTimer(hwnd_, id, delay, nullptr) != 0;
        if (!needed && running) {
            KillTimer(hwnd_, id);
            running = false;
        }
    }

    NOTIFYICONDATAW TrayIcon() const {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.uID = 1;
        icon.hWnd = hwnd_;
        icon.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP | NIF_MESSAGE;
        icon.uCallbackMessage = trayMessage;
        icon.hIcon = enabled_ ? iconOn_ : iconOff_;
        const wchar_t* tip = L"Mey - Mouse Mode Off";
        if (enabled_) tip = L"Mey - Mouse Mode On (Left Ctrl + Left Alt + M to turn off)";
        if (disabledByGame_) tip = L"Mey - Mouse Mode turned off for a game";
        lstrcpynW(icon.szTip, tip, static_cast<int>(std::size(icon.szTip)));
        return icon;
    }

    void RestoreIcon() {
        auto icon = TrayIcon();
        if (Shell_NotifyIconW(NIM_ADD, &icon) || Shell_NotifyIconW(NIM_MODIFY, &icon)) {
            icon.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &icon);
            KillTimer(hwnd_, trayTimer);
        } else {
            SetTimer(hwnd_, trayTimer, 1000, nullptr);
        }
    }

    void UpdateIcon() {
        auto icon = TrayIcon();
        Shell_NotifyIconW(NIM_MODIFY, &icon);
    }

    void ShowMenu() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING | (enabled_ ? MF_CHECKED : MF_UNCHECKED), toggleCommand,
                    L"Mouse Mode\tLeft Ctrl + Left Alt + M");
        AppendMenuW(menu, MF_STRING | (editing_ ? MF_GRAYED : 0), settingsCommand, L"Settings...");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, exitCommand, L"Exit Mey");
        POINT position{};
        GetCursorPos(&position);
        NOTIFYICONIDENTIFIER iconId{};
        iconId.cbSize = sizeof(iconId);
        iconId.hWnd = hwnd_;
        iconId.uID = 1;
        RECT iconBounds{};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&iconId, &iconBounds))) {
            position = {(iconBounds.left + iconBounds.right) / 2, iconBounds.top};
        }
        SetForegroundWindow(hwnd_);
        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                                           position.x, position.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        auto icon = TrayIcon();
        Shell_NotifyIconW(NIM_SETFOCUS, &icon);

        switch (command) {
        case toggleCommand:
            Toggle();
            break;
        case settingsCommand:
            editing_ = true;
            if (EditSettings(instance_, nullptr, settings_, mouse_)) {
                checkedWindow_ = nullptr;
                knownGame_ = false;
                CheckForGame(true);
            }
            editing_ = false;
            break;
        case exitCommand:
            DestroyWindow(hwnd_);
            break;
        }
    }

    HINSTANCE instance_;
    Settings settings_;
    HWND hwnd_ = nullptr;
    HHOOK keyboardHook_ = nullptr;
    HWINEVENTHOOK foregroundHook_ = nullptr;
    HANDLE motionClock_ = nullptr;
    HANDLE motionWait_ = nullptr;
    std::atomic<bool> motionTickPending_ = false;
    HICON iconOff_ = nullptr;
    HICON iconOn_ = nullptr;
    UINT taskbarCreated_ = 0;
    HWND checkedWindow_ = nullptr;
    LPARAM generation_ = 0;
    KeyCapture capture_;
    MouseKeys mouse_;
    MouseOutput output_;
    bool knownGame_ = false;
    bool fullscreenGame_ = false;
    bool enabled_ = false;
    bool disabledByGame_ = false;
    bool mHeld_ = false;
    bool hotkeyCaptured_ = false;
    bool editing_ = false;
    bool motionTimerRunning_ = false;
    bool preciseMotionRunning_ = false;
    bool releaseTimerRunning_ = false;
    inline static TrayApp* instanceForHook_ = nullptr;
};
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const HANDLE singleInstance = CreateMutexW(nullptr, FALSE, L"Local\\Mey.KeyboardMouse.Tray");
    if (!singleInstance) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleInstance);
        return 0;
    }

    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    TrayApp app(instance);
    if (!app.Start()) {
        MessageBoxW(nullptr, L"Mey could not start. Try launching it from the Windows desktop.", L"Mey", MB_OK | MB_ICONERROR);
        CloseHandle(singleInstance);
        return 1;
    }

    MSG message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    CloseHandle(singleInstance);
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}
