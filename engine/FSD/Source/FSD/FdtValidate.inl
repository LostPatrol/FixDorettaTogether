// Cold-load the generated graphs and exercise them against an independent stock repair clock.
#include "FdtRepairFixture.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/WorldSettings.h"

// Match the Shipping usable's disabled component tick during a hold.
UFdtStockRepairComponent::UFdtStockRepairComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
    PrimaryComponentTick.bStartWithTickEnabled = false;
}

// Simulate a stock shared timer that selects one repairer for each native pulse.
void UFdtStockRepairComponent::AdvanceStockClock(float DeltaTime)
{
    for (TActorIterator<APlayerCharacter> It(GetWorld()); It; ++It)
    {
        auto* Player = *It;
        const auto& Use = Player->GetUseComponent()->State;
        if (Use.ActiveUsable != this) { continue; }

        StockElapsed += DeltaTime;
        if (StockElapsed >= TimeBetweenTicks)
        {
            StockElapsed -= TimeBetweenTicks;
            TGuardValue<bool> StockDispatch(bEmittingStock, true);
            UseTick.Broadcast(bAnonymousStock ? nullptr : Player, Use.Key);
        }
        return;
    }
    StockElapsed = 0.0f;
}

// Model Doretta with a continuous usable that receives a native repair subscriber.
AFdtRepairFixture::AFdtRepairFixture()
{
    Repair = CreateDefaultSubobject<UFdtStockRepairComponent>(TEXT("Repair"));
    Repair->UseTick.AddDynamic(this, &AFdtRepairFixture::OnRepair);
}

// Record the player, timing and dispatch source for every call of the stock delegate.
void AFdtRepairFixture::OnRepair(APlayerCharacter* User, EInputKeys Key)
{
    auto* Health = FindComponentByClass<UHealthComponent>();
    check(Health);
    const float Before = Health->GetHealth();
    if (Repair->bEmittingStock || User != Repair->RejectReplayUser)
    {
        Health->HealFixture(bUnderAttack ? HealPerTickUnderAttack : HealPerTickNormal);
    }
    Pulses.Add({ User, Key, GetWorld()->GetTimeSeconds(), Repair->bEmittingStock, Health->GetHealth() - Before });
}

namespace
{
// Sixteen evenly spaced, exactly representable steps per fixture second.
constexpr float FixtureStep = 1.0f / 16.0f;
// Fixture stock interval, eight steps; arming waits are allowed several intervals.
constexpr int32 StockSteps = 8;
// Allow several ordinary intervals when testing recovery from a refused replay.
constexpr int32 MaxArmSteps = 8 * StockSteps;

// Own the transient gameplay world and the authoritative game state.
struct FTestWorld
{
    UWorld* World = nullptr;
    AFSDGameState* GameState = nullptr;
    // Disable the shared source when validating holds without any observed native pulses.
    bool bDriveStockClock = true;

    // Initialize Actor BeginPlay without requiring the game's level or its GameMode.
    FTestWorld()
    {
        World = UWorld::CreateWorld(EWorldType::Game, false);
        GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
        World->InitializeActorsForPlay(FURL());
        GameState = World->SpawnActor<AFSDGameState>();
        World->SetGameState(GameState);
        World->BeginPlay();
        World->GetWorldSettings()->NotifyBeginPlay();
    }

    // Release all actors and restore the editor's previous world contexts.
    ~FTestWorld()
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    }

    // Advance the actual engine tick pipeline at the fixture's fixed cadence.
    void Step(int32 Frames = 1)
    {
        for (int32 Frame = 0; Frame < Frames; ++Frame)
        {
            ++GFrameCounter;
            World->Tick(LEVELTICK_All, FixtureStep);
            if (!bDriveStockClock) { continue; }
            for (TActorIterator<AFdtRepairFixture> It(World); It; ++It)
            {
                It->Repair->AdvanceStockClock(FixtureStep);
            }
        }
    }

    // Give a controller its own recognizable session object without creating a real net driver.
    static void AttachSession(APlayerController* Controller)
    {
        auto* Session = NewObject<ULocalPlayer>(GEngine);
        Session->PlayerController = Controller;
        Controller->Player = Session;
    }

