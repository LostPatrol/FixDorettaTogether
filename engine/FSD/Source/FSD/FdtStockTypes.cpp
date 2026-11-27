// Local fixture implementations. Runtime graphs resolve these symbols from the installed game.
#include "FdtStockTypes.h"
#include "Engine/Player.h"
#include "GameFramework/PlayerController.h"
#include "Modules/ModuleManager.h"
#include "UObject/UnrealType.h"

namespace
{
// Expose existing Engine session fields to the local Blueprint compiler.
class FFdtEditorModule : public FDefaultGameModuleImpl
{
public:
    // Cooked bytecode reads the original reflected fields and does not depend on this module.
    void StartupModule() override
    {
        FDefaultGameModuleImpl::StartupModule();
        auto* Session = FindFProperty<FProperty>(APlayerController::StaticClass(), TEXT("Player"));
        auto* Controller = FindFProperty<FProperty>(UPlayer::StaticClass(), TEXT("PlayerController"));
        check(Session && Controller);
        Session->SetPropertyFlags(CPF_BlueprintVisible | CPF_BlueprintReadOnly);
        Controller->SetPropertyFlags(CPF_BlueprintVisible | CPF_BlueprintReadOnly);
    }
};
}

IMPLEMENT_PRIMARY_GAME_MODULE(FFdtEditorModule, FSD, "FSD");

// Return room for observable repair deltas in the fixture.
float UHealthComponentBase::GetHealth() const
{
    return FixtureValue;
}

// Model a successful synchronous repair within the current fixture health range.
void UHealthComponentBase::HealFixture(float Amount)
{
    FixtureValue = FMath::Min(FixtureValue + Amount, FixtureCap);
}

// Model one repairable segment for the cold-load tests.
void UHealthComponent::GetCurrentHealthSegment(int32& Segment, float& segmentHealth, float& segmentHealthPercent)
{
    Segment = 0;
    segmentHealth = FixtureValue;
    segmentHealthPercent = FixtureValue / FixtureCap;
}

// Attach the fixture health endpoint to the stock pawn facade.
AFSDPawn::AFSDPawn()
{
    FixtureHealth = CreateDefaultSubobject<UHealthComponent>(TEXT("FixtureHealth"));
}

// Return the fixture component through the name used by production Blueprints.
UHealthComponentBase* AFSDPawn::GetHealthComponent() const
{
    return FixtureHealth;
}

// Give the graph the same component endpoint that it queries on a stock character.
APlayerCharacter::APlayerCharacter()
{
    FixtureUse = CreateDefaultSubobject<UCharacterUseComponent>(TEXT("UseComponentNew"));
}

// Expose the fixture interaction state through the stock accessor name.
UCharacterUseComponent* APlayerCharacter::GetUseComponent() const
{
    return FixtureUse;
}

// Each spawned fixture pawn is alive for the duration of the isolated clock test.
bool APlayerCharacter::IsAlive() const
{
    return !IsActorBeingDestroyed();
}
