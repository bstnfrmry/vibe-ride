#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Mind/MindImpl.h"
#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

#include <arpa/inet.h>
#include <atomic>
#include <mutex>
#include <signal.h>
#include <stdlib.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#define MIND_TEST(Class, Name) IMPLEMENT_SIMPLE_AUTOMATION_TEST(Class, "VibeRide.Mind." Name, EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

static FString TestFile(const TCHAR* Name) { return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Tests/Mind") / Name); }

static Wire::FPrompt SudokuPrompt()
{
	FString Text, Schema;
	FFileHelper::LoadFileToString(Text, *TestFile(TEXT("sudoku.json")));
	TSharedPtr<FJsonObject> Game;
	Wire::FPrompt Out;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Game)) return Out;
	Out.Briefing = Game->GetStringField(TEXT("briefing"));
	for (const auto& Tool : Game->GetArrayField(TEXT("tools")))
	{
		const auto& Fields = Tool->AsObject();
		Schema.Reset();
		FJsonSerializer::Serialize(Fields->GetObjectField(TEXT("schema")).ToSharedRef(), TJsonWriterFactory<>::Create(&Schema));
		Out.Tools.Add({Fields->GetStringField(TEXT("name")), Fields->GetStringField(TEXT("description")), Schema});
	}
	return Out;
}

static FString Names(const TArray<FToolCall>& Calls)
{
	FString Out;
	for (const FToolCall& Call : Calls)
	{
		FString Args;
		FJsonSerializer::Serialize(Call.Args.ToSharedRef(), TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Args));
		Out += Call.Name + Args;
	}
	return Out;
}

/** Asks and waits, turning the engine's tickers by hand. */
struct FMindBench
{
	TSharedPtr<FMindImpl> Mind = MakeShared<FMindImpl>();
	TArray<FString> Heard; // "sentence: calls or problem", in the order of the answers

	explicit FMindBench(const FMindSettings& Settings)
	{
		const Wire::FPrompt Prompt = SudokuPrompt();
		Mind->Start(Settings, Prompt.Briefing, Prompt.Tools);
	}
	~FMindBench() { if (Mind) Mind->Close(); }
	void Ask(const FString& Said)
	{
		Mind->Ask(Said, [this, Said](const TArray<FToolCall>& Calls, const FString& Problem, double) { Heard.Add(Said + TEXT(": ") + Names(Calls) + Problem); });
	}
	static void Pump(double Seconds, TFunctionRef<bool()> Until)
	{
		for (const double End = FPlatformTime::Seconds() + Seconds; FPlatformTime::Seconds() < End && !Until();)
		{
			FTSTicker::GetCoreTicker().Tick(0.01f);
			FPlatformProcess::Sleep(0.01f);
		}
	}
	FString Answer(const FString& Said)
	{
		Heard.Reset();
		Ask(Said);
		Pump(10, [this] { return Heard.Num() > 0; });
		return Heard.Num() > 0 ? Heard[0].RightChop(Said.Len() + 2) : TEXT("nothing came");
	}
};

/** A web server on this Mac that gives prepared replies, one connection at a time each on its own thread. */
struct FFakeClaude
{
	int Socket = -1;
	int32 Port = 0;
	std::atomic<bool> bStop{false};
	std::atomic<int32> Posts{0};
	std::mutex Lock;
	std::vector<std::string> Replies; // "status body", the last one repeats
	std::string LastRequest;
	std::thread Thread;
	std::vector<std::thread> Clients;

