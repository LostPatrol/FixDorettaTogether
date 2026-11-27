// Headless Blueprint generation and cold validation entry point.
#pragma once

#include "Commandlets/Commandlet.h"
#include "FdtAuthorCommandlet.generated.h"

UCLASS()
class UFdtAuthorCommandlet : public UCommandlet
{
    GENERATED_BODY()

public:
    // Configure a headless editor-only commandlet.
    UFdtAuthorCommandlet();

    // Generate or cold-load and exercise the serialized Blueprints.
    int32 Main(const FString& Params) override;
};
