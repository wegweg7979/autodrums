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

const auto versionString = "autodrums 1.1.0"s;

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

inline const std::vector<std::string> findFiles(std::string const& path, std::string const& ext)
{
    std::vector<std::string> collected;
    for (auto& p : std::filesystem::recursive_directory_iterator(path)) {
        if (hasSuffix(p.path(), ext)) {
            collected.push_back(p.path());
        }
    }
    return collected;
}

static const std::vector<double> bassFrequencies = {
    16.35, 17.32, 18.35, 19.45, 20.60, 21.83, 23.12, 24.50,
    25.96, 27.50, 29.14, 30.87
};

int16_t* generateSawtoothWave(double freq, int sampleRate, int durationMs, double cutoffFreq = 500.0)
{
    const int amplitude = 32767;
    const int iTotalSamples = sampleRate * durationMs / 1000;
    int16_t* wave = new int16_t[iTotalSamples];
    double rc = 1.0 / (cutoffFreq * 2 * M_PI);
    double dt = 1.0 / sampleRate;
    double alpha = dt / (rc + dt);

    double previous = 0.0;

    for (int i = 0; i < iTotalSamples; ++i) {
        double envelope = 1.0;
        double sample = envelope * (2.0 * (i % (static_cast<int>(static_cast<double>(sampleRate) / freq)) / static_cast<double>(sampleRate / freq) - 0.5));
        sample = alpha * sample + (1.0 - alpha) * previous;
        previous = sample;
        wave[i] = static_cast<int16_t>(amplitude * sample);
    }
    return wave;
}

