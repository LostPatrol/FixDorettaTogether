// Generate a host-only Blueprint scheduler that calls Doretta's existing repair delegate.
#include "FdtAuthorCommandlet.h"
#include "FdtStockTypes.h"

#include "Engine/Blueprint.h"
#include "GameFramework/PlayerController.h"
#include "K2Node_BreakStruct.h"
#include "K2Node_CallArrayFunction.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Event.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_SpawnActorFromClass.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/BlueprintMapLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetArrayLibrary.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetStringLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "KismetCompiler.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "UObject/Package.h"

namespace
{
// All project assets live under this mount and use stock runtime classes.
constexpr TCHAR Mount[] = TEXT("/Game/FixDorettaTogether/");
constexpr TCHAR ManagerName[] = TEXT("BP_RepairManager");
constexpr TCHAR InitName[] = TEXT("InitCave");

// Park the original timer for longer than an Escort mission while independent clocks own it.
constexpr TCHAR ParkedInterval[] = TEXT("86400.0");

// Find a required pin while reporting the node and pin involved in an authoring failure.
UEdGraphPin* Pin(UEdGraphNode* Node, const TCHAR* Name)
{
    auto* Result = Node->FindPin(FName(Name));
    if (!Result)
    {
        TArray<FString> Available;
        for (const auto* Item : Node->Pins) { Available.Add(Item->PinName.ToString()); }
        UE_LOG(LogTemp, Fatal, TEXT("%s has no %s pin (available: %s)"), *Node->GetName(), Name,
            *FString::Join(Available, TEXT(", ")));
    }
    return Result;
}

// Connect through the Blueprint schema so wildcard containers are specialized normally.
void Wire(UEdGraphPin* Source, UEdGraphPin* Target)
{
    checkf(GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(Source, Target),
        TEXT("Cannot connect %s.%s to %s.%s"), *Source->GetOwningNode()->GetName(),
        *Source->PinName.ToString(), *Target->GetOwningNode()->GetName(), *Target->PinName.ToString());
}

// Connect an output to a named input.
void Wire(UEdGraphPin* Source, UEdGraphNode* Target, const TCHAR* Name)
{
    Wire(Source, Pin(Target, Name));
}

// Set a reflected class literal through the same schema used for normal Blueprint editing.
void ClassLiteral(UEdGraphNode* Node, const TCHAR* Name, UClass* Class)
{
    GetDefault<UEdGraphSchema_K2>()->TrySetDefaultObject(*Pin(Node, Name), Class);
}

// Allocate a node before configuring its pins.
template<class T>
T* Node(UEdGraph* Graph)
{
    auto* Item = NewObject<T>(Graph);
    Graph->AddNode(Item, false, false);
    Item->CreateNewGuid();
    Item->NodePosX = (Graph->Nodes.Num() % 6) * 360;
    Item->NodePosY = (Graph->Nodes.Num() / 6) * 200;
    return Item;
}

// Add a callable node, using the array-aware variant for wildcard array operations.
UK2Node_CallFunction* Call(UEdGraph* Graph, UClass* Owner, const TCHAR* Name)
{
    const auto* Function = Owner->FindFunctionByName(FName(Name));
    checkf(Function, TEXT("Missing function %s.%s"), *Owner->GetName(), Name);
    UK2Node_CallFunction* Result = Function->HasMetaData(TEXT("ArrayParm"))
        ? Node<UK2Node_CallArrayFunction>(Graph) : Node<UK2Node_CallFunction>(Graph);
    Result->SetFromFunction(Function);
    Result->AllocateDefaultPins();
    return Result;
}

// Add a stock Actor event override.
UK2Node_Event* Event(UEdGraph* Graph, const TCHAR* Name)
{
    auto* Result = Node<UK2Node_Event>(Graph);
    Result->EventReference.SetExternalMember(FName(Name), AActor::StaticClass());
    Result->bOverrideFunction = true;
    Result->AllocateDefaultPins();
    return Result;
}

// Read a Blueprint member or a field on a stock object.
UEdGraphPin* Read(UEdGraph* Graph, const TCHAR* Name, UClass* Owner = nullptr, UEdGraphPin* Target = nullptr)
{
    auto* Result = Node<UK2Node_VariableGet>(Graph);
    if (Owner) { Result->VariableReference.SetExternalMember(FName(Name), Owner); }
    else { Result->VariableReference.SetSelfMember(FName(Name)); }
    Result->AllocateDefaultPins();
    if (Target) { Wire(Target, Result, TEXT("self")); }
    return Pin(Result, Name);
}

// Assign a Blueprint member or a field on a stock object.
UK2Node_VariableSet* Assign(UEdGraph* Graph, UEdGraphPin* Exec, const TCHAR* Name, UEdGraphPin* Value,
    UClass* Owner = nullptr, UEdGraphPin* Target = nullptr)
{
    auto* Result = Node<UK2Node_VariableSet>(Graph);
    if (Owner) { Result->VariableReference.SetExternalMember(FName(Name), Owner); }
    else { Result->VariableReference.SetSelfMember(FName(Name)); }
    Result->AllocateDefaultPins();
    if (Target) { Wire(Target, Result, TEXT("self")); }
    if (Value) { Wire(Value, Result, Name); }
    Wire(Exec, Result, TEXT("execute"));
    return Result;
}

// Split an execution path on a Boolean condition.
UK2Node_IfThenElse* Branch(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Condition)
{
    auto* Result = Node<UK2Node_IfThenElse>(Graph);
    Result->AllocateDefaultPins();
    Wire(Exec, Result, TEXT("execute"));
    Wire(Condition, Result, TEXT("Condition"));
    return Result;
}

// Test an object before using it as a call target.
UEdGraphPin* Valid(UEdGraph* Graph, UEdGraphPin* Object)
{
    auto* Result = Call(Graph, UKismetSystemLibrary::StaticClass(), TEXT("IsValid"));
    Wire(Object, Result, TEXT("Object"));
    return Pin(Result, TEXT("ReturnValue"));
}

// Cast a stock object from a generic engine API result.
UEdGraphPin* Cast(UEdGraph* Graph, UEdGraphPin* Object, UClass* Class)
{
    auto* Result = Node<UK2Node_DynamicCast>(Graph);
    Result->TargetType = Class;
    Result->SetPurity(true);
    Result->AllocateDefaultPins();
    Wire(Object, Result->GetCastSourcePin());
    return Result->GetCastResultPin();
}

// Build a pure two-operand math node.
UEdGraphPin* Math(UEdGraph* Graph, const TCHAR* Name, UEdGraphPin* A, UEdGraphPin* B)
{
    auto* Result = Call(Graph, UKismetMathLibrary::StaticClass(), Name);
    Wire(A, Result, TEXT("A"));
    if (B) { Wire(B, Result, TEXT("B")); }
    return Pin(Result, TEXT("ReturnValue"));
}

// Add a member of the requested Blueprint type.
void Member(UBlueprint* Blueprint, const TCHAR* Name, FName Category, UObject* Class = nullptr,
    bool IsClockMap = false)
{
    FEdGraphPinType Type;
    Type.PinCategory = Category;
    Type.PinSubCategoryObject = Class;
    if (IsClockMap)
    {
        Type.ContainerType = EPinContainerType::Map;
        Type.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_Float;
    }
    check(FBlueprintEditorUtils::AddMemberVariable(Blueprint, FName(Name), Type));
}

// Create an independent non-replicated actor Blueprint under the mod mount.
UBlueprint* Blueprint(const TCHAR* Name)
{
    auto* Package = CreatePackage(*(FString(Mount) + Name));
    return FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, FName(Name), BPTYPE_Normal,
        UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
}

// Create an event graph for the generated nodes.
UEdGraph* Graph(UBlueprint* Blueprint, const TCHAR* Name)
{
    auto* Result = FBlueprintEditorUtils::CreateNewGraph(Blueprint, FName(Name),
        UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddUbergraphPage(Blueprint, Result);
    return Result;
}

// Compile the generated graph and save its editor asset.
void Save(UBlueprint* Blueprint, bool EnableTick = false)
{
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    FCompilerResultsLog Results;
    FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::None, &Results);
    checkf(!Results.NumErrors && Blueprint->Status != BS_Error, TEXT("Compilation failed: %s"), *Blueprint->GetName());
    auto* Defaults = CastChecked<AActor>(Blueprint->GeneratedClass->GetDefaultObject());
    Defaults->PrimaryActorTick.bCanEverTick = EnableTick;
    Defaults->PrimaryActorTick.bStartWithTickEnabled = EnableTick;
    const FString Filename = FPackageName::LongPackageNameToFilename(Blueprint->GetOutermost()->GetName(),
        FPackageName::GetAssetPackageExtension());
    check(UPackage::SavePackage(Blueprint->GetOutermost(), Blueprint, RF_Public | RF_Standalone,
        *Filename, GError, nullptr, false, true, SAVE_NoError));
}

// Guard every entry point with the net mode of the owning world.
UK2Node_IfThenElse* Server(UEdGraph* Graph, UEdGraphPin* Exec)
{
    auto* IsServer = Call(Graph, UKismetSystemLibrary::StaticClass(), TEXT("IsServer"));
    return Branch(Graph, Exec, Pin(IsServer, TEXT("ReturnValue")));
}

// Clear or add a clock entry in the given map.
UK2Node_CallFunction* EditMap(UEdGraph* Graph, UEdGraphPin* Exec, const TCHAR* Operation,
    const TCHAR* MapName, UEdGraphPin* Key = nullptr, UEdGraphPin* Value = nullptr)
{
    auto* Edit = Call(Graph, UBlueprintMapLibrary::StaticClass(), Operation);
    Wire(Read(Graph, MapName), Edit, TEXT("TargetMap"));
    if (Key) { Wire(Key, Edit, TEXT("Key")); }
    if (Value) { Wire(Value, Edit, TEXT("Value")); }
    Wire(Exec, Edit, TEXT("execute"));
    return Edit;
}

// Use UE's standard inlined foreach macro to process each player exactly once.
UK2Node_MacroInstance* ForEach(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Array)
{
    auto* Library = LoadObject<UBlueprint>(nullptr, TEXT("/Engine/EditorBlueprintResources/StandardMacros.StandardMacros"));
    check(Library);
    auto** LoopGraph = Library->MacroGraphs.FindByPredicate([](UEdGraph* Candidate) {
        return Candidate && Candidate->GetFName() == TEXT("ForEachLoop");
    });
    check(LoopGraph);
    auto* Loop = Node<UK2Node_MacroInstance>(Graph);
    Loop->SetMacroGraph(*LoopGraph);
    Loop->AllocateDefaultPins();
    Wire(Exec, Loop, TEXT("Exec"));
    Wire(Array, Loop, TEXT("Array"));
    return Loop;
}

// Claim the unique continuous Doretta interaction before recording any holds.
void BindRepair(UEdGraph* Graph, UEdGraphPin* Exec)
{
    auto* Clear = EditMap(Graph, Exec, TEXT("Map_Clear"), TEXT("PreviousHolds"));
    auto* FindDoretta = Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetActorOfClass"));
    ClassLiteral(FindDoretta, TEXT("ActorClass"), AEscortMule::StaticClass());
    Wire(Pin(Clear, TEXT("then")), FindDoretta, TEXT("execute"));
    auto* Doretta = Pin(FindDoretta, TEXT("ReturnValue"));
    auto* Found = Branch(Graph, Pin(FindDoretta, TEXT("then")), Valid(Graph, Doretta));

    auto* Components = Call(Graph, AActor::StaticClass(), TEXT("K2_GetComponentsByClass"));
    ClassLiteral(Components, TEXT("ComponentClass"), UContinuousUsableComponent::StaticClass());
    Wire(Doretta, Components, TEXT("self"));
    auto* Items = Pin(Components, TEXT("ReturnValue"));
    auto* Length = Call(Graph, UKismetArrayLibrary::StaticClass(), TEXT("Array_Length"));
    Wire(Items, Length, TEXT("TargetArray"));
    auto* ExactlyOne = Call(Graph, UKismetMathLibrary::StaticClass(), TEXT("EqualEqual_IntInt"));
    Wire(Pin(Length, TEXT("ReturnValue")), ExactlyOne, TEXT("A"));
    Pin(ExactlyOne, TEXT("B"))->DefaultValue = TEXT("1");
    auto* Unique = Branch(Graph, Pin(Found, TEXT("then")), Pin(ExactlyOne, TEXT("ReturnValue")));

    auto* First = Call(Graph, UKismetArrayLibrary::StaticClass(), TEXT("Array_Get"));
    Wire(Items, First, TEXT("TargetArray"));
    auto* Usable = Cast(Graph, Pin(First, TEXT("Item")), UContinuousUsableComponent::StaticClass());
    auto* UsableValid = Branch(Graph, Pin(Unique, TEXT("then")), Valid(Graph, Usable));
    auto* Interval = Read(Graph, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), Usable);
    auto* Positive = Branch(Graph, Pin(UsableValid, TEXT("then")), Math(Graph, TEXT("Greater_FloatFloat"), Interval, nullptr));
    auto* SavePeriod = Assign(Graph, Pin(Positive, TEXT("then")), TEXT("Period"), Interval);
    auto* SaveRepair = Assign(Graph, Pin(SavePeriod, TEXT("then")), TEXT("Repair"), Usable);
    auto* Park = Assign(Graph, Pin(SaveRepair, TEXT("then")), TEXT("TimeBetweenTicks"), nullptr,
        UContinuousUsableComponent::StaticClass(), Usable);
    Pin(Park, TEXT("TimeBetweenTicks"))->DefaultValue = ParkedInterval;
}

