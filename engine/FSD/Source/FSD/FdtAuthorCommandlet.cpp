// Generate a host-only Blueprint scheduler that calls Doretta's existing repair delegate.
#include "FdtAuthorCommandlet.h"
#include "FdtStockTypes.h"

#include "Engine/Blueprint.h"
#include "Engine/Player.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_BreakStruct.h"
#include "K2Node_CallArrayFunction.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Event.h"
#include "K2Node_ExecutionSequence.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_RemoveDelegate.h"
#include "K2Node_Self.h"
#include "K2Node_SpawnActorFromClass.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/BlueprintMapLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetArrayLibrary.h"
#include "Kismet/KismetMathLibrary.h"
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
void Member(UBlueprint* Blueprint, const TCHAR* Name, FName Category, UObject* Class = nullptr)
{
    FEdGraphPinType Type;
    Type.PinCategory = Category;
    Type.PinSubCategoryObject = Class;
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

// Look up a key in an object-keyed clock or session map.
UK2Node_CallFunction* FindMap(UEdGraph* Graph, const TCHAR* Name, UEdGraphPin* Key)
{
    auto* Find = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Find"));
    Wire(Read(Graph, Name), Find, TEXT("TargetMap"));
    Wire(Key, Find, TEXT("Key"));
    return Find;
}

// Create a local Blueprint event before building its dispatch and binding sites.
UK2Node_CustomEvent* CustomEvent(UEdGraph* Graph, const TCHAR* Name)
{
    auto* Event = Node<UK2Node_CustomEvent>(Graph);
    Event->CustomFunctionName = FName(Name);
    Event->AllocateDefaultPins();
    return Event;
}

// Invoke a generated event on the manager using its normal Blueprint self binding.
UK2Node_CallFunction* CustomCall(UEdGraph* Graph, UEdGraphPin* Exec, const TCHAR* Name)
{
    auto* Call = Node<UK2Node_CallFunction>(Graph);
    Call->FunctionReference.SetSelfMember(FName(Name));
    Call->AllocateDefaultPins();
    Wire(Exec, Call, TEXT("execute"));
    return Call;
}

// Bind or remove only this manager's typed listener on an existing multicast event.
UK2Node_BaseMCDelegate* WatchDelegate(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Target, UClass* Owner,
    const TCHAR* Property, const TCHAR* EventName, bool Remove = false)
{
    auto* Self = Node<UK2Node_Self>(Graph);
    Self->AllocateDefaultPins();
    auto* Ref = Node<UK2Node_CreateDelegate>(Graph);
    Ref->AllocateDefaultPins();
    Wire(Pin(Self, TEXT("self")), Ref->GetObjectInPin());

    UK2Node_BaseMCDelegate* Bind = Remove
        ? static_cast<UK2Node_BaseMCDelegate*>(Node<UK2Node_RemoveDelegate>(Graph))
        : Node<UK2Node_AddDelegate>(Graph);
    Bind->DelegateReference.SetExternalMember(FName(Property), Owner);
    Bind->AllocateDefaultPins();
    Wire(Target, Bind, TEXT("self"));
    Wire(Ref->GetDelegateOutPin(), Bind->GetDelegatePin());
    Ref->SetFunction(FName(EventName));
    Wire(Exec, Bind, TEXT("execute"));
    return Bind;
}

// Route a synchronous completion after a graph that may terminate at several branches.
UK2Node_ExecutionSequence* Sequence(UEdGraph* Graph, UEdGraphPin* Exec)
{
    auto* Part = Node<UK2Node_ExecutionSequence>(Graph);
    Part->AllocateDefaultPins();
    Wire(Exec, Part, TEXT("execute"));
    return Part;
}

// Assign a literal for a Boolean graph field.
UEdGraphPin* Flag(UEdGraph* Graph, UEdGraphPin* Exec, const TCHAR* Name, bool Value)
{
    auto* Set = Assign(Graph, Exec, Name, nullptr);
    Pin(Set, Name)->DefaultValue = Value ? TEXT("true") : TEXT("false");
    return Pin(Set, TEXT("then"));
}

// Make a pure Boolean inversion.
UEdGraphPin* Not(UEdGraph* Graph, UEdGraphPin* Value)
{
    return Math(Graph, TEXT("Not_PreBool"), Value, nullptr);
}

// Make sure every prerequisite is true after its owning objects have been validated.
UEdGraphPin* And(UEdGraph* Graph, UEdGraphPin* First, UEdGraphPin* Second)
{
    return Math(Graph, TEXT("BooleanAND"), First, Second);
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

#include "FdtConnection.inl"
#include "FdtRepairTakeover.inl"
#include "FdtRepairClocks.inl"

// Generate one mission-local repair manager and unbind its listeners on teardown.
UBlueprint* MakeManager()
{
    auto* Manager = Blueprint(ManagerName);
    Member(Manager, TEXT("Repair"), UEdGraphSchema_K2::PC_Object, UContinuousUsableComponent::StaticClass());
    Member(Manager, TEXT("RepairHealth"), UEdGraphSchema_K2::PC_Object, UHealthComponent::StaticClass());
    Member(Manager, TEXT("StockUser"), UEdGraphSchema_K2::PC_Object, APlayerCharacter::StaticClass());
    Member(Manager, TEXT("RepairOwner"), UEdGraphSchema_K2::PC_Object, AEscortMule::StaticClass());
    for (const auto* Name : {TEXT("ObservedPeriod"), TEXT("StockAt"), TEXT("RetryAfter"), TEXT("ReplayBefore"),
        TEXT("NormalAmount"), TEXT("UnderAttackAmount")})
    {
        Member(Manager, Name, UEdGraphSchema_K2::PC_Float);
    }
    for (const auto* Name : {TEXT("Cooperative"), TEXT("StockPending"), TEXT("ContinuingHold")})
    {
        Member(Manager, Name, UEdGraphSchema_K2::PC_Boolean);
    }
    DeclareClockMaps(Manager);
    DeclareRepairSessionState(Manager);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Manager);
    MakeRepairSessionGraph(Manager);
    RepairRosterEvents(Manager);
    RepairClockEvents(Manager);

    auto* Main = Graph(Manager, TEXT("RepairClocks"));
    auto* Tick = Event(Main, TEXT("ReceiveTick"));
    auto* Authority = Server(Main, Pin(Tick, TEXT("then")));
    auto* Ready = EnsureRepairRoster(Main, Pin(Authority, TEXT("then")));
    auto* Repair = Read(Main, TEXT("Repair"));
    auto* Bound = Branch(Main, Ready, And(Main, Valid(Main, Repair), Valid(Main, Read(Main, TEXT("RepairHealth")))));
    auto* Reset = Pin(Bound, TEXT("else"));
    for (const auto* Name : PreviousClockFields)
    {
        Reset = Pin(EditMap(Main, Reset, TEXT("Map_Clear"), Name), TEXT("then"));
    }
    BindRepair(Main, Reset);
    ScanHolds(Main, Pin(Bound, TEXT("then")), Repair);

    auto* Cleanup = Graph(Manager, TEXT("UnbindOnEndPlay"));
    auto* End = Event(Cleanup, TEXT("ReceiveEndPlay"));
    auto* Shutdown = Sequence(Cleanup, Pin(End, TEXT("then")));
    CustomCall(Cleanup, Pin(Shutdown, TEXT("then_0")), TEXT("ReleaseRepairClock"));
    UnbindRepairRoster(Cleanup, Pin(Shutdown, TEXT("then_1")));
    auto* Then = Shutdown->CreatePin(EGPD_Output, UEdGraphSchema_K2::PC_Exec, TEXT("then_2"));
    auto* HeldRepair = Read(Cleanup, TEXT("Repair"));
    auto* Existing = Branch(Cleanup, Then, Valid(Cleanup, HeldRepair));
    WatchDelegate(Cleanup, Pin(Existing, TEXT("then")), HeldRepair, UContinuousUsableComponent::StaticClass(),
        TEXT("UseTick"), TEXT("OnStockRepairTick"), true);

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
