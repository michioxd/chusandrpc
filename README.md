# chusandrpc

Discord Rich Presence for **CHUNITHM (chusan)**. Shows the current screen, song, difficulty, score.

<img width="1920" height="1080" alt="image" src="https://github.com/user-attachments/assets/1af160e3-733d-4e22-82c2-b02b23e80e39" />

## Supported versions

Currently only Mate (2.50.00) and Mate PLUS (2.55.00) are supported. Other versions may work, but are untested.

## Build and install

Build with Visual Studio and CMake:

```powershell
cmake -S . -B build -A Win32 -DSTATIC_MSVC_RUNTIME=ON
cmake --build build --config Release
```

1. Copy `chusandrpc.dll` from `build/Release/` to the game's `bin` folder.
2. To customize settings, copy `chusandrpc.example.ini` from the same folder and rename it to `chusandrpc.ini` beside the DLL.
3. Add `-k chusandrpc.dll` to your existing `inject_x86` command, before `chusanApp.exe`. Keep your other hooks.

```bat
inject_x86 -d -k chusanhook_x86.dll -k chusandrpc.dll chusanApp.exe
```

## Settings

Edit `[discord]` in `chusandrpc.ini`:

| Setting | Default | Options |
| --- | --- | --- |
| `score_mode` | `-` | `-`: start at 1,010,000 and subtract lost points. `+`: start at zero and add earned points. |
| `show_player_profile` | `1` | Set to `0` to hide your name, rating, and level, including the game icon tooltip. |
| `jacket_mode` | `2` | `0`: off. `1`: upload local artwork to Litterbox (public for 72 hours). `2`: use a public CDN without uploading. |

In CDN mode, `jacket_url` defaults to `https://assets2.lxns.net/chunithm/jacket/{song_id}.png`. `{song_id}` is the unpadded song ID, such as `24`.

## License

[GPLv3](https://www.gnu.org/licenses/gpl-3.0.en.html). See [`LICENSE`](LICENSE) for details.
