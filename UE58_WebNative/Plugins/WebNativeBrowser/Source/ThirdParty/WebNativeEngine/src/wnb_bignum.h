// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 纯 C++ RSA-2048 验签所需的多精度整数运算（零 UE 依赖）。
// 使用 uint32_t little-endian limb 表示法；乘法 schoolbook，取模逐位 shift-subtract。

#pragma once

#include <cstdint>
#include <vector>

namespace wnb
{

namespace detail
{

using Limb = uint32_t;

// 移除多余高位零
inline void Normalize(std::vector<Limb>& V)
{
	while (V.size() > 1 && V.back() == 0)
	{
		V.pop_back();
	}
}

// a >= b ?
inline int Cmp(const std::vector<Limb>& A, const std::vector<Limb>& B)
{
	if (A.size() != B.size())
	{
		return A.size() > B.size() ? 1 : -1;
	}
	for (int i = static_cast<int>(A.size()) - 1; i >= 0; --i)
	{
		if (A[i] != B[i])
		{
			return A[i] > B[i] ? 1 : -1;
		}
	}
	return 0;
}

// a -= b（要求 a >= b）
inline void Sub(std::vector<Limb>& A, const std::vector<Limb>& B)
{
	int64_t Borrow = 0;
	for (size_t i = 0; i < B.size(); ++i)
	{
		int64_t Cur = static_cast<int64_t>(A[i]) - static_cast<int64_t>(B[i]) - Borrow;
		if (Cur < 0)
		{
			Cur += static_cast<int64_t>(1) << 32;
			Borrow = 1;
		}
		else
		{
			Borrow = 0;
		}
		A[i] = static_cast<Limb>(Cur);
	}
	for (size_t i = B.size(); Borrow && i < A.size(); ++i)
	{
		if (A[i] == 0)
		{
			A[i] = 0xFFFFFFFFu;
		}
		else
		{
			--A[i];
			Borrow = 0;
		}
	}
	Normalize(A);
}

// 乘法（schoolbook）
inline std::vector<Limb> Mul(const std::vector<Limb>& A, const std::vector<Limb>& B)
{
	if (A.size() == 1 && A[0] == 0) return std::vector<Limb>(1, 0);
	if (B.size() == 1 && B[0] == 0) return std::vector<Limb>(1, 0);

	std::vector<Limb> C(A.size() + B.size(), 0);
	for (size_t i = 0; i < A.size(); ++i)
	{
		uint64_t Carry = 0;
		for (size_t j = 0; j < B.size(); ++j)
		{
			const uint64_t Cur = static_cast<uint64_t>(A[i]) * B[j] + C[i + j] + Carry;
			C[i + j] = static_cast<Limb>(Cur);
			Carry = Cur >> 32;
		}
		size_t K = i + B.size();
		while (Carry != 0)
		{
			const uint64_t S = static_cast<uint64_t>(C[K]) + Carry;
			C[K] = static_cast<Limb>(S);
			Carry = S >> 32;
			++K;
		}
	}
	Normalize(C);
	return C;
}

// x mod n（逐位 shift-subtract）
inline std::vector<Limb> Mod(const std::vector<Limb>& X, const std::vector<Limb>& N)
{
	if (Cmp(X, N) < 0)
	{
		return X;
	}

	std::vector<Limb> Rem(1, 0);
	const int TotalBits = static_cast<int>(X.size() * 32);
	for (int Bi = TotalBits - 1; Bi >= 0; --Bi)
	{
		// rem <<= 1
		uint32_t Carry = 0;
		for (size_t i = 0; i < Rem.size(); ++i)
		{
			const uint64_t V = (static_cast<uint64_t>(Rem[i]) << 1) | Carry;
			Rem[i] = static_cast<Limb>(V);
			Carry = static_cast<Limb>(V >> 32);
		}
		if (Carry != 0)
		{
			Rem.push_back(Carry);
		}
		// rem |= bit(X, Bi)
		const uint32_t Word = X[static_cast<size_t>(Bi) / 32];
		const uint32_t Bit = (Word >> (Bi % 32)) & 1u;
		if (Bit != 0)
		{
			Rem[0] |= 1u;
		}
		// if rem >= N: rem -= N
		if (Cmp(Rem, N) >= 0)
		{
			Sub(Rem, N);
		}
	}
	return Rem;
}

// base^exp mod mod（二进制指数化）
inline std::vector<Limb> ModPow(
	const std::vector<Limb>& Base,
	uint32_t Exp,
	const std::vector<Limb>& Modulus)
{
	std::vector<Limb> Result(1, 1);
	std::vector<Limb> B = Mod(Base, Modulus);
	while (Exp != 0)
	{
		if (Exp & 1u)
		{
			Result = Mod(Mul(Result, B), Modulus);
		}
		Exp >>= 1;
		if (Exp != 0)
		{
			B = Mod(Mul(B, B), Modulus);
		}
	}
	return Result;
}

// 大端 256 字节 -> LE limbs
inline std::vector<Limb> FromBigEndianBytes(const uint8_t* Bytes, size_t Length)
{
	std::vector<Limb> Out((Length + 3) / 4, 0);
	for (size_t i = 0; i < Length; ++i)
	{
		const size_t LimbIdx = i / 4;
		const size_t Shift = (i % 4) * 8;
		Out[LimbIdx] |= static_cast<Limb>(Bytes[Length - 1 - i]) << Shift;
	}
	Normalize(Out);
	return Out;
}

// LE limbs -> 大端 256 字节（填充到固定 Length）
inline void ToBigEndianBytes(const std::vector<Limb>& V, uint8_t* OutBytes, size_t Length)
{
	for (size_t i = 0; i < Length; ++i)
	{
		OutBytes[Length - 1 - i] = 0;
	}
	for (size_t i = 0; i < V.size() * 4 && i < Length; ++i)
	{
		OutBytes[Length - 1 - i] = static_cast<uint8_t>((V[i / 4] >> ((i % 4) * 8)) & 0xFF);
	}
}

} // namespace detail

} // namespace wnb
