// SimShim runtime: logging, files, paths, command-line parsing, Json parsing and the test registry.
#include "CoreMinimal.h"
#include "ShimJson.h"
#include "Misc/AutomationTest.h"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

void ShimCheckFailed(const char* Expr, const char* File, int Line, const char* Message)
{
	std::fprintf(stderr, "check(%s) failed at %s:%d %s\n", Expr, File, Line, Message ? Message : "");
	std::fflush(stdout);
	std::abort();
}

int32 GShimErrorCount = 0;
int32 GShimWarningCount = 0;
bool GShimQuietLog = false;

void ShimLog(const FShimLogCategory& Category, EShimVerbosity Verbosity, const FString& Message)
{
	const char* V = "";
	switch (Verbosity)
	{
	case EShimVerbosity::Fatal: V = "Fatal: "; ++GShimErrorCount; break;
	case EShimVerbosity::Error: V = "Error: "; ++GShimErrorCount; break;
	case EShimVerbosity::Warning: V = "Warning: "; ++GShimWarningCount; break;
	case EShimVerbosity::Verbose:
	case EShimVerbosity::VeryVerbose: return;
	default: break;
	}
	if (GShimQuietLog && Verbosity > EShimVerbosity::Warning) { return; }
	std::printf("%s: %s%s\n", Category.Name, V, *Message);
	if (Verbosity == EShimVerbosity::Fatal) { std::fflush(stdout); std::abort(); }
}

bool FPaths::FileExists(const FString& P) { std::error_code E; return fs::is_regular_file(fs::path(P.Std()), E); }
bool FPaths::DirectoryExists(const FString& P) { std::error_code E; return fs::is_directory(fs::path(P.Std()), E); }
bool IFileManager::MakeDirectory(const char* Path, bool bTree)
{
	std::error_code E;
	if (bTree) { fs::create_directories(fs::path(Path), E); }
	else { fs::create_directory(fs::path(Path), E); }
	return fs::is_directory(fs::path(Path), E);
}

bool FFileHelper::LoadFileToString(FString& Out, const char* Path)
{
	std::ifstream In(Path, std::ios::binary);
	if (!In) { return false; }
	std::ostringstream S;
	S << In.rdbuf();
	std::string Text = S.str();
	if (Text.size() >= 3 && (uint8)Text[0] == 0xEF && (uint8)Text[1] == 0xBB && (uint8)Text[2] == 0xBF) { Text.erase(0, 3); }
	Out = FString(Text);
	return true;
}

bool FFileHelper::SaveStringToFile(const FString& Text, const char* Path, EEncodingOptions, void*, uint32)
{
	std::error_code E;
	const fs::path P(Path);
	if (P.has_parent_path()) { fs::create_directories(P.parent_path(), E); }
	std::ofstream Out(Path, std::ios::binary);
	if (!Out) { return false; }
	Out << Text.Std();
	return (bool)Out;
}

// ---------------------------------------------------------------- FParse
namespace
{
	const char* FindMatch(const char* Stream, const char* Match)
	{
		const std::string S = FString(Stream).ToLower().Std();
		const std::string M = FString(Match).ToLower().Std();
		std::size_t Pos = 0;
		while ((Pos = S.find(M, Pos)) != std::string::npos)
		{
			if (Pos == 0 || !std::isalnum((unsigned char)S[Pos - 1])) { return Stream + Pos + M.size(); }
			++Pos;
		}
		return nullptr;
	}
}

