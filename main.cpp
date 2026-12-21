#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace std::string_literals;

using SampleIndex = int;

const int maxChannels = 32;
const int maxBeatCounter = 16;
const int windowW = 512;
const int windowH = 384;
const int logicalW = 256;
const int logicalH = 192;

#ifndef AUTODRUMS_VERSION
#define AUTODRUMS_VERSION "1.3.0"
#endif

const auto versionString = "autodrums "s + AUTODRUMS_VERSION;

// thanks https://stackoverflow.com/a/16421677/131264
template <typename Iter, typename RandomGenerator>
Iter select_randomly(Iter start, Iter end, RandomGenerator& g)
{
    std::uniform_int_distribution<> dis(0, std::distance(start, end) - 1);
    std::advance(start, dis(g));
    return start;
}

// thanks https://stackoverflow.com/a/16421677/131264
template <typename Iter>
Iter select_randomly(Iter start, Iter end)
{
    static std::random_device rd;
    static std::mt19937 gen(rd());
    return select_randomly(start, end, gen);
}

// thanks https://stackoverflow.com/a/874160/131264
inline bool hasSuffix(std::string const& fullString, std::string const& ending)
{
    if (fullString.length() >= ending.length()) {
        return (0 == fullString.compare(fullString.length() - ending.length(), ending.length(), ending));
    }
    return false;
}

inline bool contains(std::string const& strHaystack, std::string const& strNeedle)
{
    return (strHaystack.find(strNeedle) != std::string::npos);
}

// case insensitive contains
inline bool iContains(const std::string& strHaystack, const std::string& strNeedle)
{
    auto it = std::search(strHaystack.begin(), strHaystack.end(), strNeedle.begin(), strNeedle.end(),
        [](char ch1, char ch2) { return std::toupper(ch1) == std::toupper(ch2); });
    return it != strHaystack.end();
}

inline std::string toLowerCopy(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline bool hasSuffixCI(std::string const& fullString, std::string const& ending)
{
    return hasSuffix(toLowerCopy(fullString), toLowerCopy(ending));
}

// Same pooling rules as the Qt frontend: supported extension, no bpm/loop
// in the *basename* (a parent folder may legitimately be called that).
inline bool isPlayableSampleFile(std::string const& path)
{
    std::string const lower = toLowerCopy(path);
    if (!hasSuffix(lower, ".wav") && !hasSuffix(lower, ".ogg") &&
        !hasSuffix(lower, ".flac") && !hasSuffix(lower, ".mp3"))
        return false;
    std::string const base = toLowerCopy(std::filesystem::path(path).stem().string());
    return base.find("loop") == std::string::npos && base.find("bpm") == std::string::npos;
}

// Where the samples live: $AUTODRUMS_SAMPLES, then the usual install dirs,
// then ./musicradar-drum-samples / ./samples next to the working directory.
inline std::string samplesDir()
{
    std::vector<std::string> candidates;
    if (const char* env = std::getenv("AUTODRUMS_SAMPLES")) {
        if (std::filesystem::exists(env)) return env;
    }
    if (const char* xdg = std::getenv("XDG_DATA_HOME")) {
        candidates.push_back(std::string(xdg) + "/autodrums/samples");
    }
    if (const char* home = std::getenv("HOME")) {
        candidates.push_back(std::string(home) + "/.local/share/autodrums/samples");
        candidates.push_back(std::string(home) + "/.var/app/io.github.wegweg7979.autodrums/data/autodrums/samples");
    }
    candidates.push_back("./musicradar-drum-samples");
    candidates.push_back("./samples");
    for (auto const& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec) && !std::filesystem::is_empty(candidate, ec))
            return candidate;
    }
    return candidates.empty() ? std::string("./samples") : candidates.front();
}

