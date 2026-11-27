// Editor-only Doretta stand-in used to observe the generated Blueprint's stock delegate calls.
#pragma once

#include "FdtStockTypes.h"
#include "FdtRepairFixture.generated.h"

// A stock pulse and a Blueprint replay share one delegate; the fixture tags the origin.
struct FFdtRepairPulse
{
    APlayerCharacter* Player = nullptr;
    EInputKeys Key = EInputKeys::Use;
    float Time = 0.0f;
    bool bStock = false;
};

UCLASS()
class UFdtStockRepairComponent : public UContinuousUsableComponent
{
    GENERATED_BODY()

public:
    // Model a shared stock pulse source controlled by the engine's component tick flag.
    UFdtStockRepairComponent();

    // Drive one native repair clock for the current stock-selected user.
    void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

    // Simulate a stock callback that bypasses component ticking, such as a pending timer.
    void EmitStockPulse(APlayerCharacter* Player, EInputKeys Key);

    // Distinguish stock and replay at the common delegate subscriber.
    bool bEmittingStock = false;

    // Let tests mimic a game callback that no longer heals when manually replayed.
    bool bApplyReplayRepair = true;

    // Allow a verified replay for one player to hide a failed replay for another.
    APlayerCharacter* RejectReplayUser = nullptr;

private:
    // Time accrued by the shared fixture clock while it can tick.
    float StockElapsed = 0.0f;
};

UCLASS()
class AFdtRepairFixture : public AEscortMule
{
    GENERATED_BODY()

public:
    // Install the continuous component that the manager finds by its stock type.
    AFdtRepairFixture();

    // Record attribution and model the stock synchronous health increase.
    UFUNCTION()
    void OnRepair(APlayerCharacter* User, EInputKeys Key);

    // The exact target of the fixture players' holds.
    UPROPERTY()
    UFdtStockRepairComponent* Repair = nullptr;

    // Pulses received through the original delegate, in order of dispatch.
    TArray<FFdtRepairPulse> Pulses;
};
