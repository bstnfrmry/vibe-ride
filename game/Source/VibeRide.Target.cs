using UnrealBuildTool;

public class VibeRideTarget : TargetRules
{
	public VibeRideTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("VibeRide");
	}
}
