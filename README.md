# Radio Manager

A mod for Forza Horizon 2 on PC (Azimuth) that adds your own radio stations to the game, after its own. Each
station plays your music, with your own DJ between songs and over the music, and shows your own icon on the radio
display. The game's stations are left as they are. The game's files are never touched.

It's built on the [FH2 Mod Platform](https://github.com/Trinculo54/fh2-mod-platform), which comes in the zip.

## Install

1. Close Azimuth.
2. Download the zip from the [latest release](https://github.com/Trinculo54/RadioManager/releases/latest) and
   extract it into your Azimuth folder (the one with `azimuth.exe`). You should end up with:

   ```
   d3dcompiler_47.dll            next to azimuth.exe
   DWrite.dll                    next to azimuth.exe
   fh2-mods\RadioManager.dll
   ```
3. Start the game once. Radio Manager makes the `fh2-mods\RadioManager` folder, with a README that shows the
   layout.

`d3dcompiler_47.dll` and `DWrite.dll` are the same file: the FH2 Mod Platform. Azimuth 1.0.3 and newer load
`DWrite.dll`, older versions `d3dcompiler_47.dll`. Every mod's zip ships the platform it was built with, so if
you use other FH2 mods, extract the zip with the newest platform last. Radio Manager needs platform 2.8.0 or newer.

## Making a station

Every folder in `fh2-mods\RadioManager` is a station, and the folder's name is the station's name on the radio:

```
fh2-mods\
  RadioManager.dll
  RadioManager.ini                  levels and how file names are read, for every station
  RadioManager\
    My Station\                     the station's name
      Music\                        the songs
      DJ\                           the DJ's idents, played between songs
        weather_rain\               the DJ over the music when it starts to rain
        ...                         (one folder per moment, see below)
      icon.png                      the station's icon on the radio display
    Another Station\
      Music\
      ...
```

1. Make a folder in `fh2-mods\RadioManager` and name it as you want the station to be called.
2. Put your songs in a `Music` folder inside it: MP3, M4A, AAC, WMA, FLAC or WAV.
3. Put a picture in the station's folder for its icon (optional).
4. Restart the game. Stations, songs and icons are read once, when the game starts.

The stations come after the game's own on the radio, in the order of their folders' names, and they're all
unlocked from the start. A folder with no music is left out, and so is one named like one of the game's stations
(such as "Horizon Pulse"); the log says why.

### Song names

The radio display shows each song's title and artist from the file's tags. Songs without tags are named from the
file name, `Title - Artist.mp3`. If your files are named the other way round, `Artist - Title.mp3`, set
`NameOrder=ArtistTitle` in `RadioManager.ini`.

### The icon

The station's first picture (PNG, JPG or BMP) becomes its icon. It's fitted into the radio icon's 196 x 96 pixels,
keeping its shape and centred, so a picture of about 2:1 fills it. See-through parts of a PNG stay see-through.
A station with no picture borrows the Xbox Music icon.

### The DJ

The DJ works like the game's own:

- **Idents:** clips in the `DJ` folder play between songs, like a station ident or a DJ link.
- **Lines over the music:** clips in a moment folder inside `DJ` play over the start of a song when that moment
  comes up in the game. The game picks the moments; the folders are:

  | Folder | When |
  |---|---|
  | `weather_sunny` | The weather turns sunny |
  | `weather_rain` | It starts to rain |
  | `sunny_morning` | A sunny morning |
  | `rainy_night` | A rainy night |
  | `barn_find_rumour` | A new barn find rumour is out |
  | `barn_find_reminder` | A reminder of a barn find rumour not yet followed up |
  | `barn_find_spotted` | You spot a barn find |
  | `road_trip` | A road trip to a new festival site |
  | `showcase_coming_up` | A showcase event is coming up |
  | `showcase` | After a showcase event |
  | `race` | Around a championship race |
  | `wristband` | You earn a new wristband |
  | `bucket_list` | Bucket list challenges |
  | `finale` | The road to the Horizon Finale and after it |

The mod makes these folders, with a README that lists them, the first time it sees a station. Leave out any you
don't want: a station needs no DJ at all. When a moment comes up the game may move on to the next song early, to
start it with the DJ's line, as it does on its own stations.

## Levels

Every song and DJ clip is brought to the same loudness, so a loud master and a quiet one sound alike, with a limiter
so nothing clips. Each file is measured the first time it plays and the result is kept in
`RadioManager\loudness.txt`, so the first play of a new file can be a little off.

Two sliders on the mod's page (Pause > MODS > YOUR MODS > Radio Manager) set the levels for every station:

| Setting | What it does |
|---|---|
| Music level (dB) | How loud the music plays. 0 is about as loud as a radio station should be |
| DJ level (dB) | How loud the DJ is. 0 puts the voice 3 dB over the music; turn it up if the DJ gets lost |

They're kept in `RadioManager.ini`:

| Key | Section | Meaning |
|---|---|---|
| `NameOrder` | `[Music]` | `TitleArtist` (default) or `ArtistTitle`: how file names without tags are read |
| `MusicLevel` | `[Levels]` | The music level in dB, -12 to 12 |
| `DJLevel` | `[Levels]` | The DJ level in dB, -12 to 12 |

## Coming from Deep House Radio

Radio Manager replaces Deep House Radio. Delete `fh2-mods\DeepHouseRadio.dll`: the two can't both add stations.
Your `fh2-mods\DeepHouseRadio` folder keeps working, as the station "Horizon Deep" with its own icon, until you make
a `RadioManager\Horizon Deep` folder. To move it over, put the old `music` folder's files in its `Music` folder and
the `dj` folder's files (with their moment folders) in its `DJ` folder.

## Known limitations

- Changes to the stations show from the next start of the game.
- Up to 99 stations, and up to 999 songs, idents and DJ lines each per station.
- Station names with letters outside English haven't been tried in game yet.
- Not tested together with FH2 Universal Radio.

## Logs

Radio Manager writes to `fh2-mods\platform.log`: the stations it found, with their songs, DJ clips and icons, and
each song as it plays. Look there first if a station doesn't show up.

## Building

Built with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (clang), as the other FH2 mods are; MSVC isn't
supported. The platform is a git submodule:

```
git clone --recurse-submodules https://github.com/Trinculo54/RadioManager.git
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
cmake --build build
```

The output is `build\RadioManager.dll`. Add `-DRADIOMANAGER_TESTS=ON` for the tests:

- `station_test.exe [the game's media folder]`: the stations' text, against the game's own radio files if given;
- `icon_test.exe`: the icon encoder;
- `harness.exe <full path to RadioManager.dll> <the game's exe>`: the mod against a stand-in for the platform.

## Credits

- The [FH2 Mod Platform](https://github.com/Trinculo54/fh2-mod-platform); `src/unzip.hpp` is copied from it (MIT).

## Licence

GPL-3.0. See [LICENSE](LICENSE).
