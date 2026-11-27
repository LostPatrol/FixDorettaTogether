// Track current holds using actual Pawn and session objects and dispatch their independent deadlines.

// Use adjacent frame snapshots so ended holds and rejected sessions drop their clocks.
constexpr const TCHAR* PreviousClockFields[] = {TEXT("PreviousUseIds"), TEXT("PreviousSessions"),
    TEXT("PreviousEpochs"), TEXT("PreviousHolds")};
constexpr const TCHAR* CurrentClockFields[] = {TEXT("CurrentUseIds"), TEXT("CurrentSessions"),
    TEXT("CurrentEpochs"), TEXT("CurrentHolds")};

// Add a Pawn-keyed map with the requested field value type.
void ClockMap(UBlueprint* Manager, const TCHAR* Name, FName Category, UClass* TypeClass = nullptr)
{
    FEdGraphPinType Type;
    Type.PinCategory = UEdGraphSchema_K2::PC_Object;
    Type.PinSubCategoryObject = APlayerCharacter::StaticClass();
    Type.ContainerType = EPinContainerType::Map;
    Type.PinValueType.TerminalCategory = Category;
    Type.PinValueType.TerminalSubCategoryObject = TypeClass;
    check(FBlueprintEditorUtils::AddMemberVariable(Manager, FName(Name), Type));
}

// Add all identity and deadline fields needed by the two scans.
void DeclareClockMaps(UBlueprint* Manager)
{
    const FName Types[] = {UEdGraphSchema_K2::PC_Int, UEdGraphSchema_K2::PC_Object,
        UEdGraphSchema_K2::PC_Int, UEdGraphSchema_K2::PC_Float};
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Types); ++Index)
    {
        auto* TypeClass = Types[Index] == UEdGraphSchema_K2::PC_Object ? UPlayer::StaticClass() : nullptr;
        ClockMap(Manager, PreviousClockFields[Index], Types[Index], TypeClass);
        ClockMap(Manager, CurrentClockFields[Index], Types[Index], TypeClass);
    }
}

// Validate the pawn and unpack only its authoritative state for this exact interaction.
struct FRepairHold
{
    UEdGraphPin* Exec;
    UEdGraphPin* UseId;
    UEdGraphPin* Key;
};

// Keep object reads behind explicit execution branches so removed pawns cannot leak stale state.
FRepairHold ActiveRepair(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Player, UEdGraphPin* Repair)
{
    auto* IsValid = Branch(Graph, Exec, Valid(Graph, Player));
    auto* IsAlive = Call(Graph, APlayerCharacter::StaticClass(), TEXT("IsAlive"));
    Wire(Player, IsAlive, TEXT("self"));
    auto* Alive = Branch(Graph, Pin(IsValid, TEXT("then")), Pin(IsAlive, TEXT("ReturnValue")));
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
    return {Pin(Repairing, TEXT("then")), Pin(State, TEXT("UseId")), Pin(State, TEXT("Key"))};
}

// Select one of two world-time deadlines without changing either clock.
UEdGraphPin* PickDeadline(UEdGraph* Graph, UEdGraphPin* PickFirst, UEdGraphPin* First, UEdGraphPin* Other)
{
    auto* Select = Call(Graph, UKismetMathLibrary::StaticClass(), TEXT("SelectFloat"));
    Wire(PickFirst, Select, TEXT("bPickA"));
    Wire(First, Select, TEXT("A"));
    Wire(Other, Select, TEXT("B"));
    return Pin(Select, TEXT("ReturnValue"));
}

