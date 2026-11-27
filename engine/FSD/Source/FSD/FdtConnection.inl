// Generate authoritative repair-session checks using the world's current player roster.

// The function and lifecycle handlers are private to the generated mission manager.
constexpr TCHAR RepairSessionFunction[] = TEXT("ResolveRepairSession");
constexpr TCHAR RepairRosterSource[] = TEXT("RepairRosterSource");
constexpr TCHAR RepairPlayerLeft[] = TEXT("RepairPlayerLeft");
constexpr TCHAR RepairPlayerJoined[] = TEXT("RepairPlayerJoined");

// Keep the accepted path with the exact session identities used for clock lookup.
struct FPlayerEligibility
{
    UEdGraphPin* AcceptedExec;
    UEdGraphPin* Session;
    UEdGraphPin* PlayerState;
};

// Build an object pin type for function parameters and map identities.
FEdGraphPinType RepairObjectPin(UClass* Class)
{
    FEdGraphPinType Type;
    Type.PinCategory = UEdGraphSchema_K2::PC_Object;
    Type.PinSubCategoryObject = Class;
    return Type;
}

// Store observed departure and a per-state generation for same-object reconnections.
void DeclareRepairSessionState(UBlueprint* Manager)
{
    Member(Manager, RepairRosterSource, UEdGraphSchema_K2::PC_Object, AFSDGameState::StaticClass());
    auto Type = RepairObjectPin(APlayerState::StaticClass());
    Type.ContainerType = EPinContainerType::Map;
    Type.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_Boolean;
    check(FBlueprintEditorUtils::AddMemberVariable(Manager, TEXT("DepartedPlayers"), Type));
    Type.PinValueType.TerminalCategory = UEdGraphSchema_K2::PC_Int;
    check(FBlueprintEditorUtils::AddMemberVariable(Manager, TEXT("SessionEpochs"), Type));
}

// Resolve an active session without evaluating property reads on invalid objects.
void MakeRepairSessionGraph(UBlueprint* Manager)
{
    auto* Graph = FBlueprintEditorUtils::CreateNewGraph(Manager, FName(RepairSessionFunction),
        UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
    FBlueprintEditorUtils::AddFunctionGraph(Manager, Graph, true, static_cast<UClass*>(nullptr));
    TArray<UK2Node_FunctionEntry*> Entries;
    Graph->GetNodesOfClass(Entries);
    check(Entries.Num() == 1);
    auto* Entry = Entries[0];
    auto* Player = Entry->CreateUserDefinedPin(TEXT("Candidate"), RepairObjectPin(APlayerCharacter::StaticClass()), EGPD_Output);

    // All early returns expose the same nullable session and player-state outputs.
    auto* Reject = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry);
    Reject->CreateUserDefinedPin(TEXT("Session"), RepairObjectPin(UPlayer::StaticClass()), EGPD_Input);
    Reject->CreateUserDefinedPin(TEXT("PlayerState"), RepairObjectPin(APlayerState::StaticClass()), EGPD_Input);
    Pin(Reject, TEXT("execute"))->BreakAllPinLinks();
    auto* Accept = Node<UK2Node_FunctionResult>(Graph);
    Accept->FunctionReference = Reject->FunctionReference;
    Accept->AllocateDefaultPins();
    Accept->CreateUserDefinedPin(TEXT("Session"), RepairObjectPin(UPlayer::StaticClass()), EGPD_Input);
    Accept->CreateUserDefinedPin(TEXT("PlayerState"), RepairObjectPin(APlayerState::StaticClass()), EGPD_Input);

    // A single exit function result represents every ineligible case.
    auto* Exec = Pin(Entry, TEXT("then"));
    const auto Require = [&](UEdGraphPin* Condition)
    {
        auto* Decision = Branch(Graph, Exec, Condition);
        Wire(Pin(Decision, TEXT("else")), Reject, TEXT("execute"));
        Exec = Pin(Decision, TEXT("then"));
    };
    Require(Valid(Graph, Player));
    auto* GetController = Call(Graph, APawn::StaticClass(), TEXT("GetController"));
    Wire(Player, GetController, TEXT("self"));
    auto* Controller = Cast(Graph, Pin(GetController, TEXT("ReturnValue")), APlayerController::StaticClass());
    Require(Valid(Graph, Controller));

    auto* GetPawn = Call(Graph, AController::StaticClass(), TEXT("K2_GetPawn"));
    Wire(Controller, GetPawn, TEXT("self"));
    Require(Math(Graph, TEXT("EqualEqual_ObjectObject"), Player, Pin(GetPawn, TEXT("ReturnValue"))));

    // The engine clears Player at connection cleanup, before it destroys the controller.
    auto* Session = Read(Graph, TEXT("Player"), APlayerController::StaticClass(), Controller);
    Require(Valid(Graph, Session));
    auto* SessionOwner = Read(Graph, TEXT("PlayerController"), UPlayer::StaticClass(), Session);
    Require(Math(Graph, TEXT("EqualEqual_ObjectObject"), Controller, SessionOwner));

    auto* State = Read(Graph, TEXT("PlayerState"), AController::StaticClass(), Controller);
    Require(Valid(Graph, State));
    auto* GameState = Pin(Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetGameState")), TEXT("ReturnValue"));
    Require(Valid(Graph, GameState));
    auto* InRoster = Call(Graph, UKismetArrayLibrary::StaticClass(), TEXT("Array_Contains"));
    Wire(Read(Graph, TEXT("PlayerArray"), AGameStateBase::StaticClass(), GameState), InRoster, TEXT("TargetArray"));
    Wire(State, InRoster, TEXT("ItemToFind"));
    Require(Pin(InRoster, TEXT("ReturnValue")));

    auto* Absent = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Contains"));
    Wire(Read(Graph, TEXT("DepartedPlayers")), Absent, TEXT("TargetMap"));
    Wire(State, Absent, TEXT("Key"));
    auto* NotDeparted = Call(Graph, UKismetMathLibrary::StaticClass(), TEXT("Not_PreBool"));
    Wire(Pin(Absent, TEXT("ReturnValue")), NotDeparted, TEXT("A"));
    Require(Pin(NotDeparted, TEXT("ReturnValue")));

    Wire(Exec, Accept, TEXT("execute"));
    Wire(Session, Accept, TEXT("Session"));
    Wire(State, Accept, TEXT("PlayerState"));
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Manager);
}

