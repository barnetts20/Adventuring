// SimShim: a small stand-in for the slice of Unreal Engine Core that the Adventuring sim uses, so the
// headless sim (Source/AdventuringSim) and its harness can be built and run with clang/gcc on Linux.
// TCHAR is char here, so FString::Printf is vsnprintf and TEXT() is a no-op.
// Behaviour that results can depend on follows UE: FName compares case-insensitively, TMap/TSet iterate in
// insertion order, FMath::RoundToInt rounds half up, TArray::Sort uses the predicate as a strict weak order.
#pragma once

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

// ---------------------------------------------------------------- basic types and macros
using int8 = std::int8_t;
using int16 = std::int16_t;
using int32 = std::int32_t;
using int64 = long long;
using uint8 = std::uint8_t;
using uint16 = std::uint16_t;
using uint32 = std::uint32_t;
using uint64 = unsigned long long;
using TCHAR = char;
using ANSICHAR = char;
using SIZE_T = std::size_t;

#define TEXT(x) x
#define FORCEINLINE inline
#define FORCENOINLINE
#define ADVENTURINGSIM_API
#define ADVENTURINGHARNESS_API
#define ADVENTURING_API
#define WITH_DEV_AUTOMATION_TESTS 1
#define WITH_EDITOR 1
#define UE_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define ARRAY_COUNT(a) UE_ARRAY_COUNT(a)

inline constexpr int32 INDEX_NONE = -1;
inline constexpr int32 MAX_int32 = std::numeric_limits<int32>::max();
inline constexpr int32 MIN_int32 = std::numeric_limits<int32>::min();
inline constexpr uint32 MAX_uint32 = std::numeric_limits<uint32>::max();
inline constexpr int64 MAX_int64 = std::numeric_limits<int64>::max();
inline constexpr uint64 MAX_uint64 = std::numeric_limits<uint64>::max();
#define KINDA_SMALL_NUMBER (1.e-4f)
#define SMALL_NUMBER (1.e-8f)
#define UE_KINDA_SMALL_NUMBER KINDA_SMALL_NUMBER
#define UE_SMALL_NUMBER SMALL_NUMBER

void ShimCheckFailed(const char* Expr, const char* File, int Line, const char* Message);
#define check(expr) do { if (!(expr)) { ShimCheckFailed(#expr, __FILE__, __LINE__, nullptr); } } while (0)
#define checkf(expr, fmt, ...) do { if (!(expr)) { ShimCheckFailed(#expr, __FILE__, __LINE__, *FString::Printf(fmt, ##__VA_ARGS__)); } } while (0)
#define checkNoEntry() ShimCheckFailed("checkNoEntry", __FILE__, __LINE__, nullptr)
#define verify(expr) check(expr)
#define ensure(expr) (static_cast<bool>(expr))
#define ensureMsgf(expr, ...) (static_cast<bool>(expr))

template <typename T>
struct TNumericLimits
{
	static constexpr T Max() { return std::numeric_limits<T>::max(); }
	static constexpr T Min() { return std::numeric_limits<T>::is_integer ? std::numeric_limits<T>::min() : std::numeric_limits<T>::min(); }
	static constexpr T Lowest() { return std::numeric_limits<T>::lowest(); }
};

namespace ESearchCase { enum Type { CaseSensitive, IgnoreCase }; }
namespace ESearchDir { enum Type { FromStart, FromEnd }; }
enum class EAllowShrinking : uint8 { No, Yes };

template <typename T> constexpr std::remove_reference_t<T>&& MoveTemp(T&& V) { return static_cast<std::remove_reference_t<T>&&>(V); }
template <typename T> constexpr T&& Forward(std::remove_reference_t<T>& V) { return static_cast<T&&>(V); }
template <typename T> constexpr T CopyTemp(const T& V) { return V; }
template <typename T> inline void Swap(T& A, T& B) { std::swap(A, B); }

// ---------------------------------------------------------------- enum flags
#define ENUM_CLASS_FLAGS(Enum) \
	inline constexpr Enum& operator|=(Enum& L, Enum R) { return L = (Enum)((std::underlying_type_t<Enum>)L | (std::underlying_type_t<Enum>)R); } \
	inline constexpr Enum& operator&=(Enum& L, Enum R) { return L = (Enum)((std::underlying_type_t<Enum>)L & (std::underlying_type_t<Enum>)R); } \
	inline constexpr Enum& operator^=(Enum& L, Enum R) { return L = (Enum)((std::underlying_type_t<Enum>)L ^ (std::underlying_type_t<Enum>)R); } \
	inline constexpr Enum operator|(Enum L, Enum R) { return (Enum)((std::underlying_type_t<Enum>)L | (std::underlying_type_t<Enum>)R); } \
	inline constexpr Enum operator&(Enum L, Enum R) { return (Enum)((std::underlying_type_t<Enum>)L & (std::underlying_type_t<Enum>)R); } \
	inline constexpr Enum operator^(Enum L, Enum R) { return (Enum)((std::underlying_type_t<Enum>)L ^ (std::underlying_type_t<Enum>)R); } \
	inline constexpr bool operator!(Enum E) { return !(std::underlying_type_t<Enum>)E; } \
	inline constexpr Enum operator~(Enum E) { return (Enum)~(std::underlying_type_t<Enum>)E; }

template <typename Enum> constexpr bool EnumHasAnyFlags(Enum Flags, Enum Contains) { return ((std::underlying_type_t<Enum>)Flags & (std::underlying_type_t<Enum>)Contains) != 0; }
template <typename Enum> constexpr bool EnumHasAllFlags(Enum Flags, Enum Contains) { return ((std::underlying_type_t<Enum>)Flags & (std::underlying_type_t<Enum>)Contains) == (std::underlying_type_t<Enum>)Contains; }
template <typename Enum> void EnumAddFlags(Enum& Flags, Enum Add) { Flags = (Enum)((std::underlying_type_t<Enum>)Flags | (std::underlying_type_t<Enum>)Add); }
template <typename Enum> void EnumRemoveFlags(Enum& Flags, Enum Remove) { Flags = (Enum)((std::underlying_type_t<Enum>)Flags & ~(std::underlying_type_t<Enum>)Remove); }

// ---------------------------------------------------------------- scope exit
struct FShimScopeExitMaker
{
	template <typename F>
	struct FGuard
	{
		F Fn;
		explicit FGuard(F&& InFn) : Fn(std::move(InFn)) {}
		FGuard(FGuard&&) = default;
		~FGuard() { Fn(); }
	};
	template <typename F>
	FGuard<F> operator+(F&& Fn) { return FGuard<F>(std::forward<F>(Fn)); }
};
#define SHIM_CONCAT_INNER(a, b) a##b
#define SHIM_CONCAT(a, b) SHIM_CONCAT_INNER(a, b)
#define ON_SCOPE_EXIT auto SHIM_CONCAT(ShimScopeExit_, __LINE__) = FShimScopeExitMaker() + [&]()

