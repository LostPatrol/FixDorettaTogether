// Cold-load the generated graphs and exercise staggered holds in an isolated editor world.
#include "FdtRepairFixture.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"

// Match the original component's native multicast parameter contract.
AFdtRepairFixture::AFdtRepairFixture()
{
    Repair = CreateDefaultSubobject<UContinuousUsableComponent>(TEXT("Repair"));
}

// Observe each stock delegate invocation and which participant supplied it.
void AFdtRepairFixture::OnRepair(APlayerCharacter* User, EInputKeys Key)
{
    Pulses.Emplace(User, Key);
}

namespace
{
// Own the transient test world until validation ends, including on a failed assertion.
struct FTestWorld
{
    UWorld* World = nullptr;

    // Initialize Actor BeginPlay without requiring the game's level or its GameMode.
    FTestWorld()
    {
        World = UWorld::CreateWorld(EWorldType::Game, false);
        GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
        World->InitializeActorsForPlay(FURL());
        World->BeginPlay();
        World->GetWorldSettings()->NotifyBeginPlay();
    }

    // Release all actors and restore the editor's previous world contexts.
    ~FTestWorld()
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    }

    // Advance a real world tick so that Blueprint GetTimeSeconds uses the test timeline.
    void Step(float Seconds)
    {
        ++GFrameCounter;
        World->Tick(LEVELTICK_All, Seconds);
    }

    // Give each fixture pawn a separate controller, as in a host with two connected clients.
    APlayerCharacter* Player(float Offset)
    {
        auto* Controller = World->SpawnActor<APlayerController>();
        auto* Pawn = World->SpawnActor<APlayerCharacter>(FVector(Offset, 0, 100), FRotator::ZeroRotator);
        if (Controller && Pawn)
        {
            // The transient world has no GameMode to create the controller's player state.
            Controller->PlayerState = World->SpawnActor<APlayerState>();
            Controller->Possess(Pawn);
        }
        return Pawn;
    }
};

// Resolve the class from the saved Blueprint package in a fresh process.
UClass* LoadAssetClass(const TCHAR* Name)
{
    const FString Path = FString(Mount) + Name + TEXT(".") + Name + TEXT("_C");
    return LoadClass<AActor>(nullptr, *Path);
}

// Report the specific scenario that failed so a build cannot silently accept a broken graph.
bool Require(bool Condition, const TCHAR* Scenario)
{
    if (!Condition) { UE_LOG(LogTemp, Error, TEXT("FDT_VALIDATION_FAILED %s"), Scenario); }
    return Condition;
}

// Check initialization, duplicate prevention, independent phase, cancellation, and timer restoration.
bool Validate()
{
    UClass* InitClass = LoadAssetClass(InitName);
    UClass* ManagerClass = LoadAssetClass(ManagerName);
    if (!Require(InitClass && ManagerClass, TEXT("serialized startup and manager classes"))) { return false; }
    FTestWorld Test;
    auto* Doretta = Test.World->SpawnActor<AFdtRepairFixture>();
    auto* PlayerA = Test.Player(0);
    auto* PlayerB = Test.Player(1000);
    if (!Require(Doretta && PlayerA && PlayerB && PlayerA->IsPlayerControlled() && PlayerB->IsPlayerControlled(),
        TEXT("Doretta and two player-controlled fixture pawns"))) { return false; }

    Doretta->Repair->UseTick.AddDynamic(Doretta, &AFdtRepairFixture::OnRepair);
    const float StockInterval = Doretta->Repair->TimeBetweenTicks;
    Test.World->SpawnActor<AActor>(InitClass);
    Test.World->SpawnActor<AActor>(InitClass);
    Test.Step(0.125f);

    AActor* Manager = nullptr;
    for (TActorIterator<AActor> It(Test.World, ManagerClass); It; ++It)
    {
        if (!Require(!Manager, TEXT("duplicate InitCave did not spawn a second manager"))) { return false; }
        Manager = *It;
    }
    if (!Require(Manager && !Manager->GetIsReplicated() && Doretta->Repair->TimeBetweenTicks > StockInterval,
        TEXT("host manager parked the shared timer"))) { return false; }

    auto& A = PlayerA->GetUseComponent()->State;
    auto& B = PlayerB->GetUseComponent()->State;
    auto* OtherInteraction = NewObject<UContinuousUsableComponent>(PlayerB);
    A.ActiveUsable = Doretta->Repair;
    A.UseId = 1;
    B.ActiveUsable = OtherInteraction;
    B.UseId = 1;
    Test.Step(0.125f);
    Test.Step(0.25f);
    B.ActiveUsable = Doretta->Repair;
    B.UseId = 2;
    Test.Step(0.125f);
    if (!Require(Doretta->Pulses.Num() == 0, TEXT("no pulse before either player's own interval"))) { return false; }
    Test.Step(0.125f);
    if (!Require(Doretta->Pulses.Num() == 1 && Doretta->Pulses[0].Key == PlayerA,
        TEXT("A's first pulse stayed independent of B's staggered start"))) { return false; }

    B.ActiveUsable = nullptr;
    Test.Step(0.125f);
    B.ActiveUsable = Doretta->Repair;
    B.UseId = 3;
    B.Key = EInputKeys::Mine;
    Test.Step(0.125f);
    Test.Step(0.25f);
    if (!Require(Doretta->Pulses.Num() == 2 && Doretta->Pulses[1].Key == PlayerA,
        TEXT("B's canceled hold did not heal; A's second pulse stayed on schedule"))) { return false; }

    A.ActiveUsable = nullptr;
    Test.Step(0.25f);
    if (!Require(Doretta->Pulses.Num() == 3 && Doretta->Pulses[2].Key == PlayerB &&
        Doretta->Pulses[2].Value == EInputKeys::Mine, TEXT("B retained its restart phase and original key after A stopped")))
    {
        return false;
    }

    Manager->Destroy();
    return Require(Doretta->Repair->TimeBetweenTicks == StockInterval, TEXT("destroying the manager restores the stock timer"));
}
}