// Continue only if the current authoritative session was resolved.
FPlayerEligibility EligiblePlayer(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Player)
{
    auto* Resolve = CustomCall(Graph, Exec, RepairSessionFunction);
    Wire(Player, Resolve, TEXT("Candidate"));
    auto* Session = Pin(Resolve, TEXT("Session"));
    auto* Decision = Branch(Graph, Pin(Resolve, TEXT("then")), Valid(Graph, Session));
    return {Pin(Decision, TEXT("then")), Session, Pin(Resolve, TEXT("PlayerState"))};
}

// Mark a departed seat even when DRG retains its pawn or controller for a rejoin.
void RepairRosterEvents(UBlueprint* Manager)
{
    auto* Events = Graph(Manager, TEXT("RepairRosterLifecycle"));
    const auto StateType = RepairObjectPin(AFSDPlayerState::StaticClass());
    auto* Leave = CustomEvent(Events, RepairPlayerLeft);
    auto* Departed = Leave->CreateUserDefinedPin(TEXT("PlayerState"), StateType, EGPD_Output);
    auto* KnownDeparture = Branch(Events, Pin(Leave, TEXT("then")), Valid(Events, Departed));
    auto* Mark = EditMap(Events, Pin(KnownDeparture, TEXT("then")), TEXT("Map_Add"), TEXT("DepartedPlayers"), Departed);
    Pin(Mark, TEXT("Value"))->DefaultValue = TEXT("true");
    auto* Old = FindMap(Events, TEXT("SessionEpochs"), Departed);
    auto* Increment = Call(Events, UKismetMathLibrary::StaticClass(), TEXT("Add_IntInt"));
    Wire(Pin(Old, TEXT("Value")), Increment, TEXT("A"));
    Pin(Increment, TEXT("B"))->DefaultValue = TEXT("1");
    EditMap(Events, Pin(Mark, TEXT("then")), TEXT("Map_Add"), TEXT("SessionEpochs"), Departed,
        Pin(Increment, TEXT("ReturnValue")));

    auto* Join = CustomEvent(Events, RepairPlayerJoined);
    auto* Joined = Join->CreateUserDefinedPin(TEXT("PlayerState"), StateType, EGPD_Output);
    auto* KnownJoin = Branch(Events, Pin(Join, TEXT("then")), Valid(Events, Joined));
    EditMap(Events, Pin(KnownJoin, TEXT("then")), TEXT("Map_Remove"), TEXT("DepartedPlayers"), Joined);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Manager);
}

// Remove only this manager's subscriptions from the previously tracked GameState.
void UnbindRepairRoster(UEdGraph* Graph, UEdGraphPin* Exec)
{
    auto* Old = Read(Graph, RepairRosterSource);
    auto* Present = Branch(Graph, Exec, Valid(Graph, Old));
    auto* Leave = WatchDelegate(Graph, Pin(Present, TEXT("then")), Old, AFSDGameState::StaticClass(),
        TEXT("OnPlayerLeave"), RepairPlayerLeft, true);
    WatchDelegate(Graph, Pin(Leave, TEXT("then")), Old, AFSDGameState::StaticClass(),
        TEXT("OnPlayerJoined"), RepairPlayerJoined, true);
}

// Attach to the current mission roster and discard records belonging to a replaced GameState.
UEdGraphPin* EnsureRepairRoster(UEdGraph* Graph, UEdGraphPin* Exec)
{
    auto* Begin = Sequence(Graph, Exec);
    auto* CurrentState = Pin(Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetGameState")), TEXT("ReturnValue"));
    auto* Current = Cast(Graph, CurrentState, AFSDGameState::StaticClass());
    auto* Same = Math(Graph, TEXT("EqualEqual_ObjectObject"), Read(Graph, RepairRosterSource), Current);
    auto* Changed = Branch(Graph, Begin->GetThenPinGivenIndex(0), Same);
    auto* Replace = Sequence(Graph, Pin(Changed, TEXT("else")));
    UnbindRepairRoster(Graph, Replace->GetThenPinGivenIndex(0));
    auto* ClearDeparted = EditMap(Graph, Replace->GetThenPinGivenIndex(1), TEXT("Map_Clear"), TEXT("DepartedPlayers"));
    auto* ClearEpochs = EditMap(Graph, Pin(ClearDeparted, TEXT("then")), TEXT("Map_Clear"), TEXT("SessionEpochs"));
    auto* Store = Assign(Graph, Pin(ClearEpochs, TEXT("then")), RepairRosterSource, Current);
    auto* Present = Branch(Graph, Pin(Store, TEXT("then")), Valid(Graph, Current));
    auto* Leave = WatchDelegate(Graph, Pin(Present, TEXT("then")), Current, AFSDGameState::StaticClass(),
        TEXT("OnPlayerLeave"), RepairPlayerLeft);
    WatchDelegate(Graph, Pin(Leave, TEXT("then")), Current, AFSDGameState::StaticClass(),
        TEXT("OnPlayerJoined"), RepairPlayerJoined);
    return Begin->GetThenPinGivenIndex(1);
}
