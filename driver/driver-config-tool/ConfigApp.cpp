// ConfigApp.cpp : Configuration application for D-PDU Passthru J2534 device

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <string>

// Common Controls v6 theming now comes from the embedded application
// manifest (ConfigApp.manifest.rc; MSVC) / Makefile manifest object (MinGW).

// Resource IDs
#define IDI_APP_ICON                    101
#define IDD_CONFIG_DIALOG               101
#define IDC_STATIC_GROUP1               1001
#define IDC_STATIC_GROUP2               1002
#define IDC_CHECK_DISABLE_TESTER_PRESENT 1003
#define IDC_CHECK_FIX_TESTER_DEST       1004
#define IDC_CHECK_AUTO_RESTART          1005
#define IDC_CHECK_SHOW_DEBUG_WINDOW     1006
#define IDC_CHECK_DEBUG_TRAFFIC         1007
#define IDC_STATIC_DEBUG_HINT           1008
#define IDC_STATIC_INI_PATH             1009
#define IDC_STATIC_TRACE_TIMEOUT        1010
#define IDC_EDIT_TRACE_TIMEOUT          1011
#define IDC_CHECK_ALLOW_SW_CAN_FALLBACK 1012

static std::string GetSettingsPath()
{
    char profile[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    std::string dir = (len > 0 && len < MAX_PATH) ? profile : "C:\\Users\\Public";
    return dir + "\\.config\\DPDUPassthru.ini";
}

struct AppSettings
{
    bool DisableTesterpresent = false;
    bool FixTesterpresentDestination = false;
    bool AutoRestartComm = false;
    bool ShowDebugWindow = true;
    bool DebugTrafficEnabled = false;
    bool AllowSwCanPinFallback = false;
    int TraceCloseTimeout = 10;
};

AppSettings g_settings;

// --- Windows theming / light-dark -------------------------------------------
// Follows the Windows app theme live (same approach as VirtualVehicle and
// the installer): SetPreferredAppMode (own process, so safe), per-window
// AllowDarkModeForWindow, DWM immersive-dark frame, DarkMode_Explorer
// themes, and owner-painted dialog/edit brushes. APIs are loaded
// dynamically. Groupboxes are left unthemed: themed groupbox captions stay
// black in dark mode, while an unthemed one takes its colour from
// WM_CTLCOLORBTN below.
bool g_dark = false;
HBRUSH g_brDarkBg = nullptr;
HBRUSH g_brDarkEdit = nullptr;
constexpr COLORREF kDarkBg = RGB(32, 32, 32);
constexpr COLORREF kDarkEdit = RGB(37, 37, 37);
constexpr COLORREF kDarkText = RGB(241, 241, 241);

using PFNSETPREFERREDAPPMODE = int(WINAPI*)(int);
using PFNSETWINDOWTHEME = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
using PFNALLOWDARKMODEFORWINDOW = BOOL(WINAPI*)(HWND, BOOL);
using PFNDWMSETWINDOWATTRIBUTE = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
PFNSETPREFERREDAPPMODE g_pfnSetPreferredAppMode = nullptr;
PFNSETWINDOWTHEME g_pfnSetWindowTheme = nullptr;
PFNALLOWDARKMODEFORWINDOW g_pfnAllowDarkModeForWindow = nullptr;
PFNDWMSETWINDOWATTRIBUTE g_pfnDwmSetWindowAttribute = nullptr;
bool g_themeApisTried = false;

void LoadThemeApis()
{
    if (g_themeApisTried) return;
    g_themeApisTried = true;
    if (HMODULE ux = LoadLibraryW(L"uxtheme.dll"))
    {
        g_pfnSetPreferredAppMode = reinterpret_cast<PFNSETPREFERREDAPPMODE>(
            reinterpret_cast<void*>(GetProcAddress(ux, reinterpret_cast<LPCSTR>(static_cast<INT_PTR>(135)))));
        g_pfnSetWindowTheme = reinterpret_cast<PFNSETWINDOWTHEME>(
            reinterpret_cast<void*>(GetProcAddress(ux, "SetWindowTheme")));
        g_pfnAllowDarkModeForWindow = reinterpret_cast<PFNALLOWDARKMODEFORWINDOW>(
            reinterpret_cast<void*>(GetProcAddress(ux, reinterpret_cast<LPCSTR>(static_cast<INT_PTR>(133)))));
    }
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
    {
        g_pfnDwmSetWindowAttribute = reinterpret_cast<PFNDWMSETWINDOWATTRIBUTE>(
            reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
    }
}

bool SystemUsesDark()
{
    DWORD v = 1, bytes = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &bytes) == ERROR_SUCCESS)
    {
        return v == 0;
    }
    return false;
}

