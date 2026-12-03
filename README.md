<!-- Player guide for cooperative Doretta repairs in Deep Rock Galactic. -->
# FixDorettaTogether

[![Latest release](https://img.shields.io/github/v/release/LostPatrol/FixDorettaTogether?label=release&color=58a6ff&logo=github)](https://github.com/LostPatrol/FixDorettaTogether/releases/latest)
[![GitHub stars](https://img.shields.io/github/stars/LostPatrol/FixDorettaTogether?style=flat&label=GitHub%20stars&color=2ea043)](https://github.com/LostPatrol/FixDorettaTogether/stargazers)
[![Subscribe on mod.io](https://img.shields.io/badge/mod.io-subscribe-00b0b9)](https://mod.io/g/drg/m/fix-doretta-together)
[![MIT license](https://img.shields.io/github/license/LostPatrol/FixDorettaTogether?color=97ca00)](LICENSE)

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
