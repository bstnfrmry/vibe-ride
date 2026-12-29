#include "Mind/Wire.h"
#include "Mind/MindLog.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

DEFINE_LOG_CATEGORY(LogVibeRideMind);

namespace Wire
{
using FObject = TSharedPtr<FJsonObject>;
using FValue = TSharedPtr<FJsonValue>;

const TCHAR* const NoAnswer = TEXT("Claude did not answer");
const TCHAR* const NoConnection = TEXT("No connection");
const TCHAR* const NotSignedIn = TEXT("Not signed in to Claude");
const TCHAR* const UsageLimit = TEXT("Usage limit reached");

static const TCHAR* const Model = TEXT("claude-haiku-5-5");

static FString Compact(const TSharedRef<FJsonObject>& Object)
{
	FString Out;
	FJsonSerializer::Serialize(Object, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out));
	return Out;
}

static FObject Parse(const FString& Text)
{
	FObject Out;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Out);
	return Out;
}

static FString Text(const FObject& Object, const TCHAR* Field)
{
	FString Out;
	if (Object) Object->TryGetStringField(Field, Out);
	return Out;
}

static FObject Child(const FObject& Object, const TCHAR* Field)
{
	const FObject* Out = nullptr;
	return Object && Object->TryGetObjectField(Field, Out) ? *Out : nullptr;
}

static FAnswer Failed(const TCHAR* Problem, bool bRetry = false) { return {{}, Problem, bRetry}; }

/** One wrong call spoils the sentence: half of what was asked for is worse than nothing. */
static FAnswer Checked(const FPrompt& Prompt, TArray<FToolCall>&& Calls)
{
	for (const FToolCall& Call : Calls)
	{
		if (Call.Args && Prompt.Tools.ContainsByPredicate([&](const FToolSpec& Tool) { return Tool.Name.Equals(Call.Name, ESearchCase::CaseSensitive); })) continue;
		UE_LOG(LogVibeRideMind, Warning, TEXT("Unknown tool in the answer: %s"), *Call.Name.Left(80));
		return Failed(TEXT("Claude was unclear"));
	}
	return {MoveTemp(Calls)};
}

FString Framed(const FString& Said)
{
	return TEXT("Transcript: \"") + Said.Left(1000).Replace(TEXT("\""), TEXT("'")) + TEXT("\"");
}

// ---- API

/** Strict tools refuse a request whose schema has one of these. The game checks the arguments anyway. */
static void Simplify(const FObject& Schema)
{
	for (const TCHAR* Field : {TEXT("minimum"), TEXT("maximum"), TEXT("exclusiveMinimum"), TEXT("exclusiveMaximum"), TEXT("multipleOf"), TEXT("maxItems"), TEXT("uniqueItems"), TEXT("minLength"), TEXT("maxLength")})
	{
		Schema->RemoveField(Field);
	}
	double Least = 0;
	if (Schema->TryGetNumberField(TEXT("minItems"), Least) && Least > 1) Schema->SetNumberField(TEXT("minItems"), 1);
	if (Text(Schema, TEXT("type")) == TEXT("object")) Schema->SetBoolField(TEXT("additionalProperties"), false);
	if (const FObject Items = Child(Schema, TEXT("items"))) Simplify(Items);
	if (const FObject Properties = Child(Schema, TEXT("properties")))
	{
		for (const auto& Property : Properties->Values)
		{
			const FObject* Object = nullptr;
			if (Property.Value && Property.Value->TryGetObject(Object)) Simplify(*Object);
		}
	}
}

