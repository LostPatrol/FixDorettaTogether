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
    // A null sender can still credit the only pawn holding the repair before this frame.
    auto* PreviousCount = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Length"));
    Wire(Read(Graph, TEXT("PreviousHolds")), PreviousCount, TEXT("TargetMap"));
    auto* WasSolo = And(Graph, Existing, IntCompare(Graph, TEXT("EqualEqual_IntInt"),
        Pin(PreviousCount, TEXT("ReturnValue")), TEXT("1")));
    auto* Unattributed = And(Graph, WasSolo, Not(Graph, Valid(Graph, Read(Graph, TEXT("StockUser")))));
    auto* Credited = Math(Graph, TEXT("BooleanOR"), WasStockUser, Unattributed);
    auto* AlreadyCredited = And(Graph, Credited, Read(Graph, TEXT("StockPending")));
    auto* AfterStock = Math(Graph, TEXT("Add_FloatFloat"), Read(Graph, TEXT("StockAt")), Period);
    EditMap(Graph, Pin(Continue, TEXT("then_1")), TEXT("Map_Add"), TEXT("CurrentHolds"), Player,
        PickDeadline(Graph, AlreadyCredited, AfterStock, Due));
}

// Advance each phase even in solo mode; only cooperative deadlines invoke a repair.
void ProcessDeadline(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Player, UEdGraphPin* Repair)
{
    auto* Account = FindMap(Graph, TEXT("CurrentHolds"), Player);
    auto* DueAt = Pin(Account, TEXT("Value"));
    auto* DueNow = Math(Graph, TEXT("GreaterEqual_FloatFloat"), Now(Graph), DueAt);
    auto* Due = Branch(Graph, Exec, And(Graph, Pin(Account, TEXT("ReturnValue")), DueNow));

    // Skip elapsed cycles after a hitch while retaining this player's original phase.
    auto* Period = Read(Graph, TEXT("ObservedPeriod"));
    auto* Late = Math(Graph, TEXT("Subtract_FloatFloat"), Now(Graph), DueAt);
    auto* Remainder = Math(Graph, TEXT("Percent_FloatFloat"), Late, Period);
    auto* Remaining = Math(Graph, TEXT("Subtract_FloatFloat"), Period, Remainder);
    auto* Following = Math(Graph, TEXT("Add_FloatFloat"), Now(Graph), Remaining);
    auto* Advance = EditMap(Graph, Pin(Due, TEXT("then")), TEXT("Map_Add"), TEXT("CurrentHolds"), Player, Following);
    auto* Armed = Branch(Graph, Pin(Advance, TEXT("then")), Read(Graph, TEXT("Cooperative")));
    const auto Hold = ActiveRepair(Graph, Pin(Armed, TEXT("then")), Player, Repair);
    const auto Seat = EligiblePlayer(Graph, Hold.Exec, Player);
    auto* SameUse = Math(Graph, TEXT("EqualEqual_IntInt"), Hold.UseId,
        Pin(FindMap(Graph, TEXT("CurrentUseIds"), Player), TEXT("Value")));
    auto* SameSession = Math(Graph, TEXT("EqualEqual_ObjectObject"), Seat.Session,
        Pin(FindMap(Graph, TEXT("CurrentSessions"), Player), TEXT("Value")));
    auto* SameEpoch = Math(Graph, TEXT("EqualEqual_IntInt"), Pin(FindMap(Graph, TEXT("SessionEpochs"), Seat.PlayerState), TEXT("Value")),
        Pin(FindMap(Graph, TEXT("CurrentEpochs"), Player), TEXT("Value")));
    auto* Current = Branch(Graph, Seat.AcceptedExec, And(Graph, SameUse, And(Graph, SameSession, SameEpoch)));
    auto* HasTarget = Branch(Graph, Pin(Current, TEXT("then")), And(Graph,
        Valid(Graph, Read(Graph, TEXT("RepairHealth"))), Valid(Graph, Read(Graph, TEXT("RepairOwner")))));
    auto* Before = Assign(Graph, Pin(HasTarget, TEXT("then")), TEXT("ReplayBefore"), Health(Graph));
    auto* Replay = WriteRepairAmounts(Graph, Pin(Before, TEXT("then")), true);

    auto* Pulse = Node<UK2Node_CallDelegate>(Graph);
    Pulse->DelegateReference.SetExternalMember(TEXT("UseTick"), UContinuousUsableComponent::StaticClass());
    Pulse->AllocateDefaultPins();
    Wire(Repair, Pulse, TEXT("self"));
    Wire(Player, Pulse, TEXT("User"));
    Wire(Hold.Key, Pulse, TEXT("Key"));
    Wire(Replay, Pulse, TEXT("execute"));
    // The callback can end the mission. Never mute the actor again after EndPlay released it.
    auto* StillOwned = Branch(Graph, Pin(Pulse, TEXT("then")), And(Graph,
        Read(Graph, TEXT("Cooperative")), Valid(Graph, Read(Graph, TEXT("RepairOwner")))));
    auto* Replayed = WriteRepairAmounts(Graph, Pin(StillOwned, TEXT("then")), false);

    // An occasional rejected repair returns control to stock and permits a later attempt.
    auto* AfterValid = Branch(Graph, Replayed, Valid(Graph, Read(Graph, TEXT("RepairHealth"))));
    auto* NoGain = Math(Graph, TEXT("LessEqual_FloatFloat"), Health(Graph), Read(Graph, TEXT("ReplayBefore")));
    auto* Failed = Branch(Graph, Pin(AfterValid, TEXT("then")), And(Graph, NoGain, HasRepairRoom(Graph)));
    auto* Retry = Assign(Graph, Pin(Failed, TEXT("then")), TEXT("RetryAfter"),
        Math(Graph, TEXT("Add_FloatFloat"), Now(Graph), Period));
    CustomCall(Graph, Pin(Retry, TEXT("then")), TEXT("ReleaseRepairClock"));
}