// ---------------------------------------------------------------- hashing
inline uint32 HashCombine(uint32 A, uint32 B) { return A ^ (B + 0x9e3779b9u + (A << 6) + (A >> 2)); }
inline uint32 GetTypeHash(int32 V) { return (uint32)V; }
inline uint32 GetTypeHash(uint32 V) { return V; }
inline uint32 GetTypeHash(int64 V) { return (uint32)V ^ (uint32)(V >> 32); }
inline uint32 GetTypeHash(uint64 V) { return (uint32)V ^ (uint32)(V >> 32); }
inline uint32 GetTypeHash(int16 V) { return (uint32)V; }
inline uint32 GetTypeHash(uint16 V) { return (uint32)V; }
inline uint32 GetTypeHash(int8 V) { return (uint32)V; }
inline uint32 GetTypeHash(uint8 V) { return (uint32)V; }
inline uint32 GetTypeHash(char V) { return (uint32)(uint8)V; }
template <typename E, typename = std::enable_if_t<std::is_enum_v<E>>>
inline uint32 GetTypeHash(E V) { return (uint32)(std::underlying_type_t<E>)V; }
template <typename T>
inline uint32 GetTypeHash(T* P) { return (uint32)(std::uintptr_t)P; }

template <typename K>
struct FShimHasher
{
	std::size_t operator()(const K& Key) const { return GetTypeHash(Key); }
};

// ---------------------------------------------------------------- TArray
template <uint32 N> struct TInlineAllocator {};
struct FDefaultAllocator {};

template <typename T, typename Allocator = FDefaultAllocator>
class TArray
{
public:
	using ElementType = T;
	// std::vector<bool> is a bit set; keep real bools so T& works.
	struct FBoolBox { bool V = false; FBoolBox() = default; FBoolBox(bool B) : V(B) {} operator bool&() { return V; } operator const bool&() const { return V; } };
	using StorageType = std::conditional_t<std::is_same_v<T, bool>, FBoolBox, T>;

	TArray() = default;
	TArray(std::initializer_list<T> Init) { for (const T& Item : Init) { Data.push_back(Item); } }
	template <typename OtherAlloc>
	TArray(const TArray<T, OtherAlloc>& Other) { for (const T& Item : Other) { Data.push_back(Item); } }
	TArray(const T* Ptr, int32 Count) { for (int32 I = 0; I < Count; ++I) { Data.push_back(Ptr[I]); } }

	int32 Num() const { return (int32)Data.size(); }
	int32 Max() const { return (int32)Data.capacity(); }
	bool IsEmpty() const { return Data.empty(); }
	bool IsValidIndex(int32 Index) const { return Index >= 0 && Index < Num(); }
	T* GetData() { return Data.empty() ? nullptr : reinterpret_cast<T*>(Data.data()); }
	const T* GetData() const { return Data.empty() ? nullptr : reinterpret_cast<const T*>(Data.data()); }

	T& operator[](int32 Index) { check(IsValidIndex(Index)); return reinterpret_cast<T&>(Data[Index]); }
	const T& operator[](int32 Index) const { check(IsValidIndex(Index)); return reinterpret_cast<const T&>(Data[Index]); }

	T* begin() { return GetData(); }
	T* end() { return GetData() + Num(); }
	const T* begin() const { return GetData(); }
	const T* end() const { return GetData() + Num(); }

	int32 Add(const T& Item) { Data.push_back(Item); return Num() - 1; }
	int32 Add(T&& Item) { Data.push_back(std::move(Item)); return Num() - 1; }
	template <typename... ArgTypes>
	int32 Emplace(ArgTypes&&... Args) { Data.emplace_back(T(std::forward<ArgTypes>(Args)...)); return Num() - 1; }
	template <typename... ArgTypes>
	T& Emplace_GetRef(ArgTypes&&... Args) { Data.emplace_back(T(std::forward<ArgTypes>(Args)...)); return Last(); }
	T& Add_GetRef(const T& Item) { Data.push_back(Item); return Last(); }
	T& Add_GetRef(T&& Item) { Data.push_back(std::move(Item)); return Last(); }
	int32 AddDefaulted(int32 Count = 1) { const int32 Index = Num(); Data.resize(Data.size() + Count); return Index; }
	T& AddDefaulted_GetRef() { Data.emplace_back(); return Last(); }
	int32 AddZeroed(int32 Count = 1) { const int32 Index = Num(); for (int32 I = 0; I < Count; ++I) { Data.push_back(StorageType{}); } return Index; }
	int32 AddUninitialized(int32 Count = 1) { return AddDefaulted(Count); }
	int32 AddUnique(const T& Item) { const int32 Found = Find(Item); return Found != INDEX_NONE ? Found : Add(Item); }
	void Insert(const T& Item, int32 Index) { Data.insert(Data.begin() + Index, Item); }
	void Insert(const TArray& Items, int32 Index) { Data.insert(Data.begin() + Index, Items.Data.begin(), Items.Data.end()); }
	template <typename OtherAlloc>
	void Append(const TArray<T, OtherAlloc>& Other) { for (const T& Item : Other) { Data.push_back(Item); } }
	void Append(std::initializer_list<T> Init) { for (const T& Item : Init) { Data.push_back(Item); } }
	void Append(const T* Ptr, int32 Count) { for (int32 I = 0; I < Count; ++I) { Data.push_back(Ptr[I]); } }
	TArray& operator+=(const TArray& Other) { Append(Other); return *this; }

	template <typename KeyType>
	int32 Find(const KeyType& Item) const { for (int32 I = 0; I < Num(); ++I) { if ((*this)[I] == Item) { return I; } } return INDEX_NONE; }
	bool Find(const T& Item, int32& OutIndex) const { OutIndex = Find(Item); return OutIndex != INDEX_NONE; }
	template <typename KeyType>
	int32 FindLast(const KeyType& Item) const { for (int32 I = Num() - 1; I >= 0; --I) { if ((*this)[I] == Item) { return I; } } return INDEX_NONE; }
	template <typename KeyType>
	int32 IndexOfByKey(const KeyType& Key) const { return Find(Key); }
	template <typename Pred>
	int32 IndexOfByPredicate(Pred P) const { for (int32 I = 0; I < Num(); ++I) { if (P((*this)[I])) { return I; } } return INDEX_NONE; }
	template <typename KeyType>
	bool Contains(const KeyType& Item) const { return Find(Item) != INDEX_NONE; }
	template <typename Pred>
	bool ContainsByPredicate(Pred P) const { return IndexOfByPredicate(P) != INDEX_NONE; }
	template <typename Pred>
	T* FindByPredicate(Pred P) { const int32 I = IndexOfByPredicate(P); return I == INDEX_NONE ? nullptr : &(*this)[I]; }
	template <typename Pred>
	const T* FindByPredicate(Pred P) const { const int32 I = IndexOfByPredicate(P); return I == INDEX_NONE ? nullptr : &(*this)[I]; }
	template <typename KeyType>
	T* FindByKey(const KeyType& Key) { const int32 I = Find(Key); return I == INDEX_NONE ? nullptr : &(*this)[I]; }
	template <typename KeyType>
	const T* FindByKey(const KeyType& Key) const { const int32 I = Find(Key); return I == INDEX_NONE ? nullptr : &(*this)[I]; }
	template <typename Pred>
	TArray FilterByPredicate(Pred P) const { TArray Out; for (const T& Item : *this) { if (P(Item)) { Out.Add(Item); } } return Out; }

