Radio Manager
=============

Adds your own radio stations to Forza Horizon 2 (Azimuth), after the
game's own: your music, your own DJ between songs and over the music, and
your own icon on the radio display. The game's stations are left as they
are, and the game's files are never touched.

Project page and source: https://github.com/Trinculo54/RadioManager


Requirements
~~~~~~~~~~~~

  - Forza Horizon 2 running through Azimuth (from Azimuth 1.0.3, the
    platform is the DWrite.dll in this zip). Extra Options isn't needed.
  - Your own music: MP3, M4A, AAC, WMA, FLAC or WAV.


Install
~~~~~~~

1. Close Azimuth.
2. Extract this zip into your Azimuth folder (the one with azimuth.exe).
   You should end up with:
       d3dcompiler_47.dll            next to azimuth.exe
       DWrite.dll                    next to azimuth.exe
       fh2-mods\RadioManager.dll
3. Start the game once. Radio Manager makes the fh2-mods\RadioManager
   folder, with a README that shows the layout.

d3dcompiler_47.dll and DWrite.dll are the same file: the FH2 Mod
Platform, the shared base for FH2 mods
(https://github.com/Trinculo54/fh2-mod-platform). Azimuth 1.0.3 loads
DWrite.dll, older versions d3dcompiler_47.dll. It loads every mod in
fh2-mods. Each mod's zip ships the platform it was built with, so extract
the zip with the newest platform last.

This zip has platform 2.9.1, and Radio Manager runs on 2.8.0 or newer. If
platform.log says it "needs FH2 Mod Platform 2.8.0 or newer", another
mod's zip put an older platform back: extract this zip again.

Coming from Deep House Radio: delete fh2-mods\DeepHouseRadio.dll, as the
two can't both add stations. Your fh2-mods\DeepHouseRadio folder keeps
working, as the station "Horizon Deep".


Making a station
~~~~~~~~~~~~~~~~

Every folder in fh2-mods\RadioManager is a station, and the folder's name
is the station's name on the radio:

    fh2-mods\
      RadioManager.dll
      RadioManager.ini          levels and how file names are read
      RadioManager\
        My Station\             the station's name
          Music\                the songs
          DJ\                   the DJ's idents, played between songs
            weather_rain\       the DJ over the music when it rains
            ...                 (one folder per moment, see below)
          icon.png              the station's icon on the radio display

1. Make a folder in fh2-mods\RadioManager, named as you want the station
   to be called.
2. Put your songs in a Music folder inside it.
3. Put a picture in the station's folder for its icon (optional).
4. Restart the game. Stations, songs and icons are read once, when the
   game starts.

The stations come after the game's own on the radio and are unlocked from
the start. A folder with no music is left out, and so is one named like
one of the game's stations (such as "Horizon Pulse").

Song names: the radio display shows each song's title and artist from its
tags. Songs without tags are named from the file name, "Title -
Artist.mp3". If yours are "Artist - Title.mp3", set
NameOrder=ArtistTitle in RadioManager.ini.

The icon: the station's first picture (PNG, JPG or BMP), fitted into the
radio icon's 196 x 96 pixels, keeping its shape. A picture of about 2:1
fills it. With no picture a station borrows the Xbox Music icon.


The DJ
~~~~~~

Clips in the DJ folder play between songs, like a station ident. Clips in
a moment folder inside DJ play over the start of a song when that moment
comes up in the game:

    weather_sunny          the weather turns sunny
    weather_rain           it starts to rain
    sunny_morning          a sunny morning
    rainy_night            a rainy night
    barn_find_rumour       a new barn find rumour is out
    barn_find_reminder     a reminder of a barn find not yet followed up
    barn_find_spotted      you spot a barn find
    road_trip              a road trip to a new festival site
    showcase_coming_up     a showcase event is coming up
    showcase               after a showcase event
    race                   around a championship race
    wristband              you earn a new wristband
    bucket_list            bucket list challenges
    finale                 the road to the Horizon Finale and after it

The mod makes these folders the first time it sees a station. Leave any
of them empty: a station needs no DJ at all. When a moment comes up the
game may move on to the next song early, to start it with the DJ's line,
as it does on its own stations.


Levels
~~~~~~

Every song and DJ clip is brought to the same loudness, with a limiter so
nothing clips. Each file is measured the first time it plays (kept in
RadioManager\loudness.txt), so the first play of a new file can be a
little off.

Two sliders on the mod's page (Pause > MODS > YOUR MODS > Radio Manager)
set the levels for every station:

    Music level (dB)   how loud the music plays; 0 suits a radio station
    DJ level (dB)      how loud the DJ is; 0 puts the voice 3 dB over the
                       music, turn it up if the DJ gets lost

They're kept in fh2-mods\RadioManager.ini, with NameOrder.


Known limitations
~~~~~~~~~~~~~~~~~

  - Changes to the stations show from the next start of the game.
  - Up to 99 stations, and up to 999 songs, idents and DJ lines each per
    station.
  - Station names with letters outside English haven't been tried in
    game yet.
  - Not tested together with FH2 Universal Radio.


Uninstall
~~~~~~~~~

Delete fh2-mods\RadioManager.dll and fh2-mods\RadioManager.ini, and the
fh2-mods\RadioManager folder if you don't want your stations any more. If
you don't use any other FH2 mods, delete d3dcompiler_47.dll, DWrite.dll
and the fh2-mods folder too. Nothing else was changed.


If something goes wrong
~~~~~~~~~~~~~~~~~~~~~~~

Look in fh2-mods\platform.log: Radio Manager writes the stations it
found, with their songs, DJ clips and icons, and each song as it plays.
Report problems on the project page with that log attached.


Licence
~~~~~~~

Radio Manager is free software under the GNU GPL version 3 (LICENSE.txt).
The FH2 Mod Platform is MIT-licensed and includes MinHook
(LICENSE-MinHook.txt). Unofficial fan-made mod; not affiliated with
Playground Games, Turn 10, Microsoft or the Azimuth developers.
