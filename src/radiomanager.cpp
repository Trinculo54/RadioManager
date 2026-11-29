// Radio Manager: adds radio stations to the game, one for every folder in fh2-mods\RadioManager. A station folder has
// its music in Music, its DJ in DJ (idents between songs right there, lines over the music in DJ\<moment>) and its icon
// as any PNG; the folder's name is the station's name on the radio.
//
// How the game's radio works (forza_durango_release_final.exe of 24 Nov 2015):
// - The stations are media\audio\RadioInfo_<lang>.xml. The mod adds its own after the game's (station.hpp), at start-up.
// - Each station's audio is in FMOD Studio banks HZ2_MX_Radio_<nn>_Tracks.bank and so on. The loader (game+0x5AE880)
//   counts stations up from 1 and stops at the first one with no banks, so the new stations' missing banks do no harm.
// - To play a track, RadioStreamFmod::load (game+0x1018840) asks FMOD Studio for the sound by its SoundName
//   (Studio::System::getSoundInfo, called at game+0x10189A0), then creates it with what that returns
//   (System::createSound at game+0x1018A13). For the stations' names the mod answers that call itself, with a stream
//   whose PCM it hands FMOD from the player's file (OPENUSER and a read callback).
// - RadioStreamFmod::tryStart then asks the sound for its sub-sound (Sound::getSubSound, called at game+0x10221F2).
//   The mod's streams have none, so for those it hands back the stream itself.
// - Stations are unlocked by name as the player goes along: the unlocked names are a list the game keeps with the
//   player's progress (added at game+0xA6A650). The radio skips a station whose name isn't on it, asking
//   game+0xA65DF0 ("is this station locked?"). The mod answers "no" there for its own stations, so they're there from
//   the start and nothing about them goes into the save.

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shobjidl.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "fh2_version.h"
#include "fh2mod.h"
#include "icon.hpp"
#include "loudness.hpp"
#include "station.hpp"
#include "unzip.hpp"

namespace {

const FH2ModApi* g_api = nullptr;
FH2Mod* g_mod          = nullptr;
char* g_base           = nullptr;
std::wstring g_mods;   // the fh2-mods folder, where the DLL is (with a backslash at the end)
std::wstring g_root;   // fh2-mods\RadioManager (the same)
std::wstring g_ini;    // fh2-mods\RadioManager.ini

// ---- game code (RVAs from 0x140000000) -------------------------------------------------------------------------

constexpr uint32_t RVA_SOUNDINFO_CALL = 0x10189A0;   // game+0x10189A0: call Studio::System::getSoundInfo
constexpr uint32_t RVA_SUBSOUND_CALL  = 0x10221F2;   // game+0x10221F2: call FMOD::Sound::getSubSound
constexpr uint32_t RVA_GETUSERDATA    = 0x199FBE0;   // game+0x199FBE0: FMOD::Sound::getUserData (exported)
constexpr uint32_t RVA_STATION_LOCKED = 0xA65DF0;    // game+0xA65DF0: bool locked(progress, std::string name by value)

struct Code {
    uint32_t rva;
    const char* what;
    unsigned char bytes[16];
    int n;
    int skip;   // the call's rel32 (bytes skip..skip+3) isn't checked: another mod's hook changes it
};
const Code kCode[] = {
    {0x1018998, "the radio's sound lookup", {0x4C, 0x8D, 0x45, 0x80, 0x48, 0x8B, 0x4F, 0x18, 0xE8, 0, 0, 0, 0, 0x85, 0xC0, 0x0F}, 16, 9},
    {0x10221E8, "the radio's sub-sound call", {0x57, 0x18, 0x48, 0x8B, 0x4F, 0x08, 0x4C, 0x8D, 0x47, 0x10, 0xE8, 0, 0, 0, 0, 0x8B}, 16, 11},
    {RVA_GETUSERDATA, "FMOD's Sound::getUserData", {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x48}, 12, 99},
    {RVA_STATION_LOCKED, "the station lock check", {0x48, 0x89, 0x54, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0xC7, 0x44, 0x24, 0x20, 0xFE}, 16, 99},
};

// ---- FMOD 1.x as compiled into the game ------------------------------------------------------------------------

constexpr uint32_t FMOD_OK = 0, FMOD_ERR_INVALID_PARAM = 31;
constexpr uint32_t MODE_LOOP_OFF = 0x1, MODE_2D = 0x8, MODE_OPENUSER = 0x400;
constexpr uint32_t TIMEUNIT_MS = 1, TIMEUNIT_PCM = 2, TIMEUNIT_PCMBYTES = 4;
constexpr int FORMAT_PCM16 = 2;

// FMOD_STUDIO_SOUND_INFO: name_or_data, mode, FMOD_CREATESOUNDEXINFO (cbsize 0xD8, the size the game passes), then
// subsoundindex. RadioStreamFmod::load keeps it at rbp-0x80 and reads subsoundindex at rbp+0x68.
constexpr std::size_t SI_MODE = 0x08, SI_EXINFO = 0x10, SI_SUBSOUND = 0xE8, SI_SIZE = 0xEC;
constexpr std::size_t EX_LENGTH = 0x04, EX_CHANNELS = 0x0C, EX_RATE = 0x10, EX_FORMAT = 0x14, EX_PCMREAD = 0x38,
                      EX_SETPOS = 0x40, EX_USERDATA = 0x68, EX_SIZE = 0xD8;

using SoundInfoFn   = uint32_t (*)(void* studio, const char* key, void* info);
using SubSoundFn    = uint32_t (*)(void* sound, int index, void** out);
using GetUserDataFn = uint32_t (*)(void* sound, void** out);
SoundInfoFn o_sound_info     = nullptr;
SubSoundFn o_sub_sound       = nullptr;
GetUserDataFn g_get_userdata = nullptr;

void logf(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_api->log(g_mod, line);
}

std::string utf8(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), static_cast<int>(s.size()), nullptr, nullptr);
    if (!s.empty()) s.pop_back();
    return s;
}
std::wstring utf16(std::string_view ascii) { return {ascii.begin(), ascii.end()}; }   // the mod's own ASCII names only

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string n_of(std::size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

std::string read_file(const std::wstring& path) {
    std::ifstream in{std::filesystem::path(path), std::ios::binary};
    return {std::istreambuf_iterator<char>(in), {}};
}

// ---- the stations and their files ------------------------------------------------------------------------------

struct File {
    std::wstring path;
    uint32_t rate = 0, channels = 0;
    station::Track track;
    char kind        = 'T';   // T a track, S an ident between tracks, D a DJ line over the music
    int station      = 0;     // in g_stations
    std::size_t group = 0;    // a DJ line's moment, in station::kDjGroups
    uint64_t size = 0, mtime = 0;   // for the loudness cache
};

struct Station {
    std::string name;                      // on the radio (the folder's name), UTF-8
    std::wstring dir;                      // with a backslash at the end
    std::wstring music, dj;                // its Music and DJ folders (the old mod's music and dj)
    std::vector<int> tracks, idents, lines;   // into g_files
    std::vector<uint8_t> icon;             // its icon as a game texture, or empty
    bool legacy = false;                   // the old fh2-mods\DeepHouseRadio folder
};

// Set before the hooks go in, then only read.
std::vector<File> g_files;
std::vector<Station> g_stations;
bool g_artist_first = false;   // file names without tags: "Artist - Title" (NameOrder=ArtistTitle in the ini)

const std::vector<int>& files_of(const Station& s, char kind) {
    return kind == 'T' ? s.tracks : kind == 'S' ? s.idents : s.lines;
}

// ---- levels ----------------------------------------------------------------------------------------------------
// Every file is played at the same loudness, whatever its master: music at kMusicLufs, the DJ (idents and lines) 3 LU
// louder, so the voice sits over the music as the game's own DJs do. The Mods page's two sliders move each, live, for
// every station. A file's loudness is measured once, as it's first decoded, and kept in RadioManager\loudness.txt.
constexpr float kMusicLufs = -14, kDjLufs = -11;
std::unique_ptr<std::atomic<float>[]> g_lufs;   // per file in g_files; NaN until measured
std::atomic<float> g_music_db{0}, g_dj_db{0};    // the sliders

// The gain for a file in dB. Until a file is measured (its first play, for well under a second) it plays as a typical
// one: a club master at -9 LUFS, a voice clip at -20.
// shortcut: the level can step by a dB or two when the measurement lands; measure every file at start-up if that's heard.
float gain_db(std::size_t f) {
    const bool music = g_files[f].kind == 'T';
    float l          = g_lufs[f].load(std::memory_order_relaxed);
    if (std::isnan(l)) l = music ? -9.0f : -20.0f;
    if (l < -60) return 0;   // (near) silence: nothing to level
    const float g    = (music ? kMusicLufs : kDjLufs) - l + (music ? g_music_db : g_dj_db).load(std::memory_order_relaxed);
    return std::clamp(g, -30.0f, 24.0f);
}

// The cache's lines: "<LUFS>|<size>|<mtime>|<path>". A file whose size or time changed is measured again. The old
// mod's cache is read too, so its files aren't measured twice.
void load_loudness() {
    g_lufs = std::make_unique<std::atomic<float>[]>(g_files.size());
    for (std::size_t i = 0; i < g_files.size(); ++i) g_lufs[i].store(NAN);
    for (const std::wstring& cache : {g_mods + L"DeepHouseRadio\\loudness.txt", g_root + L"loudness.txt"}) {
        std::ifstream in{std::filesystem::path(cache), std::ios::binary};
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            float lufs;
            unsigned long long size, mtime;
            int at = 0;
            if (std::sscanf(line.c_str(), "%f|%llu|%llu|%n", &lufs, &size, &mtime, &at) != 3 || !at) continue;
            const std::string path = line.substr(at);
            for (std::size_t i = 0; i < g_files.size(); ++i)
                if (g_files[i].size == size && g_files[i].mtime == mtime && utf8(g_files[i].path) == path) g_lufs[i].store(lufs);
        }
    }
}