	int32 RemoveSingle(const T& Item) { const int32 I = Find(Item); if (I == INDEX_NONE) { return 0; } Data.erase(Data.begin() + I); return 1; }
	int32 Remove(const T& Item) { const T Copy = Item; const int32 Before = Num(); Data.erase(std::remove_if(Data.begin(), Data.end(), [&](const StorageType& S) { return reinterpret_cast<const T&>(S) == Copy; }), Data.end()); return Before - Num(); }
	template <typename Pred>
	int32 RemoveAll(Pred P) { const int32 Before = Num(); Data.erase(std::remove_if(Data.begin(), Data.end(), [&](const StorageType& S) { return P(reinterpret_cast<const T&>(S)); }), Data.end()); return Before - Num(); }
	template <typename Pred>
	int32 RemoveAllSwap(Pred P) { return RemoveAll(P); }
	void RemoveAt(int32 Index, int32 Count = 1, bool = true) { check(Index >= 0 && Index + Count <= Num()); Data.erase(Data.begin() + Index, Data.begin() + Index + Count); }
	void RemoveAt(int32 Index, int32 Count, EAllowShrinking) { RemoveAt(Index, Count); }
	void RemoveAt(int32 Index, EAllowShrinking) { RemoveAt(Index, 1); }
	void RemoveAtSwap(int32 Index, int32 Count = 1, bool = true)
	{
		// UE: fill the hole from the end.
		for (int32 I = 0; I < Count; ++I)
		{
			const int32 Last = Num() - 1;
			if (Index + I != Last) { Data[Index + I] = std::move(Data[Last]); }
			Data.pop_back();
		}
	}
	void Reset(int32 NewSize = 0) { Data.clear(); if (NewSize > 0) { Data.reserve(NewSize); } }
	void Empty(int32 Slack = 0) { Data.clear(); Data.shrink_to_fit(); if (Slack > 0) { Data.reserve(Slack); } }
	void Reserve(int32 Count) { Data.reserve(Count); }
	void Shrink() { Data.shrink_to_fit(); }
	void Init(const T& Value, int32 Count) { Data.assign(Count, StorageType(Value)); }
	void SetNum(int32 Count, bool = true) { Data.resize(Count); }
	void SetNum(int32 Count, EAllowShrinking) { Data.resize(Count); }
	void SetNumZeroed(int32 Count, bool = true) { if (Count < Num()) { Data.resize(Count); } else { while (Num() < Count) { Data.push_back(StorageType{}); } } }
	void SetNumZeroed(int32 Count, EAllowShrinking) { SetNumZeroed(Count); }
	void SetNumUninitialized(int32 Count, bool = true) { Data.resize(Count); }

	T& Last(int32 FromEnd = 0) { return (*this)[Num() - 1 - FromEnd]; }
	const T& Last(int32 FromEnd = 0) const { return (*this)[Num() - 1 - FromEnd]; }
	T& Top() { return Last(); }
	T Pop(bool = true) { T Out = std::move(Last()); Data.pop_back(); return Out; }
	T Pop(EAllowShrinking) { return Pop(); }
	void Push(const T& Item) { Add(Item); }
	void Swap(int32 A, int32 B) { std::swap(Data[A], Data[B]); }

	void Sort() { std::sort(begin(), end()); }
	// UE's TArray<T*>::Sort hands the predicate the pointees, not the pointers.
	template <typename Pred>
	void Sort(Pred P)
	{
		if constexpr (std::is_pointer_v<T>) { std::sort(begin(), end(), [&](const T& A, const T& B) { return P(*A, *B); }); }
		else { std::sort(begin(), end(), [&](const T& A, const T& B) { return P(A, B); }); }
	}
	void StableSort() { std::stable_sort(begin(), end()); }
	template <typename Pred>
	void StableSort(Pred P) { std::stable_sort(begin(), end(), [&](const T& A, const T& B) { return P(A, B); }); }

	bool operator==(const TArray& Other) const { if (Num() != Other.Num()) { return false; } for (int32 I = 0; I < Num(); ++I) { if (!((*this)[I] == Other[I])) { return false; } } return true; }
	bool operator!=(const TArray& Other) const { return !(*this == Other); }

private:
	std::vector<StorageType> Data;
};

namespace Algo
{
	template <typename ContainerType>
	void Reverse(ContainerType& Container) { std::reverse(Container.begin(), Container.end()); }
	template <typename ContainerType>
	void Sort(ContainerType& Container) { std::sort(Container.begin(), Container.end()); }
	template <typename ContainerType, typename Pred>
	void Sort(ContainerType& Container, Pred P) { std::sort(Container.begin(), Container.end(), P); }
}

// ---------------------------------------------------------------- FString
class FString
{
public:
	FString() = default;
	FString(const char* S) : Data(S ? S : "") {}
	FString(const std::string& S) : Data(S) {}
	FString(int32 Len, const char* S) : Data(S, S + Len) {}
	explicit FString(char C) : Data(1, C) {}

	static FString Printf(const char* Fmt, ...) __attribute__((format(printf, 1, 2)))
	{
		va_list Args;
		va_start(Args, Fmt);
		va_list Copy;
		va_copy(Copy, Args);
		const int Needed = std::vsnprintf(nullptr, 0, Fmt, Copy);
		va_end(Copy);
		std::string Out(Needed > 0 ? Needed : 0, '\0');
		if (Needed > 0)
		{
			std::vsnprintf(Out.data(), Needed + 1, Fmt, Args);
		}
		va_end(Args);
		return FString(Out);
	}
	static FString FromInt(int32 Value) { return FString(std::to_string(Value)); }
	static FString SanitizeFloat(double Value, int32 MinFractionalDigits = 1)
	{
		char Buffer[64];
		std::snprintf(Buffer, sizeof(Buffer), "%.17g", Value);
		std::string S = Buffer;
		// Shortest representation that round-trips, then make sure of the minimum fractional digits.
		for (int Precision = 1; Precision <= 17; ++Precision)
		{
			std::snprintf(Buffer, sizeof(Buffer), "%.*g", Precision, Value);
			if (std::strtod(Buffer, nullptr) == Value) { S = Buffer; break; }
		}
		if (MinFractionalDigits > 0 && S.find('.') == std::string::npos && S.find('e') == std::string::npos) { S += ".0"; }
		return FString(S);
	}
	template <typename RangeType>
	static FString Join(const RangeType& Range, const char* Separator)
	{
		FString Out;
		bool bFirst = true;
		for (const auto& Item : Range) { if (!bFirst) { Out += Separator; } Out += Item; bFirst = false; }
		return Out;
	}
	template <typename RangeType, typename ProjectionType>
	static FString JoinBy(const RangeType& Range, const char* Separator, ProjectionType Proj)
	{
		FString Out;
		bool bFirst = true;
		for (const auto& Item : Range) { if (!bFirst) { Out += Separator; } Out += Proj(Item); bFirst = false; }
		return Out;
	}

	const char* operator*() const { return Data.c_str(); }
	std::string::const_iterator begin() const { return Data.begin(); }
	std::string::const_iterator end() const { return Data.end(); }
	int32 Len() const { return (int32)Data.size(); }
	bool IsEmpty() const { return Data.empty(); }
	void Empty() { Data.clear(); }
	void Reset() { Data.clear(); }
	void Reserve(int32 N) { Data.reserve(N); }
	char& operator[](int32 I) { return Data[I]; }
	const char& operator[](int32 I) const { return Data[I]; }
	const std::string& Std() const { return Data; }
	std::string& Std() { return Data; }