    // Possess a fixture pawn with an admitted player state and a valid session back-reference.
    APlayerCharacter* Player(float Offset)
    {
        auto* Controller = World->SpawnActor<APlayerController>();
        auto* Pawn = World->SpawnActor<APlayerCharacter>(FVector(Offset, 0, 100), FRotator::ZeroRotator);
        if (Controller && Pawn)
        {
            auto* PlayerState = World->SpawnActor<AFSDPlayerState>();
            Controller->PlayerState = PlayerState;
            GameState->AddPlayerState(PlayerState);
            Controller->Possess(Pawn);
            AttachSession(Controller);
            GameState->OnPlayerJoined.Broadcast(PlayerState);
        }
        return Pawn;
    }

    // Run one real tick at a time until the requested condition becomes observable.
    template<typename Predicate>
    bool Until(Predicate&& Ready, int32 Budget = MaxArmSteps)
    {
        for (int32 Frame = 0; Frame < Budget && !Ready(); ++Frame) { Step(); }
        return Ready();
    }
};

// Resolve the class from the saved Blueprint package in a fresh process.
UClass* LoadAssetClass(const TCHAR* Name)
{
    const FString Path = FString(Mount) + Name + TEXT(".") + Name + TEXT("_C");
    return LoadClass<AActor>(nullptr, *Path);
}

// Report the specific scenario that failed to keep build diagnostics actionable.
bool Require(bool Condition, const TCHAR* Scenario)
{
    if (!Condition) { UE_LOG(LogTemp, Error, TEXT("FDT_VALIDATION_FAILED %s"), Scenario); }
    return Condition;
}

// Count real or replay pulses for the requested player without consulting the manager's private maps.
int32 Pulses(const AFdtRepairFixture* Doretta, bool IsStock, const APlayerCharacter* Player = nullptr)
{
    return Doretta->Pulses.FilterByPredicate([IsStock, Player](const FFdtRepairPulse& Pulse) {
        return Pulse.bStock == IsStock && (!Player || Pulse.Player == Player);
    }).Num();
}

// Change the native authoritative interaction state and its generation.
void Hold(APlayerCharacter* Player, UUsableComponentBase* Repair, int32 UseId, EInputKeys Key = EInputKeys::Use)
{
    auto& State = Player->GetUseComponent()->State;
    State.ActiveUsable = Repair;
    State.UseId = UseId;
    State.Key = Key;
}

// Compare solo cadence in the vanilla fixture and in a room with a loaded mod.
bool ValidateSolo(UClass* InitClass, UClass* ManagerClass)
{
    for (bool WithMod : { false, true })
    {
        FTestWorld Test;
        auto* Doretta = Test.World->SpawnActor<AFdtRepairFixture>();
        auto* Solo = Test.Player(0.0f);
        auto* Unrelated = Test.Player(1000.0f);
        if (!Require(Doretta && Solo && Unrelated, TEXT("solo fixture actors"))) { return false; }
        Hold(Solo, Doretta->Repair, 1);
        Hold(Unrelated, NewObject<UContinuousUsableComponent>(Unrelated), 1);
        if (WithMod)
        {
            Test.World->SpawnActor<AActor>(InitClass);
            Test.World->SpawnActor<AActor>(InitClass);
        }
        Test.Step(3 * StockSteps);
        int32 Managers = 0;
        for (TActorIterator<AActor> It(Test.World, ManagerClass); It; ++It)
        {
            if (!Require(!It->GetIsReplicated(), TEXT("manager remains host-local"))) { return false; }
            ++Managers;
        }
        if (!Require(Managers == (WithMod ? 1 : 0), TEXT("InitCave spawns one manager")) ||
            !Require(!Doretta->GetHealthComponent() && !Doretta->Repair->IsComponentTickEnabled() &&
                Doretta->Repair->TimeBetweenTicks == 0.5f &&
                Pulses(Doretta, true, Solo) == 3 && Pulses(Doretta, false) == 0 &&
                Doretta->FindComponentByClass<UHealthComponent>()->GetHealth() == 103.0f,
                TEXT("solo exactly matches stock cadence and amount")))
        {
            return false;
        }
    }
    return true;
}

