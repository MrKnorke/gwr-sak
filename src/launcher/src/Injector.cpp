#include "Injector.h"

#include <gwr/TextUtil.h>

#include <Psapi.h>
#include <TlHelp32.h>

#include <algorithm>
#include <format>
#include <functional>
#include <memory>
#include <gwr/I18n.h>

namespace gwr::launcher {

namespace {

struct HandleCloser {
    void operator()(HANDLE h) const
    {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

std::string LastError(std::string_view what)
{
    const DWORD code = GetLastError();
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string text = buffer ? text::Narrow(buffer) : std::string{};
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '.')) text.pop_back();
    return TRF("{} failed ({}): {}", what, code, text);
}

HMODULE FindRemoteModule(HANDLE process, const std::wstring& name)
{
    HMODULE modules[1024];
    DWORD needed = 0;
    if (!EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_32BIT)) return nullptr;
    const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), static_cast<DWORD>(std::size(modules)));
    wchar_t base[MAX_PATH];
    for (DWORD i = 0; i < count; ++i) {
        if (GetModuleBaseNameW(process, modules[i], base, MAX_PATH) && _wcsicmp(base, name.c_str()) == 0) return modules[i];
    }
    return nullptr;
}

struct WindowSearch {
    DWORD pid;
    HWND found;
};

BOOL CALLBACK FindWindowProc(HWND hwnd, LPARAM lparam)
{
    auto* search = reinterpret_cast<WindowSearch*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, 128);
    if (wcsncmp(cls, L"ArenaNet", 8) == 0) {
        search->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

InjectResult RunRemote(HANDLE process, LPTHREAD_START_ROUTINE routine, void* argument, DWORD* exit_code)
{
    UniqueHandle thread(CreateRemoteThread(process, nullptr, 0, routine, argument, 0, nullptr));
    if (!thread) return {false, LastError("CreateRemoteThread")};
    if (WaitForSingleObject(thread.get(), 15000) != WAIT_OBJECT_0) return {false, TR("Guild Wars did not respond within 15 seconds")};
    GetExitCodeThread(thread.get(), exit_code);
    return {true, {}};
}

}

std::vector<GameProcess> FindGameProcesses(const std::wstring& core_dll_name)
{
    std::vector<GameProcess> result;
    UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot || snapshot.get() == INVALID_HANDLE_VALUE) return result;

    PROCESSENTRY32W entry{.dwSize = sizeof(entry)};
    for (BOOL ok = Process32FirstW(snapshot.get(), &entry); ok; ok = Process32NextW(snapshot.get(), &entry)) {
        if (_wcsicmp(entry.szExeFile, L"Gw.exe") != 0) continue;
        GameProcess gp;
        gp.pid = entry.th32ProcessID;

        UniqueHandle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, gp.pid));
        if (!process) {
            gp.accessible = false;
        }
        else {
            wchar_t path[MAX_PATH]{};
            DWORD size = MAX_PATH;
            if (QueryFullProcessImageNameW(process.get(), 0, path, &size)) gp.exe_path = path;
            gp.injected = FindRemoteModule(process.get(), core_dll_name) != nullptr;
            FILETIME created{}, exited{}, kernel{}, user{};
            if (GetProcessTimes(process.get(), &created, &exited, &kernel, &user)) {
                const auto ticks = (static_cast<long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
                const auto unix_100ns = ticks - 116444736000000000LL;
                gp.started = std::chrono::system_clock::time_point(std::chrono::duration_cast<std::chrono::system_clock::duration>(
                    std::chrono::nanoseconds(unix_100ns * 100)));
            }
        }
        WindowSearch search{gp.pid, nullptr};
        EnumWindows(FindWindowProc, reinterpret_cast<LPARAM>(&search));
        gp.window = search.found;
        result.push_back(std::move(gp));
    }
    return result;
}

InjectResult Inject(DWORD pid, const std::filesystem::path& dll)
{
    std::error_code ec;
    if (!std::filesystem::exists(dll, ec)) return {false, TRF("{} is missing next to the launcher", text::Narrow(dll.filename().wstring()))};

    UniqueHandle process(OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                         PROCESS_VM_READ,
                                     FALSE, pid));
    if (!process) {
        if (GetLastError() == ERROR_ACCESS_DENIED) return {false, TR("Access denied. Guild Wars runs as administrator; start GWR SAK as administrator too.")};
        return {false, LastError("OpenProcess")};
    }
    return InjectInto(process.get(), dll);
}

InjectResult InjectInto(HANDLE process, const std::filesystem::path& dll)
{
    std::error_code ec;
    const auto name = text::Narrow(dll.filename().wstring());
    if (!std::filesystem::exists(dll, ec)) return {false, TRF("{} is missing", name)};
    if (FindRemoteModule(process, dll.filename().wstring())) return {true, TR("Already running in this client")};

    const std::wstring path = dll.wstring();
    const size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) return {false, LastError("VirtualAllocEx")};
    auto free_remote = std::unique_ptr<void, std::function<void(void*)>>(remote, [&](void* p) { VirtualFreeEx(process, p, 0, MEM_RELEASE); });
    if (!WriteProcessMemory(process, remote, path.c_str(), bytes, nullptr)) return {false, LastError("WriteProcessMemory")};

    const auto load_library = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    DWORD exit_code = 0;
    if (auto r = RunRemote(process, load_library, remote, &exit_code); !r.ok) return r;
    if (exit_code == 0) return {false, TRF("Guild Wars could not load {} (blocked by anti-virus, or a dependency is missing)", name)};
    return {true, TR("Loaded")};
}

InjectResult Unload(DWORD pid, const std::filesystem::path& dll)
{
    UniqueHandle process(OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_READ, FALSE, pid));
    if (!process) return {false, LastError("OpenProcess")};
    const HMODULE remote_base = FindRemoteModule(process.get(), dll.filename().wstring());
    if (!remote_base) return {true, TR("Not loaded")};

    // Resolve the export's offset from a local, non-executed mapping of the same dll.
    const HMODULE local = LoadLibraryExW(dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!local) return {false, LastError("LoadLibraryEx")};
    const auto proc = reinterpret_cast<uintptr_t>(GetProcAddress(local, "GwrUnload"));
    const uintptr_t offset = proc ? proc - reinterpret_cast<uintptr_t>(local) : 0;
    FreeLibrary(local);
    if (!offset) return {false, "GwrUnload export not found"};

    DWORD exit_code = 0;
    const auto routine = reinterpret_cast<LPTHREAD_START_ROUTINE>(reinterpret_cast<uintptr_t>(remote_base) + offset);
    if (auto r = RunRemote(process.get(), routine, nullptr, &exit_code); !r.ok) return r;
    return {true, TR("Unloaded")};
}

}
