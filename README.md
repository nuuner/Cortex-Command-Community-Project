# Cortex Command Community Project Source
*The Cortex Command Community Project is Free/Libre and Open Source under GNU AGPL v3*

[![Meson Build (Linux, macOS)](https://github.com/cortex-command-community/Cortex-Command-Community-Project/actions/workflows/meson.yml/badge.svg)](https://github.com/cortex-command-community/Cortex-Command-Community-Project/actions/workflows/meson.yml) [![Windows Build](https://github.com/cortex-command-community/Cortex-Command-Community-Project/actions/workflows/msbuild.yml/badge.svg)](https://github.com/cortex-command-community/Cortex-Command-Community-Project/actions/workflows/msbuild.yml)

This is a community-driven effort to continue the development of Cortex Command.  
Stay up to date in our [Discord channel](https://discord.gg/TSU6StNQUG).

***

# Installing the Game
If you just want to play the latest version of the game you can get it from our [website](https://cortex-command-community.github.io/downloads).

# Getting Mods
You can get mods from our [mod portal](https://cccp.mod.io).

# How To Make Your Voice Heard #
So you want to take part in the project? A good start would be going to the discord where the project is discussed. You can find a link [here](https://discord.gg/TSU6StNQUG). All our releases are available under the releases area and all of our bugs, changes, and ideas are tracked in GitHub issues. Feel free to play and suggest changes or point out any problems.

# How To Make Issues #
Please feel free to add issues and bugs. It's as simple as going to the issues tab and clicking a button. Once you do that, you'll see an easy to follow template to fill in. Try to put in the appropriate category for the issue and it'll be handled from there.

# How to Contribute #
If you've got any C++ experience, experience with the game's ini data through modding it, are good at spriting, or know Lua, you can contribute some of your time directly to the project. We'll gladly consider all pull requests that come in and are always happy to have more hands on deck.

# More Information
See the [Information and Recommendations](https://github.com/cortex-command-community/Cortex-Command-Community-Project/wiki/Information,-Recommended-Plugins-and-Useful-Links) page for more details and useful development tools.

***

# Windows Build Instructions
First you need to download the necessary files:

1. Install the necessary tools.  
You'll probably want [Visual Studio Community Edition](https://visualstudio.microsoft.com/downloads/) (build supports 2019 (>=16.10) and 2022 versions. Earlier versions are not supported due to lack of C++20 standard library features and conformance).  
You also need to have both x86 and x64 versions of the [Visual C++ Redistributable for Visual Studio 2015-2022](https://support.microsoft.com/en-us/help/2977003/the-latest-supported-visual-c-downloads) installed in order to run the compiled builds.  
You may also want to check out the list of recommended Visual Studio plugins [here](https://github.com/cortex-command-community/Cortex-Command-Community-Project/wiki/Information,-Recommended-Plugins-and-Useful-Links).

2. Clone this Repository into a folder.  

3. Copy the `fmod.dll` library from `Cortex-Command-Community-Project\external\lib\win` into the root directory.

Now you're ready to build and launch the game.  
Simply open `RTEA.sln` with Visual Studio, choose your target platform (x86 or x64) and configuration, and run the project.

* Use `Debug Full` for debugging with all visual elements enabled (builds fast, runs very slow).
* Use `Debug Minimal` for debugging with all visual elements disabled (builds fast, runs slightly faster).
* Use `Debug Release` for a debugger-enabled release build (builds slow, runs almost as fast as Final. **Debugging may be unreliable due to compiler optimizations**).
* Use `Final` to build release executable.

The first build will take a while, but future ones should be quicker.

If you want to use an IDE other than Visual Studio, you will have to build using meson. Check the [Linux](#building) and [Installing Dependencies](#installing-dependencies) section for pointers.

## Windows Subsystem for Linux (WSL)

The Linux build can be built and run on Windows 10 using WSL by following the Linux [building](#building) and [running](#running) instructions.  
Information on installing and using WSL can be found [here](https://learn.microsoft.com/en-us/windows/wsl/install).

Building can be done directly from the Windows filesystem side, without having to clone the repositories on the Linux filesystem side.  
By default WSL will mount your `C:` drive to `/mnt/c/`, or just `/c/`. From there you can navigate to the Source and Data directories to follow the meson build steps.

This has been tested with WSL2 Ubuntu 22.04 but should work with other distributions and WSL1 as well.

***

# Linux and macOS Build Instructions
The Linux build uses the meson build system, and builds against system libraries.
LuaJIT is the exception: it's always built from the copy in `external/sources`, including when cross compiling, because the game relies on changes made to it (such as its deterministic table ordering). So a system `luajit` isn't needed.

## Dependencies

* [`meson`](https://www.mesonbuild.com)`>= 1.6.0` (`pip install meson`/`brew install meson` if your distro doesn't include a recent version)
* `ninja`
* `gcc`, `g++` (>=13, clang unsupported) 
* `opengl` (usually provided by the gpu driver)
* `flac`
* `lua` (maybe optional)
* `minizip`
* `tbb`
* `lz4>=1.9.0`
* `libpng`
* `dylibbundler` (required only if installing on macOS)

For unspecified versions assume compatibility with the latest ubuntu LTS release.

## Building

1. Install Dependencies (see [below](#installing-dependencies) for instructions).

2. Clone this Repository and open a terminal in it.

3. `meson setup build` or `meson setup --buildtype=debug build` for debug build (default is release build)  
	For macOS you need to specify gcc, with `env CC=gcc-13 CXX=g++-13 meson setup build`

4. `ninja -C build`

5. (optional) `sudo ninja install -C build` (To uninstall later, keep the build directory intact. The game can then be uninstalled by `sudo ninja uninstall -C build`)

If you want to change the buildtype afterwards, you can use `meson configure --buildtype {release or debug}` in the build directory or create a secondary build directory as in Step 3. There are also additional build options documented in the [wiki](https://github.com/cortex-command-community/Cortex-Command-Community-Project/wiki/Meson-build-options) as well as through running `meson configure` in the build directory.

## Running
(If you installed the game in step 5 above, it should appear with your regular applications and will just run)

1. (*optional*) Copy (link) all `libfmod` files from `external/lib/[os]/[arch]` into the repository.
  - Linux: `cd $REPOSITORY; ln -s external/lib/linux/x86_64/libfmod.so* .`
  - macOS: `cd $REPOSITORY; ln -s external/lib/macos/libfmod.dylib .`

2. Run `./CortexCommand` or `./CortexCommand_debug`.

## Installing Dependencies

**macOS additional dependencies:**  
- `brew` [brew.sh](https://brew.sh) (or any other package manager)  
- `Xcode` or `Command Line Tools for Xcode` (if you need to, you can also generate an xcode project from meson using the `--backend=xcode` option on setup)

**Homebrew (macOS):**  
`brew install pkg-config sdl3 minizip lz4 flac lua libpng tbb gcc@13 ninja meson dylibbundler`

**Arch Linux:**  
`sudo pacman -S tbb flac lua minizip lz4 libpng meson ninja base-devel`  

**Ubuntu >=22.04:**  
`sudo apt-get install build-essential libflac++-dev liblua5.1-dev libminizip-dev liblz4-dev libpng++-dev libtbb-dev ninja-build python3-pip`  
`sudo python3 -m pip install meson`

**Fedora:**  
`# dnf install allegro-loadpng-devel allegro-devel libsdl2-devel SDL2_image-devel lua-devel meson ninja-build flac-devel minizip-compat-devel tbb-devel lz4-devel libpng-devel lua-devel gcc gcc-c++`  

## Troubleshooting

* older versions of `pipewire(-alsa)` and fmod don't work well together, so the game might [not close, have no sound or crash](https://gitlab.freedesktop.org/pipewire/pipewire/-/issues/1514). Workaround by `ln -s /bin/true /usr/bin/pulseaudio`

* LAN multiplayer on a Mac over Wi-Fi has a high input delay: the link that macOS keeps for AirDrop, AirPlay and Handoff (`awdl0`) takes the Wi-Fi radio off the network for a moment about twice a second, and the game raises its input delay from 1 update to 3-5 to cover that. Check it with `ifconfig awdl0 | grep status`, and turn it off with `sudo ifconfig awdl0 down`. It comes back when Wi-Fi restarts or one of those features wakes it, so check again then. A network cable avoids it altogether.

* LAN games don't show up on Windows: Windows Firewall asks whether to let Cortex Command onto the network the first time it hosts or looks for games. Allow it on private networks, or add it under Windows Security > Firewall & network protection > Allow an app through firewall.

* **A LAN game appears but the host doesn't answer.** The list uses UDP port 47530. Joining uses a separate UDP port chosen when the host opens the lobby. If the guest sees several addresses for the same lobby, it checks up to four and requests a slot on the first one that responds. Check that both players are on the same local network and that both firewalls allow the game there. Try **Online (code only)** if LAN traffic is blocked.

* **Reporting a failed LAN join.** Close the lobby and quit the game on both machines. Share the LAN lines from each `LogConsole.txt`. The host totals include retries and cover the whole lobby. Zero join requests means no valid request reached the host. A send failure means the local system rejected a reply. An unconfirmed slot means the host sent a reply but never received the guest's confirmation.

* A Windows build can only play games against another Windows build for now, as its math functions round differently from those on macOS and Linux. The lobby says so rather than starting the game.

### Online games

Multiplayer supports LAN games and online games through a lobby server. LAN play works without a server or an internet connection.

* To host, open **Multiplayer → Host Game**. Choose an activity, select **Host on LAN**, **Online (listed)** or **Online (code only)**, then pick a site on the planet. You can also host from Scenario Battle using the Multiplayer dropdown. For an online game, use **Copy** to share the six-character lobby code.

* If you haven't chosen a name, the game suggests a random one like `MonsualMegaCrab`. It stays the same until you quit. Press Enter to accept it when hosting online, or type your own name to save it. Names can contain up to 32 letters and digits.

* To join, open **Multiplayer**, filter by **LAN** or **Online**, select a game and click **Join Game**. For a private game, enter its code and click **Join by code**. Spaces and lowercase letters are accepted. Use the same game build as the host.

* In the lobby, click the team you want under your player number. Guests click **Ready** once the setup looks right. If the host changes the setup, check it again and ready up. Lobby and match chat support printable ASCII and Russian, Ukrainian and Belarusian letters. Each message can contain up to 80 characters.

* Use the same enabled mods in the same order. Extra disabled mods are fine. Loaded mods can change which units the game picks at random. If the lobby flags an extra mod, disable it in Mod Manager and restart.

* The lobby ignores differences in a mod's `SupportedGameVersion` value once both games have accepted it. If mod files differ, the host and guest compare checksums to identify the first differing relative file name. File contents stay on each computer. Match the indicated files and restart the game to reload them.

* Other players’ lobby names appear above the health of the actors they control. Your own actor and AI units stay unlabeled. Enemy names follow fog of war and the enemy HUD setting.

* Press **Enter** to open or send match chat and **Esc** to discard a draft. Scroll with the mouse wheel or **PgUp/PgDn** while chat is open or while hovering over lobby chat. In a match, **End** jumps to the latest messages.

* Before joining or hosting, open **Settings → Online** from the main menu to choose how many lines of chat appear in a match and adjust the volume of incoming message alerts. Set it to **0%** to mute alerts. These controls are also available when you pause a single-player game.

* **Left Alt + Enter** toggles fullscreen on your computer, including while typing or paused. The console is disabled in multiplayer lobbies and matches because multiplayer does not support console commands yet.

* If a guest loses connection during play, **keep the game open**. After three seconds of silence the match pauses and the host holds the guest's slot for 30 seconds. The game retries automatically, checks that everyone agrees on the game state and restores it from the host if needed. The host can press **F2**, **F3** or **F4** and confirm with **Enter** to continue without the corresponding guest. **Esc** cancels the prompt.

* Reconnecting requires the original running game and a working route back to the host. Leaving, getting kicked or timing out releases the slot. Restarting the game or switching networks can prevent a return. Losing the host permanently ends the session.

* The title says "(relayed)" when the two routers wouldn't let the games talk to each other directly, so the server passes everything on. This adds ping.

* The lobby server sees both players' IP addresses, and relayed traffic passes through it unencrypted. When someone joins an Online game, from the list or by code, the server sends them the host's internet and local network addresses, and sends the host theirs. This happens before the two games connect, so it also happens in relayed games. The list itself has no addresses (only code, name, Activity, Scene and whether the game is full), but anyone can join a listed game that has room. See `Tools/lobby_server/README.md`.

* Opening the Multiplayer screen contacts the server, even to join a LAN game. Hosting `Online` or `Online (code only)` does too. Hosting on the LAN doesn't. By default, multiplayer matches including LAN and direct games report ping, input delay, waits and desyncs. After a desync the game also sends game state and the active mods and global scripts. Reports exclude player names and chat. Use `-net-no-stats` to disable reports. Single player reports nothing.

* The lobby server sees the source IP when it receives a report. The updated server stores a keyed identifier for that address in both match and desync records. Reports from a shared address have the same ID until the server restarts. Earlier archives and servers running older code may still store IP addresses.

* `LobbyServerAddress` in `Settings.ini` (`host:port`) points the game at another server, which you can run from the source in `Tools/lobby_server`. The default is `cccp-mp.fly.dev:27650`. Setting it to `-` turns online play off, and the game then contacts no server.

***
## Debugging with VS Code

This repository includes launch configurations to automatically build and debug the game using [VS Code](https://code.visualstudio.com/) on any of the supported platforms using one of the two supported build systems.

### Requirements
- [C/C++ Extension Pack](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cpptools-extension-pack) extension (all platforms) 

#### msbuild *(Windows only)*
  - [msbuild command line tools](https://learn.microsoft.com/en-us/visualstudio/msbuild/msbuild?view=vs-2022) (available [here](https://visualstudio.microsoft.com/downloads/?q=build+tools#build-tools-for-visual-studio-2022)), available on system `PATH`
  - The `fmod.dll` library must be copied to the **Data Repository** (as above)
  
#### meson *(All platforms)*
  - meson, [as above](#dependencies), available on the system `PATH`
  - The [meson editor extension](https://marketplace.visualstudio.com/items?itemName=mesonbuild.mesonbuild) 
  - Run the provided `Setup Meson` task, found via the command palette -> `Tasks: Run Task`
  - Windows:
    - [Visual Studio (2022) C++ Build Tools](https://visualstudio.microsoft.com/downloads/?q=build+tools#build-tools-for-visual-studio-2022) (`MSVC v143`)
    - The `fmod.dll` library must be copied to the **Data Repository** (as above)
  - Linux:
    - [All the dependencies listed above](#dependencies)
  - macOS:
    - [All the dependencies listed above](#dependencies)
    - The [`lldb`](https://lldb.llvm.org/) debugger 


These launch configurations are accessible via the [Run and Debug](https://code.visualstudio.com/docs/editor/debugging#_run-and-debug-view) view, and provide profiles to build and run the game in Release mode or any of the [3 Debug modes](https://github.com/cortex-command-community/Cortex-Command-Community-Project/wiki/Meson-build-options). 

All configurations will run pre-launch tasks to build the game using the supported backend before launching.

## SAST Tools

[PVS-Studio](https://pvs-studio.com/en/pvs-studio/?utm_source=website&utm_medium=github&utm_campaign=open_source) - static analyzer for C, C++, C#, and Java code.
