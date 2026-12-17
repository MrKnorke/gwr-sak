#include "MultiLaunch.h"

#include <gwr/I18n.h>
#include <gwr/Log.h>
#include <gwr/TextUtil.h>

#include <winternl.h>

#include <algorithm>
#include <array>
#include <format>

namespace gwr::launcher {

namespace {

// The single-instance check of Gw.exe (same signature as GW Launcher): the patch goes 0x1A bytes before
// these bytes, at the start of the function, and makes it return 0 = "no other copy is running".
constexpr std::array<std::uint8_t, 19> kSignature = {0x56, 0x57, 0x68, 0x00, 0x01, 0x00, 0x00, 0x89, 0x85, 0xF4,
                                                     0xFE, 0xFF, 0xFF, 0xC7, 0x00, 0x00, 0x00, 0x00, 0x00};
constexpr std::array<std::uint8_t, 4> kPayload = {0x31, 0xC0, 0x90, 0xC3};  // xor eax,eax; nop; ret
constexpr std::size_t kSignatureOffset = 0x1A;

std::string ErrorText(const char* step)
{
    return std::format("{} ({})", step, GetLastError());
}

// Image base of a (suspended) 32-bit process from its PEB: PEB.ImageBaseAddress sits at offset 8.
std::uintptr_t RemoteImageBase(HANDLE process)
{
    using NtQip = NTSTATUS(NTAPI*)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
    static const auto query = reinterpret_cast<NtQip>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (!query) return 0;
    PROCESS_BASIC_INFORMATION info{};
    if (query(process, ProcessBasicInformation, &info, sizeof(info), nullptr) != 0 || !info.PebBaseAddress) return 0;
    std::uint32_t base = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<const std::uint8_t*>(info.PebBaseAddress) + 8, &base, sizeof(base), nullptr))
        return 0;
    return base;
}

std::wstring Lower(std::wstring s)
{
    std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return s;
}

std::wstring Normalized(const std::filesystem::path& p)
{
    std::error_code ec;
    auto abs = std::filesystem::weakly_canonical(p, ec);
    return Lower((ec ? p : abs).lexically_normal().wstring());
}

}

bool ApplyMulticlientPatch(HANDLE process, std::string& error)
{
    const std::uintptr_t base = RemoteImageBase(process);
    if (!base) {
        error = ErrorText("image base");
        return false;
    }
    IMAGE_DOS_HEADER dos{};
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(base), &dos, sizeof(dos), nullptr) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
        error = ErrorText("DOS header");
        return false;
    }
    IMAGE_NT_HEADERS32 nt{};
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(base + dos.e_lfanew), &nt, sizeof(nt), nullptr) ||
        nt.Signature != IMAGE_NT_SIGNATURE) {
        error = ErrorText("PE header");
        return false;
    }
    std::vector<IMAGE_SECTION_HEADER> sections(nt.FileHeader.NumberOfSections);
    const auto section_table = base + dos.e_lfanew + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    if (sections.empty() || !ReadProcessMemory(process, reinterpret_cast<LPCVOID>(section_table), sections.data(),
                                               sections.size() * sizeof(IMAGE_SECTION_HEADER), nullptr)) {
        error = ErrorText("section table");
        return false;
    }

    // Search every code section (Gw.exe has one, ".text").
    for (const auto& s : sections) {
        if (!(s.Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const std::uintptr_t start = base + s.VirtualAddress;
        std::vector<std::uint8_t> code(std::max<DWORD>(s.Misc.VirtualSize, s.SizeOfRawData));
        SIZE_T read = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(start), code.data(), code.size(), &read) && read == 0) continue;
        code.resize(read);
        const auto found = std::ranges::search(code, kSignature);
        if (found.empty()) continue;
        const auto index = static_cast<std::size_t>(found.begin() - code.begin());
        if (index < kSignatureOffset) continue;
        auto* target = reinterpret_cast<void*>(start + index - kSignatureOffset);

        DWORD old_protect = 0;
        const bool unprotected = VirtualProtectEx(process, target, kPayload.size(), PAGE_EXECUTE_READWRITE, &old_protect) != FALSE;
        SIZE_T written = 0;
        const bool ok = WriteProcessMemory(process, target, kPayload.data(), kPayload.size(), &written) && written == kPayload.size();
        if (!ok) error = ErrorText("WriteProcessMemory");
        if (unprotected) VirtualProtectEx(process, target, kPayload.size(), old_protect, &old_protect);
        FlushInstructionCache(process, target, kPayload.size());
        if (ok) log::Info("multilaunch: single-instance check patched at {:#x}", reinterpret_cast<std::uintptr_t>(target));
        return ok;
    }
    error = TR("the single-instance check was not found in Gw.exe");
    return false;
}

