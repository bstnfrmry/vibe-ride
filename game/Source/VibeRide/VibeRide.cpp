#include "HAL/PlatformProcess.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

/** The app used to be called Poueg. Its rides, voice model, puzzle, key and settings move here the first time it starts under the new name. */
namespace
{
	bool Exists(const std::string& Path) { struct stat Is; return stat(Path.c_str(), &Is) == 0; }

	void MoveIn(const FString& Base)
	{
		const std::string From = TCHAR_TO_UTF8(*(Base / TEXT("Poueg"))), To = TCHAR_TO_UTF8(*(Base / TEXT("VibeRide")));
		DIR* Folder = opendir(From.c_str());
		if (!Folder) return;
		mkdir(To.c_str(), 0755);
		TArray<std::string> Names;
		while (const dirent* Entry = readdir(Folder)) Names.Add(Entry->d_name);
		closedir(Folder);
		for (const std::string& Name : Names)
		{
			if (Name == "." || Name == ".." || Name == "Saved") continue; // Saved belongs to the engine: see TakeSettings
			if (!Exists(To + "/" + Name)) rename((From + "/" + Name).c_str(), (To + "/" + Name).c_str());
		}
	}

	void TakeSettings()
	{
		if (!GConfig || GConfig->DoesSectionExist(TEXT("VibeRide.Ride"), GGameUserSettingsIni)) return;
		const FString Tail = FString(TEXT("Poueg/Saved/Config")) / (PLATFORM_IOS ? TEXT("IOS") : TEXT("Mac")) / TEXT("GameUserSettings.ini");
		const FString Old = FString(PLATFORM_IOS ? FPlatformProcess::UserDir() : FPlatformProcess::UserSettingsDir()) / Tail;
		std::string Bytes;
		if (FILE* File = fopen(TCHAR_TO_UTF8(*Old), "rb"))
		{
			char Part[4096];
			for (size_t Got; (Got = fread(Part, 1, sizeof Part, File)) > 0;) Bytes.append(Part, Got);
			fclose(File);
		}
		if (Bytes.empty()) return;
		FConfigFile Was;
		Was.CombineFromBuffer(UTF8_TO_TCHAR(Bytes.c_str()), Old);
		for (const TCHAR* Part : { TEXT("Ride"), TEXT("Devices") })
		{
			const FConfigSection* Section = Was.FindSection(FString(TEXT("Poueg.")) + Part);
			if (!Section) continue;
			TArray<FName> Keys;
			Section->GetKeys(Keys);
			for (const FName Key : Keys)
			{
				TArray<FString> Values;
				Section->MultiFind(Key, Values, true);
				GConfig->SetArray(*(FString(TEXT("VibeRide.")) + Part), *Key.ToString(), Values, GGameUserSettingsIni);
			}
		}
		GConfig->Flush(false, GGameUserSettingsIni);
	}

	class FVibeRideModule : public FDefaultGameModuleImpl
	{
		virtual void StartupModule() override
		{
			MoveIn(FPlatformProcess::UserSettingsDir());
			MoveIn(FPlatformProcess::UserDir());
			TakeSettings();
		}
	};
}

IMPLEMENT_PRIMARY_GAME_MODULE(FVibeRideModule, VibeRide, "VibeRide");
