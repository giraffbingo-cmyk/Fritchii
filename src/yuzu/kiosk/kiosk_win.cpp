// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/kiosk/kiosk_win.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPair>

#include "yuzu/kiosk/kiosk_config.h"

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#endif

namespace Kiosk::Win {

#ifdef _WIN32

namespace {

struct Proc {
    DWORD pid;
    DWORD ppid;
    QString exe;
};

std::vector<Proc> ListProcesses() {
    std::vector<Proc> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return out;
    }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            out.push_back({pe.th32ProcessID, pe.th32ParentProcessID,
                           QString::fromWCharArray(pe.szExeFile)});
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

QString ProcPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        return {};
    }
    wchar_t buf[MAX_PATH * 2];
    DWORD len = DWORD(std::size(buf));
    QString out;
    if (QueryFullProcessImageNameW(h, 0, buf, &len)) {
        out = QString::fromWCharArray(buf, int(len));
    }
    CloseHandle(h);
    return out;
}

QString Norm(const QString& p) {
    return QDir::toNativeSeparators(QDir::cleanPath(p)).toLower();
}

QString QuoteArg(const QString& a) {
    if (!a.isEmpty() && !a.contains(QLatin1Char(' ')) && !a.contains(QLatin1Char('\t')) &&
        !a.contains(QLatin1Char('"'))) {
        return a;
    }
    QString out = QStringLiteral("\"");
    int slashes = 0;
    for (const QChar c : a) {
        if (c == QLatin1Char('\\')) {
            ++slashes;
            continue;
        }
        if (c == QLatin1Char('"')) {
            out += QString(slashes * 2 + 1, QLatin1Char('\\'));
        } else {
            out += QString(slashes, QLatin1Char('\\'));
        }
        slashes = 0;
        out += c;
    }
    out += QString(slashes * 2, QLatin1Char('\\'));
    out += QLatin1Char('"');
    return out;
}

struct EnumCtx {
    const QSet<quint32>* pids;
    std::vector<HWND> found;
    bool include_hidden;
};

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (ctx->pids->contains(pid) && !GetWindow(hwnd, GW_OWNER) &&
        (ctx->include_hidden || IsWindowVisible(hwnd))) {
        ctx->found.push_back(hwnd);
    }
    return TRUE;
}

std::vector<HWND> WindowsOf(const QSet<quint32>& pids, bool include_hidden = false) {
    EnumCtx ctx{&pids, {}, include_hidden};
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

} // namespace

QString LnkTarget(const QString& lnk, QString* args, QString* workdir) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    QString out;
    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                   reinterpret_cast<void**>(&link)))) {
        IPersistFile* file = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
            if (SUCCEEDED(file->Load(reinterpret_cast<LPCWSTR>(lnk.utf16()), STGM_READ))) {
                wchar_t buf[MAX_PATH * 2]{};
                if (SUCCEEDED(link->GetPath(buf, int(std::size(buf)), nullptr, 0))) {
                    out = QString::fromWCharArray(buf);
                }
                if (args) {
                    wchar_t a[2048]{};
                    if (SUCCEEDED(link->GetArguments(a, int(std::size(a))))) {
                        *args = QString::fromWCharArray(a);
                    }
                }
                if (workdir) {
                    wchar_t w[MAX_PATH * 2]{};
                    if (SUCCEEDED(link->GetWorkingDirectory(w, int(std::size(w))))) {
                        *workdir = QString::fromWCharArray(w);
                    }
                }
            }
            file->Release();
        }
        link->Release();
    }
    if (init == S_OK || init == S_FALSE) {
        CoUninitialize();
    }
    return out;
}