	FFakeClaude()
	{
		Socket = socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in Address{};
		Address.sin_family = AF_INET;
		Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		socklen_t Size = sizeof(Address);
		bind(Socket, reinterpret_cast<sockaddr*>(&Address), Size);
		listen(Socket, 8);
		getsockname(Socket, reinterpret_cast<sockaddr*>(&Address), &Size);
		Port = ntohs(Address.sin_port);
		Thread = std::thread([this]
		{
			while (!bStop)
			{
				fd_set Set;
				FD_ZERO(&Set);
				FD_SET(Socket, &Set);
				timeval Wait{0, 50000};
				if (select(Socket + 1, &Set, nullptr, nullptr, &Wait) <= 0) continue;
				const int Client = accept(Socket, nullptr, nullptr);
				if (Client >= 0) Clients.emplace_back([this, Client] { Serve(Client); });
			}
		});
	}
	~FFakeClaude()
	{
		bStop = true;
		Thread.join();
		for (std::thread& Client : Clients) Client.join();
		close(Socket);
	}
	void Serve(int Client)
	{
		const int On = 1;
		setsockopt(Client, SOL_SOCKET, SO_NOSIGPIPE, &On, sizeof(On));
		timeval Wait{0, 50000};
		setsockopt(Client, SOL_SOCKET, SO_RCVTIMEO, &Wait, sizeof(Wait));
		std::string In;
		size_t Head = std::string::npos, Length = 0;
		char Buffer[8192];
		while (!bStop && (Head == std::string::npos || In.size() < Head + 4 + Length))
		{
			const ssize_t Num = recv(Client, Buffer, sizeof(Buffer), 0);
			if (Num == 0) break;
			if (Num > 0) In.append(Buffer, Num);
			Head = In.find("\r\n\r\n");
			for (const char* Name : {"Content-Length: ", "content-length: "})
			{
				const size_t At = In.find(Name);
				if (Head != std::string::npos && At < Head) Length = atoi(In.c_str() + At + 16);
			}
		}
		if (In.rfind("POST", 0) == 0)
		{
			std::string Reply;
			{
				std::lock_guard<std::mutex> Guard(Lock);
				LastRequest = In;
				Reply = Replies[FMath::Min<size_t>(Posts++, Replies.size() - 1)];
			}
			const int Status = atoi(Reply.c_str());
			if (Status == 0) while (!bStop) usleep(20000); // never answers
			const std::string Body = Reply.substr(4);
			const std::string Out = "HTTP/1.1 " + std::to_string(Status) + " X\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + std::to_string(Body.size()) + "\r\n\r\n" + Body;
			if (!bStop) send(Client, Out.data(), Out.size(), 0);
		}
		else
		{
			const char Out[] = "HTTP/1.1 404 X\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
			send(Client, Out, sizeof(Out) - 1, 0);
		}
		close(Client);
	}
	void Will(std::vector<std::string> Next)
	{
		std::lock_guard<std::mutex> Guard(Lock);
		Replies = MoveTemp(Next);
		Posts = 0;
	}
	FMindSettings Settings(double Timeout = 8) const { return {FString::Printf(TEXT("http://127.0.0.1:%d"), Port), TEXT("test-key"), FString(), Timeout}; }
};

static FMindSettings Stub(double Timeout = 8) { return {FString(), FString(), TestFile(TEXT("claude-stub.sh")), Timeout}; }

MIND_TEST(FMindPromptTest, "Prompt")
bool FMindPromptTest::RunTest(const FString&)
{
	// Written by scripts/mind-eval.py --print-args, so that the eval measures what the game really sends.
	FString Text;
	TArray<TSharedPtr<FJsonValue>> Wanted;
	TestTrue(TEXT("args.json"), FFileHelper::LoadFileToString(Text, *TestFile(TEXT("args.json"))) && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Wanted));
	const TArray<FString> Args = Wire::CliArguments(SudokuPrompt());
	if (!TestEqual(TEXT("Number of arguments"), Args.Num(), Wanted.Num())) return false;
	for (int32 i = 0; i < Args.Num(); ++i) TestEqual(FString::Printf(TEXT("Argument %d"), i), Args[i], Wanted[i]->AsString());
	return true;
}

