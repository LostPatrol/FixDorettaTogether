// Editor-only Doretta stand-in used to observe the generated Blueprint's stock delegate calls.
#pragma once

#include "FdtStockTypes.h"
#include "FdtRepairFixture.generated.h"

UCLASS()
class AFdtRepairFixture : public AEscortMule
{
    GENERATED_BODY()

public:
    // Install the continuous component that the manager finds by its stock type.
    AFdtRepairFixture();

    // Record each attributed repair pulse without exercising game code in the editor.
    UFUNCTION()
    void OnRepair(APlayerCharacter* User, EInputKeys Key);

    // The exact target of the fixture players' holds.
    UPROPERTY()
    UContinuousUsableComponent* Repair = nullptr;

    // Pulses received through the original delegate, in order of dispatch.
    TArray<TPair<APlayerCharacter*, EInputKeys>> Pulses;
};
