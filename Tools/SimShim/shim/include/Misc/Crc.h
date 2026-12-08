// SimShim: FCrc::StrCrc32 as UE computes it (each character widened to 4 bytes, standard CRC-32 table).
#pragma once
#include "CoreMinimal.h"
struct FCrc
{
	static const uint32* Table()
	{
		static uint32 T[256];
		static bool bInit = false;
		if (!bInit)
		{
			for (uint32 I = 0; I < 256; ++I)
			{
				uint32 C = I;
				for (int K = 0; K < 8; ++K) { C = (C & 1) ? (0xEDB88320u ^ (C >> 1)) : (C >> 1); }
				T[I] = C;
			}
			bInit = true;
		}
		return T;
	}
	template <typename CharType>
	static uint32 StrCrc32(const CharType* Data, uint32 CRC = 0)
	{
		const uint32* T = Table();
		CRC = ~CRC;
		while (CharType Ch = *Data++)
		{
			uint32 C = (uint32)Ch;
			for (int K = 0; K < 4; ++K) { CRC = (CRC >> 8) ^ T[(CRC ^ C) & 0xFF]; C >>= 8; }
		}
		return ~CRC;
	}
	static uint32 MemCrc32(const void* Data, int32 Length, uint32 CRC = 0)
	{
		const uint32* T = Table();
		const uint8* P = (const uint8*)Data;
		CRC = ~CRC;
		for (int32 I = 0; I < Length; ++I) { CRC = (CRC >> 8) ^ T[(CRC ^ P[I]) & 0xFF]; }
		return ~CRC;
	}
};