void save_loudness(std::size_t f, float lufs) {   // the decoder thread only
    std::ofstream o{std::filesystem::path(g_root + L"loudness.txt"), std::ios::binary | std::ios::app};
    char b[96];
    std::snprintf(b, sizeof b, "%.2f|%llu|%llu|", lufs, static_cast<unsigned long long>(g_files[f].size),
                  static_cast<unsigned long long>(g_files[f].mtime));
    o << b << utf8(g_files[f].path) << "\r\n";
}

// ---- reading the player's files --------------------------------------------------------------------------------

// A reader that hands out 16-bit PCM at the file's own rate and channels. Needs COM and MFStartup on this thread.
IMFSourceReader* open_pcm(const std::wstring& path, uint32_t& rate, uint32_t& channels) {
    IMFSourceReader* r = nullptr;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &r))) return nullptr;
    IMFMediaType* want = nullptr;
    IMFMediaType* got  = nullptr;
    bool ok = SUCCEEDED(MFCreateMediaType(&want)) && SUCCEEDED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) &&
              SUCCEEDED(want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) &&
              SUCCEEDED(want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) &&
              SUCCEEDED(r->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE)) &&
              SUCCEEDED(r->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE)) &&
              SUCCEEDED(r->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want)) &&
              SUCCEEDED(r->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got));
    if (ok) {
        rate     = MFGetAttributeUINT32(got, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
        channels = MFGetAttributeUINT32(got, MF_MT_AUDIO_NUM_CHANNELS, 0);
        ok       = rate && channels && MFGetAttributeUINT32(got, MF_MT_AUDIO_BITS_PER_SAMPLE, 0) == 16;
    }
    if (want) want->Release();
    if (got) got->Release();
    if (!ok) {
        r->Release();
        return nullptr;
    }
    return r;
}

// A tag of the file (title or artist), or "".
std::string tag(IPropertyStore* store, const PROPERTYKEY& key) {
    PROPVARIANT v;
    PropVariantInit(&v);
    std::string s;
    PWSTR w = nullptr;
    if (store && SUCCEEDED(store->GetValue(key, &v)) && SUCCEEDED(PropVariantToStringAlloc(v, &w)) && w) {
        s = utf8(w);
        CoTaskMemFree(w);
    }
    PropVariantClear(&v);
    return s;
}

// The names of a folder's entries, sorted; folders (with dirs) or files with one of the extensions.
std::vector<std::wstring> list(const std::wstring& dir, bool dirs, std::initializer_list<const wchar_t*> exts = {}) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        const bool is_dir = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        if (is_dir != dirs || fd.cFileName[0] == L'.') continue;
        if (dirs) {
            names.push_back(fd.cFileName);
            continue;
        }
        const wchar_t* dot = wcsrchr(fd.cFileName, L'.');
        if (!dot) continue;
        for (const wchar_t* ext : exts)
            if (!_wcsicmp(dot, ext)) names.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    return names;
}

