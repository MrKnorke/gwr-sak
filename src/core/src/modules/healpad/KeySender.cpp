#include "KeySender.h"

#include <Windows.h>

#include <format>
#include <vector>

namespace gwr::healpad {

bool SendKeys(const keys::Result& combo, std::string* error)
{
    if (!combo.valid()) {
        if (error) *error = combo.error;
        return false;
    }
    std::vector<INPUT> inputs;
    auto push = [&](const keys::Key& k, bool up) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = k.scan;
        in.ki.dwFlags = KEYEVENTF_SCANCODE | (k.extended ? KEYEVENTF_EXTENDEDKEY : 0) | (up ? KEYEVENTF_KEYUP : 0);
        inputs.push_back(in);
    };
    for (const auto& k : combo.keys) push(k, false);
    for (auto it = combo.keys.rbegin(); it != combo.keys.rend(); ++it) push(*it, true);

    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    if (sent != inputs.size()) {
        if (error) *error = std::format("SendInput blocked (error {})", GetLastError());
        return false;
    }
    return true;
}

}
