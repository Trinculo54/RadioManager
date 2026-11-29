// Radio Manager: the text side of the stations, with no Windows or game in it, so tests/station_test.cpp can check it.
// Each station is a <RadioStation> added to the game's media\audio\RadioInfo_<lang>.xml, and its icon a DataTrigger added
// to the radio HUD's UI.zip\Controls\HUDRadioControl.xaml.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace station {

// The game's own icons are /ForzaUI;component/Textures/Anthem/HUD/HUD_RadioIcon_<x>.png, which it reads as
// ui\textures\Anthem.zip's HUD\HUD_RadioIcon_<x>.swatchbin. A station's own is written there as a loose file
// (icon_file); a station with no icon of its own borrows the game's unused Xbox Music one.
inline std::string icon_path(int station) { return "/ForzaUI;component/Textures/Anthem/HUD/HUD_RadioIcon_RM" + std::to_string(station + 1) + ".png"; }
inline std::string icon_file(int station) { return "ui/textures/Anthem/HUD/HUD_RadioIcon_RM" + std::to_string(station + 1) + ".swatchbin"; }
constexpr const char* kFallbackIcon = "/ForzaUI;component/Textures/Anthem/HUD/HUD_RadioIcon_Xbox_Music.png";
// Every sound of the stations is asked for by a name starting with this; nothing in the game does.
constexpr std::string_view kPrefix = "RM";
constexpr const char* kSilence = "RM_SIL";   // the stingers of a station with no idents: a second of silence
constexpr uint32_t kSilenceMs  = 1000;
constexpr int kMaxStations = 99, kMaxItems = 999;   // the sound names have two and three digits
// The game's own stations: a folder can't take one of these names (the radio would mix the two up).
constexpr const char* kGameStations[] = {"Horizon Pulse", "Bass Arena", "Horizon XS", "Radio Levante", "Hospital Records",
                                         "Ninja Tune", "Innovative Leisure", "Xbox Music", "StationOff", "E3"};

struct Track {
    std::string title, artist;   // UTF-8
    uint32_t ms;                 // length
};

// Text for an attribute of the radio list, written as the game writes its own ("Bridge & Tunnel", "Camo & Crooked"):
// its reader decodes no entities, so "&amp;" showed on the radio as it is. A double quote would end the attribute, so
// it becomes an apostrophe; < and > become brackets; control characters are left out.
inline std::string attr_text(std::string_view s) {
    std::string o;
    for (char c : s) switch (c) {
            case '"': o += '\''; break;
            case '<': o += '('; break;
            case '>': o += ')'; break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20) o += c;
        }
    return o;
}

// The same text in the radio HUD's XAML, whose reader does decode named entities: there & has to be &amp; for the
// trigger's Value to equal the station name the game reads from the radio list (attr_text's, & as it is).
inline std::string xaml_text(std::string_view s) {
    std::string o;
    for (char c : attr_text(s)) switch (c) {
            case '&': o += "&amp;"; break;
            default: o += c;
        }
    return o;
}

inline bool same_name(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}
inline bool game_station(std::string_view name) {
    for (const char* g : kGameStations)
        if (same_name(name, g)) return true;
    return false;
}

// A file name with no tags: "Title - Artist" (or "Artist - Title" with artist_first) is split at the first " - ";
// anything else is all title.
inline void split_name(std::string_view stem, std::string& artist, std::string& title, bool artist_first = false) {
    const auto dash = stem.find(" - ");
    if (dash == std::string_view::npos) {
        artist.clear();
        title = stem;
        return;
    }
    std::string_view a = stem.substr(0, dash), b = stem.substr(dash + 3);
    if (!artist_first) std::swap(a, b);
    artist = a;
    title  = b;
}

// Sound names: RM<station><kind><item>, e.g. RM01T001 = station 1's first track. Kinds: T a track, S an ident between
// tracks, D a DJ line over the music. Stations and items count from 0 here and from 1 in the names.
inline std::string sound_name(int st, char kind, std::size_t i) {
    char b[16];
    std::snprintf(b, sizeof b, "RM%02d%c%03zu", st + 1, kind, i + 1);
    return b;
}

struct Key {
    int station;   // from 0
    char kind;     // T, S or D
    int item;      // from 0
};
// A sound name's parts; false for anything else (the silence, the game's own names).
inline bool parse_key(std::string_view key, Key& k) {
    if (key.size() != 8 || key.substr(0, 2) != kPrefix) return false;
    auto num = [](std::string_view d, int& n) {
        n = 0;
        for (char c : d) {
            if (c < '0' || c > '9') return false;
            n = n * 10 + (c - '0');
        }
        return n > 0;
    };
    int st, it;
    if (!num(key.substr(2, 2), st) || !num(key.substr(5, 3), it)) return false;
    if (key[4] != 'T' && key[4] != 'S' && key[4] != 'D') return false;
    k = {st - 1, key[4], it - 1};
    return true;
}

