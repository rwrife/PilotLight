#include "EndpointUrl.h"
#include <cwctype>

#pragma comment(lib, "winhttp.lib")

namespace {
    bool EqualsIgnoreCase(const std::wstring& left, const wchar_t* right)
    {
        return _wcsicmp(left.c_str(), right) == 0;
    }

    bool IsLoopbackIPv4(const std::wstring& host)
    {
        int parts = 0;
        size_t position = 0;
        while (position <= host.size()) {
            size_t end = host.find(L'.', position);
            if (end == std::wstring::npos) end = host.size();
            if (end == position || end - position > 3) return false;
            int value = 0;
            for (size_t i = position; i < end; ++i) {
                if (!std::iswdigit(host[i])) return false;
                value = value * 10 + (host[i] - L'0');
            }
            if (value > 255 || (parts == 0 && value != 127)) return false;
            ++parts;
            position = end + 1;
        }
        return parts == 4;
    }

    bool IsLoopbackHost(const std::wstring& host)
    {
        return EqualsIgnoreCase(host, L"localhost") || IsLoopbackIPv4(host);
    }
}

bool EndpointUrl::Parse(const std::wstring& url, Parts& parts, std::wstring& error)
{
    URL_COMPONENTS components = {};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (url.empty() || !WinHttpCrackUrl(url.c_str(), 0, 0, &components) ||
        components.dwHostNameLength == 0) {
        error = L"Endpoint must be a valid http:// or https:// URL.";
        return false;
    }

    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    if (components.nScheme == INTERNET_SCHEME_HTTP) {
        if (!IsLoopbackHost(host)) {
            error = L"Endpoint must use https:// unless it is on this computer (localhost or 127.0.0.1), so your API key is not sent unencrypted.";
            return false;
        }
    } else if (components.nScheme != INTERNET_SCHEME_HTTPS) {
        error = L"Endpoint must be a valid http:// or https:// URL.";
        return false;
    }

    parts.host = host;
    parts.path.assign(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength > 0) {
        parts.path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    }
    if (parts.path.empty()) parts.path = L"/";
    parts.port = components.nPort;
    parts.secure = components.nScheme == INTERNET_SCHEME_HTTPS;
    error.clear();
    return true;
}