inline const std::vector<std::string> findFiles(std::string const& path)
{
    std::vector<std::string> collected;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return collected;
    for (auto it = std::filesystem::recursive_directory_iterator(
             path, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        if (it->is_regular_file(ec) && isPlayableSampleFile(it->path().string()))
            collected.push_back(it->path().string());
    }
    std::sort(collected.begin(), collected.end());
    return collected;
}

// The lane a sample path belongs to: basename keywords first (open hat
// before closed hat, snare-family articulations included), then parent
// folder names. -1 = not a hit for any lane. Mirrors core.cpp.
inline int laneForSamplePath(std::string const& path)
{
    const std::string base = toLowerCopy(std::filesystem::path(path).stem().string());
    auto has = [&base](const char* needle) { return base.find(needle) != std::string::npos; };

    if (has("cycdh_eleck01-kick02")) return 0;
    if (has("acoustic snare-02")) return 1;
    if (has("cycdh_sab_clhat-10")) return 2;
    if (has("cycdh_trashe-01")) return 3;
    if (has("cycdh_k3tom-01")) return 4;
    if (has("cycdh_eleck01-cymbal")) return 5;
    if (has("cycdh_k3ophat-01")) return 6;

    if (has("ophat") || has("openhat") || has("hlfop") || has("halfopen") ||
        has("half-open") || has("half open") || (has("open") && has("hat")))
        return 6;
    if (has("clhat") || has("closedhat") || has("clsd") || has("pdhat") ||
        has("hfhat") || has("revhat") || (has("closed") && has("hat")) ||
        (has("pdl") && has("hat")))
        return 2;
    if (has("kick")) return 0;
    if (has("snare") || has("snr") || has("sdst") || has("sidestick") ||
        has("side stick") || has("rim") || has("flam") || has("clap") || has("brsh"))
        return 1;
    if (has("crash") || has("trash") || has("china")) return 3;
    if (has("ride")) return 5;
    if (has("tom")) return 4;
    if (has("cymbal")) return 5;
    if (has("hat")) return 2;

    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    std::vector<std::string> parts;
    for (auto const& part : parent) parts.push_back(toLowerCopy(part.string()));
    for (int i = static_cast<int>(parts.size()) - 1; i >= 0; --i) {
        const std::string& p = parts[static_cast<size_t>(i)];
        auto phas = [&p](const char* needle) { return p.find(needle) != std::string::npos; };
        if (phas("ophat") || phas("open hat")) return 6;
        if (phas("kick")) return 0;
        if (phas("snare") || phas("snr")) return 1;
        if (phas("hihat") || phas("hi hat") || phas("hats") || p == "hat") return 2;
        if (phas("tom")) return 4;
        if (phas("ride")) return 5;
        if (phas("crash") || phas("cymbal")) return 3;
    }
    return -1;
}

static const std::vector<double> bassFrequencies = {
    16.35, 17.32, 18.35, 19.45, 20.60, 21.83, 23.12, 24.50,
    25.96, 27.50, 29.14, 30.87
};

// All generators emit stereo interleaved int16 (the device format the
// legacy player opens), with short fades so nothing clicks. Wave buffers
// are caller-owned (delete[]).

static int16_t clampSampleByAmp(double v)
{
    v = std::clamp(v, -1.0, 1.0);
    return static_cast<int16_t>(std::lround(v * 30000.0));
}

static void fadeBuffer(int16_t* wave, int frames, int fadeFrames)
{
    const int n = std::min(fadeFrames, frames / 2);
    for (int i = 0; i < n; ++i) {
        const double g = static_cast<double>(i) / static_cast<double>(n);
        wave[i * 2] = static_cast<int16_t>(wave[i * 2] * g);
        wave[i * 2 + 1] = static_cast<int16_t>(wave[i * 2 + 1] * g);
        wave[(frames - 1 - i) * 2] = static_cast<int16_t>(wave[(frames - 1 - i) * 2] * g);
        wave[(frames - 1 - i) * 2 + 1] = static_cast<int16_t>(wave[(frames - 1 - i) * 2 + 1] * g);
    }
}

int16_t* generateSawtoothWave(double freq, int sampleRate, int durationMs, double cutoffFreq = 500.0)
{
    const int frames = sampleRate * durationMs / 1000;
    int16_t* wave = new int16_t[static_cast<size_t>(frames) * 2];
    double rc = 1.0 / (cutoffFreq * 2 * M_PI);
    double dt = 1.0 / sampleRate;
    double alpha = dt / (rc + dt);

    double previous = 0.0;
    const double period = static_cast<double>(sampleRate) / freq;
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        double sample = 2.0 * (std::fmod(static_cast<double>(i), period) / period - 0.5);
        sample = alpha * sample + (1.0 - alpha) * previous;
        previous = sample;
        sample *= std::exp(-t * 4.0);
        wave[i * 2] = clampSampleByAmp(sample);
        wave[i * 2 + 1] = clampSampleByAmp(sample);
    }
    fadeBuffer(wave, frames, sampleRate / 200);
    return wave;
}

int16_t* generateKickDrum(int sampleRate, int durationMs)
{
    const int frames = sampleRate * durationMs / 1000;
    int16_t* wave = new int16_t[static_cast<size_t>(frames) * 2];
    double phase = 0.0;
    static std::mt19937 noiseRng{12345};
    std::uniform_real_distribution<double> noiseDist{-1.0, 1.0};

    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        // Phase-integrated pitch sweep (f * t would click as f changes).
        const double frequency = 42.0 + 100.0 * std::exp(-t * 9.0);
        phase += 2.0 * M_PI * frequency / sampleRate;
        double sample = std::sin(phase) * std::exp(-t * 10.0);
        sample += 0.25 * std::exp(-t * 70.0) * noiseDist(noiseRng);
        wave[i * 2] = clampSampleByAmp(sample);
        wave[i * 2 + 1] = clampSampleByAmp(sample);
    }
    fadeBuffer(wave, frames, sampleRate / 200);
    return wave;
}