// Start two valid holds at distinct phases, with a stock pulse and health increase first.
bool StartCoop(FTestWorld& Test, UClass* InitClass, AFdtRepairFixture*& Doretta,
    APlayerCharacter*& PlayerA, APlayerCharacter*& PlayerB, bool AnonymousStock = false)
{
    Doretta = Test.World->SpawnActor<AFdtRepairFixture>();
    PlayerA = Test.Player(0.0f);
    PlayerB = Test.Player(1000.0f);
    if (!Require(Doretta && PlayerA && PlayerB, TEXT("cooperative fixture actors"))) { return false; }
    Doretta->Repair->bAnonymousStock = AnonymousStock;
    Test.World->SpawnActor<AActor>(InitClass);
    Hold(PlayerA, Doretta->Repair, 1);
    if (!Require(Test.Until([&] { return Pulses(Doretta, true) >= 2; }), TEXT("native pulses before takeover")))
    {
        return false;
    }
    Test.Step(3);
    Hold(PlayerB, Doretta->Repair, 1, EInputKeys::Mine);
    return true;
}

// Follow the two first deadlines across the solo-to-cooperative handoff, including the scan frame.
bool ValidateFirstPulses(FTestWorld& Test, AFdtRepairFixture* Doretta, APlayerCharacter* PlayerA, APlayerCharacter* PlayerB)
{
    // StartCoop leaves both keys down between world ticks after two successful native pulses.
    const float ExpectedA = Doretta->Pulses.Last().Time + Doretta->Repair->TimeBetweenTicks;
    const float ExpectedB = Test.World->GetTimeSeconds() + FixtureStep + Doretta->Repair->TimeBetweenTicks;
    const int32 Start = Doretta->Pulses.Num();
    Test.Step(StockSteps + 1);
    int32 Paid = 0;
    for (int32 Index = Start; Index < Doretta->Pulses.Num(); ++Index)
    {
        const auto& Pulse = Doretta->Pulses[Index];
        if (Pulse.Healed == 0.0f) { continue; }
        const bool OnSchedule = (Pulse.Player == PlayerA && Pulse.Time == ExpectedA) ||
            (Pulse.Player == PlayerB && Pulse.Time == ExpectedB);
        if (!Require(!Pulse.bStock && OnSchedule && Pulse.Healed == 1.0f,
            TEXT("first cooperative pulses preserve A's native phase and B's full first hold interval"))) { return false; }
        ++Paid;
    }
    return Require(Paid == 2 && Pulses(Doretta, false, PlayerA) == 1 && Pulses(Doretta, false, PlayerB) == 1,
        TEXT("exactly one repair per player across the initial handoff"));
}

// An anonymous native pulse still identifies the solo hold's already-paid interval.
bool ValidateAnonymousHandoff(UClass* InitClass)
{
    FTestWorld Test;
    AFdtRepairFixture* Doretta = nullptr;
    APlayerCharacter* PlayerA = nullptr;
    APlayerCharacter* PlayerB = nullptr;
    return StartCoop(Test, InitClass, Doretta, PlayerA, PlayerB, true) && ValidateFirstPulses(Test, Doretta, PlayerA, PlayerB);
}

// An extended silent solo hold must preserve its phase without banking missed periods.
bool ValidateSilentHandoff(UClass* InitClass)
{
    FTestWorld Test;
    Test.bDriveStockClock = false;
    auto* Doretta = Test.World->SpawnActor<AFdtRepairFixture>();
    auto* PlayerA = Test.Player(0.0f);
    auto* PlayerB = Test.Player(1000.0f);
    if (!Require(Doretta && PlayerA && PlayerB, TEXT("silent handoff fixture actors"))) { return false; }
    Test.World->SpawnActor<AActor>(InitClass);
    Test.Step(2); // Bind the manager before timing either press.
    Hold(PlayerA, Doretta->Repair, 1);
    const float ObservedA = Test.World->GetTimeSeconds() + FixtureStep;
    // Five frames beyond four periods separates A's next ordinary deadline from B's first.
    constexpr int32 SoloFrames = 4 * StockSteps + 5;
    Test.Step(SoloFrames);
    Hold(PlayerB, Doretta->Repair, 1);
    Test.Step();
    const float ObservedB = Test.World->GetTimeSeconds();
    if (!Require(Doretta->Pulses.Num() == 0, TEXT("silent solo never banks an immediate handoff repair"))) { return false; }
    constexpr int32 Cycles = 3;
    Test.Step(Cycles * StockSteps);
    if (!Require(Doretta->Pulses.Num() == 2 * Cycles, TEXT("silent handoff pays exactly once per repairer per cycle")))
    {
        return false;
    }
    const float Period = Doretta->Repair->TimeBetweenTicks;
    for (int32 Cycle = 0; Cycle < Cycles; ++Cycle)
    {
        const auto& A = Doretta->Pulses[2 * Cycle];
        const auto& B = Doretta->Pulses[2 * Cycle + 1];
        const float ExpectedA = ObservedA + (SoloFrames / StockSteps + 1 + Cycle) * Period;
        const float ExpectedB = ObservedB + (1 + Cycle) * Period;
        if (!Require(A.Player == PlayerA && A.Time == ExpectedA && A.Healed == 1.0f &&
            B.Player == PlayerB && B.Time == ExpectedB && B.Healed == 1.0f,
            TEXT("without a stock witness both repairers keep their original start phases"))) { return false; }
    }
    return true;
}

