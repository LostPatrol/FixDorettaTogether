// Observe real stock repair, then trial a reversible component-tick handoff during cooperative repair.

// The stock scheduler stays in control until a cooperative trial succeeds.
constexpr const TCHAR* StockClock = TEXT("0");
constexpr const TCHAR* TrialClock = TEXT("1");
constexpr const TCHAR* SeparateClocks = TEXT("2");

// Compare an integer pin against the authored mode or count literal.
UEdGraphPin* IntCompare(UEdGraph* Graph, const TCHAR* Operation, UEdGraphPin* A, const TCHAR* B)
{
    auto* Compare = Call(Graph, UKismetMathLibrary::StaticClass(), Operation);
    Wire(A, Compare, TEXT("A"));
    Pin(Compare, TEXT("B"))->DefaultValue = B;
    return Pin(Compare, TEXT("ReturnValue"));
}

// Test the manager's current repair clock state.
UEdGraphPin* ClockIs(UEdGraph* Graph, const TCHAR* Mode)
{
    return IntCompare(Graph, TEXT("EqualEqual_IntInt"), Read(Graph, TEXT("ClockMode")), Mode);
}

// Store the next repair clock state.
UEdGraphPin* SetClock(UEdGraph* Graph, UEdGraphPin* Exec, const TCHAR* Mode)
{
    auto* Set = Assign(Graph, Exec, TEXT("ClockMode"), nullptr);
    Pin(Set, TEXT("ClockMode"))->DefaultValue = Mode;
    return Pin(Set, TEXT("then"));
}

