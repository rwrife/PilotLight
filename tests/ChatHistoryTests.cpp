#include "../PilotLight/ChatHistory.h"
#include "../PilotLight/EndpointUrl.h"

#include "../PilotLight/FileContext.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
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

    std::string ReadBytes(const std::wstring& path)
    {
        std::ifstream file(std::filesystem::path(path), std::ios::binary);
        return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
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
    user.attachments.push_back(second);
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
        loaded.GetMessages()[0].role == user.role &&
        loaded.GetMessages()[1].content == assistant.content &&
        loaded.GetMessages()[1].role == assistant.role,
        "message text or roles did not round-trip");
    passed &= Check(hasAttachments, "restored attachments were not reported");
    passed &= Check(loaded.GetMessages().size() == 2 &&
        loaded.GetMessages()[0].attachments.size() == 2 &&
        loaded.GetMessages()[0].attachments[1].filename == second.filename &&
        loaded.GetMessages()[0].attachments[1].mimeType == second.mimeType &&
        loaded.GetMessages()[0].attachments[1].originalSize == second.originalSize &&
        loaded.GetMessages()[1].attachments.empty(),
        "attachment metadata did not round-trip");
    passed &= Check(loaded.GetMessages().size() == 2 &&
        !loaded.GetMessages()[0].attachments.empty() &&
        loaded.GetMessages()[0].attachments[0].filename == first.filename &&
        loaded.GetMessages()[0].attachments[0].originalSize == first.originalSize &&
        loaded.GetMessages()[0].attachments[0].base64Data.empty() &&
        loaded.GetMessages()[0].attachments[0].textContent.empty(),
        "attachment contents were restored or metadata was lost");

    std::string corrupted = ReadBytes(path);
    passed &= Check(corrupted.find("must not persist") == std::string::npos,
        "attachment contents were written to disk");
    const size_t unicodeOffset = corrupted.find("\xce\xa9");
    passed &= Check(unicodeOffset != std::string::npos, "saved history is missing UTF-8 text");
    if (unicodeOffset != std::string::npos) {
        corrupted[unicodeOffset + 1] = ' ';
        passed &= Check(WriteBytes(path, corrupted), "writing invalid UTF-8 fixture failed");
        passed &= Check(loaded.LoadFromFile(path, hasAttachments) == ChatHistory::LoadResult::Error,
            "new history with invalid UTF-8 was accepted");
        passed &= Check(!loaded.SaveToFile(path) && ReadBytes(path) == corrupted,
            "invalid UTF-8 history was overwritten");
    }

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

    passed &= Check(WriteBytes(path, "[{\"role\":\"assistant\",\"content\":\"Legacy chat\"}]\r\n"),
        "writing legacy history fixture failed");
    passed &= Check(loaded.LoadFromFile(path, hasAttachments) == ChatHistory::LoadResult::Loaded &&
        !hasAttachments && loaded.GetMessages().size() == 1 &&
        loaded.GetMessages()[0].content == L"Legacy chat",
        "unmarked legacy history could not be loaded");

    EndpointUrl::Parts endpoint;
    std::wstring endpointError;
    passed &= Check(EndpointUrl::Parse(L"https://api.example.com:8443/v1/chat/completions?api-version=1", endpoint, endpointError) &&
        endpoint.secure && endpoint.host == L"api.example.com" && endpoint.port == 8443 &&
        endpoint.path == L"/v1/chat/completions?api-version=1",
        "https endpoint was not parsed with TLS, port, path, and query");
    passed &= Check(EndpointUrl::Parse(L"http://localhost:11434/v1/chat/completions", endpoint, endpointError) &&
        !endpoint.secure && endpoint.port == 11434,
        "local http endpoint was not allowed without TLS");
    passed &= Check(EndpointUrl::Parse(L"http://127.0.0.1:8080/v1", endpoint, endpointError) && !endpoint.secure,
        "loopback IPv4 http endpoint was rejected");
    passed &= Check(!EndpointUrl::Parse(L"http://api.example.com/v1", endpoint, endpointError) &&
        endpointError.find(L"https://") != std::wstring::npos,
        "remote http endpoint was allowed to send the API key unencrypted");
    passed &= Check(!EndpointUrl::Parse(L"http://127.0.0.1.example.com/v1", endpoint, endpointError),
        "hostname that only starts with a loopback address was treated as local");
    passed &= Check(!EndpointUrl::Parse(L"ftp://localhost/v1", endpoint, endpointError) &&
        !EndpointUrl::Parse(L"not a url", endpoint, endpointError),
        "invalid endpoint URL was accepted");

    ChatMessage withFiles(ChatMessage::Role::User, L"Summarize");
    FileAttachment selected;
    selected.filename = L"notes.txt";
    selected.textContent = L"selected text";
    selected.contentLoaded = true;
    FileAttachment emptySelected;
    emptySelected.filename = L"empty.md";
    emptySelected.contentLoaded = true;
    FileAttachment image;
    image.filename = L"photo.png";
    withFiles.attachments = { selected, emptySelected, image };
    const std::wstring sent = FileContext::BuildMessageContent(withFiles);
    passed &= Check(sent.find(L"[Selected attachment \"notes.txt\" begins]\nselected text\n[End selected attachment]") != std::wstring::npos,
        "selected text file contents were not sent");
    passed &= Check(sent.find(L"[Selected attachment \"empty.md\" begins]\n\n[End selected attachment]") != std::wstring::npos,
        "an empty selected text file was not sent as empty");
    passed &= Check(sent.find(L"\"photo.png\" was not included: only UTF-8 text") != std::wstring::npos,
        "unsupported attachment was not described as omitted");

    passed &= Check(original.SaveToFile(path) &&
        loaded.LoadFromFile(path, hasAttachments) == ChatHistory::LoadResult::Loaded,
        "reloading history with attachments failed");
    const std::wstring resent = FileContext::BuildMessageContent(loaded.GetMessages()[0]);
    passed &= Check(resent.find(L"was not included: its contents were not retained") != std::wstring::npos &&
        resent.find(L"must not persist") == std::wstring::npos &&
        resent.find(L"begins]") == std::wstring::npos,
        "restored attachment was sent as if its contents were available");

    DeleteFileW(path.c_str());
    return passed ? 0 : 1;
}
