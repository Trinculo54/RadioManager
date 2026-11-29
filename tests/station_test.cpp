// The stations' text and loudness: station_test.exe, or station_test.exe <game media folder> to also try it on the
// game's files, or station_test.exe --lufs <raw s16le file> <rate> <channels> to print a file's loudness (compare with
// ffmpeg's ebur128 on the same audio).
#undef NDEBUG   // the checks run in a Release build too
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include "loudness.hpp"
#include "station.hpp"
#include "unzip.hpp"

static std::string read(const std::string& p) {
    std::ifstream in{p, std::ios::binary};
    return {std::istreambuf_iterator<char>(in), {}};
}

static std::size_t count(const std::string& s, const std::string& t) {
    std::size_t n = 0;
    for (auto p = s.find(t); p != std::string::npos; p = s.find(t, p + 1)) ++n;
    return n;
}

int main(int argc, char** argv) {
    if (argc == 5 && !std::strcmp(argv[1], "--lufs")) {
        const std::string raw = read(argv[2]);
        const unsigned rate = std::atoi(argv[3]), ch = std::atoi(argv[4]);
        std::printf("%.1f LUFS\n", loudness::integrated_lufs(reinterpret_cast<const int16_t*>(raw.data()),
                                                             raw.size() / (2 * ch), ch, rate));
        return 0;
    }
    std::string a, t;
    station::split_name("I'm Always - MAKS FR", a, t);   // the default: "Title - Artist"
    assert(a == "MAKS FR" && t == "I'm Always");
    station::split_name("Kerri Chandler - Rain - Extended", a, t, true);   // NameOrder=ArtistTitle
    assert(a == "Kerri Chandler" && t == "Rain - Extended");
    station::split_name("untitled-mix", a, t);
    assert(a.empty() && t == "untitled-mix");

    // Sound names: RM, the station (2 digits), the kind, the item (3 digits); counted from 1 in the names.
    assert(station::sound_name(0, 'T', 0) == "RM01T001" && station::sound_name(11, 'D', 41) == "RM12D042");
    station::Key k;
    assert(station::parse_key("RM12D042", k) && k.station == 11 && k.kind == 'D' && k.item == 41);
    assert(station::parse_key("RM01S001", k) && k.station == 0 && k.kind == 'S' && k.item == 0);
    for (const char* bad : {station::kSilence, "RM00T001", "RM01T000", "RM01X001", "RM1T0001", "HZ2_R1_Chromeo", "RM01T00"})
        assert(!station::parse_key(bad, k));

    // Written as the game writes its own: & as it is (its reader decodes no entities), a quote can't end the attribute.
    assert(station::attr_text("Chase & Status \"Live\" <Edit>") == "Chase & Status 'Live' (Edit)");
    assert(station::attr_text(std::string("A\tB\x01")) == "AB");
    // In the HUD's XAML, & is &amp; (that reader decodes named entities), so the trigger matches the name.
    assert(station::xaml_text("Drum & Bass \"FM\"") == "Drum &amp; Bass 'FM'");
    assert(station::game_station("horizon pulse") && station::game_station("Bass Arena") && !station::game_station("Horizon Deep"));

    // Two stations after the game's seven: numbered 8 and 9, each with its own sound names.
    station::Station deep{"Horizon Deep", {{"Rain", "Kerri Chandler", 300000}, {"Q&A", "", 60000}}, {}, {}};
    station::Station dnb{"Drum & Bass FM", {{"Shake", "Sub Focus", 200000}}, {4000, 30000}, {{1, 9000}}};
    std::string xml = "<Radio>\r\n  <RadioStations>\r\n    <RadioStation Name=\"X\" Number=\"7\" "
                      "RecentlyPlayedListSize=\"-1\">\r\n      <Entry GameEvent=\"DJWeatherRain\"/>\r\n"
                      "    </RadioStation>\r\n  </RadioStations>\r\n</Radio>\r\n";
    assert(station::add_stations(xml, {deep, dnb}));
    assert(xml.find("Name=\"Horizon Deep\" Number=\"8\"") != std::string::npos);
    assert(xml.find("Name=\"Drum & Bass FM\" Number=\"9\"") != std::string::npos);
    assert(xml.find("Name=\"Horizon Deep\"") < xml.find("Name=\"Drum & Bass FM\""));
    assert(xml.find("SoundName=\"RM01T002\" SampleLength=\"60000\" DisplayName=\"Q&A\"") != std::string::npos);
    assert(xml.find("SoundName=\"RM02T001\" SampleLength=\"200000\" DisplayName=\"Shake\" Artist=\"Sub Focus\"") != std::string::npos);
    assert(xml.find("&amp;") == std::string::npos);
    assert(xml.find("StingerStart=\"298500\" DJStart=\"299500\" End=\"300000\"") != std::string::npos);
    // Horizon Deep has no idents (a second of silence); Drum & Bass FM has two, and a DJ line for the rain.
    assert(count(xml, "SoundName=\"RM_SIL\" SampleLength=\"1000\" StartNextTrack=\"900\" End=\"1000\"") == 2);   // Stingers + ShortStingers
    assert(xml.find("SoundName=\"RM02S001\" SampleLength=\"4000\" StartNextTrack=\"3900\" End=\"4000\"") != std::string::npos);
    assert(xml.find("SoundName=\"RM02S002\" SampleLength=\"30000\" StartNextTrack=\"29900\"") != std::string::npos);
    assert(xml.find("SoundName=\"RM02D001\" SampleLength=\"9000\" GameEvent=\"DJWeatherRain\"") != std::string::npos);
    assert(xml.find("RM01D") == std::string::npos);
    assert(xml.rfind("</RadioStation>\r\n  </RadioStations>") != std::string::npos);

    // The DJ over the music: folders answer game events, digits aside; '*' patterns match the end.
    assert(station::event_in("BarnFind10Available", "BarnFindAvailable") && !station::event_in("BarnFind10Seen", "BarnFindAvailable"));
    assert(station::event_in("PinkWristbandDJ", "*WristbandDJ") && !station::event_in("WristbandDJX", "*WristbandDJ"));
    assert(station::event_in("PreJetShowcaseDJ1", "PreShowcaseDJ|PreADTShowcaseDJ|PreJetShowcaseDJ"));
    assert(!station::event_in("DJShowcase1", "PreShowcaseDJ|PreADTShowcaseDJ|PreJetShowcaseDJ"));
    const std::string list = "<Entry GameEvent=\"DJWeatherRain\"/><Entry GameEvent=\"BarnFind1Seen\"/>"
                             "<Entry GameEvent=\"DJWeatherRain\"/><Entry GameEvent=\"BarnFind2Seen\"/>";
    const auto evs = station::game_events(list);
    assert(evs.size() == 3 && evs[0] == "DJWeatherRain" && evs[2] == "BarnFind2Seen");
    const std::size_t rain = 1, seen = 6;
    assert(std::string(station::kDjGroups[rain].folder) == "weather_rain" &&
           std::string(station::kDjGroups[seen].folder) == "barn_find_spotted");
    const std::string djl = station::dj_entries(2, {{rain, 9000}, {seen, 5000}}, evs);
    assert(djl.find("SoundName=\"RM03D001\" SampleLength=\"9000\" GameEvent=\"DJWeatherRain\"") != std::string::npos);
    assert(djl.find("SoundName=\"RM03D002\" SampleLength=\"5000\" GameEvent=\"BarnFind1Seen\"") != std::string::npos);
    assert(djl.find("SoundName=\"RM03D002\" SampleLength=\"5000\" GameEvent=\"BarnFind2Seen\"") != std::string::npos);
    assert(std::count(djl.begin(), djl.end(), '\n') == 3);

    // Icons: each station's own texture name, and a trigger per station with its name as the XAML writes it.
    assert(station::icon_path(0) == "/ForzaUI;component/Textures/Anthem/HUD/HUD_RadioIcon_RM1.png");
    assert(station::icon_file(11) == "ui/textures/Anthem/HUD/HUD_RadioIcon_RM12.swatchbin");
    std::string xaml = "  <DataTrigger Binding=\"{Binding StationName}\" Value=\"E3\">\r\n  </DataTrigger>\r\n";
    assert(station::add_icon(xaml, "Horizon Deep", station::icon_path(0)));
    assert(station::add_icon(xaml, "Drum & Bass FM", station::kFallbackIcon));
    assert(xaml.find("Value=\"Horizon Deep\">\r\n      <Setter Property=\"ImageSource\" Value=\"/ForzaUI;component/Textures/Anthem/HUD/HUD_RadioIcon_RM1.png\" />") != std::string::npos);
    assert(xaml.find("Value=\"Drum &amp; Bass FM\">") != std::string::npos && xaml.find("HUD_RadioIcon_Xbox_Music.png") != std::string::npos);
    assert(xaml.find("Value=\"Drum &amp; Bass FM\">") < xaml.find("Value=\"E3\">"));

    // Loudness: a 997 Hz sine of amplitude 0.1 (-20 dBFS) in both channels is -20 LUFS (BS.1770's calibration);
    // in one channel, -23; silence around it is gated out; silence alone is under the absolute gate.
    {
        auto sine = [](unsigned ch, unsigned rate, double secs, double amp, double silent_secs) {
            std::vector<int16_t> v;
            for (std::size_t i = 0; i < static_cast<std::size_t>(silent_secs * rate); ++i)
                for (unsigned c = 0; c < ch; ++c) v.push_back(0);
            for (std::size_t i = 0; i < static_cast<std::size_t>(secs * rate); ++i)
                for (unsigned c = 0; c < ch; ++c)
                    v.push_back(static_cast<int16_t>(std::lrint(amp * 32767 * std::sin(2 * 3.14159265358979 * 997 * i / rate))));
            return v;
        };
        const auto st = sine(2, 48000, 10, 0.1, 0), mono = sine(1, 44100, 10, 0.1, 0), gated = sine(2, 44100, 10, 0.1, 10);
        const double la = loudness::integrated_lufs(st.data(), st.size() / 2, 2, 48000);
        const double lb = loudness::integrated_lufs(mono.data(), mono.size(), 1, 44100);
        const double lc = loudness::integrated_lufs(gated.data(), gated.size() / 2, 2, 44100);
        std::printf("loudness: stereo %.2f, mono %.2f, with silence %.2f LUFS\n", la, lb, lc);
        assert(std::fabs(la + 20) < 0.1 && std::fabs(lb + 23.01) < 0.1 && std::fabs(lc + 20) < 0.1);
        std::vector<int16_t> quiet(44100 * 4, 0);
        assert(loudness::integrated_lufs(quiet.data(), quiet.size() / 2, 2, 44100) < -70);

        // The limiter keeps 12 dB of gain on a full-scale sine under -1 dBFS, and leaves quiet audio as it is.
        auto loud = sine(2, 44100, 2, 1.0, 0);
        loudness::Limiter lim;
        lim.run(loud.data(), loud.size(), 4.0f, 44100);
        for (int16_t s : loud) assert(std::abs(s) <= 0.89 * 32767 + 1);
        auto soft = sine(2, 44100, 1, 0.1, 0), orig = soft;
        loudness::Limiter lim2;
        lim2.run(soft.data(), soft.size(), 1.0f, 44100);
        assert(soft == orig);
    }

    std::string bad = "<nothing/>";
    assert(!station::add_stations(bad, {deep}));

    if (argc > 1) {   // the game's own files
        const std::string media = argv[1];
        for (const char* lang : {"BR", "DE", "EN", "ES", "FR", "IT", "JP", "MX", "PL", "RU"}) {
            std::string x = read(media + "/audio/RadioInfo_" + lang + ".xml");
            // Every DJ folder answers at least one of the game's own events in every language.
            const auto events = station::game_events(x);
            for (const station::DjGroup& g : station::kDjGroups) {
                std::size_t n = 0;
                for (const std::string& ev : events) n += station::event_in(ev, g.patterns);
                if (!n) std::printf("%s: no game event for DJ\\%s\n", lang, g.folder);
                assert(n);
            }
            assert(station::next_number(x) == 8 && station::add_stations(x, {deep, dnb}));
            assert(station::next_number(x) == 10);
        }
        const std::string ui = read(media + "/UI.zip");
        const auto f = unzip::from(std::vector<char>(ui.begin(), ui.end()), "Controls/HUDRadioControl.xaml");
        std::string hud(f.begin(), f.end());
        assert(hud.size() == 22313 && station::add_icon(hud, deep.name, station::icon_path(0)) &&
               station::add_icon(hud, dnb.name, station::icon_path(1)));
        assert(hud.find("HUD_RadioIcon_RM1.png") != std::string::npos && hud.find("HUD_RadioIcon_RM2.png") != std::string::npos);
        const auto at = hud.find("Value=\"Drum &amp; Bass FM\">");
        assert(at != std::string::npos && at < hud.find("Value=\"E3\">"));
        std::printf("game files: 10 radio lists and the radio HUD take two stations\n");
    }
    std::printf("station_test: all passed\n");
}