// Record an observed UseId even for a departed seat so rejoining cannot revive its stale hold.
void CollectHold(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Player, UEdGraphPin* Repair)
{
    const auto Hold = ActiveRepair(Graph, Exec, Player, Repair);
    auto* RecordUse = EditMap(Graph, Hold.Exec, TEXT("Map_Add"), TEXT("CurrentUseIds"), Player, Hold.UseId);
    const auto Seat = EligiblePlayer(Graph, Pin(RecordUse, TEXT("then")), Player);
    auto* LastUse = FindMap(Graph, TEXT("PreviousUseIds"), Player);
    auto* SameUseId = Math(Graph, TEXT("EqualEqual_IntInt"), Pin(LastUse, TEXT("Value")), Hold.UseId);
    auto* SamePress = And(Graph, Pin(LastUse, TEXT("ReturnValue")), SameUseId);
    auto* PreviousSeat = FindMap(Graph, TEXT("PreviousSessions"), Player);
    auto* SameSession = Math(Graph, TEXT("EqualEqual_ObjectObject"), Pin(PreviousSeat, TEXT("Value")), Seat.Session);
    auto* CurrentEpoch = Pin(FindMap(Graph, TEXT("SessionEpochs"), Seat.PlayerState), TEXT("Value"));
    auto* LastEpoch = Pin(FindMap(Graph, TEXT("PreviousEpochs"), Player), TEXT("Value"));
    auto* SameEpoch = Math(Graph, TEXT("EqualEqual_IntInt"), LastEpoch, CurrentEpoch);
    auto* Kept = And(Graph, SameSession, SameEpoch);
    auto* Stale = Branch(Graph, Seat.AcceptedExec, And(Graph, SamePress, Not(Graph, Kept)));
    auto* SaveSeat = EditMap(Graph, Pin(Stale, TEXT("else")), TEXT("Map_Add"), TEXT("CurrentSessions"), Player, Seat.Session);
    auto* SaveEpoch = EditMap(Graph, Pin(SaveSeat, TEXT("then")), TEXT("Map_Add"), TEXT("CurrentEpochs"), Player, CurrentEpoch);

    auto* Continue = Sequence(Graph, Pin(SaveEpoch, TEXT("then")));
    auto* Deadline = FindMap(Graph, TEXT("PreviousHolds"), Player);
    auto* Existing = And(Graph, SamePress, Pin(Deadline, TEXT("ReturnValue")));
    auto* Continuing = Branch(Graph, Pin(Continue, TEXT("then_0")), Existing);
    Flag(Graph, Pin(Continuing, TEXT("then")), TEXT("ContinuingHold"), true);

    auto* Period = Read(Graph, TEXT("ObservedPeriod"));
    auto* FirstDue = Math(Graph, TEXT("Add_FloatFloat"), Now(Graph), Period);
    auto* Due = PickDeadline(Graph, Existing, Pin(Deadline, TEXT("Value")), FirstDue);
    auto* WasStockUser = Math(Graph, TEXT("EqualEqual_ObjectObject"), Player, Read(Graph, TEXT("StockUser")));
    auto* AlreadyCredited = And(Graph, WasStockUser, Read(Graph, TEXT("StockPending")));
    auto* AfterStock = Math(Graph, TEXT("Add_FloatFloat"), Read(Graph, TEXT("StockAt")), Period);
    EditMap(Graph, Pin(Continue, TEXT("then_1")), TEXT("Map_Add"), TEXT("CurrentHolds"), Player,
        PickDeadline(Graph, AlreadyCredited, AfterStock, Due));
}

