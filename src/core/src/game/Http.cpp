#include "Http.h"

#include <gwr/TextUtil.h>
#include <gwr/Version.h>

#include <Windows.h>
#include <winhttp.h>

#include <cctype>
#include <format>
#include <memory>

namespace gwr::core::http {

namespace {
struct Closer {
    void operator()(HINTERNET h) const
    {
        if (h) WinHttpCloseHandle(h);
    }
};
using Handle = std::unique_ptr<void, Closer>;
}

Response Get(const std::wstring& url, unsigned timeout_ms)
{
    Response r;
    URL_COMPONENTS parts{.dwStructSize = sizeof(URL_COMPONENTS)};
    wchar_t host[256]{};
    wchar_t path[2048]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
        r.error = "invalid url";
        return r;
    }
    const auto agent = L"GWR-SAK/" + text::Widen(kVersion);
    Handle session(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        r.error = std::format("WinHttpOpen failed ({})", GetLastError());
        return r;
    }
    const int t = static_cast<int>(timeout_ms);
    WinHttpSetTimeouts(session.get(), t, t, t, t);
    Handle connect(WinHttpConnect(session.get(), host, parts.nPort, 0));
    if (!connect) {
        r.error = std::format("connect failed ({})", GetLastError());
        return r;
    }
    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    Handle request(WinHttpOpenRequest(connect.get(), L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request || !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        r.error = std::format("request failed ({})", GetLastError());
        return r;
    }
    DWORD status = 0;
    DWORD size = sizeof(status);
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                        WINHTTP_NO_HEADER_INDEX);
    r.status = status;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available) || available == 0) break;
        const size_t old = r.body.size();
        r.body.resize(old + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), r.body.data() + old, available, &read)) break;
        r.body.resize(old + read);
        if (r.body.size() > 8 * 1024 * 1024) break;
    }
    r.ok = status >= 200 && status < 300;
    if (!r.ok && r.error.empty()) r.error = std::format("HTTP {}", status);
    return r;
}

std::string UrlEncode(std::string_view text, char space)
{
    std::string out;
    for (const unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '.' || c == '~' || c == '_') out += static_cast<char>(c);
        else if (c == ' ') out += space;
        else out += std::format("%{:02X}", c);
    }
    return out;
}

}
