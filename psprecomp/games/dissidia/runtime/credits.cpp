// System > Credits (15 Dec): the projects and people this game builds on, the same list as the Credits section of the top-level
// README.md (keep the two in step). Each row: the project, its author, and in its help what we use from it and under which licence.
// The rows of the features that came from someone else's work say so in their own help too (psp_settings.cpp, setup/extras.cpp).
#include "psp_settings.h"

void dissidia_credits_register() {
    psp_settings_add_credit({"Dissidia012-pc", "VCKing101",
        "VCKing101 - Dissidia012-pc\n"
        "github.com/VCKing101/Dissidia012-pc, a native port of Dissidia 012 (MIT licence for its port code, tools and docs).\n"
        "From it: the drawing of the button prompts (Controls > Button Prompts, their code); the design of the online pad link and the "
        "direct connections between players, which rollback runs on (Network); L / R on the triggers, the Player 1 Controller choice and "
        "one key per two-button move (Controls, Keyboard Controls); analogue walking at the stick's own angle and the world map camera's "
        "follow dead zone; the summons, PP and KP cheats (Cheats); Japanese movies with the English picture and the Japanese sound "
        "(System > Voice Language); and their six research notes on the game's code and data.\n"
        "\n"
        "MIT License\n"
        "Copyright (c) 2026 VCKing101\n"
        "Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation "
        "files (the \"Software\"), to deal in the Software without restriction, including without limitation the rights to use, copy, "
        "modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software "
        "is furnished to do so, subject to the following conditions:\n"
        "The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.\n"
        "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE "
        "WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT "
        "HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, "
        "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE."});
    psp_settings_add_credit({"DissidiaDecompProject", "RocherBrockas, Sky Noxt",
        "Pierre Brossy (RocherBrockas) - DissidiaDecompProject\n"
        "github.com/RocherBrockas/DissidiaDecompProject (MIT): notes on the game's file formats, the stage geometry (DES4) and the text "
        "cipher; its DES4 notes are by Sky Noxt."});
    psp_settings_add_credit({"Memory Expansion", "Gojo",
        "Gojo - Memory Expansion\nTheir EBOOT patch and its map of the game's heaps (general, effects, sound, battle file loading) "
        "showed where tag team makes room for the fighters that join mid-battle."});
    psp_settings_add_credit({"pspdecrypt", "John-K",
        "John-K - pspdecrypt\ngithub.com/John-K/pspdecrypt (GPL-3.0): the setup runs it to decrypt the EBOOT.BIN of your own disc "
        "image. A separate program, not part of the game."});
    psp_settings_add_credit({"Real-ESRGAN", "Xintao Wang et al.",
        "Real-ESRGAN\ngithub.com/xinntao/Real-ESRGAN (BSD-3-Clause): the AI model our HD texture upscales were made with."});
    psp_settings_add_credit({"AdrenoToolsDrivers", "K11MCH1",
        "K11MCH1 - AdrenoToolsDrivers\ngithub.com/K11MCH1/AdrenoToolsDrivers: the list of Turnip (Mesa) driver builds that "
        "Settings > Drivers downloads from on Android."});
    psp_settings_add_credit({"Android GPU drivers", "Mesa builds",
        "StevenMXZ, MrPurple666 and whitebelyash (Turnip, Adreno), FreeSilicon (FreePVR, PowerVR of the Pixel 10 and 11) and "
        "adesyaefull (PanVK, Mali-G925)\nMakers of the other driver builds in Settings > Drivers on Android. All are built from Mesa (mesa3d.org)."});
    psp_settings_add_credit({"libadrenotools", "bylaws",
        "bylaws - libadrenotools and liblinkernsbypass\ngithub.com/bylaws/libadrenotools (BSD-2-Clause): load a downloaded GPU "
        "driver in place of the phone's own (Android)."});
    psp_settings_add_credit({"PSPRecomp", "wizardengineer",
        "PSPRecomp\ngithub.com/wizardengineer/psprecomp: the static recompiler and runtime this game grew from (GPL-2.0)."});
    psp_settings_add_credit({"PPSSPP", "hrydgard et al.",
        "PPSSPP\ngithub.com/hrydgard/ppsspp: the VFPU maths and parts of the runtime's PSP behaviour (GPL-2.0 or later), and the "
        "emulator every comparison and trace was made against."});
    psp_settings_add_credit({"DissDlcToolkit", "adriangl",
        "DissDlcToolkit\ngithub.com/adriangl/DissDlcToolkit: the object-table format and the DLC route used for added characters and mods."});
    psp_settings_add_credit({"dissidia-012-sora", "MatNyaga",
        "dissidia-012-sora\ngithub.com/MatNyaga/dissidia-012-sora: notes on effect-package ids and the CPU AI."});
    psp_settings_add_credit({"atracdenc", "dcherednik",
        "atracdenc\ngithub.com/dcherednik/atracdenc: ATRAC3 encoding for new music."});
    psp_settings_add_credit({"FidelityFX FSR 1", "AMD",
        "AMD FidelityFX Super Resolution 1\ngithub.com/GPUOpen-Effects/FidelityFX-FSR: the EASU / RCAS upscale filter (MIT)."});
    psp_settings_add_credit({"astc-encoder", "Arm",
        "Arm astc-encoder\ngithub.com/ARM-software/astc-encoder: ASTC decoding for the phone texture format (Apache-2.0)."});
    psp_settings_add_credit({"MAKO FG", "Eugenio Segala",
        "Eugenio Segala - MAKO FG\nhuggingface.co/eugeniosegala/MAKO-FG (CC BY-NC 4.0, creativecommons.org/licenses/by-nc/4.0): the "
        "default frame generation model, unchanged, for non-commercial use. Downloaded from the author by your game, never shipped."});
    psp_settings_add_credit({"LSFG4-VK", "AreChen",
        "AreChen - LSFG4-VK\ngithub.com/AreChen/LSFG4-VK (GPL-3.0-only), with DXVK's DXBC translator (zlib) and PicoSHA2 (MIT): runs "
        "your own Lossless Scaling in a separate frame generation helper program."});
    psp_settings_add_credit({"Bloodframe, volk", "ducvd89, zeux",
        "Bloodframe and volk\ngithub.com/ducvd89/bloodframe: the MAKO runtime, with github.com/zeux/volk (MIT), in a separate frame "
        "generation helper program."});
    psp_settings_add_credit({"lsfg-vk", "PancakeTAS",
        "PancakeTAS - lsfg-vk\ngithub.com/PancakeTAS/lsfg-vk: showed the way for Lossless Scaling on Linux."});
    psp_settings_add_credit({"Fonts", "Cinzel, Crimson Text, Noto Sans",
        "Fonts\nCinzel, Crimson Text, Noto Sans and Noto Sans Mono, under the SIL Open Font License 1.1."});
    psp_settings_add_credit({"Libraries", "licences",
        "Libraries\nSDL2 (zlib), FreeType (FreeType License), FFmpeg's libavcodec / libavutil (LGPL-2.1+), Mbed TLS (Apache-2.0), "
        "zlib, glslang (BSD-3-Clause), Vulkan Headers (Apache-2.0), Vulkan Memory Allocator (MIT), glad (WTFPL / CC0, Apache-2.0), "
        "QR Code generator by Project Nayuki (MIT), XZ Embedded (0BSD), the Mozilla CA bundle (MPL-2.0), SDL_GameControllerDB "
        "(zlib); in the setup: miniz (MIT), portable-file-dialogs (WTFPL), OpenSSL (Apache-2.0), and on Android zig, "
        "python-build-standalone and musl.\n"
        "The full notices and licence texts are in THIRD-PARTY-NOTICES.txt: the licenses folder of the PC download, the assets of "
        "the Android setup app."});
    psp_settings_add_credit({"The Dissidia community", "",
        "The Dissidia modding community\nEveryone in it, without whom this work could never have happened."});
}
