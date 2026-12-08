// SimShim: minimal Json DOM + reader following UE's FJsonObject/FJsonValue conversion rules.
#pragma once
#include "CoreMinimal.h"

enum class EJson { None, Null, String, Number, Boolean, Array, Object };
class FJsonObject;

class FJsonValue
{
public:
	EJson Type = EJson::Null;
	FString Str;
	double Num = 0.0;
	bool Bool = false;
	TArray<TSharedPtr<FJsonValue>> Arr;
	TSharedPtr<FJsonObject> Obj;

	bool TryGetString(FString& Out) const;
	bool TryGetNumber(double& Out) const;
	bool TryGetNumber(int32& Out) const { double D; if (!TryGetNumber(D)) { return false; } Out = (int32)std::lround(D); return true; }
	bool TryGetNumber(int64& Out) const { double D; if (!TryGetNumber(D)) { return false; } Out = (int64)std::llround(D); return true; }
	bool TryGetNumber(float& Out) const { double D; if (!TryGetNumber(D)) { return false; } Out = (float)D; return true; }
	bool TryGetBool(bool& Out) const;
	bool TryGetArray(const TArray<TSharedPtr<FJsonValue>>*& Out) const { if (Type != EJson::Array) { return false; } Out = &Arr; return true; }
	bool TryGetObject(const TSharedPtr<FJsonObject>*& Out) const { if (Type != EJson::Object) { return false; } Out = &Obj; return true; }
	FString AsString() const { FString S; TryGetString(S); return S; }
	double AsNumber() const { double D = 0; TryGetNumber(D); return D; }
	bool AsBool() const { bool B = false; TryGetBool(B); return B; }
	const TArray<TSharedPtr<FJsonValue>>& AsArray() const { return Arr; }
	TSharedPtr<FJsonObject> AsObject() const { return Obj; }
	bool IsNull() const { return Type == EJson::Null || Type == EJson::None; }
};

class FJsonObject
{
public:
	TMap<FString, TSharedPtr<FJsonValue>> Values;

	TSharedPtr<FJsonValue> TryGetField(const FString& Name) const { const TSharedPtr<FJsonValue>* V = Values.Find(Name); return V ? *V : TSharedPtr<FJsonValue>(); }
	bool HasField(const FString& Name) const { return Values.Contains(Name); }
	FString GetStringField(const FString& Name) const { FString Out; TryGetStringField(Name, Out); return Out; }
	bool TryGetStringField(const FString& Name, FString& Out) const { auto V = TryGetField(Name); return V.IsValid() && V->TryGetString(Out); }
	bool TryGetNumberField(const FString& Name, double& Out) const { auto V = TryGetField(Name); return V.IsValid() && V->TryGetNumber(Out); }
	bool TryGetNumberField(const FString& Name, int32& Out) const { auto V = TryGetField(Name); return V.IsValid() && V->TryGetNumber(Out); }
	bool TryGetNumberField(const FString& Name, int64& Out) const { auto V = TryGetField(Name); return V.IsValid() && V->TryGetNumber(Out); }
	bool TryGetNumberField(const FString& Name, float& Out) const { auto V = TryGetField(Name); return V.IsValid() && V->TryGetNumber(Out); }
	bool TryGetBoolField(const FString& Name, bool& Out) const { auto V = TryGetField(Name); return V.IsValid() && V->TryGetBool(Out); }
	bool TryGetArrayField(const FString& Name, const TArray<TSharedPtr<FJsonValue>>*& Out) const { const TSharedPtr<FJsonValue>* V = Values.Find(Name); return V && V->IsValid() && (*V)->TryGetArray(Out); }
	bool TryGetObjectField(const FString& Name, const TSharedPtr<FJsonObject>*& Out) const { const TSharedPtr<FJsonValue>* V = Values.Find(Name); return V && V->IsValid() && (*V)->TryGetObject(Out); }
	void SetField(const FString& Name, const TSharedPtr<FJsonValue>& V) { Values.Add(Name, V); }
	void RemoveField(const FString& Name) { Values.Remove(Name); }
	inline void SetStringField(const FString& Name, const FString& V);
	inline void SetNumberField(const FString& Name, double V);
	inline void SetBoolField(const FString& Name, bool V);
	inline void SetArrayField(const FString& Name, const TArray<TSharedPtr<FJsonValue>>& V);
	inline void SetObjectField(const FString& Name, const TSharedPtr<FJsonObject>& V);
};