// Every file Windows can decode in a folder, with its length, as files of that kind: tracks (10 s or longer) or the
// DJ's clips (half a second to a minute). Returns them; the caller numbers them in.
std::vector<File> scan_folder(const std::wstring& dir, char kind, std::size_t group = 0) {
    std::vector<File> out;
    for (const std::wstring& n : list(dir, false, {L".mp3", L".m4a", L".aac", L".wma", L".wav", L".flac"})) {
        File f;
        f.path  = dir + n;
        f.kind  = kind;
        f.group = group;
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW(f.path.c_str(), GetFileExInfoStandard, &a)) {
            f.size  = (uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
            f.mtime = (uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
        }
        IMFSourceReader* r = open_pcm(f.path, f.rate, f.channels);
        PROPVARIANT v;
        PropVariantInit(&v);
        if (!r || FAILED(r->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v))) {
            logf("Couldn't read %s, so it's left out (Windows can't decode it).", utf8(f.path).c_str());
            if (r) r->Release();
            continue;
        }
        f.track.ms = static_cast<uint32_t>(v.uhVal.QuadPart / 10000);
        PropVariantClear(&v);
        r->Release();
        if (kind == 'T' && f.track.ms < 10000) {
            logf("%s is shorter than 10 seconds, so it's left out.", utf8(f.path).c_str());
            continue;
        }
        if (kind != 'T' && (f.track.ms < 500 || f.track.ms > 60000)) {
            logf("The DJ clip %s isn't between half a second and a minute long, so it's left out.", utf8(f.path).c_str());
            continue;
        }
        const std::wstring stem = n.substr(0, n.rfind(L'.'));
        if (kind != 'T') f.track.title = utf8(stem);
        else {
            // The file's own tags first, then its name.
            IPropertyStore* store = nullptr;
            SHGetPropertyStoreFromParsingName(f.path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store));
            f.track.title  = tag(store, PKEY_Title);
            f.track.artist = tag(store, PKEY_Music_Artist);
            if (store) store->Release();
            if (f.track.title.empty()) station::split_name(utf8(stem), f.track.artist, f.track.title, g_artist_first);
        }
        out.push_back(std::move(f));
        if (out.size() == station::kMaxItems) break;   // the sound names have three digits
    }
    return out;
}

// A PNG (or any picture Windows reads) fitted into the radio icon's 196 x 96, centred, its shape kept, the rest
// see-through: 196 x 96 x 4 bytes of straight-alpha RGBA, or empty. Needs COM on this thread.
std::vector<uint8_t> load_picture(const std::wstring& path) {
    constexpr UINT W = 196, H = 96;
    std::vector<uint8_t> out;
    IWICImagingFactory* wic       = nullptr;
    IWICBitmapDecoder* dec        = nullptr;
    IWICBitmapFrameDecode* frame  = nullptr;
    IWICFormatConverter* conv     = nullptr;
    IWICBitmapScaler* scaler      = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h) {
        const double k = std::min(double(W) / w, double(H) / h);
        const UINT sw = std::max(1u, std::min(W, UINT(w * k + 0.5))), sh = std::max(1u, std::min(H, UINT(h * k + 0.5)));
        std::vector<uint8_t> px(std::size_t(sw) * sh * 4);
        // Scale first, convert last: the scaler can hand back its own pixel order (BGRA, swapping red and blue).
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame, sw, sh, k < 1 ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeCubic)) &&
            SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(scaler, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->CopyPixels(nullptr, sw * 4, static_cast<UINT>(px.size()), px.data()))) {
            out.assign(std::size_t(W) * H * 4, 0);
            const UINT x0 = (W - sw) / 2, y0 = (H - sh) / 2;
            for (UINT y = 0; y < sh; ++y) std::memcpy(&out[((y0 + y) * W + x0) * 4], &px[y * sw * 4], sw * 4);
        }
    }
    for (IUnknown* u : std::initializer_list<IUnknown*>{scaler, conv, frame, dec, wic})
        if (u) u->Release();
    return out;
}

// The stations' folders: every folder in RadioManager, and the old mod's DeepHouseRadio folder as Horizon Deep (unless
// a folder of that name is there too). Each gets its Music and DJ folders and the DJ's README if they're missing.
std::vector<Station> find_stations() {
    std::vector<Station> found;
    for (const std::wstring& n : list(g_root, true)) {
        Station s;
        s.name  = utf8(n);
        s.dir   = g_root + n + L"\\";
        s.music = s.dir + L"Music\\";
        s.dj    = s.dir + L"DJ\\";
        found.push_back(std::move(s));
    }
    const std::wstring old = g_mods + L"DeepHouseRadio\\";
    const bool taken = std::any_of(found.begin(), found.end(), [](const Station& s) { return station::same_name(s.name, "Horizon Deep"); });
    if (exists(old + L"music") && !taken) {
        Station s;
        s.name   = "Horizon Deep";
        s.dir    = old;
        s.music  = old + L"music\\";
        s.dj     = old + L"dj\\";
        s.legacy = true;
        found.push_back(std::move(s));
    }
    for (const Station& s : found) {
        CreateDirectoryW(s.music.c_str(), nullptr);
        CreateDirectoryW(s.dj.c_str(), nullptr);
        for (const station::DjGroup& g : station::kDjGroups) CreateDirectoryW((s.dj + utf16(g.folder)).c_str(), nullptr);
        const std::wstring readme = s.dj + L"README.txt";
        if (exists(readme)) continue;
        std::string t = "The station's DJ: your own recordings (MP3, M4A, FLAC, WMA or WAV, half a second to a minute "
                        "each). Changes apply the next time the game starts.\r\n\r\n"
                        "Clips right here, in this folder: the station's idents. The game plays one between songs, and "
                        "the next song starts as it ends.\r\n\r\n"
                        "Clips in the folders below: the DJ talking over the music, as the game's own DJs do, when that "
                        "moment comes up in the game. The game picks one of the folder's clips each time.\r\n\r\n";
        for (const station::DjGroup& g : station::kDjGroups) t += std::string("  ") + g.folder + ": " + g.what + "\r\n";
        std::ofstream o{std::filesystem::path(readme), std::ios::binary};
        o.write(t.data(), t.size());
    }
    return found;
}

// The game's own radio icon, whose header and size every icon texture of the mod's takes.
std::vector<uint8_t> icon_template() {
    const std::string zip = read_file(std::wstring(g_api->game_dir) + L"\\media\\ui\\textures\\Anthem.zip");
    const auto t          = unzip::from(std::vector<char>(zip.begin(), zip.end()), "HUD/HUD_RadioIcon_Pulse.swatchbin");
    return {t.begin(), t.end()};
}

