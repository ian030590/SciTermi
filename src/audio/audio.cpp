#include "audio.h"
#define MA_NO_ENCODING
#define MA_NO_FLAC
#define MA_NO_MP3
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio/miniaudio.h>
#include <chrono>
#include <optional>
#include <map>
#include <iostream>

namespace sci {
struct Audio::Bank {
    ma_engine engine{};
    bool ready = false, running = false;
    std::optional<std::chrono::steady_clock::time_point> lastKey;
    std::map<std::string, std::unique_ptr<ma_sound>, std::less<>> sounds;
    ~Bank() {
        for (auto &[_, s] : sounds)
            ma_sound_uninit(s.get());
        if (ready)
            ma_engine_uninit(&engine);
    }
};
Audio::Audio() = default;
Audio::~Audio() = default;
void Audio::configure(const std::filesystem::path &root, bool on, float volume) {
    enabled = on;
    if (on && !bank) {
        bank = std::make_unique<Bank>();
        auto config = ma_engine_config_init();
        config.noAutoStart = MA_TRUE;
        if (ma_engine_init(&config, &bank->engine) != MA_SUCCESS) {
            std::cerr << "Audio output unavailable\n";
            return;
        }
        bank->ready = true;
        for (auto &e : std::filesystem::directory_iterator(root / "audio"))
            if (e.path().extension() == ".wav") {
                auto sound = std::make_unique<ma_sound>();
                auto path = e.path().u8string();
                if (ma_sound_init_from_file(&bank->engine, reinterpret_cast<const char *>(path.c_str()),
                                            MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                            nullptr, sound.get()) == MA_SUCCESS)
                    bank->sounds.emplace(e.path().stem().string(), std::move(sound));
            }
    }
    if (bank && bank->ready) {
        ma_engine_set_volume(&bank->engine, volume);
        if (!on && bank->running) {
            for (auto &[_, sound] : bank->sounds)
                ma_sound_stop(sound.get());
            ma_engine_stop(&bank->engine);
            bank->running = false;
        }
    }
}
void Audio::play(std::string_view name) {
    if (!enabled || !bank)
        return;
    auto it = bank->sounds.find(name);
    if (it == bank->sounds.end() || ma_sound_is_playing(it->second.get()))
        return;
    if (name == "keyboard") {
        auto now = std::chrono::steady_clock::now();
        if (bank->lastKey && now - *bank->lastKey < std::chrono::milliseconds(30))
            return;
        bank->lastKey = now;
    }
    if (!bank->running) {
        if (ma_engine_start(&bank->engine) != MA_SUCCESS)
            return;
        bank->running = true;
    }
    ma_sound_seek_to_pcm_frame(it->second.get(), 0);
    ma_sound_start(it->second.get());
}
bool Audio::stopIfQuiet() {
    if (!bank || !bank->running)
        return false;
    for (auto &[_, sound] : bank->sounds)
        if (ma_sound_is_playing(sound.get()))
            return true;
    ma_engine_stop(&bank->engine);
    bank->running = false;
    return false;
}
void Audio::verify(const std::filesystem::path &root) {
    for (auto name : {"alarm", "denied", "error", "expand", "folder", "granted", "info", "keyboard",
                      "panels", "scan", "stdin", "stdout", "theme"}) {
        auto p = (root / "audio" / (std::string(name) + ".wav")).u8string();
        ma_decoder decoder{};
        auto config = ma_decoder_config_init(ma_format_s16, 1, 0);
        if (ma_decoder_init_file(reinterpret_cast<const char *>(p.c_str()), &config, &decoder) !=
            MA_SUCCESS)
            throw std::runtime_error(std::string("Cannot decode ") + name);
        ma_uint64 frames = 0;
        auto result = ma_decoder_get_length_in_pcm_frames(&decoder, &frames);
        ma_int16 samples[4096];
        ma_uint64 total = 0, n = 0;
        while (ma_decoder_read_pcm_frames(&decoder, samples, 4096, &n) == MA_SUCCESS && n)
            total += n;
        ma_decoder_uninit(&decoder);
        if (result != MA_SUCCESS || !frames || total != frames)
            throw std::runtime_error(std::string("Incomplete audio: ") + name);
    }
}
} // namespace sci
