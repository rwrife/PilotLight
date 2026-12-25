#include "FileContext.h"
#include "FileUtils.h"

namespace {
    void AppendQuotedFileName(std::wstring& output, const std::wstring& filename)
    {
        for (wchar_t character : filename) {
            switch (character) {
                case L'\\':
                case L'"':
                    output += L'\\';
                    output += character;
                    break;
                case L'\n':
                    output += L"\\n";
                    break;
                case L'\r':
                    output += L"\\r";
                    break;
                case L'\t':
                    output += L"\\t";
                    break;
                default:
                    output += character < 32 ? L' ' : character;
                    break;
            }
        }
    }
}

std::wstring FileContext::BuildMessageContent(const ChatMessage& message)
{
    std::wstring content = message.content;
    for (const auto& attachment : message.attachments) {
        content += L"\n\n[Selected attachment \"";
        AppendQuotedFileName(content, attachment.filename);
        content += L"\"";

        if (!FileUtils::IsTextFile(attachment.filename)) {
            content += L" was not included: only UTF-8 text and source-code files are sent.]";
            continue;
        }

        // Saved conversations keep attachment names only, so restored files have no contents.
        if (!attachment.contentLoaded) {
            content += L" was not included: its contents were not retained with the saved conversation, so the user must reattach it.]";
            continue;
        }

        content += L" begins]\n";
        content += attachment.textContent;
        content += L"\n[End selected attachment]";
    }
    return content;
}
