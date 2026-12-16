## macOS (alpha)
**Untested.** The Mac files are built automatically after the release and have never been run in game: they may not build or start.
Reports are welcome.

| Your Mac | Download this |
|---|---|
| Apple silicon (M1 and later) | `DissidiaRecomp-Setup-macos-arm64-ALPHA.tar.xz` |
| Intel | `DissidiaRecomp-Setup-macos-x86_64-ALPHA.tar.xz` |

1. Install Apple's command line tools once: open Terminal and run `xcode-select --install` (the game is compiled on your Mac with them).
2. Unpack the file (double-click it), then in Terminal: `xattr -dr com.apple.quarantine <the unpacked folder>` (the files are not signed by
   Apple, so macOS blocks them otherwise).
3. Run `DissidiaRecomp` in that folder and follow the installer. It uses OpenGL (no Vulkan on macOS).
