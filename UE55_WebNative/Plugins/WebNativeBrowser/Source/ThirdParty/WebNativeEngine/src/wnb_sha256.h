// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 纯 C++ SHA256 实现（零 UE 依赖）。算法移植自 WebNativeBrowser 原 WNBSHA256.h。

#pragma once

#include <cstdint>
#include <cstring>

namespace wnb
{

class WNBSha256
{
public:
	static void HashBuffer(const uint8_t* Data, uint32_t Length, uint8_t OutHash[32])
	{
		WNBSha256 Context;
		Context.Update(Data, Length);
		Context.Final(OutHash);
	}

	WNBSha256() { Reset(); }

	void Reset()
	{
		State[0] = 0x6a09e667;
		State[1] = 0xbb67ae85;
		State[2] = 0x3c6ef372;
		State[3] = 0xa54ff53a;
		State[4] = 0x510e527f;
		State[5] = 0x9b05688c;
		State[6] = 0x1f83d9ab;
		State[7] = 0x5be0cd19;
		BitLen = 0;
		DataLen = 0;
	}

	void Update(const uint8_t* Data, uint32_t Length)
	{
		for (uint32_t i = 0; i < Length; i++)
		{
			Buffer[DataLen] = Data[i];
			DataLen++;
			if (DataLen == 64)
			{
				Transform(Buffer);
				BitLen += 512;
				DataLen = 0;
			}
		}
	}

	void Final(uint8_t OutHash[32])
	{
		uint32_t i = DataLen;

		if (DataLen < 56)
		{
			Buffer[i++] = 0x80;
			while (i < 56) { Buffer[i++] = 0x00; }
		}
		else
		{
			Buffer[i++] = 0x80;
			while (i < 64) { Buffer[i++] = 0x00; }
			Transform(Buffer);
			std::memset(Buffer, 0, 56);
		}

		BitLen += static_cast<uint64_t>(DataLen) * 8;
		Buffer[63] = static_cast<uint8_t>(BitLen);
		Buffer[62] = static_cast<uint8_t>(BitLen >> 8);
		Buffer[61] = static_cast<uint8_t>(BitLen >> 16);
		Buffer[60] = static_cast<uint8_t>(BitLen >> 24);
		Buffer[59] = static_cast<uint8_t>(BitLen >> 32);
		Buffer[58] = static_cast<uint8_t>(BitLen >> 40);
		Buffer[57] = static_cast<uint8_t>(BitLen >> 48);
		Buffer[56] = static_cast<uint8_t>(BitLen >> 56);
		Transform(Buffer);

		for (i = 0; i < 4; i++)
		{
			OutHash[i]      = static_cast<uint8_t>(State[0] >> (24 - i * 8));
			OutHash[i + 4]  = static_cast<uint8_t>(State[1] >> (24 - i * 8));
			OutHash[i + 8]  = static_cast<uint8_t>(State[2] >> (24 - i * 8));
			OutHash[i + 12] = static_cast<uint8_t>(State[3] >> (24 - i * 8));
			OutHash[i + 16] = static_cast<uint8_t>(State[4] >> (24 - i * 8));
			OutHash[i + 20] = static_cast<uint8_t>(State[5] >> (24 - i * 8));
			OutHash[i + 24] = static_cast<uint8_t>(State[6] >> (24 - i * 8));
			OutHash[i + 28] = static_cast<uint8_t>(State[7] >> (24 - i * 8));
		}
	}

private:
	inline static const uint32_t K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
		0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
		0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
		0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
		0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
		0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
		0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
		0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
		0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
		0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
		0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
		0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
		0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
		0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
		0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
		0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
	};

	uint32_t State[8];
	uint64_t BitLen;
	uint32_t DataLen;
	uint8_t Buffer[64];

	static uint32_t ROTR(uint32_t X, uint32_t N) { return (X >> N) | (X << (32 - N)); }

	void Transform(const uint8_t* Data)
	{
		uint32_t M[64];
		uint32_t A, B, C, D, E, F, G, H, T1, T2;

		for (uint32_t i = 0, j = 0; i < 16; i++, j += 4)
		{
			M[i] = (static_cast<uint32_t>(Data[j]) << 24) |
				(static_cast<uint32_t>(Data[j + 1]) << 16) |
				(static_cast<uint32_t>(Data[j + 2]) << 8) |
				static_cast<uint32_t>(Data[j + 3]);
		}
		for (uint32_t i = 16; i < 64; i++)
		{
			M[i] = SIG1(M[i - 2]) + M[i - 7] + SIG0(M[i - 15]) + M[i - 16];
		}

		A = State[0]; B = State[1]; C = State[2]; D = State[3];
		E = State[4]; F = State[5]; G = State[6]; H = State[7];

		for (uint32_t i = 0; i < 64; i++)
		{
			T1 = H + EP1(E) + CH(E, F, G) + K[i] + M[i];
			T2 = EP0(A) + MAJ(A, B, C);
			H = G; G = F; F = E; E = D + T1; D = C; C = B; B = A; A = T1 + T2;
		}

		State[0] += A; State[1] += B; State[2] += C; State[3] += D;
		State[4] += E; State[5] += F; State[6] += G; State[7] += H;
	}

	static uint32_t EP0(uint32_t X) { return ROTR(X, 2) ^ ROTR(X, 13) ^ ROTR(X, 22); }
	static uint32_t EP1(uint32_t X) { return ROTR(X, 6) ^ ROTR(X, 11) ^ ROTR(X, 25); }
	static uint32_t SIG0(uint32_t X) { return ROTR(X, 7) ^ ROTR(X, 18) ^ (X >> 3); }
	static uint32_t SIG1(uint32_t X) { return ROTR(X, 17) ^ ROTR(X, 19) ^ (X >> 10); }
	static uint32_t CH(uint32_t X, uint32_t Y, uint32_t Z) { return (X & Y) ^ (~X & Z); }
	static uint32_t MAJ(uint32_t X, uint32_t Y, uint32_t Z) { return (X & Y) ^ (X & Z) ^ (Y & Z); }
};

} // namespace wnb