void ApplyPreferredAppMode(bool dark)
{
    LoadThemeApis();
    if (g_pfnSetPreferredAppMode)
        g_pfnSetPreferredAppMode(dark ? 2 : 3); // ForceDark / ForceLight
}

BOOL CALLBACK ThemeChildProc(HWND child, LPARAM)
{
    if (g_pfnAllowDarkModeForWindow)
        g_pfnAllowDarkModeForWindow(child, g_dark ? TRUE : FALSE);
    if (g_pfnSetWindowTheme)
    {
        LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
        if ((style & BS_TYPEMASK) == BS_GROUPBOX)
            g_pfnSetWindowTheme(child, L"", L"");
        else
            g_pfnSetWindowTheme(child, g_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }
    RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    return TRUE;
}

void ApplyTheme(HWND hwnd)
{
    LoadThemeApis();
    const bool dark = SystemUsesDark();
    g_dark = dark;
    ApplyPreferredAppMode(dark);
    if (!g_brDarkBg) g_brDarkBg = CreateSolidBrush(kDarkBg);
    if (!g_brDarkEdit) g_brDarkEdit = CreateSolidBrush(kDarkEdit);

    if (g_pfnAllowDarkModeForWindow)
        g_pfnAllowDarkModeForWindow(hwnd, dark ? TRUE : FALSE);
    if (g_pfnDwmSetWindowAttribute)
    {
        BOOL val = dark ? TRUE : FALSE;
        if (FAILED(g_pfnDwmSetWindowAttribute(hwnd, 20, &val, sizeof(val))))
            g_pfnDwmSetWindowAttribute(hwnd, 19, &val, sizeof(val));
    }
    EnumChildWindows(hwnd, ThemeChildProc, 0);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

void LoadSettings()
{
    const std::string path = GetSettingsPath();
    g_settings.DisableTesterpresent = GetPrivateProfileIntA("Settings", "DisableTesterpresent", 0, path.c_str());
    g_settings.FixTesterpresentDestination = GetPrivateProfileIntA("Settings", "FixTesterpresentDestination", 0, path.c_str());
    g_settings.AutoRestartComm = GetPrivateProfileIntA("Settings", "AutoRestartComm", 0, path.c_str());
    g_settings.ShowDebugWindow = GetPrivateProfileIntA("Settings", "ShowDebugWindow", 1, path.c_str());
    g_settings.DebugTrafficEnabled = GetPrivateProfileIntA("Settings", "DebugTrafficEnabled", 0, path.c_str());
    g_settings.AllowSwCanPinFallback = GetPrivateProfileIntA("Settings", "AllowSwCanPinFallback", 0, path.c_str());
    g_settings.TraceCloseTimeout = GetPrivateProfileIntA("Settings", "TraceCloseTimeout", 10, path.c_str());
    if (g_settings.TraceCloseTimeout < 0 || g_settings.TraceCloseTimeout > 3600)
    {
        g_settings.TraceCloseTimeout = 10;
    }
}

void SaveSettings()
{
    const std::string path = GetSettingsPath();
    std::string dir = path.substr(0, path.find_last_of('\\'));
    CreateDirectoryA(dir.c_str(), nullptr);

    WritePrivateProfileStringA("Settings", "DisableTesterpresent", g_settings.DisableTesterpresent ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "FixTesterpresentDestination", g_settings.FixTesterpresentDestination ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "AutoRestartComm", g_settings.AutoRestartComm ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "ShowDebugWindow", g_settings.ShowDebugWindow ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "DebugTrafficEnabled", g_settings.DebugTrafficEnabled ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "AllowSwCanPinFallback", g_settings.AllowSwCanPinFallback ? "1" : "0", path.c_str());
    WritePrivateProfileStringA("Settings", "TraceCloseTimeout", std::to_string(g_settings.TraceCloseTimeout).c_str(), path.c_str());
}

BOOL CALLBACK ConfigDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
        // Load current settings
        LoadSettings();

        // Set checkbox states
        CheckDlgButton(hwnd, IDC_CHECK_DISABLE_TESTER_PRESENT, g_settings.DisableTesterpresent ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_FIX_TESTER_DEST, g_settings.FixTesterpresentDestination ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_AUTO_RESTART, g_settings.AutoRestartComm ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_SHOW_DEBUG_WINDOW, g_settings.ShowDebugWindow ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_DEBUG_TRAFFIC, g_settings.DebugTrafficEnabled ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_CHECK_ALLOW_SW_CAN_FALLBACK, g_settings.AllowSwCanPinFallback ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemInt(hwnd, IDC_EDIT_TRACE_TIMEOUT, g_settings.TraceCloseTimeout, FALSE);

        // Center dialog on screen
        {
            RECT rc;
            GetWindowRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;
            int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
            int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
            SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }

        SetWindowText(hwnd, L"D-PDU Passthru Configuration");
        {
            HICON hIcon = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_APP_ICON));
            if (hIcon != nullptr)
            {
                SendMessage(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcon));
                SendMessage(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcon));
            }
        }
        ApplyTheme(hwnd);
        return TRUE;

    case WM_SETTINGCHANGE:
        ApplyTheme(hwnd);
        return TRUE;

    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (g_dark)
        {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkColor(dc, kDarkBg);
            SetTextColor(dc, kDarkText);
            return reinterpret_cast<LRESULT>(g_brDarkBg);
        }
        break;

    case WM_CTLCOLOREDIT:
        if (g_dark)
        {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkColor(dc, kDarkEdit);
            SetTextColor(dc, kDarkText);
            return reinterpret_cast<LRESULT>(g_brDarkEdit);
        }
        break;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDOK:
            // Save settings
            g_settings.DisableTesterpresent = (IsDlgButtonChecked(hwnd, IDC_CHECK_DISABLE_TESTER_PRESENT) == BST_CHECKED);
            g_settings.FixTesterpresentDestination = (IsDlgButtonChecked(hwnd, IDC_CHECK_FIX_TESTER_DEST) == BST_CHECKED);
            g_settings.AutoRestartComm = (IsDlgButtonChecked(hwnd, IDC_CHECK_AUTO_RESTART) == BST_CHECKED);
            g_settings.ShowDebugWindow = (IsDlgButtonChecked(hwnd, IDC_CHECK_SHOW_DEBUG_WINDOW) == BST_CHECKED);
            g_settings.DebugTrafficEnabled = (IsDlgButtonChecked(hwnd, IDC_CHECK_DEBUG_TRAFFIC) == BST_CHECKED);
            g_settings.AllowSwCanPinFallback = (IsDlgButtonChecked(hwnd, IDC_CHECK_ALLOW_SW_CAN_FALLBACK) == BST_CHECKED);
            {
                BOOL valid = FALSE;
                UINT timeout = GetDlgItemInt(hwnd, IDC_EDIT_TRACE_TIMEOUT, &valid, FALSE);
                g_settings.TraceCloseTimeout = (valid && timeout <= 3600) ? static_cast<int>(timeout) : 10;
            }

            SaveSettings();
            EndDialog(hwnd, IDOK);
            return TRUE;

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    // Initialize common controls
    INITCOMMONCONTROLSEX icc = { sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    ApplyPreferredAppMode(SystemUsesDark());

    // Create dialog
    DialogBox(hInstance, MAKEINTRESOURCE(IDD_CONFIG_DIALOG), NULL, ConfigDlgProc);
    return 0;
}