// Horizon Deep's own icon, built into the DLL (resource 1): the old mod's station keeps it when its folder has no PNG.
std::vector<uint8_t> builtin_icon() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&builtin_icon), &self);
    HRSRC res    = FindResourceW(self, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(10));   // RT_RCDATA
    HGLOBAL data = res ? LoadResource(self, res) : nullptr;
    if (!data) return {};
    const auto* p = static_cast<const uint8_t*>(LockResource(data));
    return {p, p + SizeofResource(self, res)};
}

// Every station's files and icon, on a thread of its own (Media Foundation and WIC need COM, and the game's thread
// keeps its own COM state). A station with no music is left out.
DWORD WINAPI scan(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    std::vector<uint8_t> tmpl;
    for (Station& s : find_stations()) {
        if (station::game_station(s.name)) {
            logf("The folder \"%s\" has the name of one of the game's own stations, so it's left out: rename it.",
                 s.name.c_str());
            continue;
        }
        if (static_cast<int>(g_stations.size()) == station::kMaxStations) {
            logf("There are more than %d station folders; \"%s\" and the rest are left out.", station::kMaxStations,
                 s.name.c_str());
            break;
        }
        std::vector<File> files = scan_folder(s.music, 'T');
        if (files.empty()) {
            logf("No music in %s, so there's no \"%s\" station. Put MP3, M4A, FLAC, WMA or WAV files there.",
                 utf8(s.music).c_str(), s.name.c_str());
            continue;
        }
        for (File& f : scan_folder(s.dj, 'S')) files.push_back(std::move(f));
        for (std::size_t g = 0; g < station::kDjGroupCount; ++g)
            for (File& f : scan_folder(s.dj + utf16(station::kDjGroups[g].folder) + L"\\", 'D', g)) files.push_back(std::move(f));

        const int st = static_cast<int>(g_stations.size());
        for (File& f : files) {
            f.station = st;
            const int i = static_cast<int>(g_files.size());
            (f.kind == 'T' ? s.tracks : f.kind == 'S' ? s.idents : s.lines).push_back(i);
            g_files.push_back(std::move(f));
        }
        if (s.lines.size() > station::kMaxItems) {   // the sound names have three digits
            logf("\"%s\" has more than %d DJ lines; the rest are left out.", s.name.c_str(), station::kMaxItems);
            s.lines.resize(station::kMaxItems);
        }

        // Its icon: the folder's first picture, made into a game texture; the old folder keeps Horizon Deep's.
        const auto pics = list(s.dir, false, {L".png", L".jpg", L".jpeg", L".bmp"});
        if (!pics.empty()) {
            const auto rgba = load_picture(s.dir + pics[0]);
            if (tmpl.empty()) tmpl = icon_template();
            if (rgba.empty()) logf("Couldn't read the picture %s, so \"%s\" borrows the game's Xbox Music icon.",
                                   utf8(s.dir + pics[0]).c_str(), s.name.c_str());
            else if (tmpl.empty()) logf("The game's radio icons couldn't be read, so \"%s\" borrows the Xbox Music icon.",
                                        s.name.c_str());
            else if ((s.icon = icon::swatchbin(rgba.data(), tmpl)).empty())
                logf("The game's radio icon isn't as expected, so \"%s\" borrows the Xbox Music icon.", s.name.c_str());
        } else if (s.legacy) {
            s.icon = builtin_icon();
        }
        g_stations.push_back(std::move(s));
    }
    load_loudness();
    MFShutdown();
    CoUninitialize();
    return 0;
}

// ---- decoding, on the mod's own thread -------------------------------------------------------------------------

// A file decoded into memory, filled in from the start while it plays.
struct Pcm {
    int track;   // in g_files
    std::vector<char> data;            // sized for the whole file up front
    std::atomic<std::size_t> ready{0};
};

std::mutex g_cache_mx;
std::deque<std::shared_ptr<Pcm>> g_cache;   // newest first; kept: kCacheTracks, so a track and the next one
std::deque<std::shared_ptr<Pcm>> g_queue;   // waiting for the decoder
std::condition_variable g_queue_cv;
constexpr std::size_t kCacheTracks = 3;

std::shared_ptr<Pcm> pcm_for(int track) {
    std::lock_guard<std::mutex> lk(g_cache_mx);
    for (auto it = g_cache.begin(); it != g_cache.end(); ++it)
        if ((*it)->track == track) {
            auto p = *it;
            g_cache.erase(it);
            g_cache.push_front(p);
            return p;
        }
    const File& f = g_files[track];
    auto p        = std::make_shared<Pcm>();
    p->track      = track;
    p->data.resize(static_cast<std::size_t>(uint64_t(f.track.ms) * f.rate / 1000) * f.channels * 2);
    g_cache.push_front(p);
    if (g_cache.size() > kCacheTracks) g_cache.pop_back();   // a stream still reading it keeps it until it lets go
    g_queue.push_back(p);
    g_queue_cv.notify_one();
    return p;
}

DWORD WINAPI decoder(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    for (;;) {
        std::shared_ptr<Pcm> p;
        {
            std::unique_lock<std::mutex> lk(g_cache_mx);
            g_queue_cv.wait(lk, [] { return !g_queue.empty(); });
            p = g_queue.front();
            g_queue.pop_front();
        }
        const File& f = g_files[p->track];
        const DWORD t0 = GetTickCount();
        uint32_t rate = 0, ch = 0;
        IMFSourceReader* r = open_pcm(f.path, rate, ch);
        std::size_t at     = 0;
        bool dropped       = false;
        while (r && rate == f.rate && ch == f.channels && at < p->data.size()) {
            DWORD flags        = 0;
            IMFSample* s       = nullptr;
            if (FAILED(r->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &s)) ||
                (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                if (s) s->Release();
                break;
            }
            if (!s) continue;
            IMFMediaBuffer* b = nullptr;
            BYTE* bytes       = nullptr;
            DWORD n           = 0;
            if (SUCCEEDED(s->ConvertToContiguousBuffer(&b)) && SUCCEEDED(b->Lock(&bytes, nullptr, &n))) {
                n = static_cast<DWORD>(std::min<std::size_t>(n, p->data.size() - at));
                std::memcpy(p->data.data() + at, bytes, n);
                at += n;
                p->ready.store(at, std::memory_order_release);
                b->Unlock();
            }
            if (b) b->Release();
            s->Release();
            if (p.use_count() == 1) {   // dropped from the cache and nothing plays it
                dropped = true;
                break;
            }
        }
        if (r) r->Release();
        p->ready.store(p->data.size(), std::memory_order_release);   // the rest (if any) stays silent
        const DWORD t1 = GetTickCount();
        if (!dropped && at && std::isnan(g_lufs[p->track].load())) {   // its first play: measure it, once
            const float l = static_cast<float>(loudness::integrated_lufs(reinterpret_cast<const int16_t*>(p->data.data()),
                                                                         at / (2 * f.channels), f.channels, f.rate));
            g_lufs[p->track].store(l);
            save_loudness(p->track, l);
            logf("Decoded \"%s\": %.1f MB in %lu ms; measured at %.1f LUFS in %lu ms, so it plays %+.1f dB.",
                 f.track.title.c_str(), at / 1048576.0, t1 - t0, l, GetTickCount() - t1, gain_db(p->track));
        } else {
            if (!dropped && !at) g_lufs[p->track].store(-99);   // nothing decoded: plays silent, not held
            logf("Decoded \"%s\": %.1f MB in %lu ms; it plays %+.1f dB.", f.track.title.c_str(), at / 1048576.0, t1 - t0,
                 gain_db(p->track));
        }
    }
}