	FString& operator+=(const FString& O) { Data += O.Data; return *this; }
	FString& operator+=(const char* O) { Data += O; return *this; }
	FString& operator+=(char C) { Data += C; return *this; }
	FString& Append(const FString& O) { Data += O.Data; return *this; }
	FString& Append(const char* O) { Data += O; return *this; }
	FString& AppendChar(char C) { Data += C; return *this; }
	FString& AppendChars(const char* S, int32 Count) { Data.append(S, Count); return *this; }
	friend FString operator+(const FString& A, const FString& B) { return FString(A.Data + B.Data); }
	friend FString operator+(const FString& A, const char* B) { return FString(A.Data + B); }
	friend FString operator+(const char* A, const FString& B) { return FString(std::string(A) + B.Data); }
	friend FString operator/(const FString& A, const FString& B)
	{
		if (A.Data.empty()) { return B; }
		const bool bSlash = A.Data.back() == '/' || A.Data.back() == '\\';
		return FString(A.Data + (bSlash ? "" : "/") + B.Data);
	}
	friend FString operator/(const FString& A, const char* B) { return A / FString(B); }

	// UE compares FStrings case-insensitively with ==.
	friend bool operator==(const FString& A, const FString& B) { return A.Equals(B, ESearchCase::IgnoreCase); }
	friend bool operator!=(const FString& A, const FString& B) { return !(A == B); }
	friend bool operator==(const FString& A, const char* B) { return A.Equals(FString(B), ESearchCase::IgnoreCase); }
	friend bool operator!=(const FString& A, const char* B) { return !(A == B); }
	friend bool operator<(const FString& A, const FString& B) { return A.ToLower().Data < B.ToLower().Data; }

	bool Equals(const FString& O, ESearchCase::Type Case = ESearchCase::CaseSensitive) const
	{
		if (Case == ESearchCase::CaseSensitive) { return Data == O.Data; }
		if (Data.size() != O.Data.size()) { return false; }
		for (std::size_t I = 0; I < Data.size(); ++I) { if (std::tolower((unsigned char)Data[I]) != std::tolower((unsigned char)O.Data[I])) { return false; } }
		return true;
	}
	int32 Compare(const FString& O, ESearchCase::Type Case = ESearchCase::CaseSensitive) const
	{
		const std::string A = Case == ESearchCase::IgnoreCase ? ToLower().Data : Data;
		const std::string B = Case == ESearchCase::IgnoreCase ? O.ToLower().Data : O.Data;
		return A.compare(B);
	}
	FString ToLower() const { std::string S = Data; for (char& C : S) { C = (char)std::tolower((unsigned char)C); } return FString(S); }
	FString ToUpper() const { std::string S = Data; for (char& C : S) { C = (char)std::toupper((unsigned char)C); } return FString(S); }
	void ToLowerInline() { *this = ToLower(); }
	void ToUpperInline() { *this = ToUpper(); }

	int32 Find(const FString& Sub, ESearchCase::Type Case = ESearchCase::IgnoreCase, ESearchDir::Type Dir = ESearchDir::FromStart, int32 Start = INDEX_NONE) const
	{
		const std::string Hay = Case == ESearchCase::IgnoreCase ? ToLower().Data : Data;
		const std::string Needle = Case == ESearchCase::IgnoreCase ? Sub.ToLower().Data : Sub.Data;
		std::size_t Pos;
		if (Dir == ESearchDir::FromStart) { Pos = Hay.find(Needle, Start == INDEX_NONE ? 0 : (std::size_t)Start); }
		else { Pos = Hay.rfind(Needle, Start == INDEX_NONE ? std::string::npos : (std::size_t)Start); }
		return Pos == std::string::npos ? INDEX_NONE : (int32)Pos;
	}
	bool Contains(const FString& Sub, ESearchCase::Type Case = ESearchCase::IgnoreCase) const { return Find(Sub, Case) != INDEX_NONE; }
	bool StartsWith(const FString& P, ESearchCase::Type Case = ESearchCase::IgnoreCase) const { return Len() >= P.Len() && Left(P.Len()).Equals(P, Case); }
	bool EndsWith(const FString& P, ESearchCase::Type Case = ESearchCase::IgnoreCase) const { return Len() >= P.Len() && Right(P.Len()).Equals(P, Case); }
	bool RemoveFromStart(const FString& P, ESearchCase::Type Case = ESearchCase::IgnoreCase) { if (P.Len() == 0 || !StartsWith(P, Case)) { return false; } *this = RightChop(P.Len()); return true; }
	bool RemoveFromEnd(const FString& P, ESearchCase::Type Case = ESearchCase::IgnoreCase) { if (P.Len() == 0 || !EndsWith(P, Case)) { return false; } *this = Left(Len() - P.Len()); return true; }
	bool FindChar(char C, int32& OutIndex) const { const auto P = Data.find(C); OutIndex = P == std::string::npos ? INDEX_NONE : (int32)P; return OutIndex != INDEX_NONE; }
	bool FindLastChar(char C, int32& OutIndex) const { const auto P = Data.rfind(C); OutIndex = P == std::string::npos ? INDEX_NONE : (int32)P; return OutIndex != INDEX_NONE; }

	FString Left(int32 Count) const { return FString(Data.substr(0, (std::size_t)std::clamp(Count, 0, Len()))); }
	FString Right(int32 Count) const { const int32 C = std::clamp(Count, 0, Len()); return FString(Data.substr(Data.size() - C)); }
	FString LeftChop(int32 Count) const { return Left(Len() - Count); }
	FString RightChop(int32 Count) const { return Right(Len() - Count); }
	FString Mid(int32 Start, int32 Count = MAX_int32) const
	{
		Start = std::clamp(Start, 0, Len());
		const int64 End = std::min<int64>((int64)Start + Count, Len());
		return FString(Data.substr(Start, (std::size_t)(End - Start)));
	}
	bool Split(const FString& Sep, FString* L, FString* R, ESearchCase::Type Case = ESearchCase::IgnoreCase, ESearchDir::Type Dir = ESearchDir::FromStart) const
	{
		const int32 I = Find(Sep, Case, Dir);
		if (I == INDEX_NONE) { return false; }
		if (L) { *L = Left(I); }
		if (R) { *R = Mid(I + Sep.Len()); }
		return true;
	}
	FString TrimStart() const { std::size_t I = 0; while (I < Data.size() && std::isspace((unsigned char)Data[I])) { ++I; } return FString(Data.substr(I)); }
	FString TrimEnd() const { std::size_t E = Data.size(); while (E > 0 && std::isspace((unsigned char)Data[E - 1])) { --E; } return FString(Data.substr(0, E)); }
	FString TrimStartAndEnd() const { return TrimStart().TrimEnd(); }
	void TrimStartAndEndInline() { *this = TrimStartAndEnd(); }
	FString Replace(const char* From, const char* To, ESearchCase::Type Case = ESearchCase::IgnoreCase) const
	{
		const FString F(From);
		if (F.IsEmpty()) { return *this; }
		FString Out;
		int32 Pos = 0;
		for (;;)
		{
			const int32 Hit = Find(F, Case, ESearchDir::FromStart, Pos);
			if (Hit == INDEX_NONE) { Out += Mid(Pos); break; }
			Out += Mid(Pos, Hit - Pos);
			Out += To;
			Pos = Hit + F.Len();
		}
		return Out;
	}
	int32 ReplaceInline(const char* From, const char* To, ESearchCase::Type Case = ESearchCase::IgnoreCase) { *this = Replace(From, To, Case); return 0; }
	int32 ParseIntoArray(TArray<FString>& Out, const char* Delim, bool bCullEmpty = true) const
	{
		Out.Reset();
		const std::string D = Delim;
		std::size_t Start = 0;
		while (true)
		{
			const std::size_t Hit = D.empty() ? std::string::npos : Data.find(D, Start);
			const std::string Piece = Data.substr(Start, Hit == std::string::npos ? std::string::npos : Hit - Start);
			if (!bCullEmpty || !Piece.empty()) { Out.Add(FString(Piece)); }
			if (Hit == std::string::npos) { break; }
			Start = Hit + D.size();
		}
		return Out.Num();
	}
	int32 ParseIntoArrayLines(TArray<FString>& Out, bool bCullEmpty = true) const
	{
		Out.Reset();
		std::string Line;
		for (std::size_t I = 0; I <= Data.size(); ++I)
		{
			const bool bEnd = I == Data.size() || Data[I] == '\n' || Data[I] == '\r';
			if (bEnd)
			{
				if (!bCullEmpty || !Line.empty()) { Out.Add(FString(Line)); }
				Line.clear();
				if (I + 1 < Data.size() && Data[I] == '\r' && Data[I + 1] == '\n') { ++I; }
			}
			else { Line += Data[I]; }
		}
		return Out.Num();
	}
	bool IsNumeric() const
	{
		if (Data.empty()) { return false; }
		char* End = nullptr;
		std::strtod(Data.c_str(), &End);
		return End && *End == '\0';
	}
	bool ToBool() const { const FString L = ToLower(); return L == "true" || L == "yes" || L == "on" || std::atoi(Data.c_str()) != 0; }
	FString LeftPad(int32 Count) const { return Len() >= Count ? *this : FString(std::string(Count - Len(), ' ') + Data); }
	FString RightPad(int32 Count) const { return Len() >= Count ? *this : FString(Data + std::string(Count - Len(), ' ')); }

private:
	std::string Data;
};