// Check a safe takeover and distinct repeating deadlines in a steady cooperative session.
bool ValidateCoop(UClass* InitClass)
{
    FTestWorld Test;
    AFdtRepairFixture* Doretta = nullptr;
    APlayerCharacter* PlayerA = nullptr;
    APlayerCharacter* PlayerB = nullptr;
    if (!StartCoop(Test, InitClass, Doretta, PlayerA, PlayerB)) { return false; }
    if (!ValidateFirstPulses(Test, Doretta, PlayerA, PlayerB)) { return false; }
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerA) >= 3 && Pulses(Doretta, false, PlayerB) >= 3; }),
        TEXT("each cooperative hold applies separate replay pulses"))) { return false; }

    TArray<float> TimesA;
    TArray<float> TimesB;
    for (const FFdtRepairPulse& Pulse : Doretta->Pulses)
    {
        if (Pulse.bStock) { continue; }
        if (Pulse.Player == PlayerA) { TimesA.Add(Pulse.Time); }
        if (Pulse.Player == PlayerB && Pulse.Key == EInputKeys::Mine) { TimesB.Add(Pulse.Time); }
    }
    const bool SeparatePhases = TimesB.Num() >= 3 &&
        TimesA.Last() - TimesA[TimesA.Num() - 2] == 0.5f && TimesB.Last() - TimesB[TimesB.Num() - 2] == 0.5f &&
        TimesA.Last() != TimesB.Last();
    if (!Require(SeparatePhases && !Doretta->Repair->IsComponentTickEnabled() && Doretta->Repair->TimeBetweenTicks == 0.5f,
        TEXT("distinct repeating deadlines without modifying stock interval"))) { return false; }

    auto* Health = Doretta->FindComponentByClass<UHealthComponent>();
    const float BeforeCoop = Health->GetHealth();
    const int32 OriginalBefore = Pulses(Doretta, true);
    Test.Step(3 * StockSteps);
    if (!Require(Pulses(Doretta, true) == OriginalBefore + 3 && Health->GetHealth() == BeforeCoop + 6.0f,
        TEXT("native timer still fires; only the two independent holds increase health"))) { return false; }
    Doretta->bUnderAttack = true;
    const float BeforeAttack = Health->GetHealth();
    Test.Step(2 * StockSteps);
    if (!Require(Health->GetHealth() == BeforeAttack + 2.0f,
        TEXT("stock under-attack amount applies to both independent repairers"))) { return false; }
    Doretta->bUnderAttack = false;

    auto* Controller = ::CastChecked<APlayerController>(PlayerB->GetController());
    auto* PlayerState = ::CastChecked<AFSDPlayerState>(Controller->PlayerState);
    const int32 ABefore = Pulses(Doretta, false, PlayerA);
    const int32 BBefore = Pulses(Doretta, false, PlayerB);
    Controller->Player = nullptr;
    Test.Step(2 * StockSteps);
    if (!Require(Pulses(Doretta, false, PlayerB) == BBefore && Pulses(Doretta, false, PlayerA) > ABefore,
        TEXT("lost host session stops replay while the other repairer continues"))) { return false; }

    FTestWorld::AttachSession(Controller);
    Test.Step(StockSteps + 2);
    if (!Require(Pulses(Doretta, false, PlayerB) == BBefore, TEXT("new session cannot inherit a stale use ID"))) { return false; }
    Hold(PlayerB, Doretta->Repair, 2, EInputKeys::Mine);
    Test.Step(StockSteps - 1);
    if (!Require(Pulses(Doretta, false, PlayerB) == BBefore, TEXT("new use ID starts a full independent interval"))) { return false; }
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerB) > BBefore; }),
        TEXT("rejoined player resumes with a fresh use ID"))) { return false; }

    const int32 BeforeQuickRejoin = Pulses(Doretta, false, PlayerB);
    Test.GameState->OnPlayerLeave.Broadcast(PlayerState);
    Test.GameState->OnPlayerJoined.Broadcast(PlayerState);
    Test.Step(StockSteps + 2);
    if (!Require(Pulses(Doretta, false, PlayerB) == BeforeQuickRejoin,
        TEXT("leave and join in the same frame invalidate a retained session's old hold"))) { return false; }
    Hold(PlayerB, Doretta->Repair, 3);
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerB) > BeforeQuickRejoin; }),
        TEXT("same-session rejoin can start a fresh press"))) { return false; }

    const int32 BeforeLeave = Pulses(Doretta, false, PlayerB);
    Test.GameState->OnPlayerLeave.Broadcast(PlayerState);
    Test.Step(StockSteps + 2);
    if (!Require(Pulses(Doretta, false, PlayerB) == BeforeLeave,
        TEXT("leave event stops replay before stale player state is pruned"))) { return false; }
    Test.GameState->RemovePlayerState(PlayerState);
    Hold(PlayerB, Doretta->Repair, 4);
    Test.Step(StockSteps + 2);
    if (!Require(Pulses(Doretta, false, PlayerB) == BeforeLeave, TEXT("absent roster entry rejects even a new use ID"))) { return false; }

    Hold(PlayerA, nullptr, 1);
    Test.Step(2);
    return Require(!Doretta->Repair->IsComponentTickEnabled() && Doretta->HealPerTickNormal == 1.0f &&
        Doretta->HealPerTickUnderAttack == 0.5f && Doretta->Repair->TimeBetweenTicks == 0.5f,
        TEXT("empty live repair session restores both original amounts"));
}