bool FParse::Value(const char* Stream, const char* Match, FString& Out, bool bShouldStopOnSeparator)
{
	const char* P = FindMatch(Stream, Match);
	if (!P) { return false; }
	std::string V;
	if (*P == '"')
	{
		++P;
		while (*P && *P != '"') { V += *P++; }
	}
	else
	{
		while (*P && !std::isspace((unsigned char)*P) && !(bShouldStopOnSeparator && (*P == ',' || *P == ')'))) { V += *P++; }
	}
	Out = FString(V);
	return true;
}
bool FParse::Value(const char* Stream, const char* Match, int32& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = (int32)std::strtol(*V, nullptr, 10); return true; }
bool FParse::Value(const char* Stream, const char* Match, uint32& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = (uint32)std::strtoul(*V, nullptr, 10); return true; }
bool FParse::Value(const char* Stream, const char* Match, int64& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = (int64)std::strtoll(*V, nullptr, 10); return true; }
bool FParse::Value(const char* Stream, const char* Match, uint64& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = (uint64)std::strtoull(*V, nullptr, 10); return true; }
bool FParse::Value(const char* Stream, const char* Match, float& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = (float)std::atof(*V); return true; }
bool FParse::Value(const char* Stream, const char* Match, double& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = std::atof(*V); return true; }
bool FParse::Value(const char* Stream, const char* Match, FName& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = FName(V); return true; }
bool FParse::Bool(const char* Stream, const char* Match, bool& Out) { FString V; if (!Value(Stream, Match, V)) { return false; } Out = V.ToBool(); return true; }
bool FParse::Param(const char* Stream, const char* Param)
{
	const std::string S = FString(Stream).ToLower().Std();
	const std::string M = FString(Param).ToLower().Std();
	std::size_t Pos = 0;
	while ((Pos = S.find(M, Pos)) != std::string::npos)
	{
		const bool bLead = Pos > 0 && (S[Pos - 1] == '-' || S[Pos - 1] == '/') && (Pos == 1 || std::isspace((unsigned char)S[Pos - 2]));
		const std::size_t End = Pos + M.size();
		const bool bTrail = End == S.size() || std::isspace((unsigned char)S[End]) || S[End] == '=';
		if (bLead && bTrail) { return true; }
		++Pos;
	}
	return false;
}

// ---------------------------------------------------------------- Json
bool FJsonValue::TryGetString(FString& Out) const
{
	switch (Type)
	{
	case EJson::String: Out = Str; return true;
	case EJson::Number:
		Out = (std::floor(Num) == Num && std::abs(Num) < 1e15) ? FString::Printf("%lld", (long long)Num) : FString::SanitizeFloat(Num);
		return true;
	case EJson::Boolean: Out = Bool ? "true" : "false"; return true;
	default: return false;
	}
}
bool FJsonValue::TryGetNumber(double& Out) const
{
	switch (Type)
	{
	case EJson::Number: Out = Num; return true;
	case EJson::String: if (Str.IsNumeric()) { Out = std::atof(*Str); return true; } return false;
	case EJson::Boolean: Out = Bool ? 1.0 : 0.0; return true;
	default: return false;
	}
}
bool FJsonValue::TryGetBool(bool& Out) const
{
	switch (Type)
	{
	case EJson::Boolean: Out = Bool; return true;
	case EJson::Number: Out = Num != 0.0; return true;
	case EJson::String: Out = Str.ToBool(); return true;
	default: return false;
	}
}

namespace
{
	struct FJsonParser
	{
		const std::string& S;
		std::size_t P = 0;
		FString Error;
		explicit FJsonParser(const std::string& In) : S(In) {}

