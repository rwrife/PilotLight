#include "SettingsStore.h"
#include "FileUtils.h"
#include <windows.h>
#include <wincrypt.h>
#include <fstream>
#include <cwctype>
#include <locale>
#include <vector>

namespace {
    const wchar_t* ApiKeyFileName = L"api_key.dat";

    bool StringEqualsIgnoreCase(const std::wstring& a, const std::wstring& b)
    {
        if (a.length() != b.length()) {
            return false;
        }
        std::wstring aLower = a;
        std::wstring bLower = b;
        for (wchar_t& ch : aLower) ch = std::towlower(ch);
        for (wchar_t& ch : bLower) ch = std::towlower(ch);
        return aLower == bLower;
    }

    void ClearSensitiveString(std::wstring& value)
    {
        if (!value.empty()) {
            SecureZeroMemory(&value[0], value.size() * sizeof(wchar_t));
            value.clear();
        }
    }

    bool WriteProtectedApiKey(const std::wstring& path, const std::wstring& apiKey)
    {
        if (apiKey.empty()) {
            if (DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
                return true;
            }
            return false;
        }

        if (apiKey.size() > MAXDWORD / sizeof(wchar_t)) {
            return false;
        }

        DATA_BLOB input = {};
        input.cbData = static_cast<DWORD>(apiKey.size() * sizeof(wchar_t));
        input.pbData = reinterpret_cast<BYTE*>(const_cast<wchar_t*>(apiKey.data()));

        DATA_BLOB protectedData = {};
        if (!CryptProtectData(&input, L"PilotLight API key", nullptr, nullptr, nullptr,
                CRYPTPROTECT_UI_FORBIDDEN, &protectedData)) {
            return false;
        }

        const std::wstring temporaryPath = path + L".tmp";
        HANDLE file = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        bool written = false;
        if (file != INVALID_HANDLE_VALUE) {
            DWORD bytesWritten = 0;
            written = WriteFile(file, protectedData.pbData, protectedData.cbData,
                &bytesWritten, nullptr) && bytesWritten == protectedData.cbData &&
                FlushFileBuffers(file);
            if (!CloseHandle(file)) {
                written = false;
            }
        }

        const bool replaced = written &&
            MoveFileExW(temporaryPath.c_str(), path.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!replaced) {
            DeleteFileW(temporaryPath.c_str());
        }

        SecureZeroMemory(protectedData.pbData, protectedData.cbData);
        LocalFree(protectedData.pbData);
        return replaced;
    }

    bool ReadProtectedApiKey(const std::wstring& path, std::wstring& apiKey)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }

        LARGE_INTEGER fileSize = {};
        const bool validSize = GetFileSizeEx(file, &fileSize) &&
            fileSize.QuadPart > 0 && fileSize.QuadPart <= 64 * 1024;
        std::vector<BYTE> protectedBytes;
        if (validSize) {
            protectedBytes.resize(static_cast<size_t>(fileSize.QuadPart));
        }

        DWORD bytesRead = 0;
        const bool read = validSize && ReadFile(file, protectedBytes.data(),
            static_cast<DWORD>(protectedBytes.size()), &bytesRead, nullptr) &&
            bytesRead == static_cast<DWORD>(protectedBytes.size());
        CloseHandle(file);
        if (!read) {
            return false;
        }

        DATA_BLOB input = {};
        input.cbData = static_cast<DWORD>(protectedBytes.size());
        input.pbData = protectedBytes.data();
        DATA_BLOB unprotectedData = {};
        if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                CRYPTPROTECT_UI_FORBIDDEN, &unprotectedData)) {
            return false;
        }

        const bool validData = unprotectedData.cbData > 0 &&
            unprotectedData.cbData % sizeof(wchar_t) == 0;
        if (validData) {
            apiKey.assign(reinterpret_cast<const wchar_t*>(unprotectedData.pbData),
                unprotectedData.cbData / sizeof(wchar_t));
        }
        SecureZeroMemory(unprotectedData.pbData, unprotectedData.cbData);
        LocalFree(unprotectedData.pbData);
        return validData;
    }
}

SettingsStore::Settings SettingsStore::s_settings;
bool SettingsStore::s_loaded = false;

const SettingsStore::Settings& SettingsStore::Get()
{
    EnsureLoaded();
    return s_settings;
}

void SettingsStore::SetApiKey(const std::wstring& apiKey)
{
    EnsureLoaded();
    s_settings.apiKey = apiKey;
}

void SettingsStore::SetEndpoint(const std::wstring& endpoint)
{
    EnsureLoaded();
    s_settings.endpoint = endpoint;
}

void SettingsStore::SetStubModeEnabled(bool enabled)
{
    EnsureLoaded();
    s_settings.stubModeEnabled = enabled;
}

bool SettingsStore::IsStubModeEnabled()
{
    EnsureLoaded();
    return s_settings.stubModeEnabled;
}