quint32 Launch(const Game& g, QString* error) {
    const QString path = ExpandEnv(g.path);
    const QString low = path.toLower();
    error->clear();
    if (path.contains(QStringLiteral("://")) || low.endsWith(QStringLiteral(".url")) ||
        low.endsWith(QStringLiteral(".lnk"))) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"open";
        sei.lpFile = reinterpret_cast<LPCWSTR>(path.utf16());
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei)) {
            *error = QStringLiteral("Windows kunde inte öppna %1 (fel %2)")
                         .arg(QDir::toNativeSeparators(path))
                         .arg(GetLastError());
            return 0;
        }
        quint32 pid = 0;
        if (sei.hProcess) {
            pid = GetProcessId(sei.hProcess);
            CloseHandle(sei.hProcess);
        }
        return pid;
    }
    if (!QFileInfo::exists(path)) {
        *error = QStringLiteral("Spelfilen finns inte: %1").arg(QDir::toNativeSeparators(path));
        return 0;
    }
    QString cmd = QuoteArg(QDir::toNativeSeparators(path));
    for (const auto& a : g.args) {
        cmd += QLatin1Char(' ') + QuoteArg(a);
    }
    QString cwd = g.workdir.isEmpty() ? QFileInfo(path).absolutePath() : g.workdir;
    cwd = QDir::toNativeSeparators(cwd);
    std::wstring wcmd = cmd.toStdWString();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        reinterpret_cast<LPCWSTR>(cwd.utf16()), &si, &pi)) {
        const DWORD err = GetLastError();
        if (err == ERROR_ELEVATION_REQUIRED) { // spelet kräver administratör: låt Windows fråga
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb = L"runas";
            const QString native = QDir::toNativeSeparators(path);
            QStringList qa;
            for (const auto& a : g.args) {
                qa << QuoteArg(a);
            }
            const QString params = qa.join(QLatin1Char(' '));
            sei.lpFile = reinterpret_cast<LPCWSTR>(native.utf16());
            sei.lpParameters = reinterpret_cast<LPCWSTR>(params.utf16());
            sei.lpDirectory = reinterpret_cast<LPCWSTR>(cwd.utf16());
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei) && sei.hProcess) {
                const quint32 pid = GetProcessId(sei.hProcess);
                CloseHandle(sei.hProcess);
                return pid;
            }
        }
        *error = QStringLiteral("Kunde inte starta %1 (fel %2)").arg(QFileInfo(path).fileName()).arg(err);
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return pi.dwProcessId;
}

QString GameFolder(const Game& g) {
    QString path = ExpandEnv(g.path);
    if (path.toLower().endsWith(QStringLiteral(".lnk"))) {
        path = LnkTarget(path);
    }
    if (path.isEmpty() || path.contains(QStringLiteral("://")) || !QFileInfo(path).isFile()) {
        return {};
    }
    const QString folder = QFileInfo(path).absolutePath();
    const QString n = Norm(folder);
    const QString home = QDir::homePath();
    const QString win = QString::fromLocal8Bit(qgetenv("SystemRoot"));
    const QStringList generic = {
        win.isEmpty() ? QStringLiteral("C:/Windows") : win,
        home,
        home + QStringLiteral("/Desktop"),
        home + QStringLiteral("/Downloads"),
        home + QStringLiteral("/Documents"),
        QString::fromLocal8Bit(qgetenv("ProgramFiles")),
        QString::fromLocal8Bit(qgetenv("ProgramFiles(x86)")),
        QCoreApplication::applicationDirPath(), // Witch själv
    };
    for (const auto& gd : generic) {
        if (!gd.isEmpty() && Norm(gd) == n) {
            return {};
        }
    }
    if (n.size() <= 3 || n.contains(QStringLiteral("system32"))) { // en hel enhet (t.ex. D:)
        return {};
    }
    return folder;
}

