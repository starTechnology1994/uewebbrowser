// Copyright (c) 2026 StarTechnology. All rights reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * 纯C++ SHA256实现,不依赖平台Crypto模块
 * 用于机器码生成和本地数据加密
 */
class FWNBSHA256
{
public:
	static void HashBuffer(const uint8* Data, uint32 Length, uint8 OutHash[32])
	{
		FWNBSHA256 Context;
		Context.Update(Data, Length);
		Context.Final(OutHash);
	}

	FWNBSHA256()
	{
		Reset();
	}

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

	void Update(const uint8* Data, uint32 Length)
	{
		for (uint32 i = 0; i < Length; i++)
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

	void Final(uint8 OutHash[32])
	{
		uint32 i = DataLen;

		// Pad whatever data is left in the buffer
		if (DataLen < 56)
		{
			Buffer[i++] = 0x80;
			while (i < 56)
			{
				Buffer[i++] = 0x00;
			}
		}
		else
		{
			Buffer[i++] = 0x80;
			while (i < 64)
			{
				Buffer[i++] = 0x00;
			}
			Transform(Buffer);
			FMemory::Memzero(Buffer, 56);
		}

		// Append total bit length
		BitLen += (uint64)DataLen * 8;
		Buffer[63] = (uint8)(BitLen);
		Buffer[62] = (uint8)(BitLen >> 8);
		Buffer[61] = (uint8)(BitLen >> 16);
		Buffer[60] = (uint8)(BitLen >> 24);
		Buffer[59] = (uint8)(BitLen >> 32);
		Buffer[58] = (uint8)(BitLen >> 40);
		Buffer[57] = (uint8)(BitLen >> 48);
		Buffer[56] = (uint8)(BitLen >> 56);
		Transform(Buffer);

		// Output big-endian
		for (i = 0; i < 4; i++)
		{
			OutHash[i]      = (uint8)(State[0] >> (24 - i * 8));
			OutHash[i + 4]  = (uint8)(State[1] >> (24 - i * 8));
			OutHash[i + 8]  = (uint8)(State[2] >> (24 - i * 8));
			OutHash[i + 12] = (uint8)(State[3] >> (24 - i * 8));
			OutHash[i + 16] = (uint8)(State[4] >> (24 - i * 8));
			OutHash[i + 20] = (uint8)(State[5] >> (24 - i * 8));
			OutHash[i + 24] = (uint8)(State[6] >> (24 - i * 8));
			OutHash[i + 28] = (uint8)(State[7] >> (24 - i * 8));
		}
	}

private:
	static const uint32 K[64];

	uint32 State[8];
	uint64 BitLen;
	uint32 DataLen;
	uint8 Buffer[64];

	static uint32 ROTR(uint32 X, uint32 N)
	{
		return (X >> N) | (X << (32 - N));
	}

	void Transform(const uint8* Data)
	{
		uint32 M[64];
		uint32 A, B, C, D, E, F, G, H, T1, T2;

		for (uint32 i = 0, j = 0; i < 16; i++, j += 4)
		{
			M[i] = (Data[j] << 24) | (Data[j + 1] << 16) | (Data[j + 2] << 8) | Data[j + 3];
		}
		for (uint32 i = 16; i < 64; i++)
		{
			M[i] = SIG1(M[i - 2]) + M[i - 7] + SIG0(M[i - 15]) + M[i - 16];
		}

		A = State[0]; B = State[1]; C = State[2]; D = State[3];
		E = State[4]; F = State[5]; G = State[6]; H = State[7];

		for (uint32 i = 0; i < 64; i++)
		{
			T1 = H + EP1(E) + CH(E, F, G) + K[i] + M[i];
			T2 = EP0(A) + MAJ(A, B, C);
			H = G; G = F; F = E; E = D + T1; D = C; C = B; B = A; A = T1 + T2;
		}

		State[0] += A; State[1] += B; State[2] += C; State[3] += D;
		State[4] += E; State[5] += F; State[6] += G; State[7] += H;
	}

	static uint32 EP0(uint32 X) { return ROTR(X, 2) ^ ROTR(X, 13) ^ ROTR(X, 22); }
	static uint32 EP1(uint32 X) { return ROTR(X, 6) ^ ROTR(X, 11) ^ ROTR(X, 25); }
	static uint32 SIG0(uint32 X) { return ROTR(X, 7) ^ ROTR(X, 18) ^ (X >> 3); }
	static uint32 SIG1(uint32 X) { return ROTR(X, 17) ^ ROTR(X, 19) ^ (X >> 10); }
	static uint32 CH(uint32 X, uint32 Y, uint32 Z) { return (X & Y) ^ (~X & Z); }
	static uint32 MAJ(uint32 X, uint32 Y, uint32 Z) { return (X & Y) ^ (X & Z) ^ (Y & Z); }
};

// SHA256常量表
const uint32 FWNBSHA256::K[64] = {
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