bool SettingsStore::Save(std::wstring* errorMessage)
{
    EnsureLoaded();
    if (errorMessage) {
        errorMessage->clear();
    }

    std::wstring appData = FileUtils::GetAppDataPath();
    if (appData.empty()) {
        if (errorMessage) *errorMessage = L"Could not locate the user settings folder.";
        return false;
    }

    if (!FileUtils::EnsureDirectoryExists(appData)) {
        if (errorMessage) *errorMessage = L"Could not create the user settings folder.";
        return false;
    }

    const std::wstring apiKeyPath = appData + L"\\" + ApiKeyFileName;
    if (!WriteProtectedApiKey(apiKeyPath, s_settings.apiKey)) {
        if (errorMessage) *errorMessage = L"Could not securely save the API key for this Windows account.";
        return false;
    }

    std::wstring path = appData + L"\\settings.ini";
    const std::wstring temporaryPath = path + L".tmp";

    std::wofstream file(temporaryPath, std::ios::out | std::ios::trunc);
    if (!file.is_open()) {
        if (errorMessage) *errorMessage = L"Could not write the settings file.";
        return false;
    }

    file.imbue(std::locale::classic());
    file << L"endpoint=" << s_settings.endpoint << L"\n";
    file << L"stubMode=" << (s_settings.stubModeEnabled ? 1 : 0) << L"\n";
    file.flush();
    const bool saved = file.good();
    file.close();

    if (!saved || !MoveFileExW(temporaryPath.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporaryPath.c_str());
        if (errorMessage) *errorMessage = L"Could not replace the settings file.";
        return false;
    }
    return true;
}

void SettingsStore::EnsureLoaded()
{
    if (s_loaded) {
        return;
    }
    s_loaded = true;

    std::wstring appData = FileUtils::GetAppDataPath();
    if (appData.empty()) {
        return;
    }

    std::wstring path = appData + L"\\settings.ini";
    std::wifstream file(path);
    std::wstring legacyApiKey;
    std::wstring line;
    if (file.is_open()) {
        while (std::getline(file, line)) {
            size_t lineStart = 0;
            size_t lineEnd = line.size();
            while (lineStart < lineEnd && std::iswspace(line[lineStart])) {
                ++lineStart;
            }
            while (lineEnd > lineStart && std::iswspace(line[lineEnd - 1])) {
                --lineEnd;
            }

            if (lineStart < lineEnd && line[lineStart] != L'#' && line[lineStart] != L';') {
                size_t separator = line.find(L'=', lineStart);
                if (separator != std::wstring::npos && separator < lineEnd) {
                    size_t keyStart = lineStart;
                    size_t keyEnd = separator;
                    while (keyStart < keyEnd && std::iswspace(line[keyStart])) {
                        ++keyStart;
                    }
                    while (keyEnd > keyStart && std::iswspace(line[keyEnd - 1])) {
                        --keyEnd;
                    }

                    size_t valueStart = separator + 1;
                    size_t valueEnd = lineEnd;
                    while (valueStart < valueEnd && std::iswspace(line[valueStart])) {
                        ++valueStart;
                    }
                    while (valueEnd > valueStart && std::iswspace(line[valueEnd - 1])) {
                        --valueEnd;
                    }

                    std::wstring key(line.data() + keyStart, keyEnd - keyStart);
                    std::wstring value(line.data() + valueStart, valueEnd - valueStart);
                    if (key == L"endpoint") {
                        s_settings.endpoint = value;
                    } else if (key == L"apiKey") {
                        ClearSensitiveString(legacyApiKey);
                        legacyApiKey = value;
                    } else if (key == L"stubMode") {
                        s_settings.stubModeEnabled = (value == L"1" || StringEqualsIgnoreCase(value, L"true"));
                    }
                    ClearSensitiveString(value);
                }
            }
            ClearSensitiveString(line);
        }
        file.close();
    }

    std::wstring apiKeyPath = appData + L"\\" + ApiKeyFileName;
    const DWORD attributes = GetFileAttributesW(apiKeyPath.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        std::wstring decryptedApiKey;
        if (ReadProtectedApiKey(apiKeyPath, decryptedApiKey)) {
            s_settings.apiKey = decryptedApiKey;
            ClearSensitiveString(decryptedApiKey);
            if (!legacyApiKey.empty()) {
                ClearSensitiveString(legacyApiKey);
                std::wstring error;
                if (!Save(&error)) {
                    MessageBoxW(nullptr,
                        (L"PilotLight could not remove the legacy plaintext API key from settings.ini. " + error).c_str(),
                        L"PilotLight settings", MB_OK | MB_ICONWARNING);
                }
            }
            return;
        }
    }

    if (!legacyApiKey.empty()) {
        s_settings.apiKey = legacyApiKey;
        ClearSensitiveString(legacyApiKey);
        std::wstring error;
        if (!Save(&error)) {
            MessageBoxW(nullptr,
                (L"PilotLight could not migrate the plaintext API key to protected storage. " + error).c_str(),
                L"PilotLight settings", MB_OK | MB_ICONWARNING);
        }
    } else if (attributes != INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr,
            L"PilotLight could not read the protected API key for this Windows account. Enter it again in Settings.",
            L"PilotLight settings", MB_OK | MB_ICONWARNING);
    }
}

std::wstring SettingsStore::SettingsFilePath()
{
    std::wstring appData = FileUtils::GetAppDataPath();
    if (appData.empty()) {
        return L"";
    }
    return appData + L"\\settings.ini";
}
