#include "vm_auto/settings_dialog.hpp"

#include "resource.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace vm_auto {
namespace {

constexpr WORD kCtrlResetDefaults = 250;

class DlgTemplateBuilder {
public:
    void Begin(const wchar_t* title, short w, short h) {
        m_buf.clear();
        DLGTEMPLATE hdr{};
        hdr.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
        hdr.dwExtendedStyle = WS_EX_DLGMODALFRAME;
        hdr.cdit = 0;
        hdr.cx = w;
        hdr.cy = h;
        AppendRaw(&hdr, sizeof(hdr));
        AppendWord(0);  // menu
        AppendWord(0);  // class
        AppendWString(title);
        AppendWord(9);  // font size
        AppendWString(L"Segoe UI");
    }

    void AddItem(
        WORD atomClass,
        DWORD style,
        short x,
        short y,
        short w,
        short h,
        WORD id,
        const wchar_t* text) {
        Align4();
        DLGITEMTEMPLATE item{};
        item.style = WS_CHILD | WS_VISIBLE | style;
        item.x = x;
        item.y = y;
        item.cx = w;
        item.cy = h;
        item.id = id;
        AppendRaw(&item, sizeof(item));
        AppendWord(0xFFFF);
        AppendWord(atomClass);
        AppendWString(text);
        AppendWord(0);  // creation data
        ++m_itemCount;
    }

    const DLGTEMPLATE* Finalize() {
        auto* hdr = reinterpret_cast<DLGTEMPLATE*>(m_buf.data());
        hdr->cdit = m_itemCount;
        return hdr;
    }

private:
    void Align4() {
        while (m_buf.size() % 4 != 0) {
            m_buf.push_back(0);
        }
    }

    void AppendRaw(const void* data, size_t bytes) {
        const auto* p = static_cast<const uint8_t*>(data);
        m_buf.insert(m_buf.end(), p, p + bytes);
    }

    void AppendWord(WORD v) { AppendRaw(&v, sizeof(v)); }

    void AppendWString(const wchar_t* s) {
        size_t len = wcslen(s);
        AppendRaw(s, (len + 1) * sizeof(wchar_t));
    }

    std::vector<uint8_t> m_buf;
    WORD m_itemCount = 0;
};

constexpr WORD kClassButton = 0x0080;
constexpr WORD kClassEdit = 0x0081;
constexpr WORD kClassStatic = 0x0082;

struct DialogContext {
    HINSTANCE hInstance = nullptr;
    AppConfig* config = nullptr;
    bool saved = false;
};

int ReadIntField(HWND hDlg, int id, int fallback, int minVal, int maxVal) {
    wchar_t buf[32]{};
    GetDlgItemTextW(hDlg, id, buf, 31);
    wchar_t* end = nullptr;
    long parsed = wcstol(buf, &end, 10);
    if (end == buf || *end != L'\0') {
        return fallback;
    }
    return std::max(minVal, std::min(static_cast<int>(parsed), maxVal));
}

void PopulateControls(HWND hDlg, const AppConfig& cfg) {
    SetDlgItemInt(hDlg, IDC_DEBOUNCE_EDIT, static_cast<UINT>(cfg.debounceMs), FALSE);
    SetDlgItemInt(hDlg, IDC_COOLDOWN_EDIT, static_cast<UINT>(cfg.busCooldownMs), FALSE);
    SetDlgItemInt(hDlg, IDC_RETRIES_EDIT, static_cast<UINT>(cfg.maxRetryAttempts), FALSE);
    SetDlgItemInt(hDlg, IDC_RETRY_INTERVAL_EDIT, static_cast<UINT>(cfg.retryIntervalMs), FALSE);

    CheckDlgButton(hDlg, IDC_CHK_ALLOW_WDM, cfg.allowWdm ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_ALLOW_KS, cfg.allowKs ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_ALLOW_MME, cfg.allowMme ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_ALLOW_ASIO, cfg.allowAsio ? BST_CHECKED : BST_UNCHECKED);

    CheckDlgButton(hDlg, IDC_CHK_SESSION_PROBE, cfg.checkWdmAudioSession ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_RESPECT_MANUAL, cfg.respectManualChanges ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_TOASTS, cfg.toastNotifications ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_STARTUP, cfg.startWithWindows ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHK_VERBOSE, cfg.verboseLogging ? BST_CHECKED : BST_UNCHECKED);
}

INT_PTR CALLBACK SettingsDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<DialogContext*>(GetWindowLongPtrW(hDlg, DWLP_USER));