		void Ws()
		{
			while (P < S.size())
			{
				if (std::isspace((unsigned char)S[P])) { ++P; }
				else if (S.compare(P, 2, "//") == 0) { while (P < S.size() && S[P] != '\n') { ++P; } }
				else { break; }
			}
		}
		bool Fail(const char* Msg)
		{
			if (Error.IsEmpty())
			{
				int Line = 1, Col = 1;
				for (std::size_t I = 0; I < P && I < S.size(); ++I) { if (S[I] == '\n') { ++Line; Col = 1; } else { ++Col; } }
				Error = FString::Printf("%s at line %d col %d", Msg, Line, Col);
			}
			return false;
		}
		bool ParseString(FString& Out)
		{
			if (S[P] != '"') { return Fail("expected string"); }
			++P;
			std::string V;
			while (P < S.size() && S[P] != '"')
			{
				char C = S[P++];
				if (C == '\\')
				{
					if (P >= S.size()) { return Fail("bad escape"); }
					const char E = S[P++];
					switch (E)
					{
					case 'n': V += '\n'; break;
					case 't': V += '\t'; break;
					case 'r': V += '\r'; break;
					case 'b': V += '\b'; break;
					case 'f': V += '\f'; break;
					case 'u':
					{
						if (P + 4 > S.size()) { return Fail("bad \\u escape"); }
						const unsigned Code = (unsigned)std::strtoul(S.substr(P, 4).c_str(), nullptr, 16);
						P += 4;
						if (Code < 0x80) { V += (char)Code; }
						else if (Code < 0x800) { V += (char)(0xC0 | (Code >> 6)); V += (char)(0x80 | (Code & 0x3F)); }
						else { V += (char)(0xE0 | (Code >> 12)); V += (char)(0x80 | ((Code >> 6) & 0x3F)); V += (char)(0x80 | (Code & 0x3F)); }
						break;
					}
					default: V += E; break;
					}
				}
				else { V += C; }
			}
			if (P >= S.size()) { return Fail("unterminated string"); }
			++P;
			Out = FString(V);
			return true;
		}
		bool ParseValue(TSharedPtr<FJsonValue>& Out)
		{
			Ws();
			if (P >= S.size()) { return Fail("unexpected end"); }
			auto V = std::make_shared<FJsonValue>();
			const char C = S[P];
			if (C == '{')
			{
				V->Type = EJson::Object;
				TSharedPtr<FJsonObject> O;
				if (!ParseObject(O)) { return false; }
				V->Obj = O;
			}
			else if (C == '[')
			{
				V->Type = EJson::Array;
				++P;
				Ws();
				if (P < S.size() && S[P] == ']') { ++P; }
				else
				{
					for (;;)
					{
						TSharedPtr<FJsonValue> Item;
						if (!ParseValue(Item)) { return false; }
						V->Arr.Add(Item);
						Ws();
						if (P < S.size() && S[P] == ',') { ++P; continue; }
						if (P < S.size() && S[P] == ']') { ++P; break; }
						return Fail("expected , or ]");
					}
				}
			}
			else if (C == '"') { V->Type = EJson::String; if (!ParseString(V->Str)) { return false; } }
			else if (S.compare(P, 4, "true") == 0) { V->Type = EJson::Boolean; V->Bool = true; P += 4; }
			else if (S.compare(P, 5, "false") == 0) { V->Type = EJson::Boolean; V->Bool = false; P += 5; }
			else if (S.compare(P, 4, "null") == 0) { V->Type = EJson::Null; P += 4; }
			else if (C == '-' || std::isdigit((unsigned char)C))
			{
				char* End = nullptr;
				V->Type = EJson::Number;
				V->Num = std::strtod(S.c_str() + P, &End);
				if (End == S.c_str() + P) { return Fail("bad number"); }
				P = End - S.c_str();
			}
			else { return Fail("unexpected character"); }
			Out = TSharedPtr<FJsonValue>(V);
			return true;
		}
		bool ParseObject(TSharedPtr<FJsonObject>& Out)
		{
			Ws();
			if (P >= S.size() || S[P] != '{') { return Fail("expected {"); }
			++P;
			auto O = std::make_shared<FJsonObject>();
			Ws();
			if (P < S.size() && S[P] == '}') { ++P; Out = TSharedPtr<FJsonObject>(O); return true; }
			for (;;)
			{
				Ws();
				FString Key;
				if (P >= S.size() || !ParseString(Key)) { return Fail("expected key"); }
				Ws();
				if (P >= S.size() || S[P] != ':') { return Fail("expected :"); }
				++P;
				TSharedPtr<FJsonValue> Value;
				if (!ParseValue(Value)) { return false; }
				O->Values.Add(Key, Value);
				Ws();
				if (P < S.size() && S[P] == ',') { ++P; continue; }
				if (P < S.size() && S[P] == '}') { ++P; break; }
				return Fail("expected , or }");
			}
			Out = TSharedPtr<FJsonObject>(O);
			return true;
		}
	};
}