MIND_TEST(FMindCommandTest, "Command")
bool FMindCommandTest::RunTest(const FString&)
{
	AddExpectedError(TEXT("LogVibeRideMind"), EAutomationExpectedErrorFlags::Contains, -1);
	setenv("CLAUDECODE", "1", 1);
	setenv("ANTHROPIC_API_KEY", "x", 1);
	FMindBench Bench(Stub(2));
	TestTrue(TEXT("Route"), Bench.Mind->Route == FMind::ERoute::ClaudeCli);
	TestEqual(TEXT("Two calls"), Bench.Answer(TEXT("two")), TEXT("undo{}write{\"cell\":\"B6\",\"digit\":3}"));
	TestEqual(TEXT("Accents"), Bench.Answer(TEXT("l'été \"dernier\"\n")), TEXT("undo{}"));
	TestEqual(TEXT("Nothing to do"), Bench.Answer(TEXT("chatter")), TEXT(""));
	TestEqual(TEXT("Name copied from the prompt"), Bench.Answer(TEXT("copied")), TEXT("undo{}"));
	TestEqual(TEXT("Nothing said"), Bench.Answer(TEXT(" ")), TEXT(""));
	TestEqual(TEXT("Unknown tool"), Bench.Answer(TEXT("invented")), TEXT("Claude was unclear"));
	TestEqual(TEXT("Not JSON"), Bench.Answer(TEXT("prose")), TEXT("Claude was unclear"));
	TestEqual(TEXT("Signed out"), Bench.Answer(TEXT("signedout")), Wire::NotSignedIn);
	TestEqual(TEXT("Offline"), Bench.Answer(TEXT("offline")), Wire::NoConnection);
	TestEqual(TEXT("Limit"), Bench.Answer(TEXT("limit")), Wire::UsageLimit);
	TestEqual(TEXT("Dies twice"), Bench.Answer(TEXT("dies")), Wire::NoAnswer);
	const double Start = FPlatformTime::Seconds();
	TestEqual(TEXT("Hangs"), Bench.Answer(TEXT("hangs")), Wire::NoAnswer);
	TestTrue(TEXT("Gives up in time"), FPlatformTime::Seconds() - Start < 3);
	unsetenv("CLAUDECODE");
	unsetenv("ANTHROPIC_API_KEY");

	FMindBench Nowhere(FMindSettings{});
	TestEqual(TEXT("No way to reach Claude"), Nowhere.Answer(TEXT("two")), TEXT("Claude is not set up"));
	FMindBench Broken(FMindSettings{FString(), FString(), TEXT("/nowhere/claude")});
	TestEqual(TEXT("Cannot start"), Broken.Answer(TEXT("two")), Wire::NoAnswer);
	return true;
}

MIND_TEST(FMindOrderTest, "OrderAndEnd")
bool FMindOrderTest::RunTest(const FString&)
{
	{
		FMindBench Bench(Stub());
		for (const TCHAR* Said : {TEXT("slow"), TEXT("two"), TEXT("chatter"), TEXT("été"), TEXT("two again")}) Bench.Ask(Said);
		TestTrue(TEXT("Nothing comes inside Ask"), Bench.Heard.IsEmpty());
		FMindBench::Pump(10, [&] { return Bench.Heard.Num() == 5; });
		if (TestEqual(TEXT("All answered"), Bench.Heard.Num(), 5))
		{
			TestTrue(TEXT("The slow one holds nobody up"), !Bench.Heard[0].StartsWith(TEXT("slow")));
			for (const TCHAR* Start : {TEXT("slow: write"), TEXT("two: undo"), TEXT("chatter: "), TEXT("two again")})
				TestTrue(Start, Bench.Heard.ContainsByPredicate([&](const FString& One) { return One.StartsWith(Start); }));
		}
	}
	{
		// Destroyed while waiting: no call back.
		bool bCalled = false;
		auto Mind = MakeUnique<FMind>();
		Mind->Ask(TEXT("two"), [&](const TArray<FToolCall>&, const FString&, double) { bCalled = true; });
		TestTrue(TEXT("Busy"), Mind->IsBusy());
		Mind.Reset();
		FMindBench::Pump(0.2, [] { return false; });
		TestFalse(TEXT("Silent after the end"), bCalled);
	}
	{
		// Destroyed by its own answer, with another sentence behind it.
		auto Mind = MakeUnique<FMind>();
		int32 Calls = 0;
		for (int32 i = 0; i < 2; ++i) Mind->Ask(TEXT("two"), [&](const TArray<FToolCall>&, const FString&, double) { ++Calls; Mind.Reset(); });
		FMindBench::Pump(0.3, [] { return false; });
		TestEqual(TEXT("Only the first answers"), Calls, 1);
	}
	{
		FFakeClaude Server;
		Server.Will({"000 "});
		FMindBench Bench(Server.Settings());
		Bench.Ask(TEXT("two"));
		FMindBench::Pump(2, [&] { return Server.Posts > 0; });
		Bench.Mind.Reset();
		FMindBench::Pump(0.2, [] { return false; });
		TestTrue(TEXT("Silent after the end of a request"), Bench.Heard.IsEmpty());
	}
	return true;
}