// ---- the streams the game plays --------------------------------------------------------------------------------

// One per sound the game made from a station. They live in a fixed ring, so a pointer can be told for the mod's
// own at a glance, and the game's FMOD never reads a freed one.
// shortcut: slot 1024 reuses slot 0; a sound kept alive across 1024 newer ones would read the wrong track.
struct Stream {
    std::weak_ptr<Pcm> pcm;   // empty: silence
    uint32_t frame_bytes = 4;
    std::atomic<uint64_t> pos{0};
    loudness::Limiter limiter;   // read by FMOD's thread only, after d_sound_info set it up
    // For the log: whether the game let a DJ clip play to its end (watch_clips).
    int file = -1;
    uint64_t length = 0;
    std::atomic<DWORD> last_read{0};
    std::atomic<bool> watched{false};
};
Stream g_streams[1024];
std::atomic<uint32_t> g_next_stream{0};

Stream* ours(void* p) {
    auto* s = static_cast<Stream*>(p);
    return s >= g_streams && s < g_streams + std::size(g_streams) ? s : nullptr;
}

uint32_t pcm_read(void* sound, void* out, uint32_t len) {
    void* ud = nullptr;
    g_get_userdata(sound, &ud);
    Stream* s           = ours(ud);
    std::shared_ptr<Pcm> p = s ? s->pcm.lock() : nullptr;
    uint32_t got        = 0;
    const float db      = p ? gain_db(p->track) : 0.0f;
    if (p) {
        const uint64_t at    = s->pos.load(std::memory_order_relaxed);
        const std::size_t rd = p->ready.load(std::memory_order_acquire);
        if (at < rd) {
            got = static_cast<uint32_t>(std::min<uint64_t>(len, rd - at)) & ~1u;
            std::memcpy(out, p->data.data() + at, got);
            s->limiter.run(static_cast<int16_t*>(out), got / 2, std::pow(10.0f, db / 20), g_files[p->track].rate);
        }
    }
    std::memset(static_cast<char*>(out) + got, 0, len - got);
    if (s) {
        s->pos.fetch_add(len, std::memory_order_relaxed);   // late decoding plays as silence, not as a delay
        s->last_read.store(GetTickCount(), std::memory_order_relaxed);
    }
    return FMOD_OK;
}

uint32_t pcm_setpos(void* sound, int, uint32_t position, uint32_t unit) {
    void* ud = nullptr;
    g_get_userdata(sound, &ud);
    Stream* s = ours(ud);
    if (!s) return FMOD_OK;
    uint64_t bytes = position;
    const File* f  = nullptr;
    if (auto p = s->pcm.lock()) f = &g_files[p->track];
    if (unit == TIMEUNIT_PCM) bytes = uint64_t(position) * s->frame_bytes;
    else if (unit == TIMEUNIT_MS) bytes = f ? uint64_t(position) * f->rate / 1000 * s->frame_bytes : 0;
    else if (unit != TIMEUNIT_PCMBYTES) return FMOD_ERR_INVALID_PARAM;
    s->pos.store(bytes, std::memory_order_relaxed);
    return FMOD_OK;
}

std::atomic<int> g_keys_logged{0};

// The file a sound name stands for, or -1 (the silence, or a name the stations don't have).
int file_of(const char* key) {
    station::Key k;
    if (!station::parse_key(key, k) || k.station >= static_cast<int>(g_stations.size())) return -1;
    const auto& v = files_of(g_stations[k.station], k.kind);
    return k.item < static_cast<int>(v.size()) ? v[k.item] : -1;
}

// Studio::System::getSoundInfo(key, info), as RadioStreamFmod::load calls it.
uint32_t d_sound_info(void* studio, const char* key, void* info) {
    if (!key || std::strncmp(key, station::kPrefix.data(), station::kPrefix.size()) != 0)
        return o_sound_info(studio, key, info);

    const int t          = file_of(key);
    const bool track     = t >= 0;
    const uint32_t rate  = track ? g_files[t].rate : 44100;
    const uint32_t chans = track ? g_files[t].channels : 2;
    Stream& s            = g_streams[g_next_stream.fetch_add(1) % std::size(g_streams)];
    s.frame_bytes        = chans * 2;
    s.pos.store(0);
    s.limiter = {};
    s.pcm.reset();
    uint64_t length = uint64_t(station::kSilenceMs) * rate / 1000 * s.frame_bytes;
    if (track) {
        auto p = pcm_for(t);
        length = p->data.size();
        s.pcm  = p;
    }
    s.file   = t;
    s.length = length;
    s.last_read.store(GetTickCount());
    s.watched.store(track && g_files[t].kind != 'T');   // the DJ's clips

    auto* b = static_cast<char*>(info);
    std::memset(b, 0, SI_SIZE);
    auto put32 = [&](std::size_t o, uint32_t v) { std::memcpy(b + o, &v, 4); };
    auto putp  = [&](std::size_t o, const void* v) { std::memcpy(b + o, &v, 8); };
    put32(SI_MODE, MODE_OPENUSER | MODE_LOOP_OFF | MODE_2D);   // the game adds CREATESTREAM and NONBLOCKING
    char* ex = b + SI_EXINFO;
    std::memcpy(ex, &EX_SIZE, 4);
    std::memcpy(ex + EX_LENGTH, &length, 4);
    std::memcpy(ex + EX_CHANNELS, &chans, 4);
    std::memcpy(ex + EX_RATE, &rate, 4);
    std::memcpy(ex + EX_FORMAT, &FORMAT_PCM16, 4);
    putp(SI_EXINFO + EX_PCMREAD, reinterpret_cast<const void*>(&pcm_read));
    putp(SI_EXINFO + EX_SETPOS, reinterpret_cast<const void*>(&pcm_setpos));
    putp(SI_EXINFO + EX_USERDATA, &s);
    put32(SI_SUBSOUND, 0);

    if (track) {
        const File& f    = g_files[t];
        const char* name = g_stations[f.station].name.c_str();
        if (f.kind == 'T') logf("Playing %s on %s: \"%s\" (%u Hz, %u channels).", key, name, f.track.title.c_str(), rate, chans);
        else if (f.kind == 'S') logf("Playing %s on %s: the DJ's ident \"%s\".", key, name, f.track.title.c_str());
        else logf("Playing %s on %s: the DJ over the music, \"%s\" from DJ\\%s.", key, name, f.track.title.c_str(),
                  station::kDjGroups[f.group].folder);
    } else if (g_keys_logged.fetch_add(1) < 5) logf("Playing %s (a second of silence between tracks).", key);
    return FMOD_OK;
}