// Replay one due hold, checking its real session again before invoking the native repair delegate.
void ReplayHold(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Player, UEdGraphPin* Repair)
{
    auto* Armed = Branch(Graph, Exec, Not(Graph, ClockIs(Graph, StockClock)));
    auto* Account = FindMap(Graph, TEXT("CurrentHolds"), Player);
    auto* DueAt = Pin(Account, TEXT("Value"));
    auto* DueNow = Math(Graph, TEXT("GreaterEqual_FloatFloat"), Now(Graph), DueAt);
    auto* Due = Branch(Graph, Pin(Armed, TEXT("then")), And(Graph, Pin(Account, TEXT("ReturnValue")), DueNow));
    const auto Hold = ActiveRepair(Graph, Pin(Due, TEXT("then")), Player, Repair);
    const auto Seat = EligiblePlayer(Graph, Hold.Exec, Player);
    auto* SameUse = Math(Graph, TEXT("EqualEqual_IntInt"), Hold.UseId,
        Pin(FindMap(Graph, TEXT("CurrentUseIds"), Player), TEXT("Value")));
    auto* SameSession = Math(Graph, TEXT("EqualEqual_ObjectObject"), Seat.Session,
        Pin(FindMap(Graph, TEXT("CurrentSessions"), Player), TEXT("Value")));
    auto* SameEpoch = Math(Graph, TEXT("EqualEqual_IntInt"), Pin(FindMap(Graph, TEXT("SessionEpochs"), Seat.PlayerState), TEXT("Value")),
        Pin(FindMap(Graph, TEXT("CurrentEpochs"), Player), TEXT("Value")));
    auto* Current = Branch(Graph, Seat.AcceptedExec, And(Graph, SameUse, And(Graph, SameSession, SameEpoch)));
    auto* HealthValid = Branch(Graph, Pin(Current, TEXT("then")), Valid(Graph, Read(Graph, TEXT("RepairHealth"))));
    ReleaseClock(Graph, Pin(HealthValid, TEXT("else")), true);
    auto* CanHeal = Branch(Graph, Pin(HealthValid, TEXT("then")), HasRepairRoom(Graph));
    ReleaseClock(Graph, Pin(CanHeal, TEXT("else")), false);
    auto* Before = Assign(Graph, Pin(CanHeal, TEXT("then")), TEXT("ReplayBefore"), Health(Graph));
    auto* Replay = Flag(Graph, Pin(Before, TEXT("then")), TEXT("ReplayingRepair"), true);

    auto* Pulse = Node<UK2Node_CallDelegate>(Graph);
    Pulse->DelegateReference.SetExternalMember(TEXT("UseTick"), UContinuousUsableComponent::StaticClass());
    Pulse->AllocateDefaultPins();
    Wire(Repair, Pulse, TEXT("self"));
    Wire(Player, Pulse, TEXT("User"));
    Wire(Hold.Key, Pulse, TEXT("Key"));
    Wire(Replay, Pulse, TEXT("execute"));
    auto* Replayed = Flag(Graph, Pin(Pulse, TEXT("then")), TEXT("ReplayingRepair"), false);

    // Preserve each phase. On a long hitch, resume a full period later without a repair burst.
    auto* Period = Read(Graph, TEXT("ObservedPeriod"));
    auto* Following = Math(Graph, TEXT("Add_FloatFloat"), DueAt, Period);
    auto* Future = Math(Graph, TEXT("Greater_FloatFloat"), Following, Now(Graph));
    auto* Later = Math(Graph, TEXT("Add_FloatFloat"), Now(Graph), Period);
    auto* Advance = EditMap(Graph, Replayed, TEXT("Map_Add"), TEXT("CurrentHolds"), Player,
        PickDeadline(Graph, Future, Following, Later));

    // Validate each repairer. The game may accept one user's replay and reject another's.
    auto* AfterValid = Branch(Graph, Pin(Advance, TEXT("then")), Valid(Graph, Read(Graph, TEXT("RepairHealth"))));
    ReleaseClock(Graph, Pin(AfterValid, TEXT("else")), true);
    auto* Gain = Math(Graph, TEXT("Greater_FloatFloat"), Health(Graph), Read(Graph, TEXT("ReplayBefore")));
    auto* Verified = Branch(Graph, Pin(AfterValid, TEXT("then")), Gain);
    ReleaseClock(Graph, Pin(Verified, TEXT("else")), true);
    auto* Proving = Branch(Graph, Pin(Verified, TEXT("then")), ClockIs(Graph, TrialClock));
    SetClock(Graph, Pin(Proving, TEXT("then")), SeparateClocks);
}

