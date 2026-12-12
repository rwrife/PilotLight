#pragma once
#include "ChatMessage.h"
#include <vector>
#include <string>

// Chat history container with persistence
class ChatHistory {
public:
    enum class LoadResult { Loaded, NotFound, Error };

    ChatHistory();
    ~ChatHistory();

    void AddMessage(const ChatMessage& msg);
    const std::vector<ChatMessage>& GetMessages() const;
    void Clear();
    
    bool SaveToFile(const std::wstring& path);
    LoadResult LoadFromFile(const std::wstring& path, bool& hasAttachments);

private:
    std::vector<ChatMessage> m_messages;
    bool m_preserveUnreadableFile;
};