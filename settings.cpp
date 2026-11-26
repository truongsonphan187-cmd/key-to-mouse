#include "settings.h"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace {
constexpr wchar_t settingsKey[] = L"Software\\Mey";
constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t startupValue[] = L"Mey";
constexpr std::wstring_view configVersion = L"MeySettings3\n";
constexpr std::wstring_view scrollConfigVersion = L"MeySettings2\n";
constexpr std::wstring_view aspectRatioLabels[]{L"1:1", L"16:9", L"16:10"};
constexpr int maxGameListLength = 8192;

struct SettingsDialog {
    Settings& saved;
    MouseKeys& mouse;
};

std::wstring ReadString(const wchar_t* key, const wchar_t* name) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes > (maxGameListLength + 32) * sizeof(wchar_t)) return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (value.empty() || RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ,
                                     nullptr, value.data(), &bytes) != ERROR_SUCCESS) return {};
    value.resize(std::char_traits<wchar_t>::length(value.c_str()));
    return value;
}

bool SaveSettings(const Settings& settings) {
    std::wstring value(configVersion);
    value += std::to_wstring(settings.mouse.cursorSpeed) + L"\n" +
             std::to_wstring(settings.mouse.cursorAcceleration) + L"\n" +
             std::to_wstring(settings.mouse.scrollSpeed) + L"\n";
    value += aspectRatioLabels[static_cast<std::size_t>(settings.mouse.cursorAspectRatio)];
    value += L'\n';
    value += settings.games;
    return RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, L"Config", REG_SZ,
                           value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool ReadPercentage(std::wstring_view& data, int& value) {
    const auto end = data.find(L'\n');
    if (end == data.npos) return false;
    value = std::clamp(std::stoi(std::wstring(data.substr(0, end))), 0, 100);
    data.remove_prefix(end + 1);
    return true;
}

std::wstring StartupCommand() {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH - 2) return {};
    return L"\"" + std::wstring(path, length) + L"\"";
}

bool StartupEnabled() {
    return !ReadString(runKey, startupValue).empty();
}

bool SetStartup(bool enabled) {
    if (!enabled) {
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, startupValue);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    const auto command = StartupCommand();
    if (command.empty()) return false;
    return RegSetKeyValueW(HKEY_CURRENT_USER, runKey, startupValue, REG_SZ,
                          command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

std::wstring GameListText(HWND dialog) {
    const HWND edit = GetDlgItem(dialog, IDC_GAME_LIST);
    const int length = GetWindowTextLengthW(edit);
    std::wstring text(length + 1, L'\0');
    text.resize(GetWindowTextW(edit, text.data(), length + 1));
    return text;
}

void AddGame(HWND dialog) {
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    picker.lpstrFilter = L"Windows applications (*.exe)\0*.exe\0\0";
    picker.lpstrFile = path;
    picker.nMaxFile = MAX_PATH;
    picker.lpstrTitle = L"Select the game's .exe file";
    picker.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&picker)) return;

    auto text = GameListText(dialog);
    if (!text.empty() && text.back() != L'\n') text += L"\r\n";
    text += path;
    if (text.size() > maxGameListLength) {
        MessageBoxW(dialog, L"The game list is full.", L"Mey", MB_OK | MB_ICONWARNING);
        return;
    }
    SetDlgItemTextW(dialog, IDC_GAME_LIST, text.c_str());
    SendDlgItemMessageW(dialog, IDC_GAME_LIST, EM_SETSEL, text.size(), text.size());
    SendDlgItemMessageW(dialog, IDC_GAME_LIST, EM_SCROLLCARET, 0, 0);
}

int SliderValue(HWND dialog, int control) {
    return static_cast<int>(SendDlgItemMessageW(dialog, control, TBM_GETPOS, 0, 0));
}

MouseTuning ReadTuning(HWND dialog) {
    const auto selection = SendDlgItemMessageW(dialog, IDC_CURSOR_ASPECT_RATIO, CB_GETCURSEL, 0, 0);
    const auto aspectRatio = static_cast<std::size_t>(selection) < std::size(aspectRatioLabels)
        ? static_cast<CursorAspectRatio>(selection) : CursorAspectRatio::Equal;
    return {SliderValue(dialog, IDC_SPEED), SliderValue(dialog, IDC_ACCELERATION),
            SliderValue(dialog, IDC_SCROLL_SPEED), aspectRatio};
}

void UpdateSliderLabels(HWND dialog, const MouseTuning& tuning) {
    SetDlgItemTextW(dialog, IDC_SPEED_VALUE, (std::to_wstring(tuning.cursorSpeed) + L"%").c_str());
    SetDlgItemTextW(dialog, IDC_ACCELERATION_VALUE, (std::to_wstring(tuning.cursorAcceleration) + L"%").c_str());
    SetDlgItemTextW(dialog, IDC_SCROLL_SPEED_VALUE, (std::to_wstring(tuning.scrollSpeed) + L"%").c_str());
}