int16_t* generateKickDrum(int sampleRate, int durationMs)
{
    const int amplitude = 32767;
    const int totalSamples = sampleRate * durationMs / 1000;
    int16_t* wave = new int16_t[totalSamples];
    double frequencyStart = 120.0;
    double frequencyEnd = 60.0;
    double envelopeStrength = 0.3;

    for (int i = 0; i < totalSamples; ++i) {
        double time = i / static_cast<double>(sampleRate);
        double frequency = frequencyStart + (frequencyEnd - frequencyStart) * (i / static_cast<double>(totalSamples));
        double envelope = amplitude * exp(-envelopeStrength * time);
        double sample = envelope * sin(2 * M_PI * frequency * time);
        wave[i] = static_cast<int16_t>(sample);
    }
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

// Initializes the application data and return a vector of samples
std::vector<Mix_Chunk*> InitAndLoad(std::vector<SampleIndex>& kicks,
    std::vector<SampleIndex>& snares, std::vector<SampleIndex>& hihats,
    std::vector<SampleIndex>& crashes, std::vector<SampleIndex>& toms,
    std::vector<SampleIndex>& rides, std::vector<SampleIndex>& ophats)
{
    int result = Mix_OpenAudio(44100, AUDIO_S16SYS, 2, 512);
    if (result < 0) {
        fprintf(stderr, "Unable to open audio: %s\n", SDL_GetError());
        exit(-1);
    }

    result = Mix_AllocateChannels(maxChannels);
    if (result < 0) {
        fprintf(stderr, "Unable to allocate mixing channels: %s\n", SDL_GetError());
        exit(-1);
    }

    std::vector<Mix_Chunk*> samples;

    std::cout << "Loading ";
    SampleIndex sampleIndex = 0;
    for (auto filename : findFiles(".", ".wav")) {
        if (contains(filename, "bpm"s) || contains(filename, "loop"s)) {
            continue;
        }

        std::cout << ".";
        auto sample = Mix_LoadWAV(filename.c_str());
        if (sample == nullptr) {
            fprintf(stderr, "\nCould not load %s\n", filename.c_str());
            continue;
        }

        auto foundSpecific = false;
        if (iContains(filename, "cycdh_eleck01-kick02")) {
            defaultKick = sampleIndex;
            foundSpecific = true;
        } else if (iContains(filename, "acoustic snare-02")) {
            defaultSnare = sampleIndex;
            foundSpecific = true;
        } else if (iContains(filename, "cycdh_sab_clhat-10")) {
            defaultHiHat = sampleIndex;
            foundSpecific = true;
        } else if (iContains(filename, "cycdh_trashe-01")) {
            defaultCrash = sampleIndex;
            foundSpecific = true;
        } else if (iContains(filename, "cycdh_k3tom-01")) {
            defaultTom = sampleIndex;
            foundSpecific = true;
        } else if (iContains(filename, "cycdh_eleck01-cymbal")) {
            defaultRide = sampleIndex;
            foundSpecific = true;
        } else if (iContains(filename, "cycdh_k3ophat-01")) {
            defaultOpHat = sampleIndex;
            foundSpecific = true;
        }

        auto foundCategory = true;
        if (iContains(filename, "kick")) {
            kicks.push_back(sampleIndex);
        } else if (iContains(filename, "snare") || iContains(filename, "snr")) {
            snares.push_back(sampleIndex);
        } else if (iContains(filename, "clhat")) {
            hihats.push_back(sampleIndex);
        } else if (iContains(filename, "crash") && !iContains(filename, "noise")) {
            crashes.push_back(sampleIndex);
        } else if (iContains(filename, "tom")) {
            toms.push_back(sampleIndex);
        } else if (iContains(filename, "ride")) {
            rides.push_back(sampleIndex);
        } else if (iContains(filename, "ophat")) {
            ophats.push_back(sampleIndex);
        } else {
            foundCategory = false;
        }

        if (foundCategory || foundSpecific) {
            samples.push_back(sample);
            sampleIndex++;
        } else {
            Mix_FreeChunk(sample);
        }
    }
    std::cout << std::endl;

    auto w = ""s;
    if (kicks.empty()) w = "kick";
    else if (snares.empty()) w = "snare";
    else if (hihats.empty()) w = "hihat";
    else if (crashes.empty()) w = "crash";
    else if (toms.empty()) w = "tom";
    else if (rides.empty()) w = "ride";
    else if (ophats.empty()) w = "ophat";
    if (!w.empty()) std::cerr << "Found no " << w << "s!" << std::endl;

    return samples;
}

int main(int argc, char** argv)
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

    SDL_Surface* bmp = SDL_LoadBMP("img/autodrums.bmp");
    if (bmp == nullptr) {
        std::cerr << "SDL_LoadBMP Error: " << SDL_GetError() << std::endl;
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return EXIT_FAILURE;
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(ren, bmp);
    if (tex == nullptr) {
        std::cerr << "SDL_CreateTextureFromSurface Error: " << SDL_GetError() << std::endl;
        SDL_FreeSurface(bmp);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return EXIT_FAILURE;
    }
    SDL_FreeSurface(bmp);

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
    Mix_Chunk* delayedKick = nullptr;
    std::chrono::steady_clock::time_point delayedKickTime{};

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
        for (int i = maxChannels - 4; i < maxChannels; ++i) {
            int ch = Mix_GroupAvailable(-1);
            if (ch >= 0) {
                Mix_Volume(ch, volume);
                Mix_PlayChannel(ch, chunk, 0);
            }
            usleep(100);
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
            delayedKick = sampleForLane(0);
            delayedKickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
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
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            beatPlaying = !beatPlaying;
            break;
        case 'v':
        {
            const double freq = *select_randomly(bassFrequencies.begin(), bassFrequencies.end());
            const int sampleRate = 44100;
            const int durationMs = 150;
            int16_t* waveData = generateSawtoothWave(freq * 2.0, sampleRate, durationMs);
            int byteLength = sampleRate * durationMs / 1000 * sizeof(int16_t);
            Mix_Chunk* waveChunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(waveData), byteLength);
            if (!waveChunk) {
                std::cerr << "Failed to load sawtooth sample" << std::endl;
                delete[] waveData;
                break;
            }
            int channel = Mix_PlayChannel(-1, waveChunk, 0);
            if (channel == -1) std::cerr << "Failed to play sawtooth sample" << std::endl;
            SDL_Delay(durationMs);
            Mix_FreeChunk(waveChunk);
            delete[] waveData;
            break;
        }
        case 'b':
        {
            const int sampleRate = 44100;
            const int durationMs = 200;
            int16_t* drumData = generateKickDrum(sampleRate, durationMs);
            int byteLength = sampleRate * durationMs / 1000 * sizeof(int16_t);
            Mix_Chunk* drumChunk = Mix_QuickLoad_RAW(reinterpret_cast<Uint8*>(drumData), byteLength);
            if (!drumChunk) {
                std::cerr << "Failed to load kick drum sound" << std::endl;
                delete[] drumData;
                break;
            }
            int channel = Mix_PlayChannel(-1, drumChunk, 0);
            if (channel == -1) std::cerr << "Failed to play kick drum sound" << std::endl;
            SDL_Delay(durationMs);
            Mix_FreeChunk(drumChunk);
            delete[] drumData;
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
            SDL_RenderCopy(ren, tex, nullptr, nullptr);
            return;
        }
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, nullptr, nullptr);

        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        fillRect(ren, 0, 0, logicalW, logicalH, 8, 10, 16, 228);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);

        drawText(ren, 4, 2, "AUTODRUMS", 220, 60, 60);
        drawText(ren, 220, 4, "1.1.0", 120, 120, 120);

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
        if (delayedKick != nullptr && now >= delayedKickTime) {
            int ch = Mix_PlayChannel(-1, delayedKick, 0);
            if (ch >= 0) Mix_Volume(ch, 128);
            delayedKick = nullptr;
        }
        if (beatPlaying) {
            int dpb = static_cast<int>(1000000.0 / (bpm / 60.0));
            auto ns = std::chrono::duration_cast<std::chrono::microseconds>(now - soundTime).count();
            if (ns > dpb) {
                soundTime = now;
                playBeat();
            }
        }

        for (int i = 0; i < 7; ++i) {
            if (flash[i] > 0) flash[i]--;
        }

        drawUI();
        SDL_Delay(1);
    }

    for (auto chunk : samples) Mix_FreeChunk(chunk);
    Mix_CloseAudio();
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();

    return 0;
}
