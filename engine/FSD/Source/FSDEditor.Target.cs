// Build local fixtures with runtime FSD names so the editor can compile gameplay graphs.
// This project has only an editor build target. The game loads the cooked Blueprints.
using UnrealBuildTool;

public class FSDEditorTarget : TargetRules
{
    // Register the local FSD reflection fixtures with the UE4.27 editor.
    public FSDEditorTarget(TargetInfo target) : base(target)
    {
        Type = TargetType.Editor;
        DefaultBuildSettings = BuildSettingsVersion.V2;
        ExtraModuleNames.Add("FSD");
    }
}
