// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 纯 C++ Base64 编解码（零 UE 依赖）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace wnb
{

inline std::string Base64Encode(const uint8_t* Data, size_t Length)
{
	static const char Table[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string Out;
	Out.reserve(((Length + 2) / 3) * 4);

	size_t i = 0;
	while (i + 2 < Length)
	{
		uint32_t V = (static_cast<uint32_t>(Data[i]) << 16) |
			(static_cast<uint32_t>(Data[i + 1]) << 8) |
			static_cast<uint32_t>(Data[i + 2]);
		Out += Table[(V >> 18) & 0x3F];
		Out += Table[(V >> 12) & 0x3F];
		Out += Table[(V >> 6) & 0x3F];
		Out += Table[V & 0x3F];
		i += 3;
	}

	const size_t Remain = Length - i;
	if (Remain == 1)
	{
		uint32_t V = static_cast<uint32_t>(Data[i]) << 16;
		Out += Table[(V >> 18) & 0x3F];
		Out += Table[(V >> 12) & 0x3F];
		Out += "==";
	}
	else if (Remain == 2)
	{
		uint32_t V = (static_cast<uint32_t>(Data[i]) << 16) |
			(static_cast<uint32_t>(Data[i + 1]) << 8);
		Out += Table[(V >> 18) & 0x3F];
		Out += Table[(V >> 12) & 0x3F];
		Out += Table[(V >> 6) & 0x3F];
		Out += '=';
	}
	return Out;
}

inline bool Base64Decode(const std::string& In, std::vector<uint8_t>& Out)
{
	Out.clear();

	auto ValueOf = [](char C) -> int
	{
		if (C >= 'A' && C <= 'Z') return C - 'A';
		if (C >= 'a' && C <= 'z') return C - 'a' + 26;
		if (C >= '0' && C <= '9') return C - '0' + 52;
		if (C == '+') return 62;
		if (C == '/') return 63;
		return -1;
	};

	uint32_t Accum = 0;
	int Bits = 0;
	for (char C : In)
	{
		if (C == '=' || C == '\r' || C == '\n' || C == ' ')
		{
			continue;
		}
		const int V = ValueOf(C);
		if (V < 0)
		{
			return false;
		}
		Accum = (Accum << 6) | static_cast<uint32_t>(V);
		Bits += 6;
		if (Bits >= 8)
		{
			Bits -= 8;
			Out.push_back(static_cast<uint8_t>((Accum >> Bits) & 0xFF));
		}
	}
	return true;
}

} // namespace wnb
