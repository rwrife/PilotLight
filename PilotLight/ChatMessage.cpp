#include "ChatMessage.h"
#include <cwchar>
#include <sstream>
#include <limits>

std::wstring ChatMessage::RoleToString() const
{
    switch (role) {
        case Role::System: return L"system";
        case Role::User: return L"user";
        case Role::Assistant: return L"assistant";
        default: return L"user";
    }
}

ChatMessage::Role ChatMessage::StringToRole(const std::wstring& str)
{
    if (str == L"system") return Role::System;
    if (str == L"assistant") return Role::Assistant;
    return Role::User;
}

// Simple JSON escaping for strings
static std::wstring EscapeJson(const std::wstring& str)
{
    std::wstring result;
    result.reserve(str.length() + 10);

    static const wchar_t hex[] = L"0123456789abcdef";
    for (wchar_t c : str) {
        switch (c) {
            case L'\\': result += L"\\\\"; break;
            case L'"': result += L"\\\""; break;
            case L'\b': result += L"\\b"; break;
            case L'\f': result += L"\\f"; break;
            case L'\n': result += L"\\n"; break;
            case L'\r': result += L"\\r"; break;
            case L'\t': result += L"\\t"; break;
            default:
                if (c < 0x20) {
                    result += L"\\u00";
                    result += hex[(c >> 4) & 0x0f];
                    result += hex[c & 0x0f];
                } else {
                    result += c;
                }
                break;
        }
    }

    return result;
}

std::wstring ChatMessage::ToJson() const
{
    std::wostringstream oss;
    oss << L"{";
    oss << L"\"role\":\"" << RoleToString() << L"\",";
    oss << L"\"content\":\"" << EscapeJson(content) << L"\"";
    
    // Add attachments if present
    if (!attachments.empty()) {
        oss << L",\"attachments\":[";
        for (size_t i = 0; i < attachments.size(); ++i) {
            if (i > 0) oss << L",";
            oss << L"{";
            oss << L"\"filename\":\"" << EscapeJson(attachments[i].filename) << L"\",";
            oss << L"\"mimeType\":\"" << EscapeJson(attachments[i].mimeType) << L"\",";
            oss << L"\"size\":" << attachments[i].originalSize;
            oss << L"}";
        }
        oss << L"]";
    }
    
    oss << L"}";
    return oss.str();
}

namespace {
    class JsonReader {
    public:
        explicit JsonReader(const std::wstring& input) : m_input(input), m_pos(0) {}

        bool ReadMessage(ChatMessage& message)
        {
            SkipWhitespace();
            if (!Consume(L'{')) return false;

            ChatMessage parsed;
            bool hasRole = false;
            bool hasContent = false;
            SkipWhitespace();
            if (Consume(L'}')) return false;

            while (true) {
                std::wstring key;
                if (!ReadString(key)) return false;
                SkipWhitespace();
                if (!Consume(L':')) return false;
                SkipWhitespace();

                if (key == L"role") {
                    std::wstring role;
                    if (hasRole || !ReadString(role) ||
                        (role != L"system" && role != L"user" && role != L"assistant")) {
                        return false;
                    }
                    parsed.role = ChatMessage::StringToRole(role);
                    hasRole = true;
                } else if (key == L"content") {
                    if (hasContent || !ReadString(parsed.content)) return false;
                    hasContent = true;
                } else if (key == L"attachments") {
                    if (m_hasAttachments || !ReadAttachments(parsed.attachments)) return false;
                    m_hasAttachments = true;
                } else if (!SkipValue()) {
                    return false;
                }

                SkipWhitespace();
                if (Consume(L'}')) break;
                if (!Consume(L',')) return false;
                SkipWhitespace();
            }

            SkipWhitespace();
            if (m_pos != m_input.size() || !hasRole || !hasContent) return false;
            message = parsed;
            return true;
        }

    private:
        const std::wstring& m_input;
        size_t m_pos;
        bool m_hasAttachments = false;