QSet<quint32> GamePids(const QString& process, const QString& folder, quint32 root_pid) {
    QSet<quint32> found;
    const auto procs = ListProcesses();
    const DWORD me = GetCurrentProcessId();
    const QString nl = process.toLower();
    const QString fl = folder.isEmpty() ? QString{} : Norm(folder) + QLatin1Char('\\');
    QSet<quint32> alive;
    std::multimap<DWORD, DWORD> children;
    for (const auto& p : procs) {
        alive.insert(p.pid);
        children.emplace(p.ppid, p.pid);
        if (p.pid == 0 || p.pid == 4 || p.pid == me) {
            continue;
        }
        if (!nl.isEmpty() && p.exe.toLower() == nl) {
            found.insert(p.pid);
        } else if (!fl.isEmpty()) {
            const QString pp = ProcPath(p.pid);
            if (!pp.isEmpty() && Norm(pp).startsWith(fl)) {
                found.insert(p.pid);
            }
        }
    }
    if (root_pid && alive.contains(root_pid) && root_pid != me) {
        found.insert(root_pid);
    }
    QList<quint32> stack = found.values(); // barnprocesser (t.ex. startprogram -> spel)
    while (!stack.isEmpty()) {
        const DWORD pid = stack.takeLast();
        auto range = children.equal_range(pid);
        for (auto it = range.first; it != range.second; ++it) {
            if (!found.contains(it->second) && it->second != me) {
                found.insert(it->second);
                stack.append(it->second);
            }
        }
    }
    return found;
}

void PostClose(const QSet<quint32>& pids) {
    for (HWND h : WindowsOf(pids)) {
        PostMessageW(h, WM_CLOSE, 0, 0);
    }
}

bool Terminate(const QSet<quint32>& pids) {
    bool ok = true;
    for (const quint32 pid : pids) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (!h || !TerminateProcess(h, 1)) {
            ok = false;
        }
        if (h) {
            CloseHandle(h);
        }
    }
    return ok;
}

void MinimizeWindows(const QSet<quint32>& pids) {
    for (HWND h : WindowsOf(pids)) {
        ShowWindow(h, SW_MINIMIZE);
    }
}

void RestoreWindows(const QSet<quint32>& pids) {
    const auto wins = WindowsOf(pids, true);
    HWND first = nullptr;
    for (HWND h : wins) {
        if (!IsWindowVisible(h) && !IsIconic(h)) {
            continue; // dolda hjälpfönster
        }
        ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW);
        if (!first) {
            first = h;
        }
    }
    if (first) {
        ForceForeground(reinterpret_cast<quintptr>(first));
    }
}

void ForceForeground(quintptr handle) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd) {
        return;
    }
    HWND fg = GetForegroundWindow();
    const DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD me = GetCurrentThreadId();
    keybd_event(VK_MENU, 0, 0, 0); // Alt ned/upp låser upp Windows förgrundsspärr
    keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
    const bool attached = fg_tid && fg_tid != me && AttachThreadInput(me, fg_tid, TRUE);
    ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    if (attached) {
        AttachThreadInput(me, fg_tid, FALSE);
    }
}

void SetTopmost(quintptr handle, bool on) {
    SetWindowPos(reinterpret_cast<HWND>(handle), on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void MoveCursorBy(int dx, int dy) {
    POINT pt{};
    GetCursorPos(&pt);
    SetCursorPos(pt.x + dx, pt.y + dy);
}

void MouseButton(bool left, bool down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = left ? (down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP)
                         : (down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP);
    SendInput(1, &in, sizeof(in));
}

void MouseWheel(int delta) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    in.mi.mouseData = DWORD(delta);
    SendInput(1, &in, sizeof(in));
}

void ParkCursor() {
    SetCursorPos(GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) - 1);
}

QStringList DisplayModes() {
    QList<QPair<int, int>> sizes;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &dm); ++i) {
        const QPair<int, int> sz(int(dm.dmPelsWidth), int(dm.dmPelsHeight));
        if (dm.dmBitsPerPel >= 32 && sz.first >= 640 && !sizes.contains(sz)) {
            sizes << sz;
        }
    }
    std::sort(sizes.begin(), sizes.end(), [](const QPair<int, int>& a, const QPair<int, int>& b) {
        return a.first * a.second > b.first * b.second;
    });
    QStringList out;
    for (const auto& s : sizes) {
        out << QStringLiteral("%1x%2").arg(s.first).arg(s.second);
    }
    return out;
}