// Best-effort synthesized kit for lanes that have no sample files, so the
// legacy player is never silent. Mirrors core.cpp's synth recipes.
static int16_t* generateSynthLane(int lane, int sampleRate, int& outFrames)
{
    std::mt19937 rng{static_cast<unsigned>(1000 + lane * 7919)};
    std::uniform_real_distribution<double> dist{-1.0, 1.0};
    double lpL = 0.0, lpR = 0.0;
    auto highL = [&]() { const double x = dist(rng); lpL += 0.35 * (x - lpL); return x - lpL; };
    auto highR = [&]() { const double x = dist(rng); lpR += 0.35 * (x - lpR); return x - lpR; };

    double seconds = 0.25;
    switch (lane) {
    case 2: seconds = 0.06; break;
    case 3: seconds = 1.2; break;
    case 4: seconds = 0.35; break;
    case 5: seconds = 0.9; break;
    case 6: seconds = 0.4; break;
    default: break;
    }
    const int frames = static_cast<int>(sampleRate * seconds);
    outFrames = frames;
    if (lane == 0) return generateKickDrum(sampleRate, static_cast<int>(seconds * 1000));

    int16_t* wave = new int16_t[static_cast<size_t>(frames) * 2];
    double phase = 0.0;
    static const double partials[] = {420.0, 563.0, 845.0, 1180.0};
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        double l = 0.0, r = 0.0;
        switch (lane) {
        case 1: {
            phase += 2.0 * M_PI * 185.0 / sampleRate;
            const double body = std::sin(phase) * std::exp(-t * 22.0) * 0.5;
            const double burst = std::exp(-t * 14.0) * 0.85;
            l = body + highL() * burst;
            r = body + highR() * burst;
            break;
        }
        case 2: l = highL() * std::exp(-t * 80.0) * 0.8; r = highR() * std::exp(-t * 80.0) * 0.8; break;
        case 6: l = highL() * std::exp(-t * 10.0) * 0.8; r = highR() * std::exp(-t * 10.0) * 0.8; break;
        case 3: l = highL() * std::exp(-t * 3.0) * 0.85; r = highR() * std::exp(-t * 3.0) * 0.85; break;
        case 4: {
            const double freq = 55.0 + 65.0 * std::exp(-t * 3.0);
            phase += 2.0 * M_PI * freq / sampleRate;
            l = r = std::sin(phase) * std::exp(-t * 7.0);
            break;
        }
        case 5: {
            double s = highL() * std::exp(-t * 6.0) * 0.35;
            for (double f : partials) s += std::sin(2.0 * M_PI * f * t) * std::exp(-t * 3.5) * 0.16;
            l = r = s;
            break;
        }
        default: l = r = 0.0; break;
        }
        wave[i * 2] = clampSampleByAmp(l);
        wave[i * 2 + 1] = clampSampleByAmp(r);
    }
    fadeBuffer(wave, frames, sampleRate / 200);
    return wave;
}

static SampleIndex defaultKick = 0;
static SampleIndex defaultSnare = 0;
static SampleIndex defaultHiHat = 0;
static SampleIndex defaultCrash = 0;
static SampleIndex defaultTom = 0;
static SampleIndex defaultRide = 0;
static SampleIndex defaultOpHat = 0;

// 5x7 font, rows separated by '/'. Index: A-Z 0-25, 0-9 26-35, space 36,
// '-' 37, '/' 38, ':' 39, '.' 40.
static const char* const FONT_SRC[41] = {
    "01110/10001/10001/11111/10001/10001/10001", // A
    "11110/10001/10001/11110/10001/10001/11110", // B
    "01110/10001/10000/10000/10000/10001/01110", // C
    "11110/10001/10001/10001/10001/10001/11110", // D
    "11111/10000/10000/11110/10000/10000/11111", // E
    "11111/10000/10000/11110/10000/10000/10000", // F
    "01110/10001/10000/10111/10001/10001/01111", // G
    "10001/10001/10001/11111/10001/10001/10001", // H
    "11111/00100/00100/00100/00100/00100/11111", // I
    "00111/00010/00010/00010/00010/10010/01100", // J
    "10001/10010/10100/11000/10100/10010/10001", // K
    "10000/10000/10000/10000/10000/10000/11111", // L
    "10001/11011/10101/10101/10001/10001/10001", // M
    "10001/10001/11001/10101/10011/10001/10001", // N
    "01110/10001/10001/10001/10001/10001/01110", // O
    "11110/10001/10001/11110/10000/10000/10000", // P
    "01110/10001/10001/10001/10101/10010/01101", // Q
    "11110/10001/10001/11110/10100/10010/10001", // R
    "01111/10000/10000/01110/00001/00001/11110", // S
    "11111/00100/00100/00100/00100/00100/00100", // T
    "10001/10001/10001/10001/10001/10001/01110", // U
    "10001/10001/10001/10001/10001/01010/00100", // V
    "10001/10001/10001/10101/10101/11011/10001", // W
    "10001/10001/01010/00100/01010/10001/10001", // X
    "10001/10001/01010/00100/00100/00100/00100", // Y
    "11111/00001/00010/00100/01000/10000/11111", // Z
    "01110/10001/10011/10101/11001/10001/01110", // 0
    "00100/01100/00100/00100/00100/00100/01110", // 1
    "01110/10001/00001/00010/00100/01000/11111", // 2
    "11111/00010/00100/00010/00001/10001/01110", // 3
    "00010/00110/01010/10010/11111/00010/00010", // 4
    "11111/10000/11110/00001/00001/10001/01110", // 5
    "00110/01000/10000/11110/10001/10001/01110", // 6
    "11111/00001/00010/00100/01000/01000/01000", // 7
    "01110/10001/10001/01110/10001/10001/01110", // 8
    "01110/10001/10001/01111/00001/00010/01100", // 9
    "00000/00000/00000/00000/00000/00000/00000", // space
    "00000/00000/00000/11111/00000/00000/00000", // -
    "00001/00010/00010/00100/01000/01000/10000", // /
    "00000/00100/00100/00000/00100/00100/00000", // :
    "00000/00000/00000/00000/00000/00110/00110", // .
};

