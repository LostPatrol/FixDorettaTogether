// Editor-only facades for the stock /Script/FSD symbols used by the generated graphs.
// Match the runtime FSD type names and parameter types from DRG-Modding/FSD-Template.
// This module is built as an editor fixture. Only cooked Blueprints ship.
#pragma once

#include "Components/ActorComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/GameState.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "FdtStockTypes.generated.h"

class APlayerCharacter;
class AFSDPlayerState;

UENUM(BlueprintType)
enum class EInputKeys : uint8
{
    Use,
    Fire,
    Mine,
    EInputKeys_MAX = 255 UMETA(Hidden)
};

UDELEGATE(BlueprintAuthorityOnly, BlueprintCallable)
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FUsedBySignature, APlayerCharacter*, User, EInputKeys, Key);

UDELEGATE(BlueprintCallable)
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FPlayerDelegate, AFSDPlayerState*, PlayerState);

UCLASS(Abstract, Blueprintable)
class UUsableComponentBase : public UActorComponent
{
    GENERATED_BODY()
};

UCLASS(Abstract, Blueprintable)
class UUsableComponent : public UUsableComponentBase
{
    GENERATED_BODY()
};

UCLASS(Blueprintable)
class UContinuousUsableComponent : public UUsableComponent
{
    GENERATED_BODY()

public:
    // Emit the stock delegate bytecode so the existing repair subscribers receive each pulse.
    UPROPERTY(BlueprintAssignable, BlueprintCallable, BlueprintReadWrite)
    FUsedBySignature UseTick;

    // The original repeat interval is captured before the manager takes over scheduling.
    UPROPERTY(BlueprintReadWrite, EditAnywhere)
    float TimeBetweenTicks = 0.5f;
};

USTRUCT(BlueprintType)
struct FCharacterUseState
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadWrite, Instanced, Transient)
    UUsableComponentBase* ActiveUsable = nullptr;

    UPROPERTY(BlueprintReadWrite, Transient)
    EInputKeys Key = EInputKeys::Use;

    UPROPERTY(BlueprintReadWrite, Transient)
    int32 UseId = 0;
};

UCLASS(Blueprintable)
class UCharacterUseComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    // The runtime field is the server-authoritative interaction, distinct from LocalState.
    UPROPERTY(BlueprintReadWrite, Transient)
    FCharacterUseState State;
};

UCLASS(Blueprintable)
class UHealthComponentBase : public UActorComponent
{
    GENERATED_BODY()

public:
    // Resolve to the stock health accessor when the cooked graph runs in DRG.
    UFUNCTION(BlueprintCallable, BlueprintPure)
    float GetHealth() const;

    // Supply positive health deltas in the editor fixture without depending on the damage system.
    void HealFixture(float Amount);

protected:
    // Fixture cap leaves room to observe separate repair pulses.
    static constexpr float FixtureCap = 1000.0f;

    // Current health of the simulated repairable segment.
    float FixtureValue = 100.0f;
};

UCLASS(Blueprintable)
class UHealthComponent : public UHealthComponentBase
{
    GENERATED_BODY()

public:
    // Read whether the current repairable segment, including after segment loss, has room.
    UFUNCTION(BlueprintCallable, BlueprintPure)
    void GetCurrentHealthSegment(int32& Segment, float& segmentHealth, float& segmentHealthPercent);
};

UCLASS(Blueprintable)
class AFSDPawn : public APawn
{
    GENERATED_BODY()

public:
    // Attach editor fixture health to the stock pawn endpoint.
    AFSDPawn();

    // Resolve to the stock pawn accessor when the cooked graph runs in DRG.
    UFUNCTION(BlueprintCallable, BlueprintPure)
    UHealthComponentBase* GetHealthComponent() const;

private:
    UPROPERTY()
    UHealthComponentBase* FixtureHealth = nullptr;
};

UCLASS(Blueprintable)
class AFSDPlayerState : public APlayerState
{
    GENERATED_BODY()
};

UCLASS(Blueprintable)
class AFSDGameState : public AGameState
{
    GENERATED_BODY()

public:
    // Host-side player lifecycle delegates exposed by the real FSD game state.
    UPROPERTY(BlueprintAssignable, BlueprintReadWrite)
    FPlayerDelegate OnPlayerJoined;

    UPROPERTY(BlueprintAssignable, BlueprintReadWrite)
    FPlayerDelegate OnPlayerLeave;
};

UCLASS(Blueprintable)
class APlayerCharacter : public ACharacter
{
    GENERATED_BODY()

public:
    // Attach the exact reflected component type for local graph validation.
    APlayerCharacter();

    // Runtime calls resolve to the game's player interaction component.
    UFUNCTION(BlueprintCallable, BlueprintPure)
    UCharacterUseComponent* GetUseComponent() const;

    // Runtime calls resolve to the game's alive predicate.
    UFUNCTION(BlueprintCallable, BlueprintPure)
    bool IsAlive() const;

private:
    UPROPERTY()
    UCharacterUseComponent* FixtureUse = nullptr;
};

UCLASS(Blueprintable)
class AEscortMule : public AFSDPawn
{
    GENERATED_BODY()

public:
    // Stock repair amount selected by Doretta outside combat.
    UPROPERTY(BlueprintReadWrite)
    float HealPerTickNormal = 1.0f;

    // Stock repair amount selected by Doretta under attack.
    UPROPERTY(BlueprintReadWrite)
    float HealPerTickUnderAttack = 0.5f;
};