// Use the instance clock's world time consistently for stock observation and deadlines.
UEdGraphPin* Now(UEdGraph* Graph)
{
    return Pin(Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetTimeSeconds")), TEXT("ReturnValue"));
}

// Read the health of the same Doretta that owns the bound repair component.
UEdGraphPin* Health(UEdGraph* Graph)
{
    auto* ReadHealth = Call(Graph, UHealthComponentBase::StaticClass(), TEXT("GetHealth"));
    Wire(Read(Graph, TEXT("RepairHealth")), ReadHealth, TEXT("self"));
    return Pin(ReadHealth, TEXT("ReturnValue"));
}

// Distinguish a full surviving segment from a replay that failed while repair was still possible.
UEdGraphPin* HasRepairRoom(UEdGraph* Graph)
{
    auto* Segment = Call(Graph, UHealthComponent::StaticClass(), TEXT("GetCurrentHealthSegment"));
    Wire(Read(Graph, TEXT("RepairHealth")), Segment, TEXT("self"));
    auto* Partial = Call(Graph, UKismetMathLibrary::StaticClass(), TEXT("Less_FloatFloat"));
    Wire(Pin(Segment, TEXT("segmentHealthPercent")), Partial, TEXT("A"));
    Pin(Partial, TEXT("B"))->DefaultValue = TEXT("1.0");
    return Pin(Partial, TEXT("ReturnValue"));
}

// Read the game component's current tick state without changing its interval.
UEdGraphPin* IsRepairTickEnabled(UEdGraph* Graph, UEdGraphPin* Repair)
{
    auto* Enabled = Call(Graph, UActorComponent::StaticClass(), TEXT("IsComponentTickEnabled"));
    Wire(Repair, Enabled, TEXT("self"));
    return Pin(Enabled, TEXT("ReturnValue"));
}

// Toggle only the component's normal tick registration, leaving native timer configuration untouched.
UEdGraphPin* SetRepairTick(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair, bool Enable)
{
    auto* Toggle = Call(Graph, UActorComponent::StaticClass(), TEXT("SetComponentTickEnabled"));
    Wire(Repair, Toggle, TEXT("self"));
    Pin(Toggle, TEXT("bEnabled"))->DefaultValue = Enable ? TEXT("true") : TEXT("false");
    Wire(Exec, Toggle, TEXT("execute"));
    return Pin(Toggle, TEXT("then"));
}

// Relinquish this component. A demonstrated scheduling conflict disables retries for this instance.
void ReleaseClock(UEdGraph* Graph, UEdGraphPin* Exec, bool Conflict)
{
    auto* Release = CustomCall(Graph, Exec, TEXT("ReleaseRepairClock"));
    Pin(Release, TEXT("Conflict"))->DefaultValue = Conflict ? TEXT("true") : TEXT("false");
}

// Build cleanup and the observer for the actual stock delegate, ignoring synchronous replay broadcasts.
void RepairClockEvents(UBlueprint* Manager)
{
    auto* Cleanup = Graph(Manager, TEXT("ReleaseRepair"));
    auto* Release = CustomEvent(Cleanup, TEXT("ReleaseRepairClock"));
    FEdGraphPinType Bool;
    Bool.PinCategory = UEdGraphSchema_K2::PC_Boolean;
    Release->CreateUserDefinedPin(TEXT("Conflict"), Bool, EGPD_Output);
    auto* OnConflict = Sequence(Cleanup, Pin(Release, TEXT("then")));
    auto* Reject = Branch(Cleanup, Pin(OnConflict, TEXT("then_0")), Pin(Release, TEXT("Conflict")));
    Flag(Cleanup, Pin(Reject, TEXT("then")), TEXT("ClockConflict"), true);
    auto* HasLease = Branch(Cleanup, Pin(OnConflict, TEXT("then_1")), Not(Cleanup, ClockIs(Cleanup, StockClock)));
    auto* Released = SetClock(Cleanup, Pin(HasLease, TEXT("then")), StockClock);
    auto* Repair = Read(Cleanup, TEXT("Repair"));
    auto* CanRestore = Branch(Cleanup, Released, Valid(Cleanup, Repair));
    auto* StillPaused = Branch(Cleanup, Pin(CanRestore, TEXT("then")), Not(Cleanup, IsRepairTickEnabled(Cleanup, Repair)));
    SetRepairTick(Cleanup, Pin(StillPaused, TEXT("then")), Repair, true);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Manager);

    auto* Observe = Graph(Manager, TEXT("ObserveOriginalRepair"));
    auto* Pulse = CustomEvent(Observe, TEXT("OnStockRepairTick"));
    FEdGraphPinType Person;
    Person.PinCategory = UEdGraphSchema_K2::PC_Object;
    Person.PinSubCategoryObject = APlayerCharacter::StaticClass();
    Pulse->CreateUserDefinedPin(TEXT("User"), Person, EGPD_Output);
    FEdGraphPinType Input;
    Input.PinCategory = UEdGraphSchema_K2::PC_Byte;
    Input.PinSubCategoryObject = StaticEnum<EInputKeys>();
    Pulse->CreateUserDefinedPin(TEXT("Key"), Input, EGPD_Output);
    auto* Stock = Branch(Observe, Pin(Pulse, TEXT("then")), Not(Observe, Read(Observe, TEXT("ReplayingRepair"))));
    auto* Unexpected = Branch(Observe, Pin(Stock, TEXT("then")), Not(Observe, ClockIs(Observe, StockClock)));
    // A separate native timer can still fire while this component tick is suspended.
    ReleaseClock(Observe, Pin(Unexpected, TEXT("then")), true);
    auto* Sender = Assign(Observe, Pin(Unexpected, TEXT("else")), TEXT("StockUser"), Pin(Pulse, TEXT("User")));
    auto* When = Assign(Observe, Pin(Sender, TEXT("then")), TEXT("StockAt"), Now(Observe));
    Flag(Observe, Pin(When, TEXT("then")), TEXT("StockPending"), true);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Manager);
}

