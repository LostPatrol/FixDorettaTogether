# FixDorettaTogether

A host-side Deep Rock Galactic mod for cooperative Drilldozer repairs in Escort Duty. Each player holding the normal repair interaction contributes on their own timer. A player who starts later has their own first repair pulse and cadence. Releasing the interaction ends that hold.

Install `FixDorettaTogether_P.pak` on the host using a DRG mod loader that supports mission `InitCave` Blueprints. Other players use the normal repair input with an unmodified client. A copy installed only on a joining client is inactive.

## Build

Use Unreal Engine 4.27.2 and a Windows C++ toolchain. Run the following in PowerShell from the checkout.

```powershell
pwsh -File .\scripts\Build-Pak.ps1
```

The script generates and validates the Blueprints in a headless editor, cooks them and writes `dist/FixDorettaTogether_P.pak`. The editor module supplies local reflection fixtures. The shipped Pak contains the two mod Blueprints and resolves repair calls against the game's existing `FSD` classes.

The manager tracks the exact repair interaction and dispatches the original `UseTick` callback with the corresponding player and key. The game owns repair amounts, health segments and multiplayer health replication. The serialized-graph test covers staggered holds, early release, restart and continued pulses after another player stops. Live multiplayer behavior requires testing in an Escort Duty lobby.

Interface references are from the [DRG Community FSD Template](https://github.com/DRG-Modding/FSD-Template).