MIND_TEST(FMindProcessTest, "NoProcessLeft")
bool FMindProcessTest::RunTest(const FString&)
{
	// Two at once: the second must not hold the first one's input open.
	const FString Pids = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("mind-pids.txt"));
	IFileManager::Get().Delete(*Pids);
	const TArray<FString> Script{TEXT("-c"), FString::Printf(TEXT("echo $$ >> '%s'; trap '' TERM; cat; echo done"), *Pids)};
	TUniquePtr<FClaudeProcess> First = FClaudeProcess::Start(TEXT("/bin/sh"), Script);
	TUniquePtr<FClaudeProcess> Second = FClaudeProcess::Start(TEXT("/bin/sh"), Script);
	TArray<FString> Lines;
	FMindBench::Pump(2, [&] { FFileHelper::LoadFileToStringArray(Lines, *Pids); return Lines.Num() == 2; });
	if (!TestEqual(TEXT("Both started"), Lines.Num(), 2)) return false;
	First.Reset();
	Second.Reset();
	const auto Left = [&] { int32 Num = 0; for (const FString& Pid : Lines) Num += kill(FCString::Atoi(*Pid), 0) == 0; return Num; };
	FMindBench::Pump(2.5, [&] { return Left() == 0; });
	TestEqual(TEXT("Both gone, by the end of their input alone"), Left(), 0);
	return true;
}