QList<int> RefreshRates(int width, int height) {
    QList<int> out;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &dm); ++i) {
        const int hz = int(dm.dmDisplayFrequency);
        if ((width == 0 || (int(dm.dmPelsWidth) == width && int(dm.dmPelsHeight) == height)) &&
            dm.dmBitsPerPel >= 32 && hz > 1 && !out.contains(hz)) {
            out << hz;
        }
    }
    std::sort(out.begin(), out.end(), std::greater<int>());
    return out;
}

QString CurrentDisplayMode(int* hz) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
        *hz = 0;
        return {};
    }
    *hz = int(dm.dmDisplayFrequency);
    return QStringLiteral("%1x%2").arg(dm.dmPelsWidth).arg(dm.dmPelsHeight);
}

bool SetDisplayMode(int width, int height, int hz, QString* error) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(nullptr, ENUM_REGISTRY_SETTINGS, &dm)) {
        *error = QStringLiteral("Kunde inte läsa skärmens inställningar.");
        return false;
    }
    dm.dmFields = 0;
    if (width > 0 && height > 0) {
        dm.dmPelsWidth = DWORD(width);
        dm.dmPelsHeight = DWORD(height);
        dm.dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT;
    }
    if (hz > 0) {
        dm.dmDisplayFrequency = DWORD(hz);
        dm.dmFields |= DM_DISPLAYFREQUENCY;
    }
    if (!dm.dmFields) {
        RestoreDisplayMode();
        return true;
    }
    // CDS_FULLSCREEN: tillfälligt, Windows går tillbaka när kiosken avslutas
    const LONG r = ChangeDisplaySettingsExW(nullptr, &dm, nullptr, CDS_FULLSCREEN, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL) {
        *error = r == DISP_CHANGE_BADMODE ? QStringLiteral("Skärmen klarar inte %1x%2 i %3 Hz.")
                                                .arg(width)
                                                .arg(height)
                                                .arg(hz)
                                          : QStringLiteral("Windows kunde inte byta upplösning (fel %1).").arg(r);
        return false;
    }
    return true;
}

void RestoreDisplayMode() {
    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
}

bool IsForeground(quintptr handle) {
    return GetForegroundWindow() == reinterpret_cast<HWND>(handle);
}

namespace {

HHOOK key_hook = nullptr;

LRESULT CALLBACK KeyHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        const bool alt = kb->flags & LLKHF_ALTDOWN;
        const bool ctrl = GetAsyncKeyState(VK_CONTROL) & 0x8000;
        if (kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN ||   // Start-menyn
            (kb->vkCode == VK_TAB && alt) ||                    // Alt+Tab
            (kb->vkCode == VK_ESCAPE && (alt || ctrl))) {       // Alt+Esc, Ctrl+Esc
            return 1;
        }
    }
    return CallNextHookEx(key_hook, code, wp, lp);
}

void SetTaskbarVisible(bool visible) {
    for (const wchar_t* cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        HWND h = FindWindowExW(nullptr, nullptr, cls, nullptr);
        while (h) {
            ShowWindow(h, visible ? SW_SHOW : SW_HIDE);
            h = FindWindowExW(nullptr, h, cls, nullptr);
        }
    }
}

struct Tweak {
    const wchar_t* path;
    const wchar_t* name;
    DWORD value;
    bool gamebar; // annars: en del av ”dölj Windows”
};
const Tweak kTweaks[] = {
    {L"Software\\Microsoft\\GameBar", L"UseNexusForGameBarEnabled", 0, true},
    {L"Software\\Microsoft\\GameBar", L"ShowStartupPanel", 0, true},
    {L"Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications", L"ToastEnabled", 0, false},
};

QString TweakKey(const Tweak& t) {
    return QString::fromWCharArray(t.path) + QLatin1Char('\\') + QString::fromWCharArray(t.name);
}

} // namespace

