# FixDorettaTogether

![Fix Doretta Together. A dwarf repairs Doretta with a pipe wrench.](docs/media/fix-doretta-together-cover.png)

A Deep Rock Galactic mod that makes each dwarf's repairs count when working on Doretta together in Escort Duty.

The host installs `FixDorettaTogether_P.pak` using a DRG mod loader with `InitCave` support. Other players can join and repair Doretta without installing the mod.

## Build

Requires Unreal Engine 4.27.2 and a Windows C++ toolchain.

```powershell
pwsh -File .\scripts\Build-Pak.ps1
```

The Pak is written to `dist/FixDorettaTogether_P.pak`.

The mod's code is licensed under the [MIT License](LICENSE).