static SDL_Texture* g_fontTex = nullptr;

static int glyphIndex(char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= '0' && ch <= '9') return 26 + (ch - '0');
    if (ch == ' ') return 36;
    if (ch == '-') return 37;
    if (ch == '/') return 38;
    if (ch == ':') return 39;
    if (ch == '.') return 40;
    return -1;
}

static SDL_Texture* createFontTexture(SDL_Renderer* ren)
{
    const int gw = 6, gh = 8, count = 41;
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, gw * count, gh, 32, SDL_PIXELFORMAT_ARGB8888);
    if (surf == nullptr) return nullptr;
    SDL_FillRect(surf, nullptr, 0);
    for (int idx = 0; idx < count; ++idx) {
        const char* row = FONT_SRC[idx];
        for (int ry = 0; ry < 7; ++ry) {
            const char* rowEnd = std::strchr(row, '/');
            int len = rowEnd ? static_cast<int>(rowEnd - row) : 5;
            for (int rx = 0; rx < len; ++rx) {
                if (row[rx] == '1') {
                    SDL_Rect pix{idx * gw + rx, ry, 1, 1};
                    SDL_FillRect(surf, &pix, 0xFFFFFFFF);
                }
            }
            if (rowEnd == nullptr) break;
            row = rowEnd + 1;
        }
    }
    SDL_Texture* tex = SDL_CreateTextureFromSurface(ren, surf);
    SDL_FreeSurface(surf);
    if (tex != nullptr) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    return tex;
}

static void drawText(SDL_Renderer* ren, int x, int y, const std::string& text, int r, int g, int b)
{
    if (g_fontTex == nullptr) return;
    SDL_SetTextureColorMod(g_fontTex, r, g, b);
    int cx = x;
    for (char ch : text) {
        int idx = glyphIndex(ch);
        if (idx >= 0) {
            SDL_Rect src{idx * 6, 0, 5, 7};
            SDL_Rect dst{cx, y, 5, 7};
            SDL_RenderCopy(ren, g_fontTex, &src, &dst);
        }
        cx += 6;
    }
}

static void drawTextCentered(SDL_Renderer* ren, int cx, int y, const std::string& text, int r, int g, int b)
{
    drawText(ren, cx - static_cast<int>(text.size()) * 3, y, text, r, g, b);
}

static void fillRect(SDL_Renderer* ren, int x, int y, int w, int h, int r, int g, int b, int a = 255)
{
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderFillRect(ren, &rect);
}

static void outlineRect(SDL_Renderer* ren, int x, int y, int w, int h, int r, int g, int b)
{
    SDL_SetRenderDrawColor(ren, r, g, b, 255);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderDrawRect(ren, &rect);
}

// Wave buffers owned by synth-fallback chunks in `samples`; freed after
// the chunks at exit. File samples own their data inside Mix_Chunk.
static std::vector<int16_t*> g_synthWaves;

