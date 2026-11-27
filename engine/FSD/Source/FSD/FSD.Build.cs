// Build the editor-only graph author and stock FSD interface fixtures.
using UnrealBuildTool;

public class FSD : ModuleRules
{
    // No part of this module is included in the Pak.
    public FSD(ReadOnlyTargetRules target) : base(target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new string[] {
            "Core", "CoreUObject", "Engine", "UnrealEd", "BlueprintGraph", "KismetCompiler"
        });
    }
}
