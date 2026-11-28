// Preserve native repair amounts and credit a single original repair at the cooperative handoff.

// The actor selects one of these two amounts when it processes its normal repair callback.
constexpr const TCHAR* NormalHeal = TEXT("HealPerTickNormal");
// Combat repair uses the same callback with the actor's under-attack amount.
constexpr const TCHAR* CombatHeal = TEXT("HealPerTickUnderAttack");

// Compare an integer pin against the authored mode or count literal.
UEdGraphPin* IntCompare(UEdGraph* Graph, const TCHAR* Operation, UEdGraphPin* A, const TCHAR* B)
{
    auto* Compare = Call(Graph, UKismetMathLibrary::StaticClass(), Operation);
    Wire(A, Compare, TEXT("A"));
    Pin(Compare, TEXT("B"))->DefaultValue = B;
    return Pin(Compare, TEXT("ReturnValue"));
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

// Temporarily expose the stock amounts for one synchronous repair, or mute the shared pulse.
UEdGraphPin* WriteRepairAmounts(UEdGraph* Graph, UEdGraphPin* Exec, bool Restore)
{
    auto* Owner = Read(Graph, TEXT("RepairOwner"));
    auto* Normal = Assign(Graph, Exec, NormalHeal, Restore ? Read(Graph, TEXT("NormalAmount")) : nullptr,
        AEscortMule::StaticClass(), Owner);
    auto* Combat = Assign(Graph, Pin(Normal, TEXT("then")), CombatHeal,
        Restore ? Read(Graph, TEXT("UnderAttackAmount")) : nullptr, AEscortMule::StaticClass(), Owner);
    return Pin(Combat, TEXT("then"));
}

// Release both actor settings on a completed or interrupted hold, including manager teardown.
void RepairClockEvents(UBlueprint* Manager)
{
    auto* Cleanup = Graph(Manager, TEXT("ReleaseRepair"));
    auto* Release = CustomEvent(Cleanup, TEXT("ReleaseRepairClock"));
    auto* Owned = Branch(Cleanup, Pin(Release, TEXT("then")), Read(Cleanup, TEXT("Cooperative")));
    auto* Released = Flag(Cleanup, Pin(Owned, TEXT("then")), TEXT("Cooperative"), false);
    auto* Present = Branch(Cleanup, Released, Valid(Cleanup, Read(Cleanup, TEXT("RepairOwner"))));
    WriteRepairAmounts(Cleanup, Pin(Present, TEXT("then")), true);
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
    auto* Stock = Branch(Observe, Pin(Pulse, TEXT("then")), Not(Observe, Read(Observe, TEXT("Cooperative"))));
    auto* Sender = Assign(Observe, Pin(Stock, TEXT("then")), TEXT("StockUser"), Pin(Pulse, TEXT("User")));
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
    // The stock Escort Mule owns a FriendlyHealthComponent; the base Pawn accessor returns null.
    auto* GetHealth = Call(Graph, AActor::StaticClass(), TEXT("GetComponentByClass"));
    ClassLiteral(GetHealth, TEXT("ComponentClass"), UHealthComponent::StaticClass());
    Wire(Doretta, GetHealth, TEXT("self"));
    auto* HealthComponent = Cast(Graph, Pin(GetHealth, TEXT("ReturnValue")), UHealthComponent::StaticClass());
    auto* Usable = Branch(Graph, Pin(Unique, TEXT("then")), And(Graph, Valid(Graph, Repair), Valid(Graph, HealthComponent)));

    auto* Period = Read(Graph, TEXT("TimeBetweenTicks"), UContinuousUsableComponent::StaticClass(), Repair);
    auto* Positive = Branch(Graph, Pin(Usable, TEXT("then")), Math(Graph, TEXT("Greater_FloatFloat"), Period, nullptr));
    auto* BaselinePeriod = Assign(Graph, Pin(Positive, TEXT("then")), TEXT("ObservedPeriod"), Period);
    auto* SaveRepair = Assign(Graph, Pin(BaselinePeriod, TEXT("then")), TEXT("Repair"), Repair);
    auto* SaveHealth = Assign(Graph, Pin(SaveRepair, TEXT("then")), TEXT("RepairHealth"), HealthComponent);
    auto* SaveOwner = Assign(Graph, Pin(SaveHealth, TEXT("then")), TEXT("RepairOwner"), Doretta);
    auto* Ready = Flag(Graph, Pin(SaveOwner, TEXT("then")), TEXT("StockPending"), false);
    WatchDelegate(Graph, Ready, Read(Graph, TEXT("Repair")),
        UContinuousUsableComponent::StaticClass(), TEXT("UseTick"), TEXT("OnStockRepairTick"));
}
