# Flux for the Mac 

Apple silicon, macOS 14 or newer. Built by GitHub's Mac (Actions, "mac"); on a Mac with Xcode's command-line tools: `./build.sh`, result in `out/`.

- `src/fand.c` is the only part that runs as root: it holds the fans at the speed Flux asks for and gives them back to macOS.
- `src/Core.swift` reads and decides, `src/UI.swift` shows, `src/smc.c` and `src/hw.c` talk to the hardware.
- To install: unzip, open Flux.app. The first time macOS refuses, because the app has no paid Apple signature: System Settings, Privacy & Security, Open Anyway.