inline uint32 GetTypeHash(const FString& S) { uint32 H = 2166136261u; for (char C : S.Std()) { H = (H ^ (uint32)std::tolower((unsigned char)C)) * 16777619u; } return H; }

struct FChar
{
	static bool IsDigit(char C) { return std::isdigit((unsigned char)C) != 0; }
	static bool IsAlpha(char C) { return std::isalpha((unsigned char)C) != 0; }
	static bool IsWhitespace(char C) { return std::isspace((unsigned char)C) != 0; }
	static char ToLower(char C) { return (char)std::tolower((unsigned char)C); }
	static char ToUpper(char C) { return (char)std::toupper((unsigned char)C); }
};
struct FCString
{
	static int32 Strcmp(const char* A, const char* B) { return std::strcmp(A ? A : "", B ? B : ""); }
	static int32 Stricmp(const char* A, const char* B) { A = A ? A : ""; B = B ? B : ""; for (;; ++A, ++B) { const int D = std::tolower((unsigned char)*A) - std::tolower((unsigned char)*B); if (D != 0 || !*A) { return D; } } }
	static int32 Atoi(const char* S) { return std::atoi(S ? S : "0"); }
	static int32 Strlen(const char* S) { return S ? (int32)std::strlen(S) : 0; }
};
inline void LexFromString(int32& Out, const char* S) { Out = std::atoi(S); }
inline void LexFromString(double& Out, const char* S) { Out = std::atof(S); }
inline void LexFromString(float& Out, const char* S) { Out = (float)std::atof(S); }
inline FString LexToString(int32 V) { return FString::FromInt(V); }

// ---------------------------------------------------------------- FName (case-insensitive, interned)
class FName
{
public:
	FName() = default;
	FName(const char* S) { Index = Intern(S ? std::string(S) : std::string()); }
	FName(const FString& S) { Index = Intern(S.Std()); }
	bool IsNone() const { return Index == 0; }
	bool IsValid() const { return true; }
	FString ToString() const { return Index == 0 ? FString("None") : FString(Table()[Index]); }
	void ToString(FString& Out) const { Out = ToString(); }
	bool operator==(const FName& O) const { return Index == O.Index; }
	bool operator!=(const FName& O) const { return Index != O.Index; }
	bool LexicalLess(const FName& O) const { return ToString() < O.ToString(); }
	uint32 GetComparisonIndex() const { return Index; }

private:
	static std::vector<std::string>& Table() { static std::vector<std::string> T{ "None" }; return T; }
	static std::unordered_map<std::string, uint32>& Lookup() { static std::unordered_map<std::string, uint32> L{ { "none", 0u }, { "", 0u } }; return L; }
	static uint32 Intern(const std::string& S)
	{
		std::string Key = S;
		for (char& C : Key) { C = (char)std::tolower((unsigned char)C); }
		auto It = Lookup().find(Key);
		if (It != Lookup().end()) { return It->second; }
		const uint32 New = (uint32)Table().size();
		Table().push_back(S);
		Lookup().emplace(Key, New);
		return New;
	}
	uint32 Index = 0;
};
struct FNameLexicalLess { bool operator()(const FName& A, const FName& B) const { return A.ToString().ToLower() < B.ToString().ToLower(); } };
struct FNameFastLess { bool operator()(const FName& A, const FName& B) const { return A.ToString() < B.ToString(); } };
inline const FName NAME_None;
inline uint32 GetTypeHash(const FName& N) { return N.GetComparisonIndex(); }
inline bool operator==(const FName& A, const char* B) { return A == FName(B); }

// ---------------------------------------------------------------- TPair, TMap, TSet
template <typename K, typename V>
struct TPair
{
	K Key{};
	V Value{};
	TPair() = default;
	TPair(const K& InKey, const V& InValue) : Key(InKey), Value(InValue) {}
	bool operator==(const TPair& O) const { return Key == O.Key && Value == O.Value; }
};
template <typename K, typename V>
TPair<K, V> MakeTuple(const K& A, const V& B) { return TPair<K, V>(A, B); }

template <typename K, typename V>
class TMap
{
public:
	using ElementType = TPair<K, V>;
	bool OrderIndependentCompareEqual(const TMap& Other) const
	{
		if (Num() != Other.Num()) { return false; }
		for (const auto& Item : Items) { const V* Found = Other.Find(Item.Key); if (!Found || !(*Found == Item.Value)) { return false; } }
		return true;
	}

	int32 Num() const { return (int32)Items.size(); }
	bool IsEmpty() const { return Items.empty(); }
	void Reset() { Items.clear(); Index.clear(); }
	void Empty(int32 = 0) { Reset(); }
	void Reserve(int32 N) { Items.reserve(N); }

	V& Add(const K& Key, const V& Value)
	{
		if (V* Existing = Find(Key)) { *Existing = Value; return *Existing; }
		Index.emplace(Key, (int32)Items.size());
		Items.emplace_back(Key, Value);
		return Items.back().Value;
	}
	V& Add(const K& Key, V&& Value)
	{
		if (V* Existing = Find(Key)) { *Existing = std::move(Value); return *Existing; }
		Index.emplace(Key, (int32)Items.size());
		Items.emplace_back(Key, V());
		Items.back().Value = std::move(Value);
		return Items.back().Value;
	}
	V& Add(const K& Key) { return FindOrAdd(Key); }
	V& Emplace(const K& Key, const V& Value) { return Add(Key, Value); }
	V& Emplace(const K& Key, V&& Value) { return Add(Key, std::move(Value)); }
	V& Emplace(const K& Key) { return FindOrAdd(Key); }