void InitializeSlider(HWND dialog, int control, int value) {
    SendDlgItemMessageW(dialog, control, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendDlgItemMessageW(dialog, control, TBM_SETPOS, TRUE, value);
}

INT_PTR CALLBACK SettingsProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        const auto& settings = reinterpret_cast<SettingsDialog*>(lParam)->saved;
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        InitializeSlider(dialog, IDC_SPEED, settings.mouse.cursorSpeed);
        InitializeSlider(dialog, IDC_ACCELERATION, settings.mouse.cursorAcceleration);
        InitializeSlider(dialog, IDC_SCROLL_SPEED, settings.mouse.scrollSpeed);
        for (const auto label : aspectRatioLabels) {
            SendDlgItemMessageW(dialog, IDC_CURSOR_ASPECT_RATIO, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(label.data()));
        }
        SendDlgItemMessageW(dialog, IDC_CURSOR_ASPECT_RATIO, CB_SETCURSEL,
                            static_cast<WPARAM>(settings.mouse.cursorAspectRatio), 0);
        CheckDlgButton(dialog, IDC_STARTUP, StartupEnabled() ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(dialog, IDC_GAME_LIST, EM_SETLIMITTEXT, maxGameListLength, 0);
        SetDlgItemTextW(dialog, IDC_GAME_LIST, settings.games.c_str());
        UpdateSliderLabels(dialog, settings.mouse);
        return TRUE;
    }

    auto* state = reinterpret_cast<SettingsDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (!state) return FALSE;
    const bool aspectRatioChanged = message == WM_COMMAND && LOWORD(wParam) == IDC_CURSOR_ASPECT_RATIO &&
                                    (HIWORD(wParam) == CBN_SELCHANGE || HIWORD(wParam) == CBN_CLOSEUP);
    if (message == WM_HSCROLL || aspectRatioChanged) {
        const auto tuning = ReadTuning(dialog);
        state->mouse.SetTuning(tuning);
        UpdateSliderLabels(dialog, tuning);
        return TRUE;
    }

    if (message != WM_COMMAND) return FALSE;
    switch (LOWORD(wParam)) {
    case IDC_ADD_GAME:
        AddGame(dialog);
        return TRUE;
    case IDCANCEL:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    case IDOK: {
        Settings revised{ReadTuning(dialog), GameListText(dialog)};
        if (!SaveSettings(revised)) {
            MessageBoxW(dialog, L"Mey could not save your settings.", L"Mey", MB_OK | MB_ICONERROR);
            return TRUE;
        }
        const bool runWithWindows = IsDlgButtonChecked(dialog, IDC_STARTUP) == BST_CHECKED;
        const auto savedStartup = ReadString(runKey, startupValue);
        const bool changeStartup = runWithWindows ? savedStartup.empty() ||
            _wcsicmp(savedStartup.c_str(), StartupCommand().c_str()) != 0 : !savedStartup.empty();
        if (changeStartup && !SetStartup(runWithWindows)) {
            MessageBoxW(dialog, L"Mouse settings were saved. Windows could not update the startup setting.",
                        L"Mey", MB_OK | MB_ICONWARNING);
        }
        state->saved = revised;
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    default:
        return FALSE;
    }
}

std::wstring NormalizedPath(std::wstring value) {
    std::replace(value.begin(), value.end(), L'/', L'\\');
    if (!value.empty()) CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
}
} // namespace

Settings LoadSettings() {
    Settings settings;
    const auto value = ReadString(settingsKey, L"Config");
    std::wstring_view data(value);
    const bool includesAspectRatio = data.starts_with(configVersion);
    const bool includesScrollSpeed = includesAspectRatio || data.starts_with(scrollConfigVersion);
    if (includesAspectRatio) data.remove_prefix(configVersion.size());
    else if (includesScrollSpeed) data.remove_prefix(scrollConfigVersion.size());
    try {
        if (!ReadPercentage(data, settings.mouse.cursorSpeed) ||
            !ReadPercentage(data, settings.mouse.cursorAcceleration) ||
            (includesScrollSpeed && !ReadPercentage(data, settings.mouse.scrollSpeed))) return {};
    } catch (const std::logic_error&) {
        return {};
    }
    if (includesAspectRatio) {
        const auto end = data.find(L'\n');
        if (end == data.npos) return {};
        const auto label = data.substr(0, end);
        const auto match = std::find(std::begin(aspectRatioLabels), std::end(aspectRatioLabels), label);
        if (match != std::end(aspectRatioLabels)) {
            settings.mouse.cursorAspectRatio = static_cast<CursorAspectRatio>(match - std::begin(aspectRatioLabels));
        }
        data.remove_prefix(end + 1);
    }
    settings.games = data;
    return settings;
}

bool EditSettings(HINSTANCE instance, HWND owner, Settings& settings, MouseKeys& mouse) {
    SettingsDialog state{settings, mouse};
    const auto result = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_SETTINGS), owner,
                                       SettingsProc, reinterpret_cast<LPARAM>(&state));
    mouse.SetTuning(settings.mouse);
    if (result == -1) MessageBoxW(owner, L"Mey could not open Settings.", L"Mey", MB_OK | MB_ICONERROR);
    return result == IDOK;
}

bool IsGameExecutable(const std::wstring& imagePath, const std::wstring& games) {
    const auto path = NormalizedPath(imagePath);
    if (path.empty()) return false;
    const auto slash = path.find_last_of(L'\\');
    const std::wstring_view name = std::wstring_view(path).substr(slash == path.npos ? 0 : slash + 1);
    for (std::size_t start = 0; start < games.size();) {
        const auto end = games.find(L'\n', start);
        auto line = games.substr(start, end - start);
        const auto first = line.find_first_not_of(L" \t\r\"");
        if (first != line.npos) {
            line = NormalizedPath(line.substr(first, line.find_last_not_of(L" \t\r\"") - first + 1));
            if (line == name || line == path) return true;
        }
        start = end == games.npos ? games.size() : end + 1;
    }

    const auto contains = [&path](std::wstring_view folder) { return path.find(folder) != path.npos; };
    return contains(L"\\steamapps\\common\\") || contains(L"\\gog games\\") ||
           contains(L"\\gog galaxy\\games\\") || contains(L"\\xboxgames\\") ||
           (contains(L"\\epic games\\") && !contains(L"\\epic games\\launcher\\")) ||
           (contains(L"\\riot games\\") && !contains(L"\\riot games\\riot client\\"));
}