// One stinger <Entry>. The game stops the stinger when the next track starts (StartNextTrack): its own idents end in a
// musical tail it cuts on purpose, 1.5 s before End. The player's clips are voice to the last word, so the next track
// starts as the clip ends (less a tenth of a second, or a tenth of a short clip, for the decoder's padding).
inline std::string stinger_entry(const std::string& name, uint32_t ms) {
    char b[224];
    std::snprintf(b, sizeof b,
                  "        <Entry EventName=\"/Master/Radio/Stinger\" SoundName=\"%s\" SampleLength=\"%u\" "
                  "StartNextTrack=\"%u\" End=\"%u\"/>\r\n",
                  name.c_str(), ms, ms - std::min<uint32_t>(100, ms / 10), ms);
    return b;
}

// One <Entry>. The markers are where the game's DJ may talk over the track (DJDrop, TrackDrop, TrackBreakDown) and
// where the stinger and the next track start (StingerStart, DJStart); the game's own sit like these.
inline std::string track_entry(const Track& t, const std::string& name) {
    const uint32_t L = t.ms, drop = std::min<uint32_t>(15000, L / 4);
    char b[256];
    std::snprintf(b, sizeof b,
                  "\" TrackStart=\"0\" DJDrop=\"%u\" TrackDrop=\"%u\" TrackBreakDown=\"%u\" StingerStart=\"%u\" "
                  "DJStart=\"%u\" End=\"%u\"/>\r\n",
                  drop, drop, L / 2, L - 1500, L - 500, L);
    return "        <Entry EventName=\"/Master/Radio/Track\" SoundName=\"" + name + "\" SampleLength=\"" +
           std::to_string(L) + "\" DisplayName=\"" + attr_text(t.title) + "\" Artist=\"" + attr_text(t.artist) + b;
}

// The highest Number of the stations there + 1 (8 with the game's own).
inline int next_number(std::string_view xml) {
    int top = 0;
    for (auto p = xml.find("<RadioStation "); p != std::string_view::npos; p = xml.find("<RadioStation ", p + 1)) {
        const auto n = xml.find("Number=\"", p);
        if (n == std::string_view::npos) break;
        top = std::max(top, std::atoi(std::string(xml.substr(n + 8, 4)).c_str()));
    }
    return top + 1;
}

// ---- the DJ talking over the music ---------------------------------------------------------------------------------
// The game's DJ lines are the DJ playlist: each line answers one game event (GameEvent="DJWeatherRain"), and the game
// plays one over the music when that happens. A station's lines are sorted by folder, one per kind of moment; a
// folder answers every game event that matches one of its patterns once the event's digits are taken out
// ("BarnFindAvailable" covers BarnFind1Available..BarnFind10Available), or that ends with a pattern starting with '*'.
struct DjGroup {
    const char* folder;     // DJ\<folder>
    const char* patterns;   // separated by '|'
    const char* what;       // for the README
};
constexpr DjGroup kDjGroups[] = {
    {"weather_sunny", "DJWeatherSunny", "the weather turns sunny"},
    {"weather_rain", "DJWeatherRain", "it starts to rain"},
    {"sunny_morning", "DJSunnyMorning", "a sunny morning"},
    {"rainy_night", "DJRainyNight", "a rainy night"},
    {"barn_find_rumour", "BarnFindAvailable", "a new barn find rumour is out"},
    {"barn_find_reminder", "BarnFindRemind", "a reminder of a barn find rumour not yet followed up"},
    {"barn_find_spotted", "BarnFindSeen", "the player spots a barn find"},
    {"road_trip", "DJRoadTripDest", "a road trip to a new festival site"},
    {"showcase_coming_up", "PreShowcaseDJ|PreADTShowcaseDJ|PreJetShowcaseDJ", "a showcase event is coming up"},
    {"showcase", "DJShowcase", "after a showcase event"},
    {"race", "DJRaceSpecific", "around a championship race"},
    {"wristband", "*WristbandDJ", "the player earns a new wristband"},
    {"bucket_list", "BucketlistDJ", "bucket list challenges"},
    {"finale", "FinaleProgressDJ|DJHorizonFinal|DJAfterFinal|DJAwardsParty", "the road to the Horizon Finale and after it"},
};
constexpr std::size_t kDjGroupCount = sizeof kDjGroups / sizeof kDjGroups[0];

struct DjLine {
    std::size_t group;   // in kDjGroups
    uint32_t ms;
};