	V* Find(const K& Key) { auto It = Index.find(Key); return It == Index.end() ? nullptr : &Items[It->second].Value; }
	const V* Find(const K& Key) const { auto It = Index.find(Key); return It == Index.end() ? nullptr : &Items[It->second].Value; }
	V FindRef(const K& Key) const { const V* P = Find(Key); return P ? *P : V(); }
	V FindRef(const K& Key, const V& Default) const { const V* P = Find(Key); return P ? *P : Default; }
	V& FindChecked(const K& Key) { V* P = Find(Key); check(P); return *P; }
	const V& FindChecked(const K& Key) const { const V* P = Find(Key); check(P); return *P; }
	V& FindOrAdd(const K& Key) { if (V* P = Find(Key)) { return *P; } return Add(Key, V()); }
	V& FindOrAdd(const K& Key, const V& Default) { if (V* P = Find(Key)) { return *P; } return Add(Key, Default); }
	bool Contains(const K& Key) const { return Index.find(Key) != Index.end(); }
	const K* FindKey(const V& Value) const { for (const auto& Item : Items) { if (Item.Value == Value) { return &Item.Key; } } return nullptr; }
	V& operator[](const K& Key) { return FindChecked(Key); }
	const V& operator[](const K& Key) const { return FindChecked(Key); }

	int32 Remove(const K& Key)
	{
		auto It = Index.find(Key);
		if (It == Index.end()) { return 0; }
		Items.erase(Items.begin() + It->second);
		Rebuild();
		return 1;
	}
	bool RemoveAndCopyValue(const K& Key, V& Out) { if (const V* P = Find(Key)) { Out = *P; Remove(Key); return true; } return false; }

	template <typename OtherAlloc>
	int32 GetKeys(TArray<K, OtherAlloc>& Out) const { Out.Reset(); for (const auto& Item : Items) { Out.Add(Item.Key); } return Out.Num(); }
	void GenerateKeyArray(TArray<K>& Out) const { GetKeys(Out); }
	void GenerateValueArray(TArray<V>& Out) const { Out.Reset(); for (const auto& Item : Items) { Out.Add(Item.Value); } }
	template <typename Pred>
	void KeySort(Pred P) { std::stable_sort(Items.begin(), Items.end(), [&](const ElementType& A, const ElementType& B) { return P(A.Key, B.Key); }); Rebuild(); }
	template <typename Pred>
	void ValueSort(Pred P) { std::stable_sort(Items.begin(), Items.end(), [&](const ElementType& A, const ElementType& B) { return P(A.Value, B.Value); }); Rebuild(); }

	ElementType* begin() { return Items.data(); }
	ElementType* end() { return Items.data() + Items.size(); }
	const ElementType* begin() const { return Items.data(); }
	const ElementType* end() const { return Items.data() + Items.size(); }

private:
	void Rebuild() { Index.clear(); for (int32 I = 0; I < (int32)Items.size(); ++I) { Index.emplace(Items[I].Key, I); } }
	std::vector<ElementType> Items;
	std::unordered_map<K, int32, FShimHasher<K>> Index;
};

template <typename K>
class TSet
{
public:
	TSet() = default;
	TSet(std::initializer_list<K> Init) { for (const K& Item : Init) { Add(Item); } }
	template <typename A> explicit TSet(const TArray<K, A>& Init) { for (const K& Item : Init) { Add(Item); } }
	TSet Intersect(const TSet& O) const { TSet Out; for (const K& Item : Items) { if (O.Contains(Item)) { Out.Add(Item); } } return Out; }
	TSet Union(const TSet& O) const { TSet Out = *this; for (const K& Item : O.Items) { Out.Add(Item); } return Out; }
	TSet Difference(const TSet& O) const { TSet Out; for (const K& Item : Items) { if (!O.Contains(Item)) { Out.Add(Item); } } return Out; }
	int32 Num() const { return (int32)Items.size(); }
	bool IsEmpty() const { return Items.empty(); }
	void Reset() { Items.clear(); Index.clear(); }
	void Empty(int32 = 0) { Reset(); }
	void Add(const K& Key, bool* bIsAlreadyInSet = nullptr)
	{
		const bool bAlready = Contains(Key);
		if (bIsAlreadyInSet) { *bIsAlreadyInSet = bAlready; }
		if (!bAlready) { Index.emplace(Key, (int32)Items.size()); Items.push_back(Key); }
	}
	void Emplace(const K& Key) { Add(Key); }
	template <typename RangeType>
	void Append(const RangeType& Range) { for (const auto& Item : Range) { Add(Item); } }
	bool Contains(const K& Key) const { return Index.find(Key) != Index.end(); }
	const K* Find(const K& Key) const { auto It = Index.find(Key); return It == Index.end() ? nullptr : &Items[It->second]; }
	int32 Remove(const K& Key)
	{
		auto It = Index.find(Key);
		if (It == Index.end()) { return 0; }
		Items.erase(Items.begin() + It->second);
		Index.clear();
		for (int32 I = 0; I < (int32)Items.size(); ++I) { Index.emplace(Items[I], I); }
		return 1;
	}
	TArray<K> Array() const { TArray<K> Out; for (const K& Item : Items) { Out.Add(Item); } return Out; }
	const K* begin() const { return Items.data(); }
	const K* end() const { return Items.data() + Items.size(); }

private:
	std::vector<K> Items;
	std::unordered_map<K, int32, FShimHasher<K>> Index;
};

// ---------------------------------------------------------------- TOptional
template <typename T>
class TOptional
{
public:
	TOptional() = default;
	TOptional(const T& V) : Value(V) {}
	TOptional(T&& V) : Value(std::move(V)) {}
	TOptional& operator=(const T& V) { Value = V; return *this; }
	bool IsSet() const { return Value.has_value(); }
	explicit operator bool() const { return IsSet(); }
	const T& GetValue() const { check(IsSet()); return *Value; }
	T& GetValue() { check(IsSet()); return *Value; }
	T Get(const T& Default) const { return IsSet() ? *Value : Default; }
	const T* GetPtrOrNull() const { return IsSet() ? &*Value : nullptr; }
	T* GetPtrOrNull() { return IsSet() ? &*Value : nullptr; }
	void Reset() { Value.reset(); }
	template <typename... ArgTypes>
	T& Emplace(ArgTypes&&... Args) { Value.emplace(std::forward<ArgTypes>(Args)...); return *Value; }
	const T* operator->() const { return &GetValue(); }
	T* operator->() { return &GetValue(); }
	const T& operator*() const { return GetValue(); }
	T& operator*() { return GetValue(); }
	bool operator==(const TOptional& O) const { return Value == O.Value; }

private:
	std::optional<T> Value;
};