        void SkipWhitespace()
        {
            while (m_pos < m_input.size() &&
                (m_input[m_pos] == L' ' || m_input[m_pos] == L'\t' ||
                 m_input[m_pos] == L'\r' || m_input[m_pos] == L'\n')) {
                ++m_pos;
            }
        }

        bool Consume(wchar_t expected)
        {
            if (m_pos >= m_input.size() || m_input[m_pos] != expected) return false;
            ++m_pos;
            return true;
        }

        static int HexValue(wchar_t c)
        {
            if (c >= L'0' && c <= L'9') return c - L'0';
            if (c >= L'a' && c <= L'f') return c - L'a' + 10;
            if (c >= L'A' && c <= L'F') return c - L'A' + 10;
            return -1;
        }

        bool ReadCodeUnit(unsigned int& value)
        {
            if (m_pos + 4 > m_input.size()) return false;
            value = 0;
            for (int i = 0; i < 4; ++i) {
                const int digit = HexValue(m_input[m_pos++]);
                if (digit < 0) return false;
                value = (value << 4) | static_cast<unsigned int>(digit);
            }
            return true;
        }

        bool ReadString(std::wstring& value)
        {
            if (!Consume(L'"')) return false;
            value.clear();
            while (m_pos < m_input.size()) {
                const wchar_t c = m_input[m_pos++];
                if (c == L'"') return true;
                if (c < 0x20) return false;
                if (c != L'\\') {
                    value += c;
                    continue;
                }

                if (m_pos >= m_input.size()) return false;
                switch (m_input[m_pos++]) {
                    case L'"': value += L'"'; break;
                    case L'\\': value += L'\\'; break;
                    case L'/': value += L'/'; break;
                    case L'b': value += L'\b'; break;
                    case L'f': value += L'\f'; break;
                    case L'n': value += L'\n'; break;
                    case L'r': value += L'\r'; break;
                    case L't': value += L'\t'; break;
                    case L'u': {
                        unsigned int codePoint = 0;
                        if (!ReadCodeUnit(codePoint)) return false;
                        if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
                            if (m_pos + 2 > m_input.size() ||
                                m_input[m_pos] != L'\\' || m_input[m_pos + 1] != L'u') {
                                return false;
                            }
                            m_pos += 2;
                            unsigned int lowSurrogate = 0;
                            if (!ReadCodeUnit(lowSurrogate) ||
                                lowSurrogate < 0xdc00 || lowSurrogate > 0xdfff) {
                                return false;
                            }
                            value += static_cast<wchar_t>(codePoint);
                            value += static_cast<wchar_t>(lowSurrogate);
                        } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
                            return false;
                        } else {
                            value += static_cast<wchar_t>(codePoint);
                        }
                        break;
                    }
                    default: return false;
                }
            }
            return false;
        }

        bool ReadUnsignedSize(size_t& value)
        {
            if (m_pos >= m_input.size() || m_input[m_pos] < L'0' || m_input[m_pos] > L'9') {
                return false;
            }
            value = 0;
            if (m_input[m_pos] == L'0') {
                ++m_pos;
                return m_pos >= m_input.size() ||
                    (m_input[m_pos] < L'0' || m_input[m_pos] > L'9');
            }
            while (m_pos < m_input.size() && m_input[m_pos] >= L'0' && m_input[m_pos] <= L'9') {
                const size_t digit = static_cast<size_t>(m_input[m_pos++] - L'0');
                if (value > ((std::numeric_limits<size_t>::max)() - digit) / 10) return false;
                value = value * 10 + digit;
            }
            return true;
        }

        bool ReadAttachments(std::vector<FileAttachment>& attachments)
        {
            if (!Consume(L'[')) return false;
            SkipWhitespace();
            if (Consume(L']')) return true;
            while (true) {
                FileAttachment attachment;
                if (!ReadAttachment(attachment)) return false;
                attachments.push_back(attachment);
                SkipWhitespace();
                if (Consume(L']')) return true;
                if (!Consume(L',')) return false;
                SkipWhitespace();
            }
        }

        bool ReadAttachment(FileAttachment& attachment)
        {
            if (!Consume(L'{')) return false;
            bool hasFilename = false;
            bool hasMimeType = false;
            bool hasSize = false;
            SkipWhitespace();
            if (Consume(L'}')) return false;
            while (true) {
                std::wstring key;
                if (!ReadString(key)) return false;
                SkipWhitespace();
                if (!Consume(L':')) return false;
                SkipWhitespace();
                if (key == L"filename") {
                    if (hasFilename || !ReadString(attachment.filename)) return false;
                    hasFilename = true;
                } else if (key == L"mimeType") {
                    if (hasMimeType || !ReadString(attachment.mimeType)) return false;
                    hasMimeType = true;
                } else if (key == L"size") {
                    if (hasSize || !ReadUnsignedSize(attachment.originalSize)) return false;
                    hasSize = true;
                } else if (!SkipValue()) {
                    return false;
                }

                SkipWhitespace();
                if (Consume(L'}')) break;
                if (!Consume(L',')) return false;
                SkipWhitespace();
            }
            return hasFilename && hasMimeType && hasSize;
        }

        bool SkipValue(unsigned depth = 0)
        {
            if (depth >= 64) return false;
            SkipWhitespace();
            if (m_pos >= m_input.size()) return false;
            if (m_input[m_pos] == L'"') {
                std::wstring ignored;
                return ReadString(ignored);
            }
            if (m_input[m_pos] == L'{') {
                ++m_pos;
                SkipWhitespace();
                if (Consume(L'}')) return true;
                while (true) {
                    std::wstring key;
                    if (!ReadString(key)) return false;
                    SkipWhitespace();
                    if (!Consume(L':') || !SkipValue(depth + 1)) return false;
                    SkipWhitespace();
                    if (Consume(L'}')) return true;
                    if (!Consume(L',')) return false;
                    SkipWhitespace();
                }
            }
            if (m_input[m_pos] == L'[') {
                ++m_pos;
                SkipWhitespace();
                if (Consume(L']')) return true;
                while (true) {
                    if (!SkipValue(depth + 1)) return false;
                    SkipWhitespace();
                    if (Consume(L']')) return true;
                    if (!Consume(L',')) return false;
                }
            }
            const wchar_t* literals[] = { L"true", L"false", L"null" };
            for (const wchar_t* literal : literals) {
                const size_t length = std::wcslen(literal);
                if (m_input.compare(m_pos, length, literal) == 0) {
                    m_pos += length;
                    return true;
                }
            }
            size_t numberEnd = m_pos;
            if (m_input[numberEnd] == L'-') ++numberEnd;
            if (numberEnd >= m_input.size()) return false;
            if (m_input[numberEnd] == L'0') {
                ++numberEnd;
            } else if (m_input[numberEnd] >= L'1' && m_input[numberEnd] <= L'9') {
                while (numberEnd < m_input.size() &&
                    m_input[numberEnd] >= L'0' && m_input[numberEnd] <= L'9') {
                    ++numberEnd;
                }
            } else {
                return false;
            }
            if (numberEnd < m_input.size() && m_input[numberEnd] == L'.') {
                ++numberEnd;
                const size_t fractionStart = numberEnd;
                while (numberEnd < m_input.size() &&
                    m_input[numberEnd] >= L'0' && m_input[numberEnd] <= L'9') {
                    ++numberEnd;
                }
                if (fractionStart == numberEnd) return false;
            }
            if (numberEnd < m_input.size() &&
                (m_input[numberEnd] == L'e' || m_input[numberEnd] == L'E')) {
                ++numberEnd;
                if (numberEnd < m_input.size() &&
                    (m_input[numberEnd] == L'+' || m_input[numberEnd] == L'-')) {
                    ++numberEnd;
                }
                const size_t exponentStart = numberEnd;
                while (numberEnd < m_input.size() &&
                    m_input[numberEnd] >= L'0' && m_input[numberEnd] <= L'9') {
                    ++numberEnd;
                }
                if (exponentStart == numberEnd) return false;
            }
            m_pos = numberEnd;
            return true;
        }
    };
}

bool ChatMessage::TryFromJson(const std::wstring& json, ChatMessage& message)
{
    JsonReader reader(json);
    return reader.ReadMessage(message);
}