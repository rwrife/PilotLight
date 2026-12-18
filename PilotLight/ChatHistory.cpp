#include "ChatHistory.h"
#include <windows.h>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {
    constexpr char Utf8Bom[] = "\xef\xbb\xbf";
    constexpr size_t Utf8BomSize = sizeof(Utf8Bom) - 1;

    bool ConvertToUtf8(const std::wstring& text, std::string& utf8)
    {
        if (text.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) return false;
        utf8.assign(Utf8Bom, Utf8BomSize);
        if (text.empty()) return true;

        const int inputLength = static_cast<int>(text.size());
        const int byteCount = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            text.data(), inputLength, nullptr, 0, nullptr, nullptr);
        if (byteCount <= 0) return false;

        utf8.resize(Utf8BomSize + static_cast<size_t>(byteCount));
        return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
            inputLength, &utf8[Utf8BomSize], byteCount, nullptr, nullptr) == byteCount;
    }

    bool ConvertFromCodePage(const char* bytes, int byteCount, UINT codePage,
        DWORD flags, std::wstring& text)
    {
        if (byteCount == 0) {
            text.clear();
            return true;
        }
        const int charCount = MultiByteToWideChar(codePage, flags, bytes, byteCount,
            nullptr, 0);
        if (charCount <= 0) return false;

        text.resize(static_cast<size_t>(charCount));
        return MultiByteToWideChar(codePage, flags, bytes, byteCount, &text[0],
            charCount) == charCount;
    }

    bool ConvertFromUtf8(const std::vector<char>& bytes, std::wstring& text)
    {
        size_t start = 0;
        if (bytes.size() >= Utf8BomSize &&
            std::memcmp(bytes.data(), Utf8Bom, Utf8BomSize) == 0) {
            start = Utf8BomSize;
        } else if (bytes.size() >= 2 &&
            static_cast<unsigned char>(bytes[0]) == 0xff &&
            static_cast<unsigned char>(bytes[1]) == 0xfe) {
            const size_t contentSize = bytes.size() - 2;
            if (contentSize % 2 != 0 ||
                contentSize > static_cast<size_t>((std::numeric_limits<int>::max)())) {
                return false;
            }
            return ConvertFromCodePage(bytes.data() + 2, static_cast<int>(contentSize),
                1200, MB_ERR_INVALID_CHARS, text);
        }

        const size_t contentSize = bytes.size() - start;
        if (contentSize > static_cast<size_t>((std::numeric_limits<int>::max)())) return false;
        const char* content = bytes.empty() ? "" : bytes.data() + start;
        if (ConvertFromCodePage(content, static_cast<int>(contentSize),
                CP_UTF8, MB_ERR_INVALID_CHARS, text)) {
            return true;
        }

        // Only unmarked legacy files may fall back to the Windows code page.
        return start == 0 && ConvertFromCodePage(content,
            static_cast<int>(contentSize), CP_ACP, 0, text);
    }

    class HistoryArrayReader {
    public:
        explicit HistoryArrayReader(const std::wstring& json) : m_json(json), m_pos(0) {}

        bool Read(std::vector<ChatMessage>& messages)
        {
            SkipWhitespace();
            if (!Consume(L'[')) return false;
            SkipWhitespace();
            if (Consume(L']')) {
                SkipWhitespace();
                return m_pos == m_json.size();
            }

            while (true) {
                SkipWhitespace();
                const size_t objectStart = m_pos;
                if (!FindObjectEnd()) return false;

                ChatMessage message;
                if (!ChatMessage::TryFromJson(
                        m_json.substr(objectStart, m_pos - objectStart), message)) {
                    return false;
                }
                messages.push_back(message);

                SkipWhitespace();
                if (Consume(L']')) break;
                if (!Consume(L',')) return false;
                SkipWhitespace();
            }

            SkipWhitespace();
            return m_pos == m_json.size();
        }

    private:
        const std::wstring& m_json;
        size_t m_pos;

        void SkipWhitespace()
        {
            while (m_pos < m_json.size() &&
                (m_json[m_pos] == L' ' || m_json[m_pos] == L'\t' ||
                 m_json[m_pos] == L'\r' || m_json[m_pos] == L'\n')) {
                ++m_pos;
            }
        }

        bool Consume(wchar_t expected)
        {
            if (m_pos >= m_json.size() || m_json[m_pos] != expected) return false;
            ++m_pos;
            return true;
        }

        bool FindObjectEnd()
        {
            if (!Consume(L'{')) return false;
            size_t depth = 1;
            bool inString = false;
            bool escaped = false;
            while (m_pos < m_json.size()) {
                const wchar_t c = m_json[m_pos++];
                if (inString) {
                    if (escaped) {
                        escaped = false;
                    } else if (c == L'\\') {
                        escaped = true;
                    } else if (c == L'"') {
                        inString = false;
                    }
                    continue;
                }
                if (c == L'"') {
                    inString = true;
                } else if (c == L'{') {
                    ++depth;
                } else if (c == L'}' && --depth == 0) {
                    return true;
                }
            }
            return false;
        }
    };
}