// ---------------------------------------------------------------- shared pointers, functions
template <typename T> class TSharedRef;
template <typename T>
class TSharedPtr
{
public:
	TSharedPtr() = default;
	TSharedPtr(std::nullptr_t) {}
	explicit TSharedPtr(T* P) : Ptr(P) {}
	TSharedPtr(std::shared_ptr<T> P) : Ptr(std::move(P)) {}
	template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
	TSharedPtr(const TSharedPtr<U>& O) : Ptr(O.Std()) {}
	template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
	TSharedPtr(const TSharedRef<U>& O) : Ptr(O.Std()) {}
	bool IsValid() const { return (bool)Ptr; }
	explicit operator bool() const { return IsValid(); }
	T* Get() const { return Ptr.get(); }
	T* operator->() const { return Ptr.get(); }
	T& operator*() const { return *Ptr; }
	void Reset() { Ptr.reset(); }
	TSharedRef<T> ToSharedRef() const;
	const std::shared_ptr<T>& Std() const { return Ptr; }
	bool operator==(const TSharedPtr& O) const { return Ptr == O.Ptr; }
	bool operator==(std::nullptr_t) const { return !Ptr; }
	bool operator!=(std::nullptr_t) const { return (bool)Ptr; }

private:
	std::shared_ptr<T> Ptr;
};
template <typename T>
class TSharedRef
{
public:
	TSharedRef(std::shared_ptr<T> P) : Ptr(std::move(P)) { check(Ptr); }
	template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
	TSharedRef(const TSharedRef<U>& O) : Ptr(O.Std()) {}
	T* operator->() const { return Ptr.get(); }
	T& operator*() const { return *Ptr; }
	T& Get() const { return *Ptr; }
	const std::shared_ptr<T>& Std() const { return Ptr; }

private:
	std::shared_ptr<T> Ptr;
};
template <typename T>
TSharedRef<T> TSharedPtr<T>::ToSharedRef() const { return TSharedRef<T>(Ptr); }
template <typename T, typename... ArgTypes>
TSharedRef<T> MakeShared(ArgTypes&&... Args) { return TSharedRef<T>(std::make_shared<T>(std::forward<ArgTypes>(Args)...)); }
template <typename T>
TSharedPtr<T> MakeShareable(T* P) { return TSharedPtr<T>(P); }
template <typename T> using TUniquePtr = std::unique_ptr<T>;
template <typename T, typename... ArgTypes>
TUniquePtr<T> MakeUnique(ArgTypes&&... Args) { return std::make_unique<T>(std::forward<ArgTypes>(Args)...); }

template <typename Sig> using TFunction = std::function<Sig>;
template <typename Sig> class TFunctionRef;
template <typename R, typename... ArgTypes>
class TFunctionRef<R(ArgTypes...)>
{
public:
	template <typename F, typename = std::enable_if_t<!std::is_same_v<std::decay_t<F>, TFunctionRef>>>
	TFunctionRef(F&& Fn) : Obj((void*)std::addressof(Fn)), Call([](void* O, ArgTypes... Args) -> R { return (*(std::remove_reference_t<F>*)O)(std::forward<ArgTypes>(Args)...); }) {}
	R operator()(ArgTypes... Args) const { return Call(Obj, std::forward<ArgTypes>(Args)...); }

private:
	void* Obj;
	R (*Call)(void*, ArgTypes...);
};

// ---------------------------------------------------------------- math
#define UE_DOUBLE_PI (3.141592653589793238462643383279502884197169399)

struct FMath
{
	template <typename A, typename B> static constexpr std::common_type_t<A, B> Max(A X, B Y) { return X > Y ? (std::common_type_t<A, B>)X : (std::common_type_t<A, B>)Y; }
	template <typename A, typename B> static constexpr std::common_type_t<A, B> Min(A X, B Y) { return X < Y ? (std::common_type_t<A, B>)X : (std::common_type_t<A, B>)Y; }
	template <typename T> static constexpr T Max3(T A, T B, T C) { return Max(Max(A, B), C); }
	template <typename T> static constexpr T Min3(T A, T B, T C) { return Min(Min(A, B), C); }
	template <typename T, typename L, typename H> static constexpr T Clamp(T X, L Lo, H Hi) { return X < (T)Lo ? (T)Lo : (X < (T)Hi ? X : (T)Hi); }
	template <typename T> static constexpr T Abs(T X) { return X < (T)0 ? -X : X; }
	template <typename T> static constexpr T Sign(T X) { return X > (T)0 ? (T)1 : (X < (T)0 ? (T)-1 : (T)0); }
	template <typename T> static constexpr T Square(T X) { return X * X; }
	static int32 RoundToInt(double X) { return (int32)std::floor(X + 0.5); }
	static int32 RoundToInt(float X) { return (int32)std::floor(X + 0.5f); }
	static int32 FloorToInt(double X) { return (int32)std::floor(X); }
	static int32 CeilToInt(double X) { return (int32)std::ceil(X); }
	static int32 CeilToInt32(double X) { return (int32)std::ceil(X); }
	static int32 FloorToInt32(double X) { return (int32)std::floor(X); }
	static int32 RoundToInt32(double X) { return (int32)std::floor(X + 0.5); }
	static double DegreesToRadians(double D) { return D * (3.14159265358979323846 / 180.0); }
	static double RadiansToDegrees(double R) { return R * (180.0 / 3.14159265358979323846); }
	static int32 TruncToInt(double X) { return (int32)X; }
	static double RoundToDouble(double X) { return std::floor(X + 0.5); }
	static double FloorToDouble(double X) { return std::floor(X); }
	static double Sqrt(double X) { return std::sqrt(X); }
	static double Atan2(double Y, double X) { return std::atan2(Y, X); }
	static double Atan(double X) { return std::atan(X); }
	static double Asin(double X) { return std::asin(X); }
	static double Acos(double X) { return std::acos(X); }
	static double Cos(double X) { return std::cos(X); }
	static double Sin(double X) { return std::sin(X); }
	static double Fmod(double X, double Y) { return std::fmod(X, Y); }
	static double Pow(double A, double B) { return std::pow(A, B); }
	static double Loge(double X) { return std::log(X); }
	static double Exp(double X) { return std::exp(X); }
	static double Frac(double X) { return X - std::floor(X); }
	template <typename T, typename U> static constexpr T Lerp(const T& A, const T& B, const U& Alpha) { return (T)(A + Alpha * (B - A)); }
	static bool IsNearlyEqual(double A, double B, double Tolerance = 1.e-8) { return std::abs(A - B) <= Tolerance; }
	static bool IsNearlyZero(double A, double Tolerance = 1.e-8) { return std::abs(A) <= Tolerance; }
	template <typename T> static constexpr T DivideAndRoundUp(T A, T B) { return (A + B - 1) / B; }
	template <typename T> static constexpr T DivideAndRoundDown(T A, T B) { return A / B; }
};

struct FIntPoint
{
	int32 X = 0;
	int32 Y = 0;
	constexpr FIntPoint() = default;
	constexpr FIntPoint(int32 InX, int32 InY) : X(InX), Y(InY) {}
	explicit constexpr FIntPoint(int32 V) : X(V), Y(V) {}
	static const FIntPoint ZeroValue;
	static const FIntPoint NoneValue;
	constexpr bool operator==(const FIntPoint& O) const { return X == O.X && Y == O.Y; }
	constexpr bool operator!=(const FIntPoint& O) const { return !(*this == O); }
	constexpr FIntPoint operator+(const FIntPoint& O) const { return FIntPoint(X + O.X, Y + O.Y); }
	constexpr FIntPoint operator-(const FIntPoint& O) const { return FIntPoint(X - O.X, Y - O.Y); }
	constexpr FIntPoint operator*(int32 S) const { return FIntPoint(X * S, Y * S); }
	constexpr FIntPoint operator/(int32 S) const { return FIntPoint(X / S, Y / S); }
	FIntPoint& operator+=(const FIntPoint& O) { X += O.X; Y += O.Y; return *this; }
	FIntPoint& operator-=(const FIntPoint& O) { X -= O.X; Y -= O.Y; return *this; }
	constexpr FIntPoint operator-() const { return FIntPoint(-X, -Y); }
	int32 operator[](int32 I) const { return I == 0 ? X : Y; }
	FString ToString() const { return FString::Printf("X=%d Y=%d", X, Y); }
	int32 Size() const { return (int32)std::sqrt((double)X * X + (double)Y * Y); }
	int32 SizeSquared() const { return X * X + Y * Y; }
	int32 GetMax() const { return std::max(X, Y); }
	int32 GetMin() const { return std::min(X, Y); }
};
inline constexpr FIntPoint FIntPoint::ZeroValue(0, 0);
inline constexpr FIntPoint FIntPoint::NoneValue(INDEX_NONE, INDEX_NONE);
inline uint32 GetTypeHash(const FIntPoint& P) { return HashCombine((uint32)P.X, (uint32)P.Y); }