class FJsonValueString : public FJsonValue { public: explicit FJsonValueString(const FString& V) { Type = EJson::String; Str = V; } };
class FJsonValueNumber : public FJsonValue { public: explicit FJsonValueNumber(double V) { Type = EJson::Number; Num = V; } };
class FJsonValueBoolean : public FJsonValue { public: explicit FJsonValueBoolean(bool V) { Type = EJson::Boolean; Bool = V; } };
class FJsonValueArray : public FJsonValue { public: explicit FJsonValueArray(const TArray<TSharedPtr<FJsonValue>>& V) { Type = EJson::Array; Arr = V; } };
class FJsonValueObject : public FJsonValue { public: explicit FJsonValueObject(const TSharedPtr<FJsonObject>& V) { Type = EJson::Object; Obj = V; } };
class FJsonValueNull : public FJsonValue { public: FJsonValueNull() { Type = EJson::Null; } };
inline void FJsonObject::SetStringField(const FString& Name, const FString& V) { Values.Add(Name, MakeShared<FJsonValueString>(V)); }
inline void FJsonObject::SetNumberField(const FString& Name, double V) { Values.Add(Name, MakeShared<FJsonValueNumber>(V)); }
inline void FJsonObject::SetBoolField(const FString& Name, bool V) { Values.Add(Name, MakeShared<FJsonValueBoolean>(V)); }
inline void FJsonObject::SetArrayField(const FString& Name, const TArray<TSharedPtr<FJsonValue>>& V) { Values.Add(Name, MakeShared<FJsonValueArray>(V)); }
inline void FJsonObject::SetObjectField(const FString& Name, const TSharedPtr<FJsonObject>& V) { Values.Add(Name, MakeShared<FJsonValueObject>(V)); }

template <typename CharType = TCHAR>
class TJsonReader
{
public:
	explicit TJsonReader(const FString& InText) : Text(InText) {}
	const FString& GetErrorMessage() const { return Error; }
	FString Text;
	FString Error;
};

template <typename CharType = TCHAR>
class TJsonReaderFactory
{
public:
	static TSharedRef<TJsonReader<CharType>> Create(const FString& Text) { return MakeShared<TJsonReader<CharType>>(Text); }
};


// ---- Writing (SimShim): condensed output only, enough for FJsonSerializer::Serialize of a DOM.
template <typename CharType = TCHAR> struct TCondensedJsonPrintPolicy {};
template <typename CharType = TCHAR> struct TPrettyJsonPrintPolicy {};
template <typename CharType = TCHAR, typename PrintPolicy = TPrettyJsonPrintPolicy<CharType>>
class TJsonWriter
{
public:
	explicit TJsonWriter(FString* InOut) : Out(InOut) {}
	FString* Out = nullptr;
	bool Close() { return true; }
};
template <typename CharType = TCHAR, typename PrintPolicy = TPrettyJsonPrintPolicy<CharType>>
class TJsonWriterFactory
{
public:
	static TSharedRef<TJsonWriter<CharType, PrintPolicy>> Create(FString* Out) { return MakeShared<TJsonWriter<CharType, PrintPolicy>>(Out); }
};
namespace ShimJson { void WriteObject(const FJsonObject& Obj, FString& Out); void WriteArray(const TArray<TSharedPtr<FJsonValue>>& Arr, FString& Out); }
template <typename CharType, typename PrintPolicy>
inline bool ShimSerialize(const TSharedRef<FJsonObject>& Obj, const TSharedRef<TJsonWriter<CharType, PrintPolicy>>& W)
{
	if (W->Out) { ShimJson::WriteObject(*Obj, *W->Out); }
	return true;
}

struct FJsonSerializer
{
	static bool Deserialize(const TSharedRef<TJsonReader<>>& Reader, TSharedPtr<FJsonObject>& OutObject);
	template <typename CharType, typename PrintPolicy>
	static bool Serialize(const TSharedRef<FJsonObject>& Obj, const TSharedRef<TJsonWriter<CharType, PrintPolicy>>& W) { return ShimSerialize(Obj, W); }
	static bool Deserialize(const TSharedRef<TJsonReader<>>& Reader, TArray<TSharedPtr<FJsonValue>>& OutArray);
	template <typename CharType, typename PrintPolicy>
	static bool Serialize(const TArray<TSharedPtr<FJsonValue>>& Arr, const TSharedRef<TJsonWriter<CharType, PrintPolicy>>& W) { if (W->Out) { ShimJson::WriteArray(Arr, *W->Out); } return true; }
};
