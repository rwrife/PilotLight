#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>

namespace EndpointUrl {
    struct Parts {
        std::wstring host;
        std::wstring path;
        INTERNET_PORT port = 0;
        bool secure = true;
    };

    // Accepts https:// URLs, and http:// only for loopback hosts so API keys are never sent in cleartext over a network.
    bool Parse(const std::wstring& url, Parts& parts, std::wstring& error);
}