struct FIntVector
{
	int32 X = 0;
	int32 Y = 0;
	int32 Z = 0;
	constexpr FIntVector() = default;
	constexpr FIntVector(int32 InX, int32 InY, int32 InZ) : X(InX), Y(InY), Z(InZ) {}
	explicit constexpr FIntVector(int32 V) : X(V), Y(V), Z(V) {}
	static const FIntVector ZeroValue;
	static const FIntVector NoneValue;
	constexpr bool operator==(const FIntVector& O) const { return X == O.X && Y == O.Y && Z == O.Z; }
	constexpr bool operator!=(const FIntVector& O) const { return !(*this == O); }
	constexpr FIntVector operator+(const FIntVector& O) const { return FIntVector(X + O.X, Y + O.Y, Z + O.Z); }
	constexpr FIntVector operator-(const FIntVector& O) const { return FIntVector(X - O.X, Y - O.Y, Z - O.Z); }
	constexpr FIntVector operator*(int32 S) const { return FIntVector(X * S, Y * S, Z * S); }
	constexpr FIntVector operator/(int32 S) const { return FIntVector(X / S, Y / S, Z / S); }
	FIntVector& operator+=(const FIntVector& O) { X += O.X; Y += O.Y; Z += O.Z; return *this; }
	FIntVector& operator-=(const FIntVector& O) { X -= O.X; Y -= O.Y; Z -= O.Z; return *this; }
	FString ToString() const { return FString::Printf("X=%d Y=%d Z=%d", X, Y, Z); }
};
inline constexpr FIntVector FIntVector::ZeroValue(0, 0, 0);
inline constexpr FIntVector FIntVector::NoneValue(INDEX_NONE, INDEX_NONE, INDEX_NONE);
inline uint32 GetTypeHash(const FIntVector& P) { return HashCombine(HashCombine((uint32)P.X, (uint32)P.Y), (uint32)P.Z); }

// ---------------------------------------------------------------- time
struct FPlatformTime
{
	static double Seconds()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}
};

// ---------------------------------------------------------------- logging
struct FShimLogCategory
{
	const char* Name;
};
enum class EShimVerbosity { Fatal, Error, Warning, Display, Log, Verbose, VeryVerbose };
void ShimLog(const FShimLogCategory& Category, EShimVerbosity Verbosity, const FString& Message);
#define DECLARE_LOG_CATEGORY_EXTERN(Cat, Default, Compile) extern FShimLogCategory Cat;
#define DEFINE_LOG_CATEGORY(Cat) FShimLogCategory Cat{ #Cat };
#define DEFINE_LOG_CATEGORY_STATIC(Cat, Default, Compile) static FShimLogCategory Cat{ #Cat };
#define UE_LOG(Cat, Verbosity, Fmt, ...) ShimLog(Cat, EShimVerbosity::Verbosity, FString::Printf(Fmt, ##__VA_ARGS__))

// ---------------------------------------------------------------- files and paths
struct FPaths
{
	static FString& ShimProjectDir() { static FString Dir; return Dir; }
	static FString ProjectDir() { return ShimProjectDir() / FString(""); }
	static FString ProjectSavedDir() { return ShimProjectDir() / FString("Saved/"); }
	static FString Combine(const FString& A, const FString& B) { return A / B; }
	template <typename... Rest>
	static FString Combine(const FString& A, const FString& B, const Rest&... More) { return Combine(A / B, FString(More)...); }
	static FString ConvertRelativePathToFull(const FString& P) { return P; }
	static FString GetCleanFilename(const FString& P)
	{
		const std::string& S = P.Std();
		const auto Slash = S.find_last_of("/\\");
		return FString(Slash == std::string::npos ? S : S.substr(Slash + 1));
	}
	static FString GetBaseFilename(const FString& P)
	{
		FString Clean = GetCleanFilename(P);
		int32 Dot;
		return Clean.FindLastChar('.', Dot) ? Clean.Left(Dot) : Clean;
	}
	static FString GetExtension(const FString& P)
	{
		const FString Clean = GetCleanFilename(P);
		int32 Dot;
		return Clean.FindLastChar('.', Dot) ? Clean.Mid(Dot + 1) : FString();
	}
	static FString GetPath(const FString& P)
	{
		const std::string& S = P.Std();
		const auto Slash = S.find_last_of("/\\");
		return FString(Slash == std::string::npos ? std::string() : S.substr(0, Slash));
	}
	static bool FileExists(const FString& P);
	static bool DirectoryExists(const FString& P);
};

class IFileManager
{
public:
	static IFileManager& Get() { static IFileManager Instance; return Instance; }
	bool DirectoryExists(const char* Path) const { return FPaths::DirectoryExists(FString(Path)); }
	bool MakeDirectory(const char* Path, bool bTree = false);
	bool FileExists(const char* Path) const { return FPaths::FileExists(FString(Path)); }
};

struct FFileHelper
{
	enum class EEncodingOptions { AutoDetect, ForceAnsi, ForceUnicode, ForceUTF8, ForceUTF8WithoutBOM };
	static bool LoadFileToString(FString& Out, const char* Path);
	static bool SaveStringToFile(const FString& Text, const char* Path, EEncodingOptions = EEncodingOptions::AutoDetect, void* = nullptr, uint32 = 0);
};

struct FParse
{
	// -Key=Value, Key matched case-insensitively; quoted values allowed.
	static bool Value(const char* Stream, const char* Match, FString& Out, bool bShouldStopOnSeparator = true);
	static bool Value(const char* Stream, const char* Match, int32& Out);
	static bool Value(const char* Stream, const char* Match, int64& Out);
	static bool Value(const char* Stream, const char* Match, uint64& Out);
	static bool Value(const char* Stream, const char* Match, uint32& Out);
	static bool Value(const char* Stream, const char* Match, float& Out);
	static bool Value(const char* Stream, const char* Match, double& Out);
	static bool Value(const char* Stream, const char* Match, FName& Out);
	static bool Bool(const char* Stream, const char* Match, bool& Out);
	static bool Param(const char* Stream, const char* Param);
};

template <typename T> struct TRemoveReference { using Type = typename std::remove_reference<T>::type; };
template <typename T> struct TDecay { using Type = typename std::decay<T>::type; };
template <typename T>
struct TGuardValue
{
	TGuardValue(T& InRef, const T& InValue) : Ref(InRef), Old(InRef) { Ref = InValue; }
	~TGuardValue() { Ref = Old; }
	T& Ref;
	T Old;
};