bool FJsonSerializer::Deserialize(const TSharedRef<TJsonReader<>>& Reader, TSharedPtr<FJsonObject>& OutObject)
{
	FJsonParser Parser(Reader->Text.Std());
	if (!Parser.ParseObject(OutObject))
	{
		Reader->Error = Parser.Error;
		OutObject.Reset();
		return false;
	}
	Parser.Ws();
	return true;
}

bool FJsonSerializer::Deserialize(const TSharedRef<TJsonReader<>>& Reader, TArray<TSharedPtr<FJsonValue>>& OutArray)
{
	OutArray.Reset();
	FJsonParser Parser(Reader->Text.Std());
	Parser.Ws();
	TSharedPtr<FJsonValue> Value;
	if (!Parser.ParseValue(Value) || !Value.IsValid() || Value->Type != EJson::Array)
	{
		Reader->Error = Parser.Error.IsEmpty() ? FString("expected array") : Parser.Error;
		return false;
	}
	OutArray = Value->Arr;
	return true;
}

// ---------------------------------------------------------------- tests
TArray<FAutomationTestBase*>& ShimAutomationRegistry() { static TArray<FAutomationTestBase*> R; return R; }
FAutomationTestBase::FAutomationTestBase(const char* InName, const char* InPath) : Name(InName), Path(InPath) { ShimAutomationRegistry().Add(this); }

// ---------------------------------------------------------------- Json writing
namespace ShimJson
{
	static void WriteString(const FString& S, FString& Out)
	{
		Out += '"';
		for (const char C : std::string(*S))
		{
			switch (C)
			{
			case '"': Out += "\\\""; break;
			case '\\': Out += "\\\\"; break;
			case '\n': Out += "\\n"; break;
			case '\r': Out += "\\r"; break;
			case '\t': Out += "\\t"; break;
			default: Out += C; break;
			}
		}
		Out += '"';
	}
	static void WriteValue(const FJsonValue& V, FString& Out)
	{
		switch (V.Type)
		{
		case EJson::String: WriteString(V.Str, Out); break;
		case EJson::Number: { char B[64]; std::snprintf(B, sizeof(B), "%.17g", V.Num); Out += B; break; }
		case EJson::Boolean: Out += V.Bool ? "true" : "false"; break;
		case EJson::Array:
			Out += '[';
			for (int32 I = 0; I < V.Arr.Num(); ++I) { if (I) { Out += ','; } if (V.Arr[I].IsValid()) { WriteValue(*V.Arr[I], Out); } else { Out += "null"; } }
			Out += ']';
			break;
		case EJson::Object: if (V.Obj.IsValid()) { WriteObject(*V.Obj, Out); } else { Out += "null"; } break;
		default: Out += "null"; break;
		}
	}
	void WriteArray(const TArray<TSharedPtr<FJsonValue>>& Arr, FString& Out)
	{
		Out += '[';
		for (int32 I = 0; I < Arr.Num(); ++I) { if (I) { Out += ','; } if (Arr[I].IsValid()) { WriteValue(*Arr[I], Out); } else { Out += "null"; } }
		Out += ']';
	}
	void WriteObject(const FJsonObject& Obj, FString& Out)
	{
		Out += '{';
		bool bFirst = true;
		for (const auto& Pair : Obj.Values)
		{
			if (!bFirst) { Out += ','; }
			bFirst = false;
			WriteString(Pair.Key, Out);
			Out += ':';
			if (Pair.Value.IsValid()) { WriteValue(*Pair.Value, Out); } else { Out += "null"; }
		}
		Out += '}';
	}
}