// Build a unique clock key from the pawn identity and this specific press of its use key.
UEdGraphPin* HoldKey(UEdGraph* Graph, UEdGraphPin* Player, UEdGraphPin* UseId)
{
    auto* Name = Call(Graph, UKismetSystemLibrary::StaticClass(), TEXT("GetObjectName"));
    Wire(Player, Name, TEXT("Object"));
    auto* Id = Call(Graph, UKismetStringLibrary::StaticClass(), TEXT("Conv_IntToString"));
    Wire(UseId, Id, TEXT("InInt"));
    auto* Prefix = Call(Graph, UKismetStringLibrary::StaticClass(), TEXT("Concat_StrStr"));
    Wire(Pin(Name, TEXT("ReturnValue")), Prefix, TEXT("A"));
    Pin(Prefix, TEXT("B"))->DefaultValue = TEXT(":");
    auto* Key = Call(Graph, UKismetStringLibrary::StaticClass(), TEXT("Concat_StrStr"));
    Wire(Pin(Prefix, TEXT("ReturnValue")), Key, TEXT("A"));
    Wire(Pin(Id, TEXT("ReturnValue")), Key, TEXT("B"));
    return Pin(Key, TEXT("ReturnValue"));
}

// Observe only authoritative holds on the exact repair component and replay its original callback.
void ScanHolds(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair)
{
    auto* Clear = EditMap(Graph, Exec, TEXT("Map_Clear"), TEXT("CurrentHolds"));
    auto* Players = Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetAllActorsOfClass"));
    ClassLiteral(Players, TEXT("ActorClass"), APlayerCharacter::StaticClass());
    Wire(Pin(Clear, TEXT("then")), Players, TEXT("execute"));
    auto* Loop = ForEach(Graph, Pin(Players, TEXT("then")), Pin(Players, TEXT("OutActors")));
    auto* Player = Cast(Graph, Pin(Loop, TEXT("Array Element")), APlayerCharacter::StaticClass());
    auto* PlayerValid = Branch(Graph, Pin(Loop, TEXT("LoopBody")), Valid(Graph, Player));
    auto* PlayerControlled = Call(Graph, APawn::StaticClass(), TEXT("IsPlayerControlled"));
    Wire(Player, PlayerControlled, TEXT("self"));
    auto* Controlled = Branch(Graph, Pin(PlayerValid, TEXT("then")), Pin(PlayerControlled, TEXT("ReturnValue")));
    auto* IsAlive = Call(Graph, APlayerCharacter::StaticClass(), TEXT("IsAlive"));
    Wire(Player, IsAlive, TEXT("self"));
    auto* Alive = Branch(Graph, Pin(Controlled, TEXT("then")), Pin(IsAlive, TEXT("ReturnValue")));
    auto* GetUse = Call(Graph, APlayerCharacter::StaticClass(), TEXT("GetUseComponent"));
    Wire(Player, GetUse, TEXT("self"));
    auto* Use = Pin(GetUse, TEXT("ReturnValue"));
    auto* HasUse = Branch(Graph, Pin(Alive, TEXT("then")), Valid(Graph, Use));

    auto* State = Node<UK2Node_BreakStruct>(Graph);
    State->StructType = FCharacterUseState::StaticStruct();
    State->AllocateDefaultPins();
    Wire(Read(Graph, TEXT("State"), UCharacterUseComponent::StaticClass(), Use), State, TEXT("CharacterUseState"));
    auto* IsRepair = Math(Graph, TEXT("EqualEqual_ObjectObject"), Pin(State, TEXT("ActiveUsable")), Repair);
    auto* Repairing = Branch(Graph, Pin(HasUse, TEXT("then")), IsRepair);
    auto* Key = HoldKey(Graph, Player, Pin(State, TEXT("UseId")));
    auto* Find = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Find"));
    Wire(Read(Graph, TEXT("PreviousHolds")), Find, TEXT("TargetMap"));
    Wire(Key, Find, TEXT("Key"));
    auto* Seen = Branch(Graph, Pin(Repairing, TEXT("then")), Pin(Find, TEXT("ReturnValue")));
    auto* Now = Pin(Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetTimeSeconds")), TEXT("ReturnValue"));
    auto* Period = Read(Graph, TEXT("Period"));
    auto* DueAt = Pin(Find, TEXT("Value"));
    auto* FirstDue = Math(Graph, TEXT("Add_FloatFloat"), Now, Period);
    EditMap(Graph, Pin(Seen, TEXT("else")), TEXT("Map_Add"), TEXT("CurrentHolds"), Key, FirstDue);

    auto* Due = Branch(Graph, Pin(Seen, TEXT("then")), Math(Graph, TEXT("GreaterEqual_FloatFloat"), Now, DueAt));
    EditMap(Graph, Pin(Due, TEXT("else")), TEXT("Map_Add"), TEXT("CurrentHolds"), Key, DueAt);

    // Retain phase after frame jitter. A long hitch skips missed pulses instead of healing in a burst.
    auto* NextDue = Math(Graph, TEXT("Add_FloatFloat"), DueAt, Period);
    auto* OnSchedule = Math(Graph, TEXT("Greater_FloatFloat"), NextDue, Now);
    auto* NextAllowed = Call(Graph, UKismetMathLibrary::StaticClass(), TEXT("SelectFloat"));
    Wire(NextDue, NextAllowed, TEXT("A"));
    Wire(FirstDue, NextAllowed, TEXT("B"));
    Wire(OnSchedule, NextAllowed, TEXT("bPickA"));
    auto* Advance = EditMap(Graph, Pin(Due, TEXT("then")), TEXT("Map_Add"), TEXT("CurrentHolds"), Key,
        Pin(NextAllowed, TEXT("ReturnValue")));

    auto* Pulse = Node<UK2Node_CallDelegate>(Graph);
    Pulse->DelegateReference.SetExternalMember(TEXT("UseTick"), UContinuousUsableComponent::StaticClass());
    Pulse->AllocateDefaultPins();
    Wire(Repair, Pulse, TEXT("self"));
    Wire(Player, Pulse, TEXT("User"));
    Wire(Pin(State, TEXT("Key")), Pulse, TEXT("Key"));
    Wire(Pin(Advance, TEXT("then")), Pulse, TEXT("execute"));

    Assign(Graph, Pin(Loop, TEXT("Completed")), TEXT("PreviousHolds"), Read(Graph, TEXT("CurrentHolds")));
}

// Create the mission-local scheduler and restore the stock timer when it relinquishes the component.
UBlueprint* MakeManager()
{
    auto* Manager = Blueprint(ManagerName);
    Member(Manager, TEXT("Repair"), UEdGraphSchema_K2::PC_Object, UContinuousUsableComponent::StaticClass());
    Member(Manager, TEXT("Period"), UEdGraphSchema_K2::PC_Float);
    Member(Manager, TEXT("PreviousHolds"), UEdGraphSchema_K2::PC_String, nullptr, true);
    Member(Manager, TEXT("CurrentHolds"), UEdGraphSchema_K2::PC_String, nullptr, true);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Manager);

    auto* Main = Graph(Manager, TEXT("RepairClocks"));
    auto* Tick = Event(Main, TEXT("ReceiveTick"));
    auto* Authority = Server(Main, Pin(Tick, TEXT("then")));
    auto* Repair = Read(Main, TEXT("Repair"));
    auto* Bound = Branch(Main, Pin(Authority, TEXT("then")), Valid(Main, Repair));
    BindRepair(Main, Pin(Bound, TEXT("else")));
    ScanHolds(Main, Pin(Bound, TEXT("then")), Repair);

    auto* Cleanup = Graph(Manager, TEXT("RestoreOriginalTimer"));
    auto* End = Event(Cleanup, TEXT("ReceiveEndPlay"));
    auto* CleanupAuthority = Server(Cleanup, Pin(End, TEXT("then")));
    auto* HeldRepair = Read(Cleanup, TEXT("Repair"));
    auto* StillBound = Branch(Cleanup, Pin(CleanupAuthority, TEXT("then")), Valid(Cleanup, HeldRepair));
    auto* CurrentPeriod = Read(Cleanup, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), HeldRepair);
    auto* Parked = Call(Cleanup, UKismetMathLibrary::StaticClass(), TEXT("EqualEqual_FloatFloat"));
    Wire(CurrentPeriod, Parked, TEXT("A"));
    Pin(Parked, TEXT("B"))->DefaultValue = ParkedInterval;
    auto* OwnsTimer = Branch(Cleanup, Pin(StillBound, TEXT("then")), Pin(Parked, TEXT("ReturnValue")));
    Assign(Cleanup, Pin(OwnsTimer, TEXT("then")), TEXT("TimeBetweenTicks"), Read(Cleanup, TEXT("Period")),
        UContinuousUsableComponent::StaticClass(), HeldRepair);

    Save(Manager, true);
    return Manager;
}