void Lock(bool hide_windows, bool hide_gamebar, const QString& backup_file) {
    QJsonObject backup;
    QFile in(backup_file);
    if (in.open(QIODevice::ReadOnly)) { // finns kvar efter en krasch: behåll originalvärdena
        backup = QJsonDocument::fromJson(in.readAll()).object();
        in.close();
    }
    for (const auto& t : kTweaks) {
        if (t.gamebar ? !hide_gamebar : !hide_windows) {
            continue;
        }
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, t.path, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr,
                            &key, nullptr) != ERROR_SUCCESS) {
            continue;
        }
        const QString k = TweakKey(t);
        if (!backup.contains(k)) {
            DWORD old = 0, size = sizeof(old), type = 0;
            const bool had = RegQueryValueExW(key, t.name, nullptr, &type,
                                              reinterpret_cast<BYTE*>(&old), &size) == ERROR_SUCCESS &&
                             type == REG_DWORD;
            backup.insert(k, had ? QJsonValue(qint64(old)) : QJsonValue());
        }
        RegSetValueExW(key, t.name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&t.value), sizeof(DWORD));
        RegCloseKey(key);
    }
    if (!backup.isEmpty()) {
        QDir().mkpath(QFileInfo(backup_file).absolutePath());
        QFile out(backup_file);
        if (out.open(QIODevice::WriteOnly)) {
            out.write(QJsonDocument(backup).toJson());
        }
    }
    if (hide_gamebar) { // Game Bar som redan körs stängs
        Terminate(GamePids(QStringLiteral("GameBar.exe"), {}, 0));
    }
    if (hide_windows) {
        SetTaskbarVisible(false);
        if (!key_hook) {
            key_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyHook, GetModuleHandleW(nullptr), 0);
        }
    }
}

void Unlock(const QString& backup_file) {
    if (key_hook) {
        UnhookWindowsHookEx(key_hook);
        key_hook = nullptr;
    }
    SetTaskbarVisible(true);
    QFile in(backup_file);
    if (!in.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonObject backup = QJsonDocument::fromJson(in.readAll()).object();
    in.close();
    for (const auto& t : kTweaks) {
        const QString k = TweakKey(t);
        if (!backup.contains(k)) {
            continue;
        }
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, t.path, 0, KEY_WRITE, &key) != ERROR_SUCCESS) {
            continue;
        }
        const QJsonValue v = backup.value(k);
        if (v.isNull()) {
            RegDeleteValueW(key, t.name);
        } else {
            const DWORD old = DWORD(v.toInteger());
            RegSetValueExW(key, t.name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&old), sizeof(DWORD));
        }
        RegCloseKey(key);
    }
    QFile::remove(backup_file);
}

#else // inte Windows: kiosken visar bara Switch-spel

QString LnkTarget(const QString&, QString*, QString*) {
    return {};
}
quint32 Launch(const Game&, QString* error) {
    *error = QStringLiteral("PC-spel kan bara startas i Windows.");
    return 0;
}
QString GameFolder(const Game&) {
    return {};
}
QSet<quint32> GamePids(const QString&, const QString&, quint32) {
    return {};
}
void PostClose(const QSet<quint32>&) {}
bool Terminate(const QSet<quint32>&) {
    return true;
}
void MinimizeWindows(const QSet<quint32>&) {}
void RestoreWindows(const QSet<quint32>&) {}
void ForceForeground(quintptr) {}
void SetTopmost(quintptr, bool) {}
void MoveCursorBy(int, int) {}
void MouseButton(bool, bool) {}
void MouseWheel(int) {}
void ParkCursor() {}
bool IsForeground(quintptr) {
    return true;
}
void Lock(bool, bool, const QString&) {}
QStringList DisplayModes() {
    return {};
}
QList<int> RefreshRates(int, int) {
    return {};
}
QString CurrentDisplayMode(int* hz) {
    *hz = 0;
    return {};
}
bool SetDisplayMode(int, int, int, QString*) {
    return true;
}
void RestoreDisplayMode() {}
void Unlock(const QString&) {}

#endif

} // namespace Kiosk::Win