FString ApiRequest(const FPrompt& Prompt, const FString& Said)
{
	const auto Object = [] { return MakeShared<FJsonObject>(); };
	const auto List = [](const TSharedRef<FJsonObject>& Item) { return TArray<FValue>{MakeShared<FJsonValueObject>(Item)}; };

	TArray<FValue> Tools;
	for (const FToolSpec& Spec : Prompt.Tools)
	{
		const FObject Schema = Parse(Spec.Schema);
		if (!Schema) { UE_LOG(LogVibeRideMind, Error, TEXT("The schema of %s is not JSON"), *Spec.Name); continue; }
		Simplify(Schema);
		const auto Tool = Object();
		Tool->SetStringField(TEXT("name"), Spec.Name);
		Tool->SetStringField(TEXT("description"), Spec.Description);
		Tool->SetObjectField(TEXT("input_schema"), Schema);
		Tool->SetBoolField(TEXT("strict"), true);
		Tools.Add(MakeShared<FJsonValueObject>(Tool));
	}

	// The mark covers the tools too, which come first. Below 512 tokens it does nothing.
	const auto Cache = Object();
	Cache->SetStringField(TEXT("type"), TEXT("ephemeral"));
	const auto System = Object();
	System->SetStringField(TEXT("type"), TEXT("text"));
	System->SetStringField(TEXT("text"), Prompt.Briefing);
	System->SetObjectField(TEXT("cache_control"), Cache);

	const auto Message = Object();
	Message->SetStringField(TEXT("role"), TEXT("user"));
	Message->SetStringField(TEXT("content"), Framed(Said));
	const auto Choice = Object();
	Choice->SetStringField(TEXT("type"), TEXT("auto"));
	const auto Output = Object();
	Output->SetStringField(TEXT("effort"), TEXT("low"));

	const auto Body = Object();
	Body->SetStringField(TEXT("model"), Model);
	Body->SetNumberField(TEXT("max_tokens"), 2048); // thinking counts too
	Body->SetObjectField(TEXT("output_config"), Output);
	Body->SetArrayField(TEXT("system"), List(System));
	Body->SetArrayField(TEXT("tools"), Tools);
	Body->SetObjectField(TEXT("tool_choice"), Choice);
	Body->SetArrayField(TEXT("messages"), List(Message));
	return Compact(Body);
}

FAnswer ApiAnswer(const FPrompt& Prompt, int32 Status, const FString& Body)
{
	const FObject Reply = Parse(Body);
	if (Status != 200)
	{
		const FObject Error = Child(Reply, TEXT("error"));
		UE_LOG(LogVibeRideMind, Warning, TEXT("Claude answered %d %s: %s"), Status, *Text(Error, TEXT("type")), *Text(Error, TEXT("message")).Left(300));
		if (Status == 401 || Status == 403) return Failed(TEXT("Claude refused the key"));
		if (Status == 402) return Failed(UsageLimit);
		if (Status == 429) return Failed(UsageLimit, true);
		return Failed(NoAnswer, Status >= 500);
	}

	const FString Stop = Text(Reply, TEXT("stop_reason"));
	if (const FObject Usage = Child(Reply, TEXT("usage")))
	{
		UE_LOG(LogVibeRideMind, Verbose, TEXT("Tokens: %s"), *Compact(Usage.ToSharedRef()));
	}
	if (Stop == TEXT("end_turn")) return {};
	if (Stop != TEXT("tool_use"))
	{
		UE_LOG(LogVibeRideMind, Warning, TEXT("Claude stopped with '%s'"), *Stop);
		return Failed(Stop == TEXT("refusal") ? TEXT("Claude declined") : NoAnswer);
	}

	TArray<FToolCall> Calls;
	const TArray<FValue>* Content = nullptr;
	if (Reply->TryGetArrayField(TEXT("content"), Content)) for (const FValue& Item : *Content)
	{
		const FObject* Block = nullptr;
		if (Item && Item->TryGetObject(Block) && Text(*Block, TEXT("type")) == TEXT("tool_use")) Calls.Add({Text(*Block, TEXT("name")), Child(*Block, TEXT("input"))});
	}
	return Calls.IsEmpty() ? Failed(NoAnswer) : Checked(Prompt, MoveTemp(Calls));
}

// ---- Command

/** Plain JSON in the reply is about 0.2 s faster than the command's own structured output, and was as accurate.
 *  scripts/mind-eval.py builds the same text; the test VibeRide.Mind.Prompt compares them. */
static FString CliSystem(const FPrompt& Prompt)
{
	FString Out = Prompt.Briefing + TEXT("\n\nAnswer with JSON only, without a code fence: an array of tool calls in order, [] when there is nothing to call. ")
		TEXT("Each call is one flat object with exactly the fields of its tool. The tools and their fields:");
	for (const FToolSpec& Spec : Prompt.Tools)
	{
		const FObject Schema = Parse(Spec.Schema);
		if (!Schema) { UE_LOG(LogVibeRideMind, Error, TEXT("The schema of %s is not JSON"), *Spec.Name); continue; }
		const auto Fields = MakeShared<FJsonObject>();
		const auto Name = MakeShared<FJsonObject>();
		Name->SetStringField(TEXT("const"), Spec.Name);
		Fields->SetObjectField(TEXT("tool"), Name);
		TArray<FString> Needed, Optional;
		Schema->TryGetStringArrayField(TEXT("required"), Needed);
		if (const FObject Properties = Child(Schema, TEXT("properties"))) for (const auto& Property : Properties->Values)
		{
			const FString Key(*Property.Key);
			Fields->SetField(Key, Property.Value);
			if (!Needed.Contains(Key)) Optional.Add(Key);
		}
		Out += FString::Printf(TEXT("\n- %s: %s %s"), *Spec.Name, *Spec.Description, *Compact(Fields));
		if (Optional.Num() > 0) Out += FString::Printf(TEXT(" Optional: %s."), *FString::Join(Optional, TEXT(", ")));
	}
	return Out;
}

