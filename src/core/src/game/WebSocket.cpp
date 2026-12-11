#include "WebSocket.h"

#include <gwr/TextUtil.h>
#include <gwr/Version.h>

#include <Windows.h>
#include <winhttp.h>

#include <format>
#include <vector>

namespace gwr::core {

WebSocket::~WebSocket()
{
    Close();
}

void WebSocket::Connect(const std::wstring& url)
{
    Close();
    stop_ = false;
    state_ = State::Connecting;
    thread_ = std::thread([this, url] { Run(url); });
}

void WebSocket::Close()
{
    stop_ = true;
    {
        std::scoped_lock lock(mutex_);
        if (socket_) WinHttpWebSocketShutdown(static_cast<HINTERNET>(socket_), WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
    }
    if (thread_.joinable()) thread_.join();
    std::scoped_lock lock(mutex_);
    inbox_.clear();
    if (state_ != State::Failed) state_ = State::Closed;
}

bool WebSocket::Send(const std::string& text)
{
    std::scoped_lock lock(mutex_);
    if (!socket_ || state_ != State::Open) return false;
    return WinHttpWebSocketSend(static_cast<HINTERNET>(socket_), WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, const_cast<char*>(text.data()),
                                static_cast<DWORD>(text.size())) == NO_ERROR;
}

bool WebSocket::Poll(std::string* message)
{
    std::scoped_lock lock(mutex_);
    if (inbox_.empty()) return false;
    *message = std::move(inbox_.front());
    inbox_.pop_front();
    return true;
}

std::string WebSocket::Error() const
{
    std::scoped_lock lock(mutex_);
    return error_;
}

void WebSocket::Run(std::wstring url)
{
    auto fail = [this](std::string message) {
        std::scoped_lock lock(mutex_);
        error_ = std::move(message);
        state_ = State::Failed;
    };

    std::wstring http_url = url;
    if (http_url.starts_with(L"wss://")) http_url.replace(0, 6, L"https://");
    else if (http_url.starts_with(L"ws://")) http_url.replace(0, 5, L"http://");
    URL_COMPONENTS parts{.dwStructSize = sizeof(URL_COMPONENTS)};
    wchar_t host[256]{};
    wchar_t path[2048]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    wchar_t extra[1024]{};
    parts.lpszExtraInfo = extra;
    parts.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(http_url.c_str(), 0, 0, &parts)) return fail("invalid url");
    const std::wstring full_path = std::wstring(path) + extra;

    const auto agent = L"GWR-SAK/" + text::Widen(kVersion);
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET connect = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", full_path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags) : nullptr;
    auto cleanup = [&] {
        if (request) WinHttpCloseHandle(request);
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
    };
    if (!request) {
        fail(std::format("connect failed ({})", GetLastError()));
        return cleanup();
    }
    WinHttpSetTimeouts(session, 8000, 8000, 8000, 0);
    if (!WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) ||
        !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr)) {
        fail(std::format("handshake failed ({})", GetLastError()));
        return cleanup();
    }
    HINTERNET ws = WinHttpWebSocketCompleteUpgrade(request, 0);
    WinHttpCloseHandle(request);
    request = nullptr;
    if (!ws) {
        fail(std::format("upgrade refused ({})", GetLastError()));
        return cleanup();
    }
    {
        std::scoped_lock lock(mutex_);
        socket_ = ws;
        state_ = State::Open;
    }

    std::vector<char> buffer(64 * 1024);
    std::string message;
    while (!stop_) {
        DWORD read = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
        const DWORD rc = WinHttpWebSocketReceive(ws, buffer.data(), static_cast<DWORD>(buffer.size()), &read, &type);
        if (rc != NO_ERROR) {
            if (!stop_) fail(std::format("connection lost ({})", rc));
            break;
        }
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) break;
        message.append(buffer.data(), read);
        if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE) continue;
        std::scoped_lock lock(mutex_);
        if (inbox_.size() < 2000) inbox_.push_back(std::move(message));
        message.clear();
    }
    {
        std::scoped_lock lock(mutex_);
        socket_ = nullptr;
        if (state_ == State::Open) state_ = State::Closed;
    }
    WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
    WinHttpCloseHandle(ws);
    cleanup();
}

}