// Spawn one non-replicated manager from the loader's stock mission entry point.
void MakeInit(UClass* Manager)
{
    auto* Init = Blueprint(InitName);
    auto* InitGraph = Graph(Init, TEXT("StartOnHost"));
    auto* Begin = Event(InitGraph, TEXT("ReceiveBeginPlay"));
    auto* Authority = Server(InitGraph, Pin(Begin, TEXT("then")));
    auto* Existing = Call(InitGraph, UGameplayStatics::StaticClass(), TEXT("GetActorOfClass"));
    ClassLiteral(Existing, TEXT("ActorClass"), Manager);
    Wire(Pin(Authority, TEXT("then")), Existing, TEXT("execute"));
    auto* Present = Branch(InitGraph, Pin(Existing, TEXT("then")), Valid(InitGraph, Pin(Existing, TEXT("ReturnValue"))));
    auto* Spawn = Node<UK2Node_SpawnActorFromClass>(InitGraph);
    Spawn->AllocateDefaultPins();
    ClassLiteral(Spawn, TEXT("Class"), Manager);
    auto* Origin = Pin(Call(InitGraph, UKismetMathLibrary::StaticClass(), TEXT("MakeTransform")), TEXT("ReturnValue"));
    Wire(Origin, Spawn, TEXT("SpawnTransform"));
    Pin(Spawn, TEXT("CollisionHandlingOverride"))->DefaultValue = TEXT("AlwaysSpawn");
    Wire(Pin(Present, TEXT("else")), Spawn, TEXT("execute"));
    Save(Init);
}

// Run the serialized graph against editor fixture actors in a separate process.
bool Validate();
}

// Configure the commandlet so project content can be loaded and compiled without opening the editor UI.
UFdtAuthorCommandlet::UFdtAuthorCommandlet()
{
    IsClient = false;
    IsServer = false;
    IsEditor = true;
    LogToConsole = true;
}

// Dispatch one explicit authoring or validation operation.
int32 UFdtAuthorCommandlet::Main(const FString& Params)
{
    if (FParse::Param(*Params, TEXT("Generate")))
    {
        MakeInit(MakeManager()->GeneratedClass);
        UE_LOG(LogTemp, Display, TEXT("FDT_GENERATED"));
        return 0;
    }
    if (FParse::Param(*Params, TEXT("Validate")) && Validate())
    {
        UE_LOG(LogTemp, Display, TEXT("FDT_VALIDATED"));
        return 0;
    }
    return 1;
}

#include "FdtValidate.inl"