inline bool event_in(std::string_view event, std::string_view patterns) {
    std::string bare;
    for (char c : event)
        if (c < '0' || c > '9') bare += c;
    while (!patterns.empty()) {
        const auto bar = patterns.find('|');
        const std::string_view p = patterns.substr(0, bar);
        if (p.size() > 1 && p[0] == '*' ? event.size() >= p.size() - 1 && event.substr(event.size() - (p.size() - 1)) == p.substr(1)
                                         : bare == p)
            return true;
        patterns = bar == std::string_view::npos ? std::string_view{} : patterns.substr(bar + 1);
    }
    return false;
}

// Every GameEvent name in a radio list, once each, in the order first seen.
inline std::vector<std::string> game_events(std::string_view xml) {
    std::vector<std::string> out;
    for (auto p = xml.find("GameEvent=\""); p != std::string_view::npos; p = xml.find("GameEvent=\"", p + 1)) {
        const auto e = xml.find('"', p + 11);
        if (e == std::string_view::npos) break;
        std::string ev(xml.substr(p + 11, e - p - 11));
        if (std::find(out.begin(), out.end(), ev) == out.end()) out.push_back(std::move(ev));
    }
    return out;
}

// ---- a station -----------------------------------------------------------------------------------------------------

struct Station {
    std::string name;              // on the radio, UTF-8
    std::vector<Track> tracks;
    std::vector<uint32_t> idents;  // ms
    std::vector<DjLine> dj;
};

// The DJ playlist: each line once for every game event its folder answers.
inline std::string dj_entries(int st, const std::vector<DjLine>& dj, const std::vector<std::string>& events) {
    std::string o;
    for (std::size_t i = 0; i < dj.size(); ++i)
        for (const std::string& ev : events)
            if (event_in(ev, kDjGroups[dj[i].group].patterns))
                o += "        <Entry EventName=\"/Master/Radio/DJ\" SoundName=\"" + sound_name(st, 'D', i) + "\" SampleLength=\"" +
                     std::to_string(dj[i].ms) + "\" GameEvent=\"" + attr_text(ev) + "\"/>\r\n";
    return o;
}

// Station st (from 0) as a <RadioStation> numbered number; its DJ answers the game events in events.
inline std::string station_xml(const Station& s, int st, int number, const std::vector<std::string>& events) {
    std::string tr;
    for (std::size_t i = 0; i < s.tracks.size(); ++i) tr += track_entry(s.tracks[i], sound_name(st, 'T', i));
    std::string sil;
    for (std::size_t i = 0; i < s.idents.size(); ++i) sil += stinger_entry(sound_name(st, 'S', i), s.idents[i]);
    if (s.idents.empty()) sil = stinger_entry(kSilence, kSilenceMs);
    return "    <RadioStation Name=\"" + attr_text(s.name) + "\" Number=\"" + std::to_string(number) +
           "\" RecentlyPlayedListSize=\"-1\">\r\n"
           "      <Playlist Type=\"FreeroamTracks\">\r\n" + tr + "      </Playlist>\r\n"
           "      <Playlist Type=\"EventTracks\">\r\n" + tr + "      </Playlist>\r\n"
           "      <Playlist Type=\"Stingers\">\r\n" + sil + "      </Playlist>\r\n"
           "      <Playlist Type=\"ShortStingers\">\r\n" + sil + "      </Playlist>\r\n"
           "      <Playlist Type=\"DJ\">\r\n" + dj_entries(st, s.dj, events) + "      </Playlist>\r\n"
           "    </RadioStation>\r\n";
}

// Adds the stations after the game's own, numbered on from them, their DJs answering the game events the file's own
// stations use. False if the file isn't the game's radio list.
inline bool add_stations(std::string& xml, const std::vector<Station>& stations) {
    const auto end = xml.rfind("</RadioStations>");
    if (end == std::string::npos) return false;
    const auto events = game_events(xml);
    const int first   = next_number(xml);
    std::string add;
    for (std::size_t i = 0; i < stations.size(); ++i)
        add += station_xml(stations[i], static_cast<int>(i), first + static_cast<int>(i), events);
    xml.insert(xml.rfind('\n', end) + 1, add);
    return true;
}

// Gives a station its icon on the radio HUD: a trigger like the game's own, before the hidden "E3" one.
inline bool add_icon(std::string& xaml, std::string_view name, const std::string& icon) {
    const std::string_view anchor = "<DataTrigger Binding=\"{Binding StationName}\" Value=\"E3\">";
    const auto at = xaml.find(anchor);
    if (at == std::string::npos) return false;
    const auto line = xaml.rfind('\n', at) + 1;
    const std::string indent = xaml.substr(line, at - line);
    xaml.insert(at, "<DataTrigger Binding=\"{Binding StationName}\" Value=\"" + xaml_text(name) + "\">\r\n" + indent +
                        "    <Setter Property=\"ImageSource\" Value=\"" + icon + "\" />\r\n" + indent +
                        "</DataTrigger>\r\n" + indent);
    return true;
}

} // namespace station
