# Six-Guns for Intel macOS

Experimental x86-64 port of the 1.1.0 compatibility layer. It targets a 2019 Intel MacBook Pro with Radeon Pro 5500M graphics, 4 GB VRAM and 16 GB RAM. The deployment target is macOS 14.0. The Metal path and gameplay on physical Macs still need validation.

## Game files

Keep these three original files together in a directory named GameFiles beside SixGuns.app or in `~/Library/Application Support/SixGunsIntel/GameFiles`. The latter location takes precedence when it contains files. The app also accepts the directory as a command-line argument. Keep the OBB files intact.

| Six-Guns 2.9.9a input | Bytes |
| --- | ---: |
| Android APK | 27,866,311 |
| main.29431.com.gameloft.android.ANMP.GloftSXHM.obb | 757,030,504 |
| patch.29523.com.gameloft.android.ANMP.GloftSXHM.obb | 16,911,303 |

Validation uses SHA-256 and the archive layout. Renaming a different build will fail. The source repository excludes game files, generated translations, executables and saves. Use your own copy. Do not upload the contents of GameFiles or build to a public repository.

## Local build

1. On an Intel Mac, install the Xcode command line tools. Use a recent Apple Clang with C++20 support. Install Homebrew and run `brew install cmake ninja python sdl2 nlohmann-json openssl@3`.
2. Copy the supported APK into GameFiles at the root of this checkout. You can build and run the startup check before adding the OBBs.
3. Run `bash mac/Build.command` from the checkout root. This downloads the pinned [ANGLE Metal libraries](https://github.com/yorickreum/angle-libs/releases/tag/a96fca8), verifies their archive digest and installs the two translation dependencies in an isolated Python environment. It does not download game data. Three build workers are used by default. Set `JOBS=2` to reduce load during compilation.
4. The resulting app is `build/intel/SixGuns.app`. The local build signs it ad hoc. It has no Apple Developer ID or notarization. You can move the entire app next to GameFiles.

## Diagnostics

Run these commands from the repository root after building. Supply the real APK name in the second command.

```sh
bin=build/intel/SixGuns.app/Contents/MacOS
SDL_AUDIODRIVER=dummy "$bin/SixGunsTest"
"$bin/SixGuns" --check-engine "GameFiles/Six-Guns.apk"
"$bin/SixGuns" --verify-files GameFiles
"$bin/SixGuns" GameFiles
```

The first command tests graphics with a pbuffer, a synthetic triangle, ETC1 upload, buffer handling, audio queueing, mapping permissions and package helpers. The second checks ARM64 library initialization and JNI registration. It exits before starting the game or opening a profile. Only the last two commands require the OBBs. Missing or incorrect inputs produce a diagnostic and exit code 2.

The portable tests also work on x86-64 Linux with a C++20 compiler, SDL2, OpenSSL 3, zlib, Mesa EGL and GLES development headers installed. No game files are needed.

```sh
cmake -S mac -B build/test -DCMAKE_BUILD_TYPE=Release
cmake --build build/test --parallel 2
ctest --test-dir build/test --output-on-failure
python3 -m unittest discover -s tests
```

Install the packages in tools/requirements-aot.txt for the CPU fixtures. These tests cannot validate the Mac window, Metal driver, hardware audio or full game.

## Performance and controls

- Default rendering is 1600 × 900 at the original 25 FPS target with VSync. Use the Display menu for 720p, 900p or 1080p. Try 720p first for sustained load or heat issues. The optional 60 FPS cap does not change the simulation step. No hardware frame rates are claimed.
- The renderer uses SDL2, EGL, OpenGL ES 3 and ANGLE on Metal. It keeps a 16:9 view with letterboxing. It does not implement the Windows XeSS, frame generation or post-processing options.
- WASD moves, the mouse looks, left click fires and right click aims. R reloads, E interacts, F calls the horse, Space rolls, M opens the map, I opens the bag, and Esc pauses. Hold Option or press F9 to release the cursor. F10 resets window size, F11 toggles fullscreen and Command-Q exits.
- The app stores offline.sav, previous.sav, graphics.ini and session.log under `~/Library/Application Support/SixGunsIntel`. It locks the profile, backs up an existing loaded save and uses a temporary file plus atomic rename for updates. Back up saves separately before testing.

## Hardware validation still needed

Verify a cold launch, first mission, horse riding, aiming, audio sync, fullscreen, sleep and resume, and save recovery after a clean quit. Record a sustained run on the Radeon, including frame pacing and any temperature-related slowdowns. The port is experimental until these tests pass with the correct game data.

The upstream [license](../LICENSE) applies to the compatibility layer. Third-party libraries keep their own licenses. Six-Guns belongs to its respective rights holders. This project is unofficial.