// FMOD::Sound::getSubSound(index, out), as RadioStreamFmod::tryStart calls it.
uint32_t d_sub_sound(void* sound, int index, void** out) {
    void* ud = nullptr;
    if (sound && g_get_userdata(sound, &ud) == FMOD_OK && ours(ud)) {
        if (out) *out = sound;   // a user stream has no sub-sounds: the stream itself plays
        return FMOD_OK;
    }
    return o_sub_sound(sound, index, out);
}

// ---- start-up --------------------------------------------------------------------------------------------------

const char* const kLanguages[] = {"BR", "DE", "EN", "ES", "FR", "IT", "JP", "MX", "PL", "RU"};

// The stations into every language's radio list, and their icons onto the radio HUD.
bool add_stations() {
    const std::wstring media = std::wstring(g_api->game_dir) + L"\\media\\";
    std::vector<station::Station> text;
    for (const Station& s : g_stations) {
        station::Station t;
        t.name = s.name;
        for (int i : s.tracks) t.tracks.push_back(g_files[i].track);
        for (int i : s.idents) t.idents.push_back(g_files[i].track.ms);
        for (int i : s.lines) t.dj.push_back({g_files[i].group, g_files[i].track.ms});
        text.push_back(std::move(t));
    }
    int added = 0;
    for (const char* lang : kLanguages) {
        const std::string rel = std::string("audio/RadioInfo_") + lang + ".xml";
        std::string xml       = read_file(media + L"audio\\RadioInfo_" + std::wstring(lang, lang + 2) + L".xml");
        if (!station::add_stations(xml, text)) {
            logf("The game's %s isn't as expected, so the stations aren't in that language's radio.", rel.c_str());
            continue;
        }
        if (g_api->set_file(g_mod, rel.c_str(), xml.data(), xml.size())) ++added;
        else logf("Another mod already replaces %s, so the stations aren't in that language's radio.", rel.c_str());
    }
    if (!added) return false;

    const std::string ui = read_file(media + L"UI.zip");
    const auto x         = unzip::from(std::vector<char>(ui.begin(), ui.end()), "Controls/HUDRadioControl.xaml");
    std::string xaml(x.begin(), x.end());
    bool hud = true;
    for (int st = 0; st < static_cast<int>(g_stations.size()); ++st) {
        const Station& s = g_stations[st];
        // The HUD only names the station's own texture once it's there.
        std::string icon = station::kFallbackIcon;
        if (!s.icon.empty() && g_api->set_file(g_mod, station::icon_file(st).c_str(), s.icon.data(), s.icon.size()))
            icon = station::icon_path(st);
        else if (!s.icon.empty()) logf("\"%s\"'s icon couldn't be written, so it borrows the Xbox Music icon.", s.name.c_str());
        hud = hud && station::add_icon(xaml, s.name, icon);
    }
    if (!hud) logf("The radio HUD's file isn't as expected, so the stations show no icons.");
    else if (!g_api->set_file(g_mod, "UI/Controls/HUDRadioControl.xaml", xaml.data(), xaml.size()))
        logf("Another mod already replaces the radio HUD, so the stations show no icons.");
    return true;
}

// MSVC 2012 std::string: 16 bytes inline or a pointer, size at +0x10, capacity at +0x18.
std::string game_string(const char* s) {
    const uint64_t size = *reinterpret_cast<const uint64_t*>(s + 0x10), cap = *reinterpret_cast<const uint64_t*>(s + 0x18);
    if (size > 200) return "?";
    const char* p = cap >= 16 ? *reinterpret_cast<char* const*>(s) : s;
    return std::string(p, size);
}

// game+0xA65DF0: is the station locked? The name is passed by value, and the function frees it, so it's read first.
// The game knows a station by the name in its radio list, which is the folder's name as attr_text writes it.
bool our_station(const std::string& n) {
    return std::any_of(g_stations.begin(), g_stations.end(), [&](const Station& s) { return station::attr_text(s.name) == n; });
}

using LockedFn = bool (*)(void*, void*);
LockedFn o_locked = nullptr;
std::atomic<bool> g_lock_logged{false};
bool d_locked(void* progress, void* name) {
    const std::string n = name ? game_string(static_cast<char*>(name)) : std::string();
    const bool ours     = our_station(n);
    const bool r        = o_locked(progress, name);
    if (!ours) return r;
    if (!g_lock_logged.exchange(true)) logf("The radio asked whether \"%s\" is unlocked: it is (every station of the mod is).", n.c_str());
    return false;
}

// game+0x66DFD0: before a race, road trip or bucket list challenge (the stateflow's RadioSetMusicTrack and
// RadioSetMusicFromGameOptions), the radio makes a list of "valid" stations from its slots 1 to 8 only, and moves the
// player to a random one of them unless they're already on one. The mod's stations come after slot 8, so they never
// count and the player was moved off them every time. The function takes the radio module (current station name at
// +0x78) and the behaviour's settings: 8 track lists, then change_to_random_valid_station at +0xC0 and
// random_station_even_on_valid at +0xC1. On one of the mod's stations, when the game would only move the player off a
// station that isn't valid, change_to_random_valid_station is turned off for the call: everything else still happens.
constexpr uint32_t RVA_PICK_STATION = 0x66DFD0;
constexpr unsigned char kPickBytes[] = {0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
                                        0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x80};