std::vector<std::filesystem::path> GwInstallPaths(const Profile& profile)
{
    std::vector<std::filesystem::path> result;
    std::vector<std::wstring> seen;
    auto add = [&](const std::string& utf8) {
        if (utf8.empty()) return;
        const std::filesystem::path p(text::Widen(utf8));
        auto key = Normalized(p);
        if (std::ranges::find(seen, key) != seen.end()) return;
        seen.push_back(std::move(key));
        result.push_back(p);
    };
    add(profile.launcher.gw_path);
    for (const auto& p : profile.launcher.extra_gw_paths) add(p);
    return result;
}

bool IsInstallRunning(const std::filesystem::path& gw_exe, const std::vector<GameProcess>& clients)
{
    const auto key = Normalized(gw_exe);
    return std::ranges::any_of(clients, [&](const GameProcess& c) { return !c.exe_path.empty() && Normalized(c.exe_path) == key; });
}

std::optional<std::filesystem::path> PickFreeInstall(const Profile& profile, const std::vector<GameProcess>& clients)
{
    std::error_code ec;
    for (const auto& p : GwInstallPaths(profile)) {
        if (std::filesystem::is_regular_file(p, ec) && !IsInstallRunning(p, clients)) return p;
    }
    return std::nullopt;
}

InjectResult CopyGwInstall(const std::filesystem::path& gw_exe, const std::filesystem::path& target_dir, CopyProgress& progress,
                           std::filesystem::path& copied_exe)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path source_dir = gw_exe.parent_path();
    if (!fs::is_regular_file(gw_exe, ec)) return {false, TR("Gw.exe not found, check the path")};
    if (Normalized(source_dir) == Normalized(target_dir)) return {false, TR("Pick a different folder than the original Guild Wars folder.")};

    // Top level files only: Gw.exe, Gw.dat and what the game keeps next to them. Leftover temp files are skipped.
    std::vector<fs::path> files;
    std::uint64_t total = 0;
    for (const auto& entry : fs::directory_iterator(source_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto ext = Lower(entry.path().extension().wstring());
        if (ext == L".tmp" || ext == L".log") continue;
        files.push_back(entry.path());
        total += entry.file_size(ec);
    }
    if (files.empty()) return {false, TR("The Guild Wars folder is empty.")};
    progress.total = total;
    progress.done = 0;

    fs::create_directories(target_dir, ec);
    if (ec) return {false, TRF("Could not create the folder: {}", ec.message())};

    struct Context {
        CopyProgress* progress;
        std::uint64_t before;
    } context{&progress, 0};
    auto routine = [](LARGE_INTEGER, LARGE_INTEGER transferred, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE,
                      LPVOID data) -> DWORD {
        auto* c = static_cast<Context*>(data);
        c->progress->done = c->before + static_cast<std::uint64_t>(transferred.QuadPart);
        return PROGRESS_CONTINUE;
    };
    for (const auto& file : files) {
        const fs::path target = target_dir / file.filename();
        if (!CopyFileExW(file.c_str(), target.c_str(), routine, &context, nullptr, 0)) {
            if (GetLastError() == ERROR_SHARING_VIOLATION)
                return {false, TRF("{} is in use: close the Guild Wars client of this folder first, then copy again.",
                                   text::Narrow(file.filename().wstring()))};
            return {false, TRF("Could not copy {}: error {}", text::Narrow(file.filename().wstring()), GetLastError())};
        }
        context.before += fs::file_size(file, ec);
        progress.done = context.before;
    }
    copied_exe = target_dir / gw_exe.filename();
    log::Info("multilaunch: copied Guild Wars to {}", text::Narrow(target_dir.wstring()));
    return {true, TRF("Guild Wars copied to {}", text::Narrow(target_dir.wstring()))};
}

}