MIND_TEST(FMindApiTest, "Api")
bool FMindApiTest::RunTest(const FString&)
{
	AddExpectedError(TEXT("LogVibeRideMind"), EAutomationExpectedErrorFlags::Contains, -1);
	AddExpectedError(TEXT("LogHttp"), EAutomationExpectedErrorFlags::Contains, -1);
	const std::string Two = R"(200 {"type":"message","stop_reason":"tool_use","content":[{"type":"thinking","thinking":"","signature":"x"},{"type":"tool_use","id":"1","name":"undo","input":{}},{"type":"text","text":"ok"},{"type":"tool_use","id":"2","name":"write","input":{"cell":"B6","digit":3}}]})";
	const auto Stopped = [](const std::string& Reason) { return R"(200 {"type":"message","stop_reason":")" + Reason + R"(","content":[{"type":"tool_use","id":"1","name":"undo","input":{}}]})"; };
	const std::string Error = R"({"type":"error","error":{"type":"some_error","message":"secret details"}})";
	const FString Calls = TEXT("undo{}write{\"cell\":\"B6\",\"digit\":3}");

	FFakeClaude Server;
	FMindBench Bench(Server.Settings(1.5));
	TestTrue(TEXT("Route"), Bench.Mind->Route == FMind::ERoute::ApiKey);
	Server.Will({Two});
	TestEqual(TEXT("Two calls"), Bench.Answer(TEXT("put trois in \"B6\", été")), Calls);
	const FString Sent = UTF8_TO_TCHAR(Server.LastRequest.c_str());
	TestTrue(TEXT("Path"), Sent.StartsWith(TEXT("POST /v1/messages HTTP")));
	TestTrue(TEXT("Key"), Sent.Contains(TEXT("x-api-key: test-key")));
	TestTrue(TEXT("Version"), Sent.Contains(TEXT("anthropic-version: 2026-10-21")));
	TSharedPtr<FJsonObject> Body;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Sent.Mid(Sent.Find(TEXT("\r\n\r\n")) + 4)), Body);
	if (TestTrue(TEXT("The body is JSON"), Body.IsValid()))
	{
		TestEqual(TEXT("Only the words"), Body->GetArrayField(TEXT("messages"))[0]->AsObject()->GetStringField(TEXT("content")), TEXT("Transcript: \"put trois in 'B6', été\""));
		TestEqual(TEXT("One message"), Body->GetArrayField(TEXT("messages")).Num(), 1);
		TestEqual(TEXT("All tools"), Body->GetArrayField(TEXT("tools")).Num(), 7);
	}

	Server.Will({Stopped("end_turn")});
	TestEqual(TEXT("Nothing to do"), Bench.Answer(TEXT("a")), TEXT(""));
	Server.Will({Stopped("refusal")});
	TestEqual(TEXT("Refusal"), Bench.Answer(TEXT("a")), TEXT("Claude declined"));
	Server.Will({Stopped("max_tokens")});
	TestEqual(TEXT("Cut short"), Bench.Answer(TEXT("a")), Wire::NoAnswer);
	Server.Will({"529 " + Error, Two});
	TestEqual(TEXT("Busy, then fine"), Bench.Answer(TEXT("a")), Calls);
	Server.Will({"429 " + Error});
	TestEqual(TEXT("Limit"), Bench.Answer(TEXT("a")), Wire::UsageLimit);
	TestEqual(TEXT("Asked twice"), Server.Posts.load(), 2);
	Server.Will({"401 " + Error});
	TestEqual(TEXT("Bad key"), Bench.Answer(TEXT("a")), TEXT("Claude refused the key"));
	TestEqual(TEXT("Asked once"), Server.Posts.load(), 1);
	Server.Will({"400 " + Error});
	TestEqual(TEXT("Bad request"), Bench.Answer(TEXT("a")), Wire::NoAnswer);
	Server.Will({"000 "});
	TestEqual(TEXT("Never answers"), Bench.Answer(TEXT("a")), Wire::NoAnswer);

	FMindSettings Closed = Server.Settings();
	Closed.Url = TEXT("http://127.0.0.1:9");
	FMindBench Offline(Closed);
	TestEqual(TEXT("Nobody there"), Offline.Answer(TEXT("a")), Wire::NoConnection);

	// Limits that strict tools refuse are taken out, the rest stays.
	const FString Request = Wire::ApiRequest({TEXT("b"), {{TEXT("t"), TEXT("d"), TEXT(R"({"type":"object","properties":{"n":{"type":"array","minItems":2,"maxItems":9,"items":{"type":"integer","minimum":1,"enum":[1,2]}}},"required":["n"]})")}}}, TEXT("x"));
	TestTrue(TEXT("Schema"), !Request.Contains(TEXT("maxItems")) && !Request.Contains(TEXT("minimum")) && Request.Contains(TEXT("\"minItems\":1")) && Request.Contains(TEXT("\"enum\":[1,2]")) && Request.Contains(TEXT("\"additionalProperties\":false")));
	return true;
}

MIND_TEST(FMindLiveTest, "Live")
bool FMindLiveTest::RunTest(const FString&)
{
	// Costs a little of the subscription or key, so only on request: add -VibeRideMindLive to the command in scripts/test.sh.
	if (!FParse::Param(FCommandLine::Get(), TEXT("VibeRideMindLive"))) return true;
	FMindBench Bench(FMindSettings::Find());
	for (const TCHAR* Said : {TEXT("Put tree in be six."), TEXT("C2, peut-être 1 ou 4."), TEXT("Thank you."), TEXT("Undo that, and put 4 in B6."), TEXT("A1 2, A2 5, A3 9.")})
	{
		FMindBench::Pump(3, [] { return false; }); // the rider thinks
		const double Start = FPlatformTime::Seconds();
		const FString Answer = Bench.Answer(Said);
		AddInfo(FString::Printf(TEXT("%.2f s, %s -> %s"), FPlatformTime::Seconds() - Start, Said, *Answer));
		TestFalse(TEXT("Answered"), Answer.Contains(TEXT("Claude")) || Answer == TEXT("nothing came"));
	}
	return true;
}
#endif