constexpr std::size_t PICK_CURRENT = 0x78, PICK_CHANGE = 0xC0, PICK_EVEN_ON_VALID = 0xC1;
using PickFn  = void (*)(char* module, unsigned char* settings);
PickFn o_pick = nullptr;
void d_pick(char* module, unsigned char* settings) {
    if (!settings[PICK_CHANGE] || settings[PICK_EVEN_ON_VALID]) return o_pick(module, settings);
    const std::string now = game_string(module + PICK_CURRENT);
    if (!our_station(now)) return o_pick(module, settings);
    settings[PICK_CHANGE] = 0;
    o_pick(module, settings);
    settings[PICK_CHANGE] = 1;
    logf("The game picked the stations for what comes next: staying on \"%s\".", now.c_str());
}

// For the log, for the rest of the session: whether each DJ clip played to its end or the game stopped it. A stopped
// sound isn't read any more, so a clip whose reads stop short of its end for good was cut. A clip the game has loaded
// but not started yet pauses its reads for about 2 s, so only a 20 s pause counts. FMOD reads a little ahead of what's
// heard, so "played to its end" can come a few hundred ms before the last word.
[[noreturn]] void watch_clips() {
    for (;;) {
        Sleep(500);
        const DWORD now = GetTickCount();
        for (Stream& s : g_streams) {
            if (!s.watched.load(std::memory_order_relaxed)) continue;
            const File& f       = g_files[s.file];
            const uint64_t pos  = s.pos.load(std::memory_order_relaxed);
            const double secs   = static_cast<double>(s.length) / (f.rate * s.frame_bytes);
            const double played = static_cast<double>(pos) / (f.rate * s.frame_bytes);
            if (pos >= s.length) {
                logf("The DJ's \"%s\" played to its end (%.1f s).", f.track.title.c_str(), secs);
                s.watched.store(false);
            } else if (now - s.last_read.load(std::memory_order_relaxed) > 20000) {
                logf("The DJ's \"%s\" was stopped by the game after about %.1f s of %.1f s.", f.track.title.c_str(),
                     played, secs);
                s.watched.store(false);
            }
        }
    }
}

bool code_ok() {
    for (const Code& k : kCode)
        for (int i = 0; i < k.n; ++i)
            if ((i < k.skip || i >= k.skip + 4) && static_cast<unsigned char>(g_base[k.rva + i]) != k.bytes[i]) {
                logf("The game's code for %s (game+0x%X) doesn't match this game version, so the stations stay silent.",
                     k.what, k.rva);
                return false;
            }
    return true;
}

DWORD WINAPI worker(void*) {
    g_base = static_cast<char*>(g_api->wait_for_code(10 * 60 * 1000));
    if (!g_base) {
        logf("The game didn't get going within 10 minutes, so the stations stay silent.");
        return 0;
    }
    if (!code_ok()) return 0;
    g_get_userdata = reinterpret_cast<GetUserDataFn>(g_base + RVA_GETUSERDATA);
    FH2Hook* a     = g_api->hook_call(g_mod, "radio sound lookup", g_base + RVA_SOUNDINFO_CALL,
                                      reinterpret_cast<void*>(&d_sound_info), reinterpret_cast<void**>(&o_sound_info));
    FH2Hook* b     = g_api->hook_call(g_mod, "radio sub-sound", g_base + RVA_SUBSOUND_CALL,
                                      reinterpret_cast<void*>(&d_sub_sound), reinterpret_cast<void**>(&o_sub_sound));
    FH2Hook* c     = g_api->hook_function(g_mod, "station lock check", g_base + RVA_STATION_LOCKED,
                                          reinterpret_cast<void*>(&d_locked), reinterpret_cast<void**>(&o_locked));
    if (!a || !b || !c) {
        logf("The radio hooks couldn't go in (the platform's log says why), so the stations stay silent.");
        return 0;
    }
    if (HANDLE t = CreateThread(nullptr, 0, &decoder, nullptr, 0, nullptr)) CloseHandle(t);
    else {
        logf("Couldn't start the decoding thread, so the stations stay silent.");
        return 0;
    }
    if (!g_api->enable_hooks(g_mod, a) || !g_api->enable_hooks(g_mod, b) || !g_api->enable_hooks(g_mod, c)) {
        logf("The radio hooks couldn't be turned on, so the stations stay silent.");
        return 0;
    }
    // Only keeps the player on the mod's station: on its own, a mismatch leaves the stations playing.
    if (std::memcmp(g_base + RVA_PICK_STATION, kPickBytes, sizeof kPickBytes) != 0)
        logf("The game's code for picking the stations before an event doesn't match this game version, so events will "
             "move you off the mod's stations.");
    else if (FH2Hook* d = g_api->hook_function(g_mod, "event station pick", g_base + RVA_PICK_STATION,
                                               reinterpret_cast<void*>(&d_pick), reinterpret_cast<void**>(&o_pick));
             !d || !g_api->enable_hooks(g_mod, d))
        logf("The hook that keeps you on the mod's stations before events couldn't go in, so events will move you off them.");
    logf("Ready: the radio's code checked and hooked.");
    watch_clips();
    return 0;
}

const char kIniText[] =
    "; Radio Manager's settings. Changes apply the next time the game starts.\r\n"
    "[Music]\r\n"
    "; How to read a music file's name when the file has no title and artist tags (files with tags use those).\r\n"
    "; TitleArtist: \"Title - Artist.mp3\". ArtistTitle: \"Artist - Title.mp3\".\r\n"
    "NameOrder=TitleArtist\r\n"
    "[Levels]\r\n"
    "; The Mods page's sliders, in dB, for every station: every track and DJ clip is first brought to the same\r\n"
    "; loudness, then moved by these. Music level 0 = -14 LUFS; DJ level 0 = 3 dB over the music.\r\n"
    "MusicLevel=0\r\n"
    "DJLevel=0\r\n";

const char kRootReadme[] =
    "Radio Manager: every folder in here is a radio station, added after the game's own.\r\n\r\n"
    "  RadioManager\\\r\n"
    "    My Station\\          the folder's name is the station's name on the radio\r\n"
    "      Music\\             the songs: MP3, M4A, FLAC, WMA or WAV (10 seconds or longer)\r\n"
    "      DJ\\                the DJ's idents between songs (half a second to a minute each)\r\n"
    "        weather_rain\\    ...and the DJ over the music at a moment like this one (DJ\\README.txt lists them)\r\n"
    "      icon.png           the station's icon on the radio display (any picture; 196 x 96 fits best)\r\n\r\n"
    "Songs without title and artist tags are read from the file name, \"Title - Artist.mp3\" (or the other way\r\n"
    "round with NameOrder=ArtistTitle in RadioManager.ini). A station can't take the name of one of the game's\r\n"
    "own. Changes apply the next time the game starts.\r\n";

