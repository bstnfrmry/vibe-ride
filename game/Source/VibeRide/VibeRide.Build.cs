using System.IO;
using System.Linq;
using UnrealBuildTool;

public class VibeRide : ModuleRules
{
	public VibeRide(ReadOnlyTargetRules Target) : base(Target)
	{
		bUseUnity = false; // files may use the same private names
		// The shared header for iOS is built without the exceptions that the microphone needs.
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		if (Target.Platform == UnrealTargetPlatform.IOS) PrivatePCHHeaderFile = "VibeRidePad.h";
		PublicIncludePaths.Add(ModuleDirectory);
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore", "Slate", "SlateCore", "ApplicationCore", "RHI", "RenderCore", "Json", "HTTP" });
		PublicFrameworks.AddRange(new[] { "CoreBluetooth", "Foundation", "AVFoundation", "AudioToolbox", "CoreAudio" });
		if (Target.Platform == UnrealTargetPlatform.IOS) PublicFrameworks.AddRange(new[] { "Accelerate", "Metal", "MetalKit", "HealthKit" }); // the first three for the speech library
		AddVoice();
	}

	/** The speech library, and the one model that is used. */
	void AddVoice()
	{
		bEnableObjCExceptions = true; // AVAudioEngine throws when a device goes away
		string Game = Path.GetFullPath(Path.Combine(ModuleDirectory, "../.."));
		string Library = Path.Combine(Game, "ThirdParty/transcribe");
		PublicSystemIncludePaths.Add(Path.Combine(Library, "include"));
		bool bPad = Target.Platform == UnrealTargetPlatform.IOS;
		PublicAdditionalLibraries.Add(Path.Combine(Library, bPad ? "lib/ios/libtranscribe.a" : "lib/libtranscribe.dylib"));
		if (!bPad) RuntimeDependencies.Add(Path.Combine(Library, "lib/libtranscribe.dylib"));

		// Another model: put its file in game/Models and its name in DefaultGame.ini, as [Voice] Model=
		string Model = "cohere-transcribe-2.0-Q8_0.gguf";
		string Config = Path.Combine(Game, "Config/DefaultGame.ini");
		ExternalDependencies.Add(Config);
		string Chosen = File.ReadAllLines(Config).SkipWhile(Line => Line.Trim() != "[Voice]").Skip(1).TakeWhile(Line => !Line.StartsWith("[")).FirstOrDefault(Line => Line.StartsWith("Model="));
		if (Chosen != null) Model = Chosen.Substring(6).Trim();
		PrivateDefinitions.Add($"VIBERIDE_VOICE_MODEL=\"{Model}\"");
		if (bPad) return; // scripts/ipad.sh copies the model once, so that not every install carries it
		string ModelFile = Path.Combine(Game, "Models", Model);
		if (File.Exists(ModelFile)) RuntimeDependencies.Add(ModelFile, StagedFileType.NonUFS);
	}
}
