#include "Mind/ClaudeProcess.h"
#include "Mind/MindLog.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"

#if PLATFORM_IOS
// An iPad app may not start other programs.
TUniquePtr<FClaudeProcess> FClaudeProcess::Start(const FString&, const TArray<FString>&) { return nullptr; }
FClaudeProcess::~FClaudeProcess() = default;
bool FClaudeProcess::Write(const FString&) { return false; }
bool FClaudeProcess::Read(TArray<FString>&) { return false; }
#else

#include <crt_externs.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

// Unreal's own CreateProc takes one string of arguments and cannot change the environment.

static std::string Utf8(const FString& Text) { return std::string(TCHAR_TO_UTF8(*Text)); }

/** The app's environment without anything that would point the command at another account, or tell it that it runs inside Claude Code. */
static std::vector<std::string> Environment()
{
	std::vector<std::string> Out;
	for (char** Entry = *_NSGetEnviron(); Entry && *Entry; ++Entry)
	{
		if (strncmp(*Entry, "CLAUDE", 6) != 0 && strncmp(*Entry, "ANTHROPIC", 9) != 0) Out.emplace_back(*Entry);
	}
	Out.emplace_back("CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC=1");
	Out.emplace_back("ENABLE_CLAUDEAI_MCP_SERVERS=false");
	Out.emplace_back("CLAUDE_CODE_MAX_RETRIES=1");
	return Out;
}

static std::vector<char*> Pointers(std::vector<std::string>& Texts)
{
	std::vector<char*> Out;
	for (std::string& Text : Texts) Out.push_back(Text.data());
	Out.push_back(nullptr);
	return Out;
}

TUniquePtr<FClaudeProcess> FClaudeProcess::Start(const FString& Program, const TArray<FString>& Arguments)
{
	const FString Empty = FPaths::Combine(FPlatformProcess::UserTempDir(), TEXT("viberide-mind"));
	IFileManager::Get().MakeDirectory(*Empty, true);

	int ToChild[2], FromChild[2];
	if (pipe(ToChild) != 0) return nullptr;
	if (pipe(FromChild) != 0) { close(ToChild[0]); close(ToChild[1]); return nullptr; }
	// A copy of our end in any other child would keep this one alive for ever.
	for (const int End : {ToChild[0], ToChild[1], FromChild[0], FromChild[1]}) fcntl(End, F_SETFD, FD_CLOEXEC);

	posix_spawn_file_actions_t Actions;
	posix_spawn_file_actions_init(&Actions);
	posix_spawn_file_actions_adddup2(&Actions, ToChild[0], STDIN_FILENO);
	posix_spawn_file_actions_adddup2(&Actions, FromChild[1], STDOUT_FILENO);
	posix_spawn_file_actions_addopen(&Actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addchdir_np(&Actions, Utf8(Empty).c_str());

	// Unreal ignores or blocks some signals, which children inherit.
	posix_spawnattr_t Attributes;
	posix_spawnattr_init(&Attributes);
	posix_spawnattr_setflags(&Attributes, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
	sigset_t All, None;
	sigfillset(&All);
	sigemptyset(&None);
	posix_spawnattr_setsigdefault(&Attributes, &All);
	posix_spawnattr_setsigmask(&Attributes, &None);

	std::vector<std::string> Args{Utf8(Program)}, Env = Environment();
	for (const FString& Argument : Arguments) Args.push_back(Utf8(Argument));
	pid_t Pid = 0;
	const int Error = posix_spawn(&Pid, Args[0].c_str(), &Actions, &Attributes, Pointers(Args).data(), Pointers(Env).data());
	posix_spawn_file_actions_destroy(&Actions);
	posix_spawnattr_destroy(&Attributes);
	close(ToChild[0]);
	close(FromChild[1]);
	if (Error != 0)
	{
		UE_LOG(LogVibeRideMind, Warning, TEXT("Could not start %s: %hs"), *Program, strerror(Error));
		close(ToChild[1]);
		close(FromChild[0]);
		return nullptr;
	}

	fcntl(ToChild[1], F_SETNOSIGPIPE, 1);
	fcntl(ToChild[1], F_SETFL, O_NONBLOCK);
	fcntl(FromChild[0], F_SETFL, O_NONBLOCK);
	TUniquePtr<FClaudeProcess> Process(new FClaudeProcess);
	Process->Pid = Pid;
	Process->In = ToChild[1];
	Process->Out = FromChild[0];
	return Process;
}

FClaudeProcess::~FClaudeProcess()
{
	close(In);
	close(Out);
	kill(Pid, SIGTERM);
	if (waitpid(Pid, nullptr, WNOHANG) != 0) return;
	// Its number stays taken until it is waited for, so the second signal cannot hit a stranger.
	// Not an Unreal thread and no Unreal calls: at quitting this may still run when the engine is gone.
	const pid_t Child = Pid;
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		for (int i = 0; i < 30; ++i)
		{
			if (waitpid(Child, nullptr, WNOHANG) != 0) return;
			usleep(100000);
		}
		kill(Child, SIGKILL);
		waitpid(Child, nullptr, 0);
	});
}

bool FClaudeProcess::Write(const FString& Text)
{
	const std::string Bytes = Utf8(Text);
	// A sentence is far smaller than the pipe, so it goes in at once or not at all.
	return write(In, Bytes.data(), Bytes.size()) == ssize_t(Bytes.size());
}

bool FClaudeProcess::Read(TArray<FString>& Lines)
{
	ANSICHAR Buffer[16384];
	for (;;)
	{
		const ssize_t Num = read(Out, Buffer, sizeof(Buffer));
		if (Num < 0 && errno == EINTR) continue;
		if (Num < 0) return errno == EAGAIN;
		if (Num == 0) return false;
		// Only whole lines are decoded: a read may end inside an accented letter.
		for (ssize_t i = 0; i < Num; ++i)
		{
			if (Buffer[i] != '\n') { Partial.Add(Buffer[i]); continue; }
			Partial.Add('\0');
			Lines.Add(UTF8_TO_TCHAR(Partial.GetData()));
			Partial.Reset();
		}
	}
}
#endif