// Verify phase continuity when the original repairer leaves and at a full segment.
bool ValidateTransitions(UClass* InitClass)
{
    FTestWorld Test;
    AFdtRepairFixture* Doretta = nullptr;
    APlayerCharacter* PlayerA = nullptr;
    APlayerCharacter* PlayerB = nullptr;
    if (!StartCoop(Test, InitClass, Doretta, PlayerA, PlayerB)) { return false; }
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerB) >= 2; }),
        TEXT("staggered player B establishes a recurring deadline"))) { return false; }

    auto* Health = Doretta->FindComponentByClass<UHealthComponent>();
    const float LastB = Test.World->GetTimeSeconds();
    const float Before = Health->GetHealth();
    Test.Step(2);
    Hold(PlayerA, nullptr, 1);
    Test.Step(StockSteps - 3);
    if (!Require(Health->GetHealth() == Before, TEXT("remaining player retains the unelapsed part of their interval"))) { return false; }
    Test.Step();
    const int32 LastPulse = Doretta->Pulses.FindLastByPredicate([PlayerB](const FFdtRepairPulse& Pulse) {
        return Pulse.Player == PlayerB && Pulse.Healed > 0;
    });
    if (!Require(LastPulse != INDEX_NONE && Doretta->Pulses[LastPulse].Time == LastB + StockSteps * FixtureStep &&
        Health->GetHealth() == Before + 1.0f,
        TEXT("first player leaving preserves the second player's next repair"))) { return false; }

    Hold(PlayerA, Doretta->Repair, 2);
    Health->HealFixture(1000.0f);
    const float Full = Health->GetHealth();
    Test.Step(4 * StockSteps);
    if (!Require(Health->GetHealth() == Full, TEXT("overlapping holds respect the full segment cap"))) { return false; }
    Health->HealFixture(-10.0f);
    if (!Require(Test.Until([&] { return Health->GetHealth() > Full - 10.0f; }),
        TEXT("continuing holds resume when the segment takes damage"))) { return false; }
    const float AfterDamage = Health->GetHealth();
    Test.Step(2 * StockSteps);
    return Require(Health->GetHealth() == AfterDamage + 4.0f, TEXT("no saved-up burst after a full segment"));
}

