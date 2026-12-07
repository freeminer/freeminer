/*
Copyright (C) 2026 proller <proler@gmail.com>
*/

#include "client.h"
#include "chatmessage.h"
#include "util/numeric.h"

#include "config.h"
#if USE_CLIENT_MCP

static const char *mcpChatMessageTypeName(ChatMessageType type)
{
	switch (type) {
	case CHATMESSAGE_TYPE_RAW:
		return "raw";
	case CHATMESSAGE_TYPE_NORMAL:
		return "player";
	case CHATMESSAGE_TYPE_ANNOUNCE:
		return "announce";
	case CHATMESSAGE_TYPE_SYSTEM:
		return "system";
	default:
		return "unknown";
	}
}

void Client::recordMCPChatMessage(const ChatMessage &message)
{
	Json::Value item;
	item["id"] = Json::UInt64(m_mcp_chat_next_id++);
	item["type"] = mcpChatMessageTypeName(message.type);
	item["sender"] = wide_to_utf8(unescape_enriched(message.sender));
	item["text"] = wide_to_utf8(unescape_enriched(message.message));
	item["timestamp"] = Json::Int64(message.timestamp);
	if (!item["sender"].asString().empty())
		item["formatted"] =
				"<" + item["sender"].asString() + "> " + item["text"].asString();
	else
		item["formatted"] = item["text"];

	m_mcp_chat_history.push_back(std::move(item));
	while (m_mcp_chat_history.size() > 1000)
		m_mcp_chat_history.pop_front();
}

Json::Value Client::getMCPChatMessages(u64 after_id, u32 count) const
{
	count = rangelim<u32>(count, 1, 200);
	Json::Value result;
	Json::Value messages(Json::arrayValue);
	size_t start = 0;

	if (after_id == 0 && m_mcp_chat_history.size() > count) {
		start = m_mcp_chat_history.size() - count;
	} else if (after_id != 0) {
		while (start < m_mcp_chat_history.size() &&
				m_mcp_chat_history[start]["id"].asUInt64() <= after_id)
			start++;
	}

	size_t index = start;
	for (; index < m_mcp_chat_history.size() && messages.size() < count; index++)
		messages.append(m_mcp_chat_history[index]);

	result["success"] = true;
	result["messages"] = messages;
	result["returned"] = static_cast<Json::UInt>(messages.size());
	result["has_more"] = index < m_mcp_chat_history.size();
	result["oldest_id"] = m_mcp_chat_history.empty() ? Json::UInt64(0)
													 : m_mcp_chat_history.front()["id"];
	result["latest_id"] = m_mcp_chat_history.empty() ? Json::UInt64(0)
													 : m_mcp_chat_history.back()["id"];
	result["next_after_id"] = messages.empty() ? Json::UInt64(after_id)
											   : messages[messages.size() - 1]["id"];
	return result;
}

#endif