// Initializes the application data and return a vector of samples
std::vector<Mix_Chunk*> InitAndLoad(std::vector<SampleIndex>& kicks,
    std::vector<SampleIndex>& snares, std::vector<SampleIndex>& hihats,
    std::vector<SampleIndex>& crashes, std::vector<SampleIndex>& toms,
    std::vector<SampleIndex>& rides, std::vector<SampleIndex>& ophats)
{
    if (Mix_OpenAudio(44100, AUDIO_S16SYS, 2, 512) < 0) {
        // Headless/no device: retry on the dummy driver instead of dying.
        setenv("SDL_AUDIODRIVER", "dummy", 1);
        if (Mix_OpenAudio(44100, AUDIO_S16SYS, 2, 512) < 0) {
            fprintf(stderr, "Unable to open audio (continuing silent): %s\n", Mix_GetError());
        }
    }
    Mix_AllocateChannels(maxChannels);

    std::vector<Mix_Chunk*> samples;
    std::vector<SampleIndex>* laneVecs[7] = {&kicks, &snares, &hihats, &crashes, &toms, &rides, &ophats};
    SampleIndex* defaults[7] = {&defaultKick, &defaultSnare, &defaultHiHat, &defaultCrash,
                                &defaultTom, &defaultRide, &defaultOpHat};
    const char* defaultNames[7] = {"cycdh_eleck01-kick02", "acoustic snare-02", "cycdh_sab_clhat-10",
                                   "cycdh_trashe-01", "cycdh_k3tom-01", "cycdh_eleck01-cymbal",
                                   "cycdh_k3ophat-01"};

    const std::string dir = samplesDir();
    std::cout << "Loading samples from " << dir;
    SampleIndex sampleIndex = 0;
    for (auto const& filename : findFiles(dir)) {
        const int lane = laneForSamplePath(filename);
        if (lane < 0) continue;

        std::cout << ".";
        auto sample = Mix_LoadWAV(filename.c_str());
        if (sample == nullptr) {
            fprintf(stderr, "\nCould not load %s\n", filename.c_str());
            continue;
        }
        samples.push_back(sample);
        laneVecs[lane]->push_back(sampleIndex);

        const std::string baseLower = toLowerCopy(std::filesystem::path(filename).stem().string());
        if (baseLower.find(defaultNames[lane]) != std::string::npos)
            *defaults[lane] = sampleIndex;
        sampleIndex++;
    }
    std::cout << std::endl;

    // Lanes without files get a synthesized hit, so every lane always has
    // something to play (the Qt frontend does the same).
    const char* laneNames[7] = {"kick", "snare", "hihat", "crash", "tom", "ride", "ophat"};
    for (int lane = 0; lane < 7; ++lane) {
        if (!laneVecs[lane]->empty()) continue;
        std::cerr << "No " << laneNames[lane] << " samples in " << dir << "; using synthesized " << laneNames[lane] << std::endl;
        int frames = 0;
        int16_t* wave = generateSynthLane(lane, 44100, frames);
        auto* chunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(wave),
                                        frames * 2 * static_cast<int>(sizeof(int16_t)));
        if (chunk == nullptr) {
            delete[] wave;
            continue;
        }
        g_synthWaves.push_back(wave);
        *defaults[lane] = sampleIndex;
        samples.push_back(chunk);
        laneVecs[lane]->push_back(sampleIndex);
        sampleIndex++;
    }

    return samples;
}