// Exercise recovery after a refused replay and teardown during a live cooperative session.
bool ValidateRecovery(UClass* InitClass, UClass* ManagerClass)
{
    FTestWorld Test;
    AFdtRepairFixture* Doretta = nullptr;
    APlayerCharacter* PlayerA = nullptr;
    APlayerCharacter* PlayerB = nullptr;
    if (!StartCoop(Test, InitClass, Doretta, PlayerA, PlayerB)) { return false; }
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerB) > 0; }),
        TEXT("recovery fixture establishes both independent holds"))) { return false; }
    const int32 BeforeRefusal = Pulses(Doretta, false, PlayerB);
    Doretta->Repair->RejectReplayUser = PlayerB;
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerB) > BeforeRefusal; }),
        TEXT("refusal delivered to an active repairer"))) { return false; }
    Doretta->Repair->RejectReplayUser = nullptr;
    const int32 AfterRefusal = Pulses(Doretta, false, PlayerB);
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerB) >= AfterRefusal + 2; }),
        TEXT("one refused replay does not disable the vehicle for the mission"))) { return false; }

    for (TActorIterator<AActor> It(Test.World, ManagerClass); It; ++It) { It->Destroy(); }
    if (!Require(Doretta->HealPerTickNormal == 1.0f && Doretta->HealPerTickUnderAttack == 0.5f,
        TEXT("destroying the manager returns both repair amounts to their original values"))) { return false; }
    auto* Health = Doretta->FindComponentByClass<UHealthComponent>();
    const float BeforeStock = Health->GetHealth();
    const int32 BeforeRemoval = Pulses(Doretta, false);
    Test.Step(2 * StockSteps);
    return Require(Pulses(Doretta, false) == BeforeRemoval && Health->GetHealth() == BeforeStock + 2.0f,
        TEXT("independent original clock resumes normal healing after teardown"));
}

// Admit three late players to a running two-seat lease and check all five accrue separately.
bool ValidateExpandedRoster(UClass* InitClass)
{
    FTestWorld Test;
    AFdtRepairFixture* Doretta = nullptr;
    APlayerCharacter* PlayerA = nullptr;
    APlayerCharacter* PlayerB = nullptr;
    if (!StartCoop(Test, InitClass, Doretta, PlayerA, PlayerB)) { return false; }
    if (!Require(Test.Until([&] { return Pulses(Doretta, false, PlayerA) > 0 && Pulses(Doretta, false, PlayerB) > 0; }),
        TEXT("two existing players established the lease before late joins"))) { return false; }

    TArray<APlayerCharacter*> LatePlayers;
    for (float Offset : {2000.0f, 3000.0f, 4000.0f})
    {
        auto* Player = Test.Player(Offset);
        if (!Require(Player != nullptr, TEXT("expanded roster late join"))) { return false; }
        LatePlayers.Add(Player);
        Hold(Player, Doretta->Repair, 1);
    }
    const int32 ABefore = Pulses(Doretta, false, PlayerA);
    const int32 BBefore = Pulses(Doretta, false, PlayerB);
    Test.Step(StockSteps);
    for (auto* Player : LatePlayers)
    {
        if (!Require(Pulses(Doretta, false, Player) == 0, TEXT("late join cannot inherit an existing hold's deadline")))
        {
            return false;
        }
    }
    Test.Step();
    for (auto* Player : LatePlayers)
    {
        if (!Require(Pulses(Doretta, false, Player) == 1, TEXT("all three late players receive a separate pulse")))
        {
            return false;
        }
    }
    return Require(Pulses(Doretta, false, PlayerA) > ABefore && Pulses(Doretta, false, PlayerB) > BBefore,
        TEXT("all five eligible players contributed"));
}

// Validate the saved assets under a native clock, staggered holds and concrete fallback cases.
bool Validate()
{
    auto* InitClass = LoadAssetClass(InitName);
    auto* ManagerClass = LoadAssetClass(ManagerName);
    return Require(InitClass && ManagerClass, TEXT("serialized startup and manager classes")) &&
        ValidateSolo(InitClass, ManagerClass) && ValidateCoop(InitClass) && ValidateAnonymousHandoff(InitClass) &&
        ValidateSilentHandoff(InitClass) && ValidateTransitions(InitClass) &&
        ValidateRecovery(InitClass, ManagerClass) && ValidateExpandedRoster(InitClass);
}
}