ChatHistory::ChatHistory()
    : m_preserveUnreadableFile(false)
{
}

ChatHistory::~ChatHistory()
{
}

void ChatHistory::AddMessage(const ChatMessage& msg)
{
    m_messages.push_back(msg);
}

const std::vector<ChatMessage>& ChatHistory::GetMessages() const
{
    return m_messages;
}

void ChatHistory::Clear()
{
    m_messages.clear();
    m_preserveUnreadableFile = false;
}

bool ChatHistory::SaveToFile(const std::wstring& path)
{
    if (m_preserveUnreadableFile) return false;

    std::wstring json = L"[\n";
    for (size_t i = 0; i < m_messages.size(); ++i) {
        if (i > 0) json += L",\n";
        json += L"  " + m_messages[i].ToJson();
    }
    json += L"\n]\n";

    std::string utf8;
    if (!ConvertToUtf8(json, utf8)) return false;

    const std::wstring temporaryPath = path + L".tmp";
    HANDLE file = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    bool written = true;
    size_t offset = 0;
    while (offset < utf8.size()) {
        const size_t remaining = utf8.size() - offset;
        const DWORD chunkSize = remaining > MAXDWORD ? MAXDWORD : static_cast<DWORD>(remaining);
        DWORD bytesWritten = 0;
        if (!WriteFile(file, utf8.data() + offset, chunkSize, &bytesWritten, nullptr) ||
            bytesWritten != chunkSize) {
            written = false;
            break;
        }
        offset += bytesWritten;
    }
    if (!FlushFileBuffers(file)) written = false;
    if (!CloseHandle(file)) written = false;

    if (!written || !MoveFileExW(temporaryPath.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporaryPath.c_str());
        return false;
    }
    return true;
}

ChatHistory::LoadResult ChatHistory::LoadFromFile(
    const std::wstring& path, bool& hasAttachments)
{
    hasAttachments = false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            m_preserveUnreadableFile = false;
            return LoadResult::NotFound;
        }
        m_preserveUnreadableFile = true;
        return LoadResult::Error;
    }

    LARGE_INTEGER fileSize = {};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart < 0 ||
        static_cast<unsigned long long>(fileSize.QuadPart) >
            static_cast<unsigned long long>((std::numeric_limits<int>::max)())) {
        CloseHandle(file);
        m_preserveUnreadableFile = true;
        return LoadResult::Error;
    }

    std::vector<char> bytes(static_cast<size_t>(fileSize.QuadPart));
    size_t offset = 0;
    bool read = true;
    while (offset < bytes.size()) {
        const size_t remaining = bytes.size() - offset;
        const DWORD chunkSize = remaining > MAXDWORD ? MAXDWORD : static_cast<DWORD>(remaining);
        DWORD bytesRead = 0;
        if (!ReadFile(file, &bytes[offset], chunkSize, &bytesRead, nullptr) ||
            bytesRead != chunkSize) {
            read = false;
            break;
        }
        offset += bytesRead;
    }
    if (!CloseHandle(file)) read = false;
    if (!read) {
        m_preserveUnreadableFile = true;
        return LoadResult::Error;
    }

    std::wstring json;
    if (!ConvertFromUtf8(bytes, json)) {
        m_preserveUnreadableFile = true;
        return LoadResult::Error;
    }

    std::vector<ChatMessage> loadedMessages;
    HistoryArrayReader reader(json);
    if (!reader.Read(loadedMessages)) {
        m_preserveUnreadableFile = true;
        return LoadResult::Error;
    }

    for (const ChatMessage& message : loadedMessages) {
        if (!message.attachments.empty()) {
            hasAttachments = true;
            break;
        }
    }
    m_messages.swap(loadedMessages);
    m_preserveUnreadableFile = false;
    return LoadResult::Loaded;
}
