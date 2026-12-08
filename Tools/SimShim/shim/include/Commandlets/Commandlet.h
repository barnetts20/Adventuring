#pragma once
#include "CoreMinimal.h"
#define UCLASS(...)
#define GENERATED_BODY()
class UCommandlet
{
public:
	virtual ~UCommandlet() = default;
	virtual int32 Main(const FString& Params) { return 0; }
	bool IsClient = true;
	bool IsServer = true;
	bool IsEditor = false;
	bool LogToConsole = false;
	bool ShowErrorCount = false;
};