// The folders next to the DLL (made if missing), the ini (written with its defaults if missing), and its settings.
void find_folders() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&find_folders), &self);
    wchar_t dir[MAX_PATH];
    DWORD n = GetModuleFileNameW(self, dir, MAX_PATH);
    while (n && dir[n - 1] != L'\\') --n;
    dir[n] = 0;
    g_mods = dir;
    g_root = g_mods + L"RadioManager\\";
    g_ini  = g_mods + L"RadioManager.ini";
    CreateDirectoryW(g_root.c_str(), nullptr);
    const std::wstring readme = g_root + L"README.txt";
    if (!exists(readme)) {
        std::ofstream o{std::filesystem::path(readme), std::ios::binary};
        o.write(kRootReadme, sizeof kRootReadme - 1);
    }
    if (!exists(g_ini)) {
        std::ofstream o{std::filesystem::path(g_ini), std::ios::binary};
        o.write(kIniText, sizeof kIniText - 1);
    }
    wchar_t order[32];
    GetPrivateProfileStringW(L"Music", L"NameOrder", L"TitleArtist", order, 32, g_ini.c_str());
    g_artist_first = !_wcsicmp(order, L"ArtistTitle");
    wchar_t v[32];
    GetPrivateProfileStringW(L"Levels", L"MusicLevel", L"0", v, 32, g_ini.c_str());
    g_music_db = std::clamp(static_cast<float>(_wtof(v)), -12.0f, 12.0f);
    GetPrivateProfileStringW(L"Levels", L"DJLevel", L"0", v, 32, g_ini.c_str());
    g_dj_db = std::clamp(static_cast<float>(_wtof(v)), -12.0f, 12.0f);
}

// A slider moved (the game's UI thread): the new level applies from FMOD's next read, and is kept in the ini.
void on_level(void*, const char* key, float value) {
    const bool music = !std::strcmp(key, "MusicLevel");
    (music ? g_music_db : g_dj_db).store(value);
    wchar_t v[16];
    swprintf(v, 16, L"%.0f", value);
    WritePrivateProfileStringW(L"Levels", music ? L"MusicLevel" : L"DJLevel", v, g_ini.c_str());
}

} // namespace

FH2MOD_EXPORT int fh2mod_init(const FH2ModApi* api) {
    if (!api) return 0;
    g_api = api;
    FH2ModInfo info{};
    info.size             = sizeof info;
    info.name             = "Radio Manager";
    info.version          = MOD_VERSION_STR;
    info.platform_version = FH2MOD_PLATFORM_VERSION;
    info.description      = "Adds your own radio stations: every folder in fh2-mods\\RadioManager is a station named "
                            "after it, with its songs in Music, its DJ in DJ and any PNG as its icon. Restart the game "
                            "after changing them. RadioManager\\README.txt shows the layout.";
    g_mod = api->register_mod(&info);
    if (!g_mod) return 0;
    if (api->api_version < 9) {
        api->log(g_mod, "Radio Manager needs FH2 Mod Platform 2.8.0 or newer, so it's off.");
        return 0;
    }
    if (!api->game_dir || !*api->game_dir) {
        api->log(g_mod, "The platform didn't find the game's folder, so there are no stations.");
        return 0;
    }
    find_folders();
    if (exists(g_mods + L"DeepHouseRadio.dll"))
        logf("DeepHouseRadio.dll is still installed: delete it. Radio Manager replaces it (its station is in here as "
             "Horizon Deep), and the two can't both add stations.");

    const DWORD t0 = GetTickCount();
    if (HANDLE t = CreateThread(nullptr, 0, &scan, nullptr, 0, nullptr)) {
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    if (g_stations.empty()) {
        logf("No stations: make a folder in %s with your songs in a Music folder inside it, and restart the game "
             "(README.txt there shows the layout).", utf8(g_root).c_str());
        return 0;
    }
    for (const Station& s : g_stations) {
        logf("Station \"%s\"%s: %s, %s, %s, %s.", s.name.c_str(), s.legacy ? " (the old DeepHouseRadio folder)" : "",
             n_of(s.tracks.size(), "track", "tracks").c_str(), n_of(s.idents.size(), "DJ ident", "DJ idents").c_str(),
             n_of(s.lines.size(), "DJ line", "DJ lines").c_str(), s.icon.empty() ? "the Xbox Music icon" : "its own icon");
        for (std::size_t g = 0; g < station::kDjGroupCount; ++g) {
            std::size_t n = 0;
            for (int i : s.lines) n += g_files[i].group == g;
            if (n) logf("  its DJ talks over the music with %zu line(s) from DJ\\%s: %s.", n, station::kDjGroups[g].folder,
                        station::kDjGroups[g].what);
        }
    }
    logf("Found %s in %lu ms (file names read as %s when there are no tags).",
         n_of(g_stations.size(), "station", "stations").c_str(), GetTickCount() - t0, g_artist_first ? "Artist - Title" : "Title - Artist");
    if (!add_stations()) {
        logf("The stations couldn't be added to the radio, so they're off.");
        return 0;
    }

    // The two levels, on the mod's page: they apply at once, while a station plays.
    struct Row {
        const char *key, *label, *description;
        float value;
    };
    const Row rows[] = {
        {"MusicLevel", "Music level (dB)",
         "How loud the stations' music plays. Every track is first brought to the same loudness, so a loud master "
         "and a quiet one sound alike; 0 is about as loud as a radio station should be.",
         g_music_db.load()},
        {"DJLevel", "DJ level (dB)",
         "How loud the DJs are, over the music and between songs. 0 puts the voice 3 dB over the music; turn it up if "
         "a DJ gets lost in the music.",
         g_dj_db.load()},
    };
    for (const Row& r : rows) {
        FH2Setting s{};
        s.size         = sizeof s;
        s.key          = r.key;
        s.label        = r.label;
        s.description  = r.description;
        s.kind         = FH2_SETTING_SLIDER;
        s.min          = -12;
        s.max          = 12;
        s.step         = 1;
        s.slider_value = r.value;
        s.on_slide     = &on_level;
        api->add_setting(g_mod, &s);
    }

    if (HANDLE t = CreateThread(nullptr, 0, &worker, nullptr, 0, nullptr)) CloseHandle(t);
    else logf("Couldn't start the mod's thread, so the stations stay silent.");
    return 0;
}
