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
    // Actual health delta after the original repair callback.
    float Healed = 0.0f;
};

UCLASS()
class UFdtStockRepairComponent : public UContinuousUsableComponent
{
    GENERATED_BODY()

public:
    // Match the live usable, which accepts interactions with its component tick disabled.
    UFdtStockRepairComponent();

    // Advance the independent shared clock for the current stock-selected user.
    void AdvanceStockClock(float DeltaTime);

    // Distinguish stock and replay at the common delegate subscriber.
    bool bEmittingStock = false;

    // Some stock notifications may omit the active player while still healing the vehicle.
    bool bAnonymousStock = false;

    // Let one replay fail transiently without affecting the real shared clock.
    APlayerCharacter* RejectReplayUser = nullptr;

private:
    // Time accrued by the independent stock clock during a continuous hold.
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

    // Select the alternative stock repair amount while Doretta is under attack.
    bool bUnderAttack = false;
};
