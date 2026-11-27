// Cold-load the generated graphs and exercise them against an independent stock repair clock.
#include "FdtRepairFixture.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/WorldSettings.h"

// Register the stand-in stock component in the regular engine component tick pipeline.
UFdtStockRepairComponent::UFdtStockRepairComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = true;
}

// Simulate a stock shared timer that selects one repairer for each native pulse.
void UFdtStockRepairComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    for (TActorIterator<APlayerCharacter> It(GetWorld()); It; ++It)
    {
        auto* Player = *It;
        const auto& Use = Player->GetUseComponent()->State;
        if (Use.ActiveUsable != this) { continue; }

        StockElapsed += DeltaTime;
        if (StockElapsed >= TimeBetweenTicks)
        {
            StockElapsed -= TimeBetweenTicks;
            EmitStockPulse(Player, Use.Key);
        }
        return;
    }
    StockElapsed = 0.0f;
}

// Deliver a native pulse even when a test has parked component ticking.
void UFdtStockRepairComponent::EmitStockPulse(APlayerCharacter* Player, EInputKeys Key)
{
    TGuardValue<bool> StockDispatch(bEmittingStock, true);
    UseTick.Broadcast(Player, Key);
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
    Pulses.Add({ User, Key, GetWorld()->GetTimeSeconds(), Repair->bEmittingStock });
    if (Repair->bEmittingStock || (Repair->bApplyReplayRepair && User != Repair->RejectReplayUser))
    {
        GetHealthComponent()->HealFixture(1.0f);
    }
}

namespace
{
// Sixteen evenly spaced, exactly representable steps per fixture second.
constexpr float FixtureStep = 1.0f / 16.0f;
// Fixture stock interval, eight steps; arming waits are allowed several intervals.
constexpr int32 StockSteps = 8;
constexpr int32 MaxArmSteps = 8 * StockSteps;

// Own the transient gameplay world and the authoritative game state.
struct FTestWorld
{
    UWorld* World = nullptr;
    AFSDGameState* GameState = nullptr;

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
            !Require(Doretta->Repair->IsComponentTickEnabled() && Doretta->Repair->TimeBetweenTicks == 0.5f &&
                Pulses(Doretta, true, Solo) == 3 && Pulses(Doretta, false) == 0 &&
                Doretta->GetHealthComponent()->GetHealth() == 103.0f, TEXT("solo exactly matches stock cadence and amount")))
        {
            return false;
        }
    }
    return true;
}

// Start two valid holds at distinct phases, with a stock pulse and health increase first.
bool StartCoop(FTestWorld& Test, UClass* InitClass, AFdtRepairFixture*& Doretta,
    APlayerCharacter*& PlayerA, APlayerCharacter*& PlayerB)
{
    Doretta = Test.World->SpawnActor<AFdtRepairFixture>();
    PlayerA = Test.Player(0.0f);
    PlayerB = Test.Player(1000.0f);
    if (!Require(Doretta && PlayerA && PlayerB, TEXT("cooperative fixture actors"))) { return false; }
    Test.World->SpawnActor<AActor>(InitClass);
    Hold(PlayerA, Doretta->Repair, 1);
    if (!Require(Test.Until([&] { return Pulses(Doretta, true, PlayerA) >= 2; }), TEXT("native pulses before takeover")))
    {
        return false;
    }
    Test.Step(3);
    Hold(PlayerB, Doretta->Repair, 1, EInputKeys::Mine);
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
    return Require(Doretta->Repair->IsComponentTickEnabled() && Doretta->Repair->TimeBetweenTicks == 0.5f,
        TEXT("empty live repair session restores the original component tick"));
}

// Exercise separate fallback triggers against the independently ticking stock fixture.
bool ValidateFallback(UClass* InitClass, UClass* ManagerClass)
{
    enum class EExit { NativeDuringTrial, NativePulse, ReplayNoHeal, PlayerNoHeal, ChangedInterval, ExternalEnable, EndPlay };
    for (const EExit Exit : { EExit::NativeDuringTrial, EExit::NativePulse, EExit::ReplayNoHeal, EExit::PlayerNoHeal,
        EExit::ChangedInterval, EExit::ExternalEnable, EExit::EndPlay })
    {
        FTestWorld Test;
        AFdtRepairFixture* Doretta = nullptr;
        APlayerCharacter* PlayerA = nullptr;
        APlayerCharacter* PlayerB = nullptr;
        if (!StartCoop(Test, InitClass, Doretta, PlayerA, PlayerB)) { return false; }

        auto* Repair = Doretta->Repair;
        if (Exit == EExit::NativeDuringTrial)
        {
            if (!Require(Test.Until([&] { return !Repair->IsComponentTickEnabled(); }), TEXT("entered the reversible trial")))
            {
                return false;
            }
            Repair->EmitStockPulse(PlayerA, EInputKeys::Use);
            Test.Step(2 * StockSteps);
            if (!Require(Repair->IsComponentTickEnabled() && Pulses(Doretta, false) == 0,
                TEXT("a native timer surviving the trial prevents any replay"))) { return false; }
            continue;
        }
        Repair->bApplyReplayRepair = Exit != EExit::ReplayNoHeal;
        if (!Require(Test.Until([&] { return Pulses(Doretta, false) > 0; }), TEXT("fallback fixture attempted a replay")))
        {
            return false;
        }
        if (Exit != EExit::ReplayNoHeal && !Require(!Repair->IsComponentTickEnabled(), TEXT("fallback starts with an active lease")))
        {
            return false;
        }
        switch (Exit)
        {
            case EExit::NativeDuringTrial: checkNoEntry(); break;
            case EExit::NativePulse: Repair->EmitStockPulse(PlayerA, EInputKeys::Use); break;
            case EExit::ReplayNoHeal: break;
            case EExit::PlayerNoHeal:
                Repair->RejectReplayUser = PlayerB;
                if (!Require(Test.Until([&] { return Repair->IsComponentTickEnabled(); }),
                    TEXT("later replay missed health for another player and aborted the lease"))) { return false; }
                break;
            case EExit::ChangedInterval: Repair->TimeBetweenTicks = 0.75f; break;
            case EExit::ExternalEnable: Repair->SetComponentTickEnabled(true); break;
            case EExit::EndPlay:
                for (TActorIterator<AActor> It(Test.World, ManagerClass); It; ++It) { It->Destroy(); }
                break;
        }
        Test.Step();
        if (!Require(Repair->IsComponentTickEnabled(), TEXT("fallback restores stock ticking")) ||
            !Require(Repair->TimeBetweenTicks == (Exit == EExit::ChangedInterval ? 0.75f : 0.5f),
                TEXT("fallback preserves original or external interval"))) { return false; }

        const int32 StockBefore = Pulses(Doretta, true);
        const int32 ReplaysBefore = Pulses(Doretta, false);
        Hold(PlayerB, nullptr, 1);
        Test.Step(2 * StockSteps);
        if (!Require(Pulses(Doretta, true) > StockBefore && Pulses(Doretta, false) == ReplaysBefore,
            TEXT("stock takes over without duplicate replays after fallback"))) { return false; }
    }
    return true;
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
        ValidateSolo(InitClass, ManagerClass) && ValidateCoop(InitClass) && ValidateFallback(InitClass, ManagerClass) &&
        ValidateExpandedRoster(InitClass);
}
}
