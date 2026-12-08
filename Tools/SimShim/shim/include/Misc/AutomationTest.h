// SimShim: just enough of UE's automation framework to run IMPLEMENT_SIMPLE_AUTOMATION_TEST tests.
#pragma once
#include "CoreMinimal.h"
#include <sstream>

namespace EAutomationTestFlags_ { enum Type : uint32 { EditorContext = 1, EngineFilter = 2, ProductFilter = 4, SmokeFilter = 8, ApplicationContextMask = 16 }; }
struct EAutomationTestFlags
{
	static constexpr uint32 EditorContext = 1, ClientContext = 2, ServerContext = 4, CommandletContext = 8, EngineFilter = 16, ProductFilter = 32, SmokeFilter = 64, ApplicationContextMask = 15;
};

template <typename T> std::string ShimToText(const T& V)
{
	if constexpr (std::is_same_v<T, FString>) { return V.Std(); }
	else if constexpr (std::is_same_v<T, FName>) { return V.ToString().Std(); }
	else if constexpr (std::is_enum_v<T>) { return std::to_string((long long)(std::underlying_type_t<T>)V); }
	else if constexpr (std::is_arithmetic_v<T>) { std::ostringstream S; S << +V; return S.str(); }
	else if constexpr (std::is_convertible_v<T, const char*>) { return std::string((const char*)V); }
	else if constexpr (std::is_same_v<T, FIntPoint>) { return V.ToString().Std(); }
	else { return "<value>"; }
}

class FAutomationTestBase
{
public:
	FAutomationTestBase(const char* InName, const char* InPath);
	virtual ~FAutomationTestBase() = default;
	virtual bool RunTest(const FString& Parameters) = 0;

	const FString& GetTestName() const { return Path; }
	void AddError(const FString& Msg, int32 = 0) { Errors.Add(Msg); }
	void AddWarning(const FString& Msg, int32 = 0) { Warnings.Add(Msg); }
	void AddInfo(const FString& Msg, int32 = 0) { Infos.Add(Msg); }
	bool HasAnyErrors() const { return Errors.Num() > 0; }

	bool TestTrue(const FString& What, bool bValue) { if (!bValue) { AddError(FString::Printf("Expected '%s' to be true.", *What)); } return bValue; }
	bool TestFalse(const FString& What, bool bValue) { if (bValue) { AddError(FString::Printf("Expected '%s' to be false.", *What)); } return !bValue; }
	template <typename T> bool TestNull(const FString& What, const T* P) { if (P) { AddError(FString::Printf("Expected '%s' to be null.", *What)); return false; } return true; }
	template <typename T> bool TestNotNull(const FString& What, const T* P) { if (!P) { AddError(FString::Printf("Expected '%s' to be not null.", *What)); return false; } return true; }
	template <typename T> bool TestValid(const FString& What, const TSharedPtr<T>& P) { return TestTrue(What, P.IsValid()); }

	template <typename A, typename B>
	bool TestEqual(const FString& What, const A& Actual, const B& Expected)
	{
		bool bOk;
		if constexpr (std::is_floating_point_v<A> || std::is_floating_point_v<B>) { bOk = std::abs((double)Actual - (double)Expected) <= 1.e-4; }
		else if constexpr (std::is_convertible_v<A, const char*> || std::is_convertible_v<B, const char*>) { bOk = FString(Actual).Equals(FString(Expected), ESearchCase::CaseSensitive); }
		else if constexpr (std::is_same_v<A, FString> && std::is_same_v<B, FString>) { bOk = Actual.Equals(Expected, ESearchCase::CaseSensitive); }
		else { bOk = Actual == Expected; }
		if (!bOk) { AddError(FString::Printf("Expected '%s' to be %s, but it was %s.", *What, ShimToText(Expected).c_str(), ShimToText(Actual).c_str())); }
		return bOk;
	}
	template <typename A>
	bool TestEqual(const FString& What, const A& Actual, const A& Expected, double Tolerance)
	{
		const bool bOk = std::abs((double)Actual - (double)Expected) <= Tolerance;
		if (!bOk) { AddError(FString::Printf("Expected '%s' to be %s, but it was %s (tolerance %g).", *What, ShimToText(Expected).c_str(), ShimToText(Actual).c_str(), Tolerance)); }
		return bOk;
	}
	bool TestEqual(const FString& What, double Actual, double Expected, double Tolerance)
	{
		const bool bOk = std::abs(Actual - Expected) <= Tolerance;
		if (!bOk) { AddError(FString::Printf("Expected '%s' to be %g, but it was %g (tolerance %g).", *What, Expected, Actual, Tolerance)); }
		return bOk;
	}
	template <typename A, typename B>
	bool TestNotEqual(const FString& What, const A& Actual, const B& Expected)
	{
		const bool bOk = !(Actual == Expected);
		if (!bOk) { AddError(FString::Printf("Expected '%s' to differ from %s.", *What, ShimToText(Expected).c_str())); }
		return bOk;
	}

	FString Name;
	FString Path;
	TArray<FString> Errors;
	TArray<FString> Warnings;
	TArray<FString> Infos;
};

TArray<FAutomationTestBase*>& ShimAutomationRegistry();

#define IMPLEMENT_SIMPLE_AUTOMATION_TEST(TClass, PrettyName, TFlags) \
	class TClass : public FAutomationTestBase \
	{ \
	public: \
		TClass(const char* InName) : FAutomationTestBase(InName, PrettyName) {} \
		virtual bool RunTest(const FString& Parameters) override; \
	}; \
	namespace { TClass SHIM_CONCAT(TClass, _Instance)(#TClass); }