// Leave solo stock repair untouched. Once cooperation starts, keep each continuing hold's phase.
void UpdateRepairClock(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair)
{
    auto* SequenceNode = Sequence(Graph, Exec);
    auto* Disjoint = Branch(Graph, Pin(SequenceNode, TEXT("then_0")), Not(Graph, Read(Graph, TEXT("ContinuingHold"))));
    CustomCall(Graph, Pin(Disjoint, TEXT("then")), TEXT("ReleaseRepairClock"));

    auto* Manage = Sequence(Graph, Pin(SequenceNode, TEXT("then_1")));
    auto* Length = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Length"));
    Wire(Read(Graph, TEXT("CurrentHolds")), Length, TEXT("TargetMap"));
    auto* HasTwo = IntCompare(Graph, TEXT("GreaterEqual_IntInt"), Pin(Length, TEXT("ReturnValue")), TEXT("2"));
    auto* RetryDue = Math(Graph, TEXT("GreaterEqual_FloatFloat"), Now(Graph), Read(Graph, TEXT("RetryAfter")));
    auto* MayStart = Branch(Graph, Pin(Manage, TEXT("then_0")),
        And(Graph, HasTwo, And(Graph, RetryDue, Not(Graph, Read(Graph, TEXT("Cooperative"))))));
    auto* Owner = Read(Graph, TEXT("RepairOwner"));
    auto* Normal = Assign(Graph, Pin(MayStart, TEXT("then")), TEXT("NormalAmount"),
        Read(Graph, NormalHeal, AEscortMule::StaticClass(), Owner));
    auto* Combat = Assign(Graph, Pin(Normal, TEXT("then")), TEXT("UnderAttackAmount"),
        Read(Graph, CombatHeal, AEscortMule::StaticClass(), Owner));
    auto* Owned = Flag(Graph, Pin(Combat, TEXT("then")), TEXT("Cooperative"), true);
    WriteRepairAmounts(Graph, Owned, false);

    auto* Keys = Call(Graph, UBlueprintMapLibrary::StaticClass(), TEXT("Map_Keys"));
    Wire(Read(Graph, TEXT("CurrentHolds")), Keys, TEXT("TargetMap"));
    Wire(Pin(Manage, TEXT("then_1")), Keys, TEXT("execute"));
    auto* Loop = ForEach(Graph, Pin(Keys, TEXT("then")), Pin(Keys, TEXT("Keys")));
    ProcessDeadline(Graph, Pin(Loop, TEXT("LoopBody")), Pin(Loop, TEXT("Array Element")), Repair);
}

// Scan first, then select a clock and dispatch only validated due holds in this world.
void ScanHolds(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair)
{
    auto* Period = Read(Graph, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), Repair);
    auto* Positive = Branch(Graph, Exec, Math(Graph, TEXT("Greater_FloatFloat"), Period, nullptr));
    CustomCall(Graph, Pin(Positive, TEXT("else")), TEXT("ReleaseRepairClock"));
    auto* Update = Assign(Graph, Pin(Positive, TEXT("then")), TEXT("ObservedPeriod"), Period);
    auto* ClearNext = Flag(Graph, Pin(Update, TEXT("then")), TEXT("ContinuingHold"), false);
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
    auto* Commit = Flag(Graph, Pin(After, TEXT("then_1")), TEXT("StockPending"), false);
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(PreviousClockFields); ++Index)
    {
        Commit = Pin(Assign(Graph, Commit, PreviousClockFields[Index], Read(Graph, CurrentClockFields[Index])), TEXT("then"));
    }
}