// Observe one unambiguous continuous interaction and its health component before considering a handoff.
void BindRepair(UEdGraph* Graph, UEdGraphPin* Exec)
{
    auto* Release = CustomCall(Graph, Exec, TEXT("ReleaseRepairClock"));
    auto* FindDoretta = Call(Graph, UGameplayStatics::StaticClass(), TEXT("GetActorOfClass"));
    ClassLiteral(FindDoretta, TEXT("ActorClass"), AEscortMule::StaticClass());
    Wire(Pin(Release, TEXT("then")), FindDoretta, TEXT("execute"));
    auto* Doretta = Cast(Graph, Pin(FindDoretta, TEXT("ReturnValue")), AEscortMule::StaticClass());
    auto* Found = Branch(Graph, Pin(FindDoretta, TEXT("then")), Valid(Graph, Doretta));

    auto* Components = Call(Graph, AActor::StaticClass(), TEXT("K2_GetComponentsByClass"));
    ClassLiteral(Components, TEXT("ComponentClass"), UContinuousUsableComponent::StaticClass());
    Wire(Doretta, Components, TEXT("self"));
    auto* Items = Pin(Components, TEXT("ReturnValue"));
    auto* Length = Call(Graph, UKismetArrayLibrary::StaticClass(), TEXT("Array_Length"));
    Wire(Items, Length, TEXT("TargetArray"));
    auto* Unique = Branch(Graph, Pin(Found, TEXT("then")),
        IntCompare(Graph, TEXT("EqualEqual_IntInt"), Pin(Length, TEXT("ReturnValue")), TEXT("1")));
    auto* First = Call(Graph, UKismetArrayLibrary::StaticClass(), TEXT("Array_Get"));
    Wire(Items, First, TEXT("TargetArray"));
    auto* Repair = Cast(Graph, Pin(First, TEXT("Item")), UContinuousUsableComponent::StaticClass());
    auto* GetHealth = Call(Graph, AFSDPawn::StaticClass(), TEXT("GetHealthComponent"));
    Wire(Doretta, GetHealth, TEXT("self"));
    auto* HealthComponent = Cast(Graph, Pin(GetHealth, TEXT("ReturnValue")), UHealthComponent::StaticClass());
    auto* Usable = Branch(Graph, Pin(Unique, TEXT("then")), And(Graph, Valid(Graph, Repair), Valid(Graph, HealthComponent)));

    auto* Period = Read(Graph, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), Repair);
    auto* Positive = Branch(Graph, Pin(Usable, TEXT("then")), Math(Graph, TEXT("Greater_FloatFloat"), Period, nullptr));
    auto* BaselinePeriod = Assign(Graph, Pin(Positive, TEXT("then")), TEXT("ObservedPeriod"), Period);
    auto* SaveRepair = Assign(Graph, Pin(BaselinePeriod, TEXT("then")), TEXT("Repair"), Repair);
    auto* SaveHealth = Assign(Graph, Pin(SaveRepair, TEXT("then")), TEXT("RepairHealth"), HealthComponent);
    auto* Unrejected = Flag(Graph, Pin(SaveHealth, TEXT("then")), TEXT("ClockConflict"), false);
    auto* Ready = Flag(Graph, Unrejected, TEXT("StockPending"), false);
    auto* Baseline = Assign(Graph, Ready, TEXT("LastHealth"), Health(Graph));
    WatchDelegate(Graph, Pin(Baseline, TEXT("then")), Read(Graph, TEXT("Repair")),
        UContinuousUsableComponent::StaticClass(), TEXT("UseTick"), TEXT("OnStockRepairTick"));
}

// Start the bounded trial only after an observed stock pulse increased this Doretta's health.
void TryRepairClock(UEdGraph* Graph, UEdGraphPin* Exec, UEdGraphPin* Repair, UEdGraphPin* HasTwo)
{
    auto* Eligible = Branch(Graph, Exec, And(Graph, HasTwo, Not(Graph, Read(Graph, TEXT("ClockConflict")))));
    auto* RecentPulse = Branch(Graph, Pin(Eligible, TEXT("then")), Read(Graph, TEXT("StockPending")));
    auto* Witness = FindMap(Graph, TEXT("CurrentHolds"), Read(Graph, TEXT("StockUser")));
    auto* Gain = Math(Graph, TEXT("Greater_FloatFloat"), Health(Graph), Read(Graph, TEXT("LastHealth")));
    auto* StockHealed = Branch(Graph, Pin(RecentPulse, TEXT("then")), And(Graph, Pin(Witness, TEXT("ReturnValue")), Gain));

    auto* Interval = Read(Graph, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), Repair);
    auto* Period = Read(Graph, TEXT("ObservedPeriod"));
    auto* Stable = Math(Graph, TEXT("EqualEqual_FloatFloat"), Interval, Period);
    auto* SafeToPause = And(Graph, Stable, And(Graph, IsRepairTickEnabled(Graph, Repair), HasRepairRoom(Graph)));
    auto* CanPause = Branch(Graph, Pin(StockHealed, TEXT("then")), SafeToPause);
    auto* TrialUntil = Math(Graph, TEXT("Add_FloatFloat"), Now(Graph), Period);
    auto* SaveDeadline = Assign(Graph, Pin(CanPause, TEXT("then")), TEXT("TrialUntil"), TrialUntil);
    auto* Starting = SetClock(Graph, Pin(SaveDeadline, TEXT("then")), TrialClock);
    SetRepairTick(Graph, Starting, Repair, false);
}