    switch (msg) {
    case WM_INITDIALOG: {
        ctx = reinterpret_cast<DialogContext*>(lParam);
        SetWindowLongPtrW(hDlg, DWLP_USER, reinterpret_cast<LONG_PTR>(ctx));
        if (ctx && ctx->hInstance) {
            HICON icon = LoadIconW(ctx->hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
            if (icon) {
                SendMessageW(hDlg, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
                SendMessageW(hDlg, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
            }
        }
        if (ctx && ctx->config) {
            PopulateControls(hDlg, *ctx->config);
        }
        SetForegroundWindow(hDlg);
        return TRUE;
    }

    case WM_COMMAND: {
        WORD id = LOWORD(wParam);
        if (id == kCtrlResetDefaults) {
            AppConfig defaults;
            PopulateControls(hDlg, defaults);
            return TRUE;
        }
        if (id == IDOK && ctx && ctx->config) {
            AppConfig& c = *ctx->config;
            c.debounceMs = ReadIntField(hDlg, IDC_DEBOUNCE_EDIT, c.debounceMs, 250, 15000);
            c.busCooldownMs = ReadIntField(hDlg, IDC_COOLDOWN_EDIT, c.busCooldownMs, 500, 30000);
            c.maxRetryAttempts = ReadIntField(hDlg, IDC_RETRIES_EDIT, c.maxRetryAttempts, 1, 10);
            c.retryIntervalMs = ReadIntField(hDlg, IDC_RETRY_INTERVAL_EDIT, c.retryIntervalMs, 500, 15000);

            c.allowWdm = IsDlgButtonChecked(hDlg, IDC_CHK_ALLOW_WDM) == BST_CHECKED;
            c.allowKs = IsDlgButtonChecked(hDlg, IDC_CHK_ALLOW_KS) == BST_CHECKED;
            c.allowMme = IsDlgButtonChecked(hDlg, IDC_CHK_ALLOW_MME) == BST_CHECKED;
            c.allowAsio = IsDlgButtonChecked(hDlg, IDC_CHK_ALLOW_ASIO) == BST_CHECKED;

            c.checkWdmAudioSession = IsDlgButtonChecked(hDlg, IDC_CHK_SESSION_PROBE) == BST_CHECKED;
            c.respectManualChanges = IsDlgButtonChecked(hDlg, IDC_CHK_RESPECT_MANUAL) == BST_CHECKED;
            c.toastNotifications = IsDlgButtonChecked(hDlg, IDC_CHK_TOASTS) == BST_CHECKED;
            c.startWithWindows = IsDlgButtonChecked(hDlg, IDC_CHK_STARTUP) == BST_CHECKED;
            c.verboseLogging = IsDlgButtonChecked(hDlg, IDC_CHK_VERBOSE) == BST_CHECKED;

            ctx->saved = true;
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    }

    case WM_CLOSE:
        EndDialog(hDlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

}  // namespace

bool ShowSettingsDialog(HINSTANCE hInstance, HWND parentHwnd, AppConfig& inOutConfig) {
    DlgTemplateBuilder dlg;
    dlg.Begin(L"Voicemeeter Auto Output Select - Settings", 272, 232);

    // Timing group
    dlg.AddItem(kClassButton, BS_GROUPBOX, 10, 8, 252, 72, 0xFFFF, L"Timing and Retries");
    dlg.AddItem(kClassStatic, SS_LEFT, 20, 24, 150, 10, 0xFFFF, L"Reconnect settle debounce (ms):");
    dlg.AddItem(kClassEdit, WS_BORDER | WS_TABSTOP | ES_NUMBER, 194, 22, 54, 13, IDC_DEBOUNCE_EDIT, L"");

    dlg.AddItem(kClassStatic, SS_LEFT, 20, 39, 150, 10, 0xFFFF, L"Cooldown after attempt (ms):");
    dlg.AddItem(kClassEdit, WS_BORDER | WS_TABSTOP | ES_NUMBER, 194, 37, 54, 13, IDC_COOLDOWN_EDIT, L"");

    dlg.AddItem(kClassStatic, SS_LEFT, 20, 54, 150, 10, 0xFFFF, L"Retry attempts / interval (ms):");
    dlg.AddItem(kClassEdit, WS_BORDER | WS_TABSTOP | ES_NUMBER, 162, 52, 26, 13, IDC_RETRIES_EDIT, L"");
    dlg.AddItem(kClassEdit, WS_BORDER | WS_TABSTOP | ES_NUMBER, 194, 52, 54, 13, IDC_RETRY_INTERVAL_EDIT, L"");

    // Drivers group
    dlg.AddItem(kClassButton, BS_GROUPBOX, 10, 86, 252, 34, 0xFFFF, L"Monitored Output Drivers");
    dlg.AddItem(kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 20, 101, 46, 11, IDC_CHK_ALLOW_WDM, L"WDM");
    dlg.AddItem(kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 78, 101, 42, 11, IDC_CHK_ALLOW_KS, L"KS");
    dlg.AddItem(kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 132, 101, 46, 11, IDC_CHK_ALLOW_MME, L"MME");
    dlg.AddItem(kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 190, 101, 52, 11, IDC_CHK_ALLOW_ASIO, L"ASIO");

    // Behavior group
    dlg.AddItem(kClassButton, BS_GROUPBOX, 10, 126, 252, 76, 0xFFFF, L"Behavior");
    dlg.AddItem(
        kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 20, 141, 232, 11, IDC_CHK_SESSION_PROBE,
        L"Detect dead WDM outputs via active WASAPI session probe");
    dlg.AddItem(
        kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 20, 155, 232, 11, IDC_CHK_RESPECT_MANUAL,
        L"Respect manual bus edits without forcing old device");
    dlg.AddItem(
        kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 20, 169, 112, 11, IDC_CHK_TOASTS,
        L"Toast notifications");
    dlg.AddItem(
        kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 140, 169, 112, 11, IDC_CHK_STARTUP,
        L"Start with Windows");
    dlg.AddItem(
        kClassButton, BS_AUTOCHECKBOX | WS_TABSTOP, 20, 183, 220, 11, IDC_CHK_VERBOSE,
        L"Verbose debug logging");

    // Bottom buttons
    dlg.AddItem(kClassButton, BS_PUSHBUTTON | WS_TABSTOP, 10, 209, 70, 15, kCtrlResetDefaults, L"Defaults");
    dlg.AddItem(kClassButton, BS_DEFPUSHBUTTON | WS_TABSTOP, 148, 209, 54, 15, IDOK, L"Save");
    dlg.AddItem(kClassButton, BS_PUSHBUTTON | WS_TABSTOP, 208, 209, 54, 15, IDCANCEL, L"Cancel");

    DialogContext ctx{hInstance, &inOutConfig, false};
    DialogBoxIndirectParamW(
        hInstance, dlg.Finalize(), parentHwnd, &SettingsDlgProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.saved;
}

}  // namespace vm_auto
