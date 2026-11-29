// Offline check of RadioManager.dll against a fake platform:
//   harness.exe <RadioManager.dll> <forza_durango_release_final.exe>
// Makes station folders next to the DLL (two in RadioManager, the old mod's DeepHouseRadio folder, and two the mod
// must leave out), runs fh2mod_init (must return 0, add three stations to 10 radio lists and the HUD, with icons), then
// plays the game's part: asks for the stations' sounds the way RadioStreamFmod::load does and reads their PCM the way
// FMOD would, comparing it with the WAVs.
#undef NDEBUG
#include <windows.h>

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "fh2mod.h"
#include "icon.hpp"
#include "loudness.hpp"
#include "unzip.hpp"

namespace {
std::map<std::string, std::string> g_files;
std::map<uintptr_t, void*> g_detours;   // call site -> detour
char* g_image = nullptr;

std::mutex g_log_mx;
std::vector<std::string> g_log;
void log(FH2Mod*, const char* s) {
    std::printf("  log: %s\n", s);
    std::lock_guard<std::mutex> lk(g_log_mx);
    g_log.push_back(s);
}
bool logged(const char* t) {
    std::lock_guard<std::mutex> lk(g_log_mx);
    for (const std::string& l : g_log)
        if (l.find(t) != std::string::npos) return true;
    return false;
}
FH2Mod* reg(const FH2ModInfo*) { return reinterpret_cast<FH2Mod*>(1); }
int set_file(FH2Mod*, const char* p, const void* d, size_t n) {
    g_files[p] = std::string(static_cast<const char*>(d), n);
    return 1;
}
void* wait_for_code(uint32_t) { return g_image; }
uint32_t fake_original(void*, const char*, void*) { return 77; }
FH2Hook* hook_call(FH2Mod*, const char*, void* site, void* detour, void** orig) {
    g_detours[reinterpret_cast<char*>(site) - g_image] = detour;
    *orig = reinterpret_cast<void*>(&fake_original);
    return reinterpret_cast<FH2Hook*>(site);
}
int enable_hooks(FH2Mod*, FH2Hook*) { return 1; }
std::map<std::string, FH2Setting> g_sliders;
int add_setting(FH2Mod*, const FH2Setting* s) {
    g_sliders[s->key] = *s;
    return 1;
}
bool fake_locked(void*, void*) { return true; }   // the game: every station locked
int g_pick_change = -1;                             // change_to_random_valid_station as the game's pick saw it
void fake_pick(char*, unsigned char* settings) { g_pick_change = settings[0xC0]; }
FH2Hook* hook_function(FH2Mod*, const char*, void* target, void* detour, void** orig) {
    g_detours[reinterpret_cast<char*>(target) - g_image] = detour;
    *orig = target == g_image + 0xA65DF0   ? reinterpret_cast<void*>(&fake_locked)
            : target == g_image + 0x66DFD0 ? reinterpret_cast<void*>(&fake_pick)
                                           : target;   // the rest: never called
    return reinterpret_cast<FH2Hook*>(target);
}

int16_t sample(uint32_t i) { return static_cast<int16_t>((i * 37) % 20000 - 10000); }

void write_wav(const std::string& path, uint32_t frames) {
    std::vector<int16_t> pcm(frames * 2);
    for (uint32_t i = 0; i < pcm.size(); ++i) pcm[i] = sample(i);
    const uint32_t data = static_cast<uint32_t>(pcm.size() * 2), rate = 44100, br = rate * 4;
    std::ofstream o(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
    o.write("RIFF", 4); u32(36 + data); o.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32(rate); u32(br); u16(4);
    u16(16); o.write("data", 4); u32(data);
    o.write(reinterpret_cast<const char*>(pcm.data()), data);
}

// The station's picture: a red-heavy colour ramp at the icon's size, as RGBA, and as the 24-bit BMP the mod reads
// (rows bottom up, blue first), so a red/blue swap or a flip shows as a different texture.
uint8_t ramp(int x, int y, int c) { return c == 0 ? 200 : c == 1 ? uint8_t(y * 255 / 96) : c == 2 ? uint8_t(x * 255 / 196) : 255; }
void write_bmp(const std::string& path) {
    const int w = 196, h = 96, row = (w * 3 + 3) & ~3;
    std::vector<uint8_t> px(row * h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &px[y * row + x * 3];
            for (int c = 0; c < 3; ++c) p[c] = ramp(x, h - 1 - y, 2 - c);
        }
    std::ofstream o(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
    o.write("BM", 2); u32(54 + px.size()); u32(0); u32(54);
    u32(40); u32(w); u32(h); u16(1); u16(24); u32(0); u32(px.size()); u32(2835); u32(2835); u32(0); u32(0);
    o.write(reinterpret_cast<const char*>(px.data()), px.size());
}

void mkdirs(const std::string& p) {
    for (std::size_t i = p.find('\\', 3); i != std::string::npos; i = p.find('\\', i + 1)) CreateDirectoryA(p.substr(0, i).c_str(), nullptr);
    CreateDirectoryA(p.c_str(), nullptr);
}

void cache_line(std::ofstream& c, const std::string& p, const char* lufs) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    assert(GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &a));
    c << lufs << '|' << ((uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow) << '|'
      << ((uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime) << '|' << p << "\r\n";
}
} // namespace

int main(int argc, char** argv) {
    assert(argc == 3);
    std::string dll = argv[1], dir = dll.substr(0, dll.find_last_of("\\/") + 1);
    const std::string rm = dir + "RadioManager\\", deep = rm + "Deep Test\\", dnb = rm + "Drum & Bass FM\\",
                      old = dir + "DeepHouseRadio\\";
    const uint32_t frames = 44100 * 12;
    // Deep Test: a track, an ident, a rain line, a picture.
    mkdirs(deep + "Music");
    mkdirs(deep + "DJ\\weather_rain");
    write_wav(deep + "Music\\Test Tone - Test Artist.wav", frames);   // no tags: "Title - Artist"
    write_wav(deep + "DJ\\Station ID.wav", 44100 * 3);
    write_wav(deep + "DJ\\weather_rain\\Rain.wav", 44100 * 2);
    write_bmp(deep + "logo.bmp");
    // Drum & Bass FM: a track; no DJ, no picture.
    mkdirs(dnb + "Music");
    write_wav(dnb + "Music\\Shake - Sub Focus.wav", 44100 * 20);
    // Left out: a folder with the name of one of the game's stations, and one with no music.
    mkdirs(rm + "Horizon Pulse\\Music");
    write_wav(rm + "Horizon Pulse\\Music\\Nope.wav", 44100 * 20);
    mkdirs(rm + "Empty");
    // The old mod's folder: Horizon Deep, with its built-in icon.
    mkdirs(old + "music");
    write_wav(old + "music\\Old Song - Old Artist.wav", 44100 * 15);

    // The loudness cache: Deep Test's track and ident already measured, at their targets (so they play as they are);
    // Rain isn't, so it's measured on its first play.
    {
        std::ofstream c(rm + "loudness.txt", std::ios::binary);
        cache_line(c, deep + "Music\\Test Tone - Test Artist.wav", "-14.00");
        cache_line(c, deep + "DJ\\Station ID.wav", "-11.00");
    }

    // The game image: the real exe's .text bytes where the mod checks them.
    std::ifstream in(argv[2], std::ios::binary);
    const std::string exe((std::istreambuf_iterator<char>(in)), {});
    g_image = static_cast<char*>(VirtualAlloc(nullptr, 0x3A18000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    std::memcpy(g_image + 0x1000, exe.data() + 0x600, 0x1DB3000);   // .text: raw 0x600 -> rva 0x1000

    FH2ModApi api{};
    api.size          = sizeof api;
    api.api_version   = 11;
    api.game_dir      = L"D:\\Games\\Forza Horizon 2\\Mount";
    api.register_mod  = &reg;
    api.log           = &log;
    api.set_file      = &set_file;
    api.wait_for_code = &wait_for_code;
    api.hook_call     = &hook_call;
    api.hook_function = &hook_function;
    api.add_setting   = &add_setting;
    api.enable_hooks  = &enable_hooks;

    HMODULE m = LoadLibraryA(dll.c_str());
    assert(m);
    auto init = reinterpret_cast<int (*)(const FH2ModApi*)>(GetProcAddress(m, "fh2mod_init"));
    assert(init && init(&api) == 0);

    // Three stations, in folder order, the old folder last; the two that don't qualify left out, with a reason.
    assert(logged("The folder \"Horizon Pulse\" has the name of one of the game's own stations"));
    assert(logged("there's no \"Empty\" station"));
    assert(logged("Found 3 stations"));
    const std::string& en = g_files["audio/RadioInfo_EN.xml"];
    assert(en.find("Name=\"Deep Test\" Number=\"8\"") != std::string::npos);
    assert(en.find("Name=\"Drum & Bass FM\" Number=\"9\"") != std::string::npos);
    assert(en.find("Name=\"Horizon Deep\" Number=\"10\"") != std::string::npos);
    assert(en.find("Nope") == std::string::npos);
    assert(en.find("SoundName=\"RM01T001\" SampleLength=\"12000\" DisplayName=\"Test Tone\" Artist=\"Test Artist\"") != std::string::npos);
    assert(en.find("SoundName=\"RM02T001\" SampleLength=\"20000\" DisplayName=\"Shake\" Artist=\"Sub Focus\"") != std::string::npos);
    assert(en.find("SoundName=\"RM03T001\" SampleLength=\"15000\" DisplayName=\"Old Song\" Artist=\"Old Artist\"") != std::string::npos);

    // Icons: Deep Test's picture made into a texture, Horizon Deep's built-in one, Drum & Bass FM borrows Xbox Music.
    // 10 radio lists + the HUD + 2 textures.
    assert(g_files.size() == 13);
    const std::string &t1 = g_files["ui/textures/Anthem/HUD/HUD_RadioIcon_RM1.swatchbin"],
                      &t3 = g_files["ui/textures/Anthem/HUD/HUD_RadioIcon_RM3.swatchbin"];
    assert(t1.size() == 32851 && t1.compare(0, 4, "burG") == 0 && t3.size() == 32851);
    const std::string here = __FILE__;   // tests\harness.cpp in the repo
    std::ifstream bi(here.substr(0, here.find_last_of("\\/") + 1) + "../src/icon/HUD_RadioIcon_Horizon_Deep.swatchbin",
                     std::ios::binary);
    assert(bi);
    assert(t3 == std::string((std::istreambuf_iterator<char>(bi)), {}));
    {   // RM1 is the picture as it is: red first, top row first (the scaler once handed back blue first)
        std::ifstream zi("D:\\Games\\Forza Horizon 2\\Mount\\media\\ui\\textures\\Anthem.zip", std::ios::binary);
        const auto tmpl = unzip::from(std::vector<char>(std::istreambuf_iterator<char>(zi), {}), "HUD/HUD_RadioIcon_Pulse.swatchbin");
        std::vector<uint8_t> rgba(196 * 96 * 4);
        for (int i = 0; i < 196 * 96 * 4; ++i) rgba[i] = ramp(i / 4 % 196, i / 4 / 196, i % 4);
        const auto want = icon::swatchbin(rgba.data(), std::vector<uint8_t>(tmpl.begin(), tmpl.end()));
        assert(t1 == std::string(want.begin(), want.end()));
    }
    assert(!g_files.count("ui/textures/Anthem/HUD/HUD_RadioIcon_RM2.swatchbin"));
    const std::string& hud = g_files["UI/Controls/HUDRadioControl.xaml"];
    assert(hud.find("Value=\"Deep Test\">") != std::string::npos && hud.find("HUD_RadioIcon_RM1.png") != std::string::npos);
    assert(hud.find("Value=\"Drum &amp; Bass FM\">") != std::string::npos);
    assert(hud.find("Value=\"Horizon Deep\">") != std::string::npos && hud.find("HUD_RadioIcon_RM3.png") != std::string::npos);
    // The station folders got their DJ folders and READMEs; the root its README and the ini.
    assert(GetFileAttributesA((dnb + "DJ\\weather_rain").c_str()) != INVALID_FILE_ATTRIBUTES);
    assert(GetFileAttributesA((rm + "README.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    assert(GetFileAttributesA((dir + "RadioManager.ini").c_str()) != INVALID_FILE_ATTRIBUTES);

    for (int i = 0; i < 100 && g_detours.size() < 4; ++i) Sleep(50);
    assert(g_detours.count(0x10189A0) && g_detours.count(0x10221F2) && g_detours.count(0xA65DF0) && g_detours.count(0x66DFD0));
    Sleep(200);   // "Ready"

    // FMOD's Sound::getUserData, replaced now that the code check is done: a "sound" here is a slot holding userdata.
    const unsigned char stub[] = {0x48, 0x8B, 0x01, 0x48, 0x89, 0x02, 0x31, 0xC0, 0xC3};   // *out = *sound; return 0
    std::memcpy(g_image + 0x199FBE0, stub, sizeof stub);

    using InfoFn = uint32_t (*)(void*, const char*, void*);
    using SubFn  = uint32_t (*)(void*, int, void**);
    using ReadFn = uint32_t (*)(void*, void*, uint32_t);
    using PosFn  = uint32_t (*)(void*, int, uint32_t, uint32_t);
    auto info_d = reinterpret_cast<InfoFn>(g_detours[0x10189A0]);
    auto sub_d  = reinterpret_cast<SubFn>(g_detours[0x10221F2]);

    alignas(16) char info[0xF0];
    assert(info_d(nullptr, "HZ2_R1_Chromeo_ComeAlive", info) == 77);   // the game's own sounds go to the game
    assert(info_d(nullptr, "RM01T001", info) == 0);
    auto u32at = [&](int o) { uint32_t v; std::memcpy(&v, info + o, 4); return v; };
    auto ptrat = [&](int o) { void* v; std::memcpy(&v, info + o, 8); return v; };
    assert(u32at(0x08) == (0x400 | 0x1 | 0x8));
    assert(u32at(0x10) == 0xD8 && u32at(0x14) == frames * 4 && u32at(0x1C) == 2 && u32at(0x20) == 44100);
    void* sound[1] = {ptrat(0x10 + 0x68)};
    auto rd  = reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38));
    auto pos = reinterpret_cast<PosFn>(ptrat(0x10 + 0x40));
    void* out = nullptr;
    assert(sub_d(sound, 0, &out) == 0 && out == sound);

    Sleep(1000);   // the decoder
    std::vector<int16_t> buf(4096 * 2);
    assert(rd(sound, buf.data(), 4096 * 4) == 0);
    for (uint32_t i = 0; i < buf.size(); ++i) assert(buf[i] == sample(i));
    assert(pos(sound, 0, 10000, 1) == 0);   // 10 s in, in ms
    assert(rd(sound, buf.data(), 4096 * 4) == 0);
    for (uint32_t i = 0; i < buf.size(); ++i) assert(buf[i] == sample(441000 * 2 + i));
    assert(pos(sound, 0, 11990, 1) == 0);   // past the end: the rest is silence
    assert(rd(sound, buf.data(), 4096 * 4) == 0);
    assert(buf[0] == sample(528759 * 2) && buf.back() == 0);

    // Another station's track: its own file (20 s), and the old folder's (15 s).
    assert(info_d(nullptr, "RM02T001", info) == 0 && u32at(0x14) == 44100 * 20 * 4);
    assert(info_d(nullptr, "RM03T001", info) == 0 && u32at(0x14) == 44100 * 15 * 4);
    assert(logged("Playing RM02T001 on Drum & Bass FM: \"Shake\""));
    // A name the stations don't have: a second of silence.
    assert(info_d(nullptr, "RM04T001", info) == 0 && u32at(0x14) == 44100 * 4);
    assert(info_d(nullptr, "RM02S001", info) == 0 && u32at(0x14) == 44100 * 4);

    // The lock check: an MSVC std::string (inline under 16 characters, size at +0x10, capacity at +0x18).
    auto locked = reinterpret_cast<bool (*)(void*, void*)>(g_detours[0xA65DF0]);
    auto msvc   = [](const char* t) {
        std::vector<char> s(32, 0);
        std::strcpy(s.data(), t);
        const uint64_t n = std::strlen(t), cap = 15;
        std::memcpy(s.data() + 0x10, &n, 8);
        std::memcpy(s.data() + 0x18, &cap, 8);
        return s;
    };
    auto s1 = msvc("Deep Test"), s2 = msvc("Drum & Bass FM"), s3 = msvc("Horizon Deep"), hp = msvc("Horizon Pulse");
    assert(!locked(nullptr, s1.data()) && !locked(nullptr, s2.data()) && !locked(nullptr, s3.data()));
    assert(locked(nullptr, hp.data()));

    // The pick before an event: on the mod's station the game isn't told to move the player to a valid one; on its own
    // stations, or when it wants a random station anyway, it is.
    auto pick = reinterpret_cast<void (*)(char*, unsigned char*)>(g_detours[0x66DFD0]);
    auto pick_sees = [&](const char* current, bool change, bool even_on_valid) {
        std::vector<char> module(0x100, 0);
        const auto name = msvc(current);
        std::memcpy(module.data() + 0x78, name.data(), 32);
        unsigned char settings[0xC8] = {};
        settings[0xC0] = change;
        settings[0xC1] = even_on_valid;
        g_pick_change = -1;
        pick(module.data(), settings);
        assert(settings[0xC0] == change);   // put back after the call
        return g_pick_change;
    };
    assert(pick_sees("Deep Test", true, false) == 0 && pick_sees("Drum & Bass FM", true, false) == 0);
    assert(pick_sees("Horizon Pulse", true, false) == 1 && pick_sees("Deep Test", true, true) == 1);
    assert(pick_sees("Deep Test", false, false) == 0 && pick_sees("", true, false) == 1);
    assert(logged("staying on \"Deep Test\""));

    // The DJ's clip, between tracks: in the list as a stinger, and played from the DJ folder.
    assert(en.find("SoundName=\"RM01S001\" SampleLength=\"3000\" StartNextTrack=\"2900\" End=\"3000\"") != std::string::npos);
    assert(info_d(nullptr, "RM01S001", info) == 0 && u32at(0x14) == 44100 * 3 * 4);
    void* clip[1] = {ptrat(0x10 + 0x68)};
    Sleep(500);
    assert(reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38))(clip, buf.data(), 4096 * 4) == 0);
    for (uint32_t i = 0; i < buf.size(); ++i) assert(buf[i] == sample(i));
    // Read to its end, as FMOD would for a clip the game lets finish (the watcher logs it; checked at the end).
    for (uint32_t done = 4096 * 4; done < 44100 * 3 * 4; done += 4096 * 4)
        reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38))(clip, buf.data(), 4096 * 4);

    // The DJ over the music: DJ\weather_rain answers the game's rain event, and plays from that folder.
    assert(en.find("SoundName=\"RM01D001\" SampleLength=\"2000\" GameEvent=\"DJWeatherRain\"") != std::string::npos);
    assert(en.find("SoundName=\"RM01D002\"") == std::string::npos && en.find("RM02D") == std::string::npos);
    assert(info_d(nullptr, "RM01D001", info) == 0 && u32at(0x14) == 44100 * 2 * 4);
    void* line[1] = {ptrat(0x10 + 0x68)};
    auto line_rd  = reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38));
    Sleep(500);
    // Rain wasn't in the cache: it was measured as it decoded, and plays at -11 LUFS through the limiter.
    std::vector<int16_t> rain(44100 * 2 * 2);
    for (uint32_t i = 0; i < rain.size(); ++i) rain[i] = sample(i);
    const double rain_lufs = loudness::integrated_lufs(rain.data(), rain.size() / 2, 2, 44100);
    auto expect = [&](float db_extra) {
        std::vector<int16_t> e(rain.begin(), rain.begin() + buf.size());
        loudness::Limiter lim;
        lim.run(e.data(), e.size(), std::pow(10.0f, static_cast<float>(-11 - rain_lufs + db_extra) / 20), 44100);
        return e;
    };
    assert(line_rd(line, buf.data(), 4096 * 4) == 0);
    auto want = expect(0);
    for (uint32_t i = 0; i < buf.size(); ++i) assert(std::abs(buf[i] - want[i]) <= 1);
    const std::string cache = [&] {
        std::ifstream c(rm + "loudness.txt", std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(c)), {});
    }();
    assert(cache.find("weather_rain\\Rain.wav") != std::string::npos);

    // The sliders: on the mod's page, and the DJ one moves the DJ live (6 dB down here, a fresh play of the line).
    assert(g_sliders.count("MusicLevel") && g_sliders.count("DJLevel"));
    const FH2Setting& djs = g_sliders["DJLevel"];
    assert(djs.kind == FH2_SETTING_SLIDER && djs.min == -12 && djs.max == 12 && djs.slider_value == 0 && djs.on_slide);
    djs.on_slide(djs.user, "DJLevel", -6);
    assert(info_d(nullptr, "RM01D001", info) == 0);
    void* again[1] = {ptrat(0x10 + 0x68)};
    assert(reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38))(again, buf.data(), 4096 * 4) == 0);
    want = expect(-6);
    for (uint32_t i = 0; i < buf.size(); ++i) assert(std::abs(buf[i] - want[i]) <= 1);
    djs.on_slide(djs.user, "DJLevel", 0);

    // A seek on a DJ clip goes where the game asks (1.5 s in), at the DJ level (under the limiter's ceiling here).
    auto setpos = reinterpret_cast<uint32_t (*)(void*, int, uint32_t, uint32_t)>(ptrat(0x10 + 0x40));
    assert(setpos(again, 0, 1500, 1) == 0);
    assert(reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38))(again, buf.data(), 4096 * 4) == 0);
    const float g = std::pow(10.0f, static_cast<float>(-11 - rain_lufs) / 20);
    for (uint32_t i = 0; i < 64; ++i) assert(std::abs(buf[i] - std::lrintf(sample(66150 * 2 + i) * g)) <= 2);

    assert(info_d(nullptr, "RM_SIL", info) == 0);
    void* sil[1] = {ptrat(0x10 + 0x68)};
    assert(reinterpret_cast<ReadFn>(ptrat(0x10 + 0x38))(sil, buf.data(), 4096 * 4) == 0 && buf[100] == 0);

    // The log: the ident read to its end; no "stopped" for Rain, only paused for a few seconds.
    Sleep(2500);
    assert(logged("The DJ's \"Station ID\" played to its end (3.0 s)."));
    assert(!logged("was stopped by the game"));
    std::printf("harness: all passed\n");
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);   // as Azimuth ends the game: no DLL detach
}
