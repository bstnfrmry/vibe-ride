#pragma once
#include "CoreMinimal.h"
#include <sys/types.h>

/** One claude command waiting for one sentence. It ends when its input closes, so it cannot outlive the app, even after a crash. */
class FClaudeProcess
{
public:
	/** Null if it could not be started. */
	static TUniquePtr<FClaudeProcess> Start(const FString& Program, const TArray<FString>& Arguments);
	~FClaudeProcess();

	/** False if the process is gone. */
	bool Write(const FString& Text);
	/** Adds the complete lines that have arrived. False once the output has ended. Never waits. */
	bool Read(TArray<FString>& Lines);
	double Age() const { return FPlatformTime::Seconds() - Born; }

private:
	FClaudeProcess() = default;
	pid_t Pid = 0;
	int In = -1, Out = -1;
	TArray<ANSICHAR> Partial;
	double Born = FPlatformTime::Seconds();
};