// Decide whether to leave stock alone, test the handoff, maintain it, or restore immediately.
void UpdateRepairClock(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair)
{
    auto* Length = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Length"));
    Wire(Read(Graph, TEXT("CurrentHolds")), Length, TEXT("TargetMap"));
    auto* Count = Pin(Length, TEXT("ReturnValue"));
    auto* HasTwo = IntCompare(Graph, TEXT("GreaterEqual_IntInt"), Count, TEXT("2"));
    auto* HasHolds = IntCompare(Graph, TEXT("Greater_IntInt"), Count, TEXT("0"));
    auto* Stock = Branch(Graph, Exec, ClockIs(Graph, StockClock));
    TryRepairClock(Graph, Pin(Stock, TEXT("then")), Repair, HasTwo);

    auto* Period = Read(Graph, TEXT("ObservedPeriod"));
    auto* Interval = Read(Graph, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), Repair);
    auto* Unchanged = Math(Graph, TEXT("EqualEqual_FloatFloat"), Interval, Period);
    auto* HoldsTick = And(Graph, Unchanged, Not(Graph, IsRepairTickEnabled(Graph, Repair)));
    auto* StillOurClock = Branch(Graph, Pin(Stock, TEXT("else")), HoldsTick);
    ReleaseClock(Graph, Pin(StillOurClock, TEXT("else")), true);
    auto* CanContinue = And(Graph, HasHolds, Read(Graph, TEXT("ContinuingHold")));
    auto* Proving = ClockIs(Graph, TrialClock);
    auto* AtLeastTwoInTrial = Math(Graph, TEXT("BooleanOR"), HasTwo, Not(Graph, Proving));
    auto* Continuous = Branch(Graph, Pin(StillOurClock, TEXT("then")), And(Graph, CanContinue, AtLeastTwoInTrial));
    ReleaseClock(Graph, Pin(Continuous, TEXT("else")), false);

    // Wait through one nominal stock interval for an unsuppressed native timer to expose itself.
    auto* Quiet = Math(Graph, TEXT("Greater_FloatFloat"), Now(Graph), Read(Graph, TEXT("TrialUntil")));
    auto* Ready = Branch(Graph, Pin(Continuous, TEXT("then")), Math(Graph, TEXT("BooleanOR"), Quiet, Not(Graph, Proving)));
    auto* Keys = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Keys"));
    Wire(Read(Graph, TEXT("CurrentHolds")), Keys, TEXT("TargetMap"));
    Wire(Pin(Ready, TEXT("then")), Keys, TEXT("execute"));
    auto* Loop = ForEach(Graph, Pin(Keys, TEXT("then")), Pin(Keys, TEXT("Keys")));
    ReplayHold(Graph, Pin(Loop, TEXT("LoopBody")), Pin(Loop, TEXT("Array Element")), Repair);
}

// Scan first, then select a clock and dispatch only validated due holds in this world.
void ScanHolds(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair)
{
    auto* HealthValid = Branch(Graph, Exec, Valid(Graph, Read(Graph, TEXT("RepairHealth"))));
    ReleaseClock(Graph, Pin(HealthValid, TEXT("else")), true);
    auto* ClearNext = Flag(Graph, Pin(HealthValid, TEXT("then")), TEXT("ContinuingHold"), false);
    for (const auto* Name : CurrentClockFields)
    {
        ClearNext = Pin(EditMap(Graph, ClearNext, TEXT("Map_Clear"), Name), TEXT("then"));
    }
    auto* Players = Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetAllActorsOfClass"));
    ClassLiteral(Players, TEXT("ActorClass"), APlayerCharacter::StaticClass());
    Wire(ClearNext, Players, TEXT("execute"));
    auto* Loop = ForEach(Graph, Pin(Players, TEXT("then")), Pin(Players, TEXT("OutActors")));
    auto* Player = Cast(Graph, Pin(Loop, TEXT("Array Element")), APlayerCharacter::StaticClass());
    CollectHold(Graph, Pin(Loop, TEXT("LoopBody")), Player, Repair);

    auto* After = Sequence(Graph, Pin(Loop, TEXT("Completed")));
    UpdateRepairClock(Graph, Pin(After, TEXT("then_0")), Repair);
    auto* Finish = Flag(Graph, Pin(After, TEXT("then_1")), TEXT("StockPending"), false);
    auto* StillValid = Branch(Graph, Finish, Valid(Graph, Read(Graph, TEXT("RepairHealth"))));
    auto* Sample = Assign(Graph, Pin(StillValid, TEXT("then")), TEXT("LastHealth"), Health(Graph));
    auto* Commit = Pin(Sample, TEXT("then"));
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(PreviousClockFields); ++Index)
    {
        Commit = Pin(Assign(Graph, Commit, PreviousClockFields[Index], Read(Graph, CurrentClockFields[Index])), TEXT("then"));
    }
}
