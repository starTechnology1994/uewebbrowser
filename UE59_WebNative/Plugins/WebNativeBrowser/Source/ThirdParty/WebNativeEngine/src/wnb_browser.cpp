// Copyright (c) 2026 StarTechnology. All rights reserved.

#include "wnb_browser.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace wnb
{

std::string NormalizeURL(const std::string& URL)
{
	if (URL.empty() || URL.find("://") != std::string::npos)
	{
		return URL;
	}
	// Detect local file paths:
	//   Linux:   /home/user/file.html
	//   Windows: C:\path\to\file.html or \\server\share\file.html
	if (URL[0] == '/' || URL[0] == '\\' ||
		(URL.size() >= 2 && std::isalpha(static_cast<unsigned char>(URL[0])) && URL[1] == ':'))
	{
		std::string FilePath = URL;
		for (char& Ch : FilePath)
		{
			if (Ch == '\\')
			{
				Ch = '/';
			}
		}
		return "file:///" + FilePath;
	}
	// Detect host:port patterns (e.g. 127.0.0.1:8080, localhost:3000)
	// CEF treats these as search queries without a scheme, so prepend http://
	// Match: digits/dots/word-chars followed by colon and digits
	const size_t ColonPos = URL.find(':');
	if (ColonPos != std::string::npos && ColonPos > 0)
	{
		const std::string HostPart = URL.substr(0, ColonPos);
		const std::string PortPart = URL.substr(ColonPos + 1);
		// Host must be alphanumeric, dots, or hyphens (IP or hostname)
		// Port must be all digits
		bool bValidHost = true;
		for (const unsigned char Ch : HostPart)
		{
			if (!std::isalnum(Ch) && Ch != '.' && Ch != '-')
			{
				bValidHost = false;
				break;
			}
		}
		bool bValidPort = !PortPart.empty();
		for (const unsigned char Ch : PortPart)
		{
			if (!std::isdigit(Ch))
			{
				bValidPort = false;
				break;
			}
		}
		if (bValidHost && bValidPort)
		{
			return "http://" + URL;
		}
	}
	return URL;
}

size_t JsonQuotedSize(const std::string& Value)
{
	size_t Size = 2;
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\':
		case '"':
		case '\b':
		case '\f':
		case '\n':
		case '\r':
		case '\t':
			Size += 2;
			break;
		default:
			Size += Character < 0x20 ? 6 : 1;
			break;
		}
	}
	return Size;
}

void JsonQuoteAppend(std::string& Out, const std::string& Value)
{
	static constexpr char Hex[] = "0123456789abcdef";
	Out.push_back('"');
	for (const unsigned char Character : Value)
	{
		switch (Character)
		{
		case '\\': Out += "\\\\"; break;
		case '"': Out += "\\\""; break;
		case '\b': Out += "\\b"; break;
		case '\f': Out += "\\f"; break;
		case '\n': Out += "\\n"; break;
		case '\r': Out += "\\r"; break;
		case '\t': Out += "\\t"; break;
		default:
			if (Character < 0x20)
			{
				Out += "\\u00";
				Out.push_back(Hex[(Character >> 4) & 0x0f]);
				Out.push_back(Hex[Character & 0x0f]);
			}
			else
			{
				Out.push_back(static_cast<char>(Character));
			}
			break;
		}
	}
	Out.push_back('"');
}

std::string MakeDispatchScriptLocal(const std::string& FunctionName, const std::string& MessageBody)
{
	auto JsonEscape = [](const std::string& S, std::string& Out)
	{
		Out += '"';
		for (const char c : S)
		{
			switch (c)
			{
			case '"': Out += "\\\""; break;
			case '\\': Out += "\\\\"; break;
			case '\n': Out += "\\n"; break;
			case '\r': Out += "\\r"; break;
			case '\t': Out += "\\t"; break;
			default:
				if (static_cast<unsigned char>(c) < 0x20)
				{
					char Buf[8];
					snprintf(Buf, sizeof(Buf), "\\u%04x", c);
					Out += Buf;
				}
				else { Out += c; }
				break;
			}
		}
		Out += '"';
	};

	std::string Script;
	Script.reserve(FunctionName.size() + MessageBody.size() + 512);
	Script += "(() => { const payload = { functionName: ";
	JsonEscape(FunctionName, Script);
	Script += ", messageBody: ";
	JsonEscape(MessageBody, Script);
	Script += " }; if (window.WebNative && typeof window.WebNative.__receive === 'function') {";
	Script += " window.WebNative.__receive(payload); return; } })();";
	return Script;
}

bool BuildLinuxBatchScriptChunks(
	const std::vector<std::pair<std::string, std::string>>& Messages,
	std::vector<std::string>& OutChunks)
{
	OutChunks.clear();
	if (Messages.empty())
	{
		return true;
	}

	const size_t MessageCount = Messages.size();
	const size_t NumChunks =
		(MessageCount + kLinuxUEToJSBatchChunkSize - 1) / kLinuxUEToJSBatchChunkSize;
	OutChunks.reserve(NumChunks);

	for (size_t ChunkIndex = 0; ChunkIndex < NumChunks; ++ChunkIndex)
	{
		const size_t Start = ChunkIndex * kLinuxUEToJSBatchChunkSize;
		const size_t End = (std::min)(Start + kLinuxUEToJSBatchChunkSize, MessageCount);

		std::vector<std::pair<std::string, std::string>> Utf8Messages;
		Utf8Messages.reserve(End - Start);
		size_t JsonEstimate = 2;

		for (size_t Index = Start; Index < End; ++Index)
		{
			const auto& Message = Messages[Index];
			std::string NameUtf8 = Message.first;
			std::string BodyUtf8 = Message.second;

			const size_t EntrySize =
				JsonQuotedSize(NameUtf8) + JsonQuotedSize(BodyUtf8) + 3;
			if (JsonEstimate > kLinuxMaxBatchScriptBytes
				|| EntrySize > kLinuxMaxBatchScriptBytes - JsonEstimate)
			{
				OutChunks.clear();
				return false;
			}

			JsonEstimate += EntrySize;
			Utf8Messages.emplace_back(std::move(NameUtf8), std::move(BodyUtf8));
		}

		std::string Json;
		Json.reserve(JsonEstimate);
		Json.push_back('[');
		for (size_t Index = 0; Index < Utf8Messages.size(); ++Index)
		{
			if (Index > 0)
			{
				Json.push_back(',');
			}
			Json.push_back('[');
			JsonQuoteAppend(Json, Utf8Messages[Index].first);
			Json.push_back(',');
			JsonQuoteAppend(Json, Utf8Messages[Index].second);
			Json.push_back(']');
		}
		Json.push_back(']');

		std::string Script;
		Script.reserve(Json.size() * 2 + 80);
		Script += "window.WebNative&&window.WebNative.__receiveBatch(JSON.parse('";
		for (const char Character : Json)
		{
			if (Character == '\\')
			{
				Script += "\\\\";
			}
			else if (Character == '\'')
			{
				Script += "\\'";
			}
			else
			{
				Script.push_back(Character);
			}
		}
		Script += "'))";

		if (Script.size() > kLinuxMaxBatchScriptBytes)
		{
			OutChunks.clear();
			return false;
		}
		OutChunks.emplace_back(std::move(Script));
	}

	return true;
}

} // namespace wnb