TArray<FString> CliArguments(const FPrompt& Prompt)
{
	return {
		TEXT("-p"), TEXT("--model"), Model, TEXT("--effort"), TEXT("low"), TEXT("--tools"), TEXT(""), TEXT("--strict-mcp-config"), TEXT("--setting-sources"), TEXT(""),
		TEXT("--disable-slash-commands"), TEXT("--no-session-persistence"), TEXT("--input-format"), TEXT("stream-json"), TEXT("--output-format"), TEXT("stream-json"), TEXT("--verbose"),
		TEXT("--system-prompt"), CliSystem(Prompt)};
}

FString CliSentence(const FString& Said)
{
	const auto Message = MakeShared<FJsonObject>();
	Message->SetStringField(TEXT("role"), TEXT("user"));
	Message->SetStringField(TEXT("content"), Framed(Said));
	const auto Line = MakeShared<FJsonObject>();
	Line->SetStringField(TEXT("type"), TEXT("user"));
	Line->SetObjectField(TEXT("message"), Message);
	return Compact(Line) + TEXT("\n");
}

static FAnswer CliFailure(const FObject& Result)
{
	const FString Error = Text(Result, TEXT("api_error"));
	int32 Status = 0;
	Result->TryGetNumberField(TEXT("api_error_status"), Status);
	UE_LOG(LogVibeRideMind, Warning, TEXT("The claude command failed: %s %d %s"), *Error, Status, *Text(Result, TEXT("result")).Left(300));
	if (Error == TEXT("no_credential") || Status == 401 || Status == 403) return Failed(NotSignedIn);
	if (Error == TEXT("connection_failed")) return Failed(NoConnection);
	if (Status == 429 || Status == 402) return Failed(UsageLimit);
	// The wording is only a last resort, for limits the command notices by itself.
	return Failed(Text(Result, TEXT("result")).Contains(TEXT("limit")) ? UsageLimit : NoAnswer);
}

bool CliAnswer(const FPrompt& Prompt, const FString& Line, FAnswer& Out)
{
	const FObject Event = Parse(Line);
	if (Text(Event, TEXT("type")) != TEXT("result")) return false;
	bool bError = false;
	Event->TryGetBoolField(TEXT("is_error"), bError);
	if (bError || Text(Event, TEXT("subtype")) != TEXT("success")) { Out = CliFailure(Event); return true; }
	const FString Stop = Text(Event, TEXT("stop_reason"));
	if (Stop != TEXT("end_turn"))
	{
		UE_LOG(LogVibeRideMind, Warning, TEXT("Claude stopped with '%s'"), *Stop);
		Out = Failed(Stop == TEXT("refusal") ? TEXT("Claude declined") : NoAnswer);
		return true;
	}

	const FString Reply = Text(Event, TEXT("result"));
	TArray<FValue> Items;
	if (!Reply.TrimStart().StartsWith(TEXT("[")) || !Reply.TrimEnd().EndsWith(TEXT("]")) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Reply), Items))
	{
		UE_LOG(LogVibeRideMind, Warning, TEXT("Not a list of calls: %s"), *Reply.Left(300));
		Out = Failed(TEXT("Claude was unclear"));
		return true;
	}
	TArray<FToolCall> Calls;
	for (const FValue& Item : Items)
	{
		const FObject* Fields = nullptr;
		FToolCall& Call = Calls.AddDefaulted_GetRef();
		if (!Item || !Item->TryGetObject(Fields)) continue; // without a name it fails the check
		Call.Name = Text(*Fields, TEXT("tool"));
		if (Call.Name.IsEmpty()) Call.Name = Text(Child(*Fields, TEXT("tool")), TEXT("const")); // now and then the name is copied as the prompt shows it
		(*Fields)->RemoveField(TEXT("tool"));
		Call.Args = *Fields;
	}
	Out = Checked(Prompt, MoveTemp(Calls));
	return true;
}
}