int main(int, char**)
{
    std::cout << versionString << std::endl;
    std::srand(static_cast<unsigned>(std::time(nullptr)));

    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    atexit(SDL_Quit);

    SDL_Window* win = SDL_CreateWindow("Autodrums", SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED, windowW, windowH, SDL_WINDOW_SHOWN);
    if (win == nullptr) {
        std::cerr << "SDL_CreateWindow Error: " << SDL_GetError() << std::endl;
        return EXIT_FAILURE;
    }

    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, 0);
    if (ren == nullptr) {
        std::cerr << "SDL_CreateRenderer Error: " << SDL_GetError() << std::endl;
        SDL_DestroyWindow(win);
        SDL_Quit();
        return EXIT_FAILURE;
    }
    SDL_RenderSetLogicalSize(ren, logicalW, logicalH);
    g_fontTex = createFontTexture(ren);
    if (g_fontTex == nullptr) std::cerr << "Font texture creation failed" << std::endl;

    // The background art is decorative: missing/unreadable only loses the
    // picture, it must not stop the drum machine from starting.
    SDL_Texture* tex = nullptr;
    SDL_Surface* bmp = SDL_LoadBMP("img/autodrums.bmp");
    if (bmp == nullptr) {
        std::cerr << "Warning: SDL_LoadBMP: " << SDL_GetError() << " (continuing without background)" << std::endl;
    } else {
        tex = SDL_CreateTextureFromSurface(ren, bmp);
        if (tex == nullptr)
            std::cerr << "Warning: SDL_CreateTextureFromSurface: " << SDL_GetError() << std::endl;
        SDL_FreeSurface(bmp);
    }

    std::vector<SampleIndex> kicks, snares, hihats, crashes, toms, rides, ophats;
    auto samples = InitAndLoad(kicks, snares, hihats, crashes, toms, rides, ophats);

    SampleIndex currentKick = defaultKick;
    SampleIndex currentSnare = defaultSnare;
    SampleIndex currentHiHat = defaultHiHat;
    SampleIndex currentCrash = defaultCrash;
    SampleIndex currentTom = defaultTom;
    SampleIndex currentRide = defaultRide;
    SampleIndex currentOpHat = defaultOpHat;

    std::string kPat = "k   k   Kk  k   ";
    std::string sPat = "  s           s ";
    std::string hPat = " h h hhh  hh h h";
    std::string cPat = "        c       ";
    std::string tPat = "t               ";
    std::string rPat = "  r             ";
    std::string oPat = "    o           ";
    std::string pats[7] = {kPat, sPat, hPat, cPat, tPat, rPat, oPat};
    const char LANE_CHARS[7] = {'k', 's', 'h', 'c', 't', 'r', 'o'};
    const char LANE_LABELS[7] = {'K', 'S', 'H', 'C', 'T', 'R', 'O'};
    const int LANE_COLORS[7][3] = {
        {220, 80, 80}, {230, 140, 60}, {230, 220, 80}, {220, 90, 180},
        {90, 140, 230}, {80, 220, 220}, {100, 220, 120}
    };
    const char* PAD_NAMES[8] = {"KICK", "SNARE", "HAT", "CRASH", "TOM", "RIDE", "OPHAT", "DELAY"};
    const char* PAD_KEYS[8] = {"A", "W/F", "S", "D", "Q", "E", "X", "RET"};

    bool beatPlaying = true;
    bool useRandomBeatSkip = true;
    bool useRandomBeatSilence = true;
    bool useRandomSamples = true;

    double bpm = 500.0;
    const double randomChanceBeatSkip = 0.6;
    const double randomChanceBeatSilence = 0.005;
    const double randomChanceNewSamples = 0.01;

    int flash[7] = {0};
    int beatCounter = 0;
    auto soundTime = std::chrono::steady_clock::now();

    // Non-blocking scheduled sounds: delayed snare echoes, the accented-kick
    // repeat, and generated saw/kick buffers (played now, freed after their
    // ttl). The old code usleep/SDL_Delayed inside the event handlers,
    // freezing input and rendering for hundreds of milliseconds per hit.
    struct Pending {
        Mix_Chunk* chunk;
        int16_t* wave; // non-null only for generated (owned) sounds
        int volume;
        std::chrono::steady_clock::time_point at;
        bool freeOnly;
    };
    std::vector<Pending> pending;

    auto scheduleSound = [&](Mix_Chunk* chunk, int volume, int delayMs, int16_t* wave = nullptr, int ttlMs = 0) {
        const auto now = std::chrono::steady_clock::now();
        pending.push_back({chunk, wave, volume, now + std::chrono::milliseconds(delayMs), false});
        if (wave != nullptr)
            pending.push_back({chunk, wave, 0, now + std::chrono::milliseconds(delayMs + ttlMs), true});
    };

    auto processPending = [&]() {
        const auto now = std::chrono::steady_clock::now();
        for (auto it = pending.begin(); it != pending.end();) {
            if (now < it->at) {
                ++it;
                continue;
            }
            if (it->freeOnly) {
                Mix_FreeChunk(it->chunk);
                delete[] it->wave;
            } else {
                const int ch = Mix_GroupAvailable(-1);
                if (ch >= 0) {
                    Mix_Volume(ch, it->volume);
                    Mix_PlayChannel(ch, it->chunk, 0);
                } else if (it->wave != nullptr) {
                    // No channel: the free entry will dispose of it later.
                }
            }
            it = pending.erase(it);
        }
    };

    auto sampleForLane = [&](int lane) -> Mix_Chunk* {
        SampleIndex idx = -1;
        switch (lane) {
        case 0: idx = currentKick; break;
        case 1: idx = currentSnare; break;
        case 2: idx = currentHiHat; break;
        case 3: idx = currentCrash; break;
        case 4: idx = currentTom; break;
        case 5: idx = currentRide; break;
        case 6: idx = currentOpHat; break;
        default: return nullptr;
        }
        if (idx < 0 || idx >= static_cast<int>(samples.size())) return nullptr;
        return samples[idx];
    };

    auto playLane = [&](int lane, int volume = 128) {
        int ch = Mix_GroupAvailable(-1);
        if (ch < 0) return;
        Mix_Chunk* chunk = sampleForLane(lane);
        if (chunk != nullptr) {
            Mix_Volume(ch, volume);
            Mix_PlayChannel(ch, chunk, 0);
        }
        flash[lane] = 12;
    };

    auto pickRandomSamples = [&]() {
        auto pick = [](std::vector<SampleIndex>& v, SampleIndex& current) {
            if (!v.empty()) current = *select_randomly(v.begin(), v.end());
        };
        pick(kicks, currentKick);
        pick(snares, currentSnare);
        pick(hihats, currentHiHat);
        pick(crashes, currentCrash);
        pick(toms, currentTom);
        pick(rides, currentRide);
        pick(ophats, currentOpHat);
    };

    auto playSnareDelay = [&]() {
        Mix_Chunk* chunk = sampleForLane(1);
        if (chunk == nullptr) return;
        int volume = 128;
        for (int i = 0; i < 4; ++i) {
            scheduleSound(chunk, volume, i * 90);
            volume /= 2;
        }
        flash[1] = 12;
    };

    auto playBeat = [&]() {
        float r1 = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        bool silenceBeat = useRandomBeatSilence && (r1 < randomChanceBeatSilence);
        if (silenceBeat) return;

        float r2 = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        bool skipBeat = useRandomBeatSkip && (r2 < randomChanceBeatSkip);
        if (skipBeat) {
            beatCounter++;
            if (beatCounter >= maxBeatCounter) beatCounter = 0;
        }

        float r3 = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        if (useRandomSamples && r3 < randomChanceNewSamples) pickRandomSamples();

        if (pats[0].at(beatCounter) == 'k') playLane(0);
        if (pats[0].at(beatCounter) == 'K') {
            playLane(0);
            if (Mix_Chunk* kick = sampleForLane(0))
                scheduleSound(kick, 110, 100);
        }
        if (pats[1].at(beatCounter) == 's') playLane(1);
        if (pats[2].at(beatCounter) == 'h') playLane(2);
        if (pats[3].at(beatCounter) == 'c') playLane(3);
        if (pats[4].at(beatCounter) == 't') playLane(4);
        if (pats[5].at(beatCounter) == 'r') playLane(5);
        if (pats[6].at(beatCounter) == 'o') playLane(6);

        beatCounter++;
        if (beatCounter >= maxBeatCounter) beatCounter = 0;
    };

    auto handleKey = [&](SDL_Keycode sym) {
        switch (sym) {
        case 'a': playLane(0); break;
        case SDLK_RETURN: playSnareDelay(); break;
        case 'w':
        case 'f': playLane(1); break;
        case 'd': playLane(3); break;
        case 's': playLane(2); break;
        case 'q': playLane(4); break;
        case 'e': playLane(5); break;
        case 'x': playLane(6); break;
        case 'o':
            std::cerr << "k " << currentKick << " s " << currentSnare << " hh "
                      << currentHiHat << " c " << currentCrash << " t " << currentTom
                      << " r " << currentRide << " oh " << currentOpHat << std::endl;
            break;
        case 'r': pickRandomSamples(); break;
        case 'p': beatPlaying = !beatPlaying; break;
        case 'm': bpm = std::min(1000.0, bpm + 10.0); break;
        case 'n': bpm = std::max(20.0, bpm - 10.0); break;
        case 'y':
            beatPlaying = true;
            useRandomBeatSkip = true;
            useRandomBeatSilence = true;
            useRandomSamples = false;
            break;
        case 'i': useRandomBeatSkip = !useRandomBeatSkip; break;
        case 'j': useRandomBeatSilence = !useRandomBeatSilence; break;
        case SDLK_ESCAPE: return false;
        case SDLK_SPACE:
            Mix_FadeOutChannel(-1, 200);
            beatPlaying = !beatPlaying;
            break;
        case 'v':
        {
            const double freq = *select_randomly(bassFrequencies.begin(), bassFrequencies.end());
            const int sampleRate = 44100;
            const int durationMs = 180;
            int16_t* waveData = generateSawtoothWave(freq * 4.0, sampleRate, durationMs);
            const int frames = sampleRate * durationMs / 1000;
            int byteLength = frames * 2 * static_cast<int>(sizeof(int16_t));
            Mix_Chunk* waveChunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(waveData), byteLength);
            if (!waveChunk) {
                std::cerr << "Failed to load sawtooth sample" << std::endl;
                delete[] waveData;
                break;
            }
            scheduleSound(waveChunk, 110, 0, waveData, durationMs + 80);
            break;
        }
        case 'b':
        {
            const int sampleRate = 44100;
            const int durationMs = 280;
            int16_t* drumData = generateKickDrum(sampleRate, durationMs);
            const int frames = sampleRate * durationMs / 1000;
            int byteLength = frames * 2 * static_cast<int>(sizeof(int16_t));
            Mix_Chunk* drumChunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(drumData), byteLength);
            if (!drumChunk) {
                std::cerr << "Failed to load kick drum sound" << std::endl;
                delete[] drumData;
                break;
            }
            scheduleSound(drumChunk, 120, 0, drumData, durationMs + 80);
            flash[0] = 12;
            break;
        }
        default: break;
        }
        return true;
    };

    auto handleMouse = [&](int wx, int wy) {
        float lx = 0.0f, ly = 0.0f;
        SDL_RenderWindowToLogical(ren, wx, wy, &lx, &ly);

        for (int i = 0; i < 8; ++i) {
            int x = 1 + i * 32;
            if (lx >= x && lx < x + 30 && ly >= 110 && ly < 134) {
                if (i == 7) playSnareDelay();
                else playLane(i);
                return;
            }
        }

        if (ly >= 20 && ly < 96 && lx >= 13 && lx < 252) {
            int step = static_cast<int>((lx - 13) / 15);
            int lane = static_cast<int>((ly - 20) / 11);
            int cx = 13 + step * 15;
            int cy = 20 + lane * 11;
            if (step < 16 && lane < 7 && lx >= cx && lx < cx + 14 && ly >= cy && ly < cy + 10) {
                char& c = pats[lane][step];
                c = (c == ' ') ? LANE_CHARS[lane] : ' ';
            }
        }
    };

    const bool bmpOnly = std::getenv("AUTODRUMS_BMP_ONLY") != nullptr;

    auto drawUI = [&]() {
        if (bmpOnly) {
            SDL_RenderClear(ren);
            if (tex != nullptr) SDL_RenderCopy(ren, tex, nullptr, nullptr);
            return;
        }
        SDL_RenderClear(ren);
        if (tex != nullptr) SDL_RenderCopy(ren, tex, nullptr, nullptr);

        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        fillRect(ren, 0, 0, logicalW, logicalH, 8, 10, 16, 228);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);

        drawText(ren, 4, 2, "AUTODRUMS", 220, 60, 60);
        drawText(ren, 220, 4, AUTODRUMS_VERSION, 120, 120, 120);

        fillRect(ren, 0, 16, logicalW, 92, 22, 26, 36);
        outlineRect(ren, 0, 16, logicalW, 92, 64, 70, 86);

        for (int lane = 0; lane < 7; ++lane) {
            drawText(ren, 3, 20 + lane * 11 + 2, std::string(1, LANE_LABELS[lane]),
                     LANE_COLORS[lane][0], LANE_COLORS[lane][1], LANE_COLORS[lane][2]);
        }

        for (int lane = 0; lane < 7; ++lane) {
            for (int step = 0; step < 16; ++step) {
                int x = 13 + step * 15;
                int y = 20 + lane * 11;
                bool lit = pats[lane][step] != ' ';
                if (flash[lane] > 0) {
                    fillRect(ren, x, y, 14, 10, 255, 255, 255);
                } else if (lit) {
                    fillRect(ren, x, y, 14, 10,
                             LANE_COLORS[lane][0] / 2 + 40,
                             LANE_COLORS[lane][1] / 2 + 40,
                             LANE_COLORS[lane][2] / 2 + 40);
                } else {
                    fillRect(ren, x, y, 14, 10, 40, 45, 56);
                }
                outlineRect(ren, x, y, 14, 10, 12, 14, 20);
                if (step == beatCounter) {
                    fillRect(ren, x - 1, y, 1, 10, 120, 220, 255);
                }
            }
        }

        for (int i = 0; i < 8; ++i) {
            int x = 1 + i * 32;
            int y = 110;
            int lane = i < 7 ? i : 1;
            bool fl = flash[lane] > 0;
            if (fl) {
                fillRect(ren, x, y, 30, 24, 255, 255, 255);
            } else {
                fillRect(ren, x, y, 30, 24, 46, 52, 64);
            }
            outlineRect(ren, x, y, 30, 24, fl ? 255 : 90, fl ? 255 : 96, fl ? 255 : 110);
            int cx = x + 15;
            drawTextCentered(ren, cx, y + 4, PAD_NAMES[i], 235, 235, 235);
            drawTextCentered(ren, cx, y + 13, PAD_KEYS[i], fl ? 40 : LANE_COLORS[lane][0],
                             fl ? 40 : LANE_COLORS[lane][1], fl ? 40 : LANE_COLORS[lane][2]);
        }

        std::string state = beatPlaying ? "PLAYING" : "PAUSED";
        std::string status = "BPM " + std::to_string(static_cast<int>(bpm)) + "  " + state;
        drawText(ren, 4, 142, status, 220, 220, 220);

        std::string flags = "I:" + std::string(useRandomBeatSkip ? "ON" : "OFF")
                          + " J:" + std::string(useRandomBeatSilence ? "ON" : "OFF")
                          + " R:" + std::string(useRandomSamples ? "ON" : "OFF");
        drawText(ren, 256 - 4 - static_cast<int>(flags.size()) * 6, 142, flags,
                 useRandomSamples ? 160 : 220, 220, 160);

        drawText(ren, 4, 156, "CLICK PADS OR STEPS TO EDIT", 170, 175, 185);
        drawText(ren, 204, 156, "ESC QUIT", 170, 175, 185);
        drawText(ren, 4, 170, "KEYS A W/F D S Q E X RET", 170, 175, 185);
        drawText(ren, 4, 184, "r random  y fix  i/j toggles", 130, 135, 145);
    };

    bool done = false;
    SDL_Event Event;
    while (!done) {
        while (SDL_PollEvent(&Event)) {
            if (Event.type == SDL_QUIT) {
                done = true;
            } else if (Event.type == SDL_KEYDOWN) {
                if (!handleKey(Event.key.keysym.sym)) done = true;
            } else if (Event.type == SDL_MOUSEBUTTONDOWN && Event.button.button == SDL_BUTTON_LEFT) {
                handleMouse(Event.button.x, Event.button.y);
            }
            if (done) break;
        }
        if (done) break;

        auto now = std::chrono::steady_clock::now();
        processPending();
        if (beatPlaying) {
            // Accumulate deadlines instead of resetting to now, so the
            // tempo does not drift by the frame time every step; resync
            // only after a genuine stall instead of bursting catch-ups.
            const auto interval = std::chrono::microseconds(static_cast<long long>(60000000.0 / bpm));
            if (now - soundTime >= interval) {
                soundTime = (now - soundTime > interval * 5) ? now : soundTime + interval;
                playBeat();
            }
        }

        for (int i = 0; i < 7; ++i) {
            if (flash[i] > 0) flash[i]--;
        }

        drawUI();
        SDL_Delay(16);
    }

    {
        std::set<int16_t*> freedWaves;
        for (const auto& p : pending) {
            if (p.wave != nullptr && !freedWaves.contains(p.wave)) {
                freedWaves.insert(p.wave);
                Mix_FreeChunk(p.chunk);
                delete[] p.wave;
            }
        }
    }
    for (auto chunk : samples) Mix_FreeChunk(chunk);
    for (auto* wave : g_synthWaves) delete[] wave;
    Mix_CloseAudio();
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();

    return 0;
}
