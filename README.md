# FixDorettaTogether

![Fix Doretta Together. A dwarf repairs Doretta with a pipe wrench.](docs/media/fix-doretta-together-cover.png)

*Cover uses a Ghost Ship Games gameplay screenshot with added lettering.* [Original screenshot](https://drive.google.com/file/d/1Y-nvt8ZpskRTWKl8oWuNYfOjN2Gll6_T/view)

A host-side Deep Rock Galactic mod for cooperative Drilldozer repairs in Escort Duty. Each player holding the normal repair interaction contributes on their own timer. A player who starts later has their own first repair pulse and cadence. Releasing the interaction ends that hold.

Install `FixDorettaTogether_P.pak` on the host using a DRG mod loader that supports mission `InitCave` Blueprints. Other players use the normal repair input with an unmodified client. A copy installed only on a joining client is inactive.

## Build

Use Unreal Engine 4.27.2 and a Windows C++ toolchain. Run the following in PowerShell from the checkout.

```powershell
pwsh -File .\scripts\Build-Pak.ps1
```

The script generates and validates the Blueprints in a headless editor, cooks them and writes `dist/FixDorettaTogether_P.pak`. The editor module supplies local reflection fixtures. The shipped Pak contains the two mod Blueprints and resolves repair calls against the game's existing `FSD` classes.

The manager leaves solo repair on the stock clock. With multiple eligible holds and an observed stock repair, it briefly suspends the repair component's tick to check whether the stock scheduler can hand off. Each due hold then dispatches the original `UseTick` with that player and key. A stock pulse during the handoff, a scheduler conflict or a replay that fails to heal a damaged segment restores stock ticking. The game's repair interval stays intact throughout.

The host checks each pawn's current player session and roster membership. A detected departure invalidates the hold even when the game retains the pawn for rejoining. A physical disconnect becomes visible when the host processes departure or connection cleanup.

The serialized-graph tests cover solo parity with a stock clock, staggered holds, a dropped or replaced session, a rejoin with stale interaction state, five eligible players, and handoff failures. The current Steam build's actual component scheduler and remote interactions still require Escort Duty lobby verification.

Interface references are from the [DRG Community FSD Template](https://github.com/DRG-Modding/FSD-Template).
