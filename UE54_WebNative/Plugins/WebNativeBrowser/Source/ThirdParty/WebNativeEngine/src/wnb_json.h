// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 最小 JSON 解析器（零 UE 依赖）。仅支持 license 文件所需结构：
// 对象 / 字符串 / 数组 / 数字 / 布尔 / null。

#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace wnb
{

namespace detail
{

class MiniJson
{
public:
	struct Value
	{
		enum class Type : int
		{
			Null,
			String,
			Object,
			Array,
			Number,
			Bool
		};

		Type Kind = Type::Null;
		std::string Str;
		double Num = 0.0;
		bool BoolValue = false;
		std::vector<std::pair<std::string, Value>> Object;
		std::vector<Value> Array;

		const Value* Find(const std::string& Key) const
		{
			if (Kind != Type::Object)
			{
				return nullptr;
			}
			for (const auto& Pair : Object)
			{
				if (Pair.first == Key)
				{
					return &Pair.second;
				}
			}
			return nullptr;
		}
	};

	static bool Parse(const std::string& Text, Value& Out)
	{
		size_t Pos = 0;
		if (!ParseValue(Text, Pos, Out))
		{
			return false;
		}
		SkipSpace(Text, Pos);
		return Pos == Text.size();
	}

private:
	static void SkipSpace(const std::string& S, size_t& Pos)
	{
		while (Pos < S.size() &&
			(S[Pos] == ' ' || S[Pos] == '\t' || S[Pos] == '\r' || S[Pos] == '\n'))
		{
			++Pos;
		}
	}

	static bool ParseValue(const std::string& S, size_t& Pos, Value& Out)
	{
		SkipSpace(S, Pos);
		if (Pos >= S.size())
		{
			return false;
		}

		switch (S[Pos])
		{
		case '{':
			return ParseObject(S, Pos, Out);
		case '[':
			return ParseArray(S, Pos, Out);
		case '"':
		{
			std::string Str;
			if (!ParseString(S, Pos, Str))
			{
				return false;
			}
			Out.Kind = Value::Type::String;
			Out.Str = std::move(Str);
			return true;
		}
		case 't':
			if (S.compare(Pos, 4, "true") == 0) { Pos += 4; Out.Kind = Value::Type::Bool; Out.BoolValue = true; return true; }
			return false;
		case 'f':
			if (S.compare(Pos, 5, "false") == 0) { Pos += 5; Out.Kind = Value::Type::Bool; Out.BoolValue = false; return true; }
			return false;
		case 'n':
			if (S.compare(Pos, 4, "null") == 0) { Pos += 4; Out.Kind = Value::Type::Null; return true; }
			return false;
		default:
			if (S[Pos] == '-' || (S[Pos] >= '0' && S[Pos] <= '9'))
			{
				return ParseNumber(S, Pos, Out);
			}
			return false;
		}
	}

	static bool ParseString(const std::string& S, size_t& Pos, std::string& Out)
	{
		// S[Pos] == '"'
		++Pos;
		Out.clear();
		while (Pos < S.size())
		{
			const char C = S[Pos];
			if (C == '"')
			{
				++Pos;
				return true;
			}
			if (C == '\\')
			{
				if (Pos + 1 >= S.size())
				{
					return false;
				}
				const char Esc = S[Pos + 1];
				switch (Esc)
				{
				case '"': Out += '"'; Pos += 2; break;
				case '\\': Out += '\\'; Pos += 2; break;
				case '/': Out += '/'; Pos += 2; break;
				case 'b': Out += '\b'; Pos += 2; break;
				case 'f': Out += '\f'; Pos += 2; break;
				case 'n': Out += '\n'; Pos += 2; break;
				case 'r': Out += '\r'; Pos += 2; break;
				case 't': Out += '\t'; Pos += 2; break;
				case 'u':
				{
					if (Pos + 6 > S.size())
					{
						return false;
					}
					uint32_t Code = 0;
					for (int i = 0; i < 4; ++i)
					{
						const char H = S[Pos + 2 + i];
						Code <<= 4;
						if (H >= '0' && H <= '9') Code |= static_cast<uint32_t>(H - '0');
						else if (H >= 'a' && H <= 'f') Code |= static_cast<uint32_t>(H - 'a' + 10);
						else if (H >= 'A' && H <= 'F') Code |= static_cast<uint32_t>(H - 'A' + 10);
						else return false;
					}
					Pos += 6;
					// 仅处理 BMP 字符（ASCII 常见场景）
					if (Code <= 0x7F)
					{
						Out += static_cast<char>(Code);
					}
					else
					{
						Out += "?";
					}
					break;
				}
				default:
					return false;
				}
			}
			else
			{
				Out += C;
				++Pos;
			}
		}
		return false;
	}

	static bool ParseNumber(const std::string& S, size_t& Pos, Value& Out)
	{
		const size_t Start = Pos;
		if (Pos < S.size() && S[Pos] == '-')
		{
			++Pos;
		}
		while (Pos < S.size() && std::isdigit(static_cast<unsigned char>(S[Pos])))
		{
			++Pos;
		}
		if (Pos < S.size() && S[Pos] == '.')
		{
			++Pos;
			while (Pos < S.size() && std::isdigit(static_cast<unsigned char>(S[Pos])))
			{
				++Pos;
			}
		}
		if (Pos < S.size() && (S[Pos] == 'e' || S[Pos] == 'E'))
		{
			++Pos;
			if (Pos < S.size() && (S[Pos] == '+' || S[Pos] == '-'))
			{
				++Pos;
			}
			while (Pos < S.size() && std::isdigit(static_cast<unsigned char>(S[Pos])))
			{
				++Pos;
			}
		}
		if (Pos == Start)
		{
			return false;
		}
		Out.Kind = Value::Type::Number;
		Out.Num = std::stod(S.substr(Start, Pos - Start));
		return true;
	}

	static bool ParseObject(const std::string& S, size_t& Pos, Value& Out)
	{
		++Pos; // '{'
		Out.Kind = Value::Type::Object;
		SkipSpace(S, Pos);
		if (Pos < S.size() && S[Pos] == '}')
		{
			++Pos;
			return true;
		}
		while (true)
		{
			SkipSpace(S, Pos);
			if (Pos >= S.size() || S[Pos] != '"')
			{
				return false;
			}
			std::string Key;
			if (!ParseString(S, Pos, Key))
			{
				return false;
			}
			SkipSpace(S, Pos);
			if (Pos >= S.size() || S[Pos] != ':')
			{
				return false;
			}
			++Pos;
			Value V;
			if (!ParseValue(S, Pos, V))
			{
				return false;
			}
			Out.Object.emplace_back(std::move(Key), std::move(V));
			SkipSpace(S, Pos);
			if (Pos >= S.size())
			{
				return false;
			}
			if (S[Pos] == ',')
			{
				++Pos;
				continue;
			}
			if (S[Pos] == '}')
			{
				++Pos;
				return true;
			}
			return false;
		}
	}

	static bool ParseArray(const std::string& S, size_t& Pos, Value& Out)
	{
		++Pos; // '['
		Out.Kind = Value::Type::Array;
		SkipSpace(S, Pos);
		if (Pos < S.size() && S[Pos] == ']')
		{
			++Pos;
			return true;
		}
		while (true)
		{
			Value V;
			if (!ParseValue(S, Pos, V))
			{
				return false;
			}
			Out.Array.push_back(std::move(V));
			SkipSpace(S, Pos);
			if (Pos >= S.size())
			{
				return false;
			}
			if (S[Pos] == ',')
			{
				++Pos;
				continue;
			}
			if (S[Pos] == ']')
			{
				++Pos;
				return true;
			}
			return false;
		}
	}
};

} // namespace detail

} // namespace wnb
