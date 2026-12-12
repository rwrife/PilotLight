#include "../PilotLight/ChatHistory.h"
#include <iostream>
#include <string>
#include <vector>

namespace {
    bool Check(bool condition, const char* message)
    {
        if (!condition) std::cerr << message << "\n";
        return condition;
    }

    bool WriteBytes(const std::wstring& path, const std::string& content)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        const bool ok = WriteFile(file, content.data(),
            static_cast<DWORD>(content.size()), &written, nullptr) &&
            written == content.size();
        return CloseHandle(file) && ok;
    }
}

int wmain()
{
    wchar_t temporaryDirectory[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, temporaryDirectory)) return 1;
    wchar_t temporaryFile[MAX_PATH] = {};
    if (!GetTempFileNameW(temporaryDirectory, L"PLH", 0, temporaryFile)) return 1;
    const std::wstring path = temporaryFile;

    bool passed = true;
    ChatHistory original;
    ChatMessage user(ChatMessage::Role::User,
        L"quote: \" slash: \\ braces: { nested } newline:\nUnicode: \u03a9");
    FileAttachment first;
    first.filename = L"source {one}.cpp";
    first.mimeType = L"text/x-c++";
    first.originalSize = 42;
    first.base64Data = "must not persist";
    first.textContent = L"must not persist either";
    user.attachments.push_back(first);

    ChatMessage assistant(ChatMessage::Role::Assistant, L"second message");
    FileAttachment second;
    second.filename = L"notes\"two.txt";
    second.mimeType = L"text/plain";
    second.originalSize = 17;
    assistant.attachments.push_back(second);
    original.AddMessage(user);
    original.AddMessage(assistant);

    passed &= Check(original.SaveToFile(path), "saving history failed");
    ChatHistory loaded;
    bool hasAttachments = false;
    passed &= Check(loaded.LoadFromFile(path, hasAttachments) ==
        ChatHistory::LoadResult::Loaded, "loading a valid history failed");
    passed &= Check(loaded.GetMessages().size() == 2,
        "history did not retain the exact message count");
    passed &= Check(loaded.GetMessages().size() == 2 &&
        loaded.GetMessages()[0].content == user.content &&
        loaded.GetMessages()[1].content == assistant.content,
        "escaped text or Unicode did not round-trip");
    passed &= Check(hasAttachments, "restored attachments were not reported");
    passed &= Check(loaded.GetMessages().size() == 2 &&
        loaded.GetMessages()[0].attachments.size() == 1 &&
        loaded.GetMessages()[1].attachments.size() == 1,
        "attachment metadata did not round-trip");
    passed &= Check(loaded.GetMessages().size() == 2 &&
        loaded.GetMessages()[0].attachments[0].filename == first.filename &&
        loaded.GetMessages()[0].attachments[0].originalSize == first.originalSize &&
        loaded.GetMessages()[0].attachments[0].base64Data.empty() &&
        loaded.GetMessages()[0].attachments[0].textContent.empty(),
        "attachment contents or paths were persisted");

    passed &= Check(WriteBytes(path, "[{\"role\":\"user\",\"content\":\"unfinished}]"),
        "writing malformed history fixture failed");
    const ChatHistory::LoadResult malformedResult =
        loaded.LoadFromFile(path, hasAttachments);
    passed &= Check(malformedResult == ChatHistory::LoadResult::Error,
        "malformed history was accepted");
    passed &= Check(loaded.GetMessages().size() == 2 &&
        loaded.GetMessages()[0].content == user.content,
        "malformed history replaced the in-memory conversation");
    passed &= Check(!loaded.SaveToFile(path),
        "malformed history was overwritten by a subsequent save");

    const std::wstring invalidSavePath = path + L"\\missing\\history.json";
    passed &= Check(!original.SaveToFile(invalidSavePath),
        "saving into a missing directory unexpectedly succeeded");
    passed &= Check(loaded.GetMessages().size() == 2,
        "failed save altered the loaded conversation");

    loaded.Clear();
    passed &= Check(loaded.SaveToFile(path),
        "explicitly clearing history did not allow replacing the saved file");

    DeleteFileW(path.c_str());
    return passed ? 0 : 1;
}
