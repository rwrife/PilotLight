#pragma once
#include "ChatMessage.h"
#include <string>

namespace FileContext {
    std::wstring BuildMessageContent(const ChatMessage& message);
}
