#pragma once

#include <windows.h>
#include <string>

#include "mouse_keys.h"

struct Settings {
    MouseTuning mouse;
    std::wstring games;
};

Settings LoadSettings();
bool EditSettings(HINSTANCE instance, HWND owner, Settings& settings, MouseKeys& mouse);
bool IsGameExecutable(const std::wstring& imagePath, const std::wstring& games);
