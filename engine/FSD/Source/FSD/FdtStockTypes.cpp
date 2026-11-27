// Local fixture implementations. Runtime graphs resolve these symbols from the installed game.
#include "FdtStockTypes.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_PRIMARY_GAME_MODULE(FDefaultGameModuleImpl, FSD, "FSD");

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
