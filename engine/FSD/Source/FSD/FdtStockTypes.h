// Editor-only facades for the stock /Script/FSD symbols used by the generated graphs.
// Match the runtime FSD type names and parameter types from DRG-Modding/FSD-Template.
// This module is built as an editor fixture. Only cooked Blueprints ship.
#pragma once

#include "Components/ActorComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "FdtStockTypes.generated.h"

class APlayerCharacter;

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
class AFSDPawn : public APawn
{
    GENERATED_BODY()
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
};
