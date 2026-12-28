#include "voice.hpp"
#include "net.hpp"

#include <SDL3/SDL.h>
#include <opus.h>

#include <algorithm>
#include <array>
#include <deque>
#include <map>

namespace mk {
namespace {
constexpr int sampleRate = 16000;
constexpr int samples = sampleRate / 50;
constexpr int frameBytes = samples * static_cast<int>(sizeof(opus_int16));
constexpr int maxPacket = 200;
using Frame = std::array<opus_int16, samples>;
using Packet = std::array<unsigned char, maxPacket>;
using Audio = std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)>;
using Encoder = std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)>;
using Decoder = std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)>;

std::string to_hex(const Packet& packet, int size) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string hex;
    hex.reserve(static_cast<std::size_t>(size) * 2);
    for (int i = 0; i < size; ++i) {
        hex.push_back(digits[packet[i] >> 4]);
        hex.push_back(digits[packet[i] & 15]);
    }
    return hex;
}

Packet from_hex(std::string_view hex) {
    auto value = [](char digit) { return digit <= '9' ? digit - '0' : digit - 'a' + 10; };
    Packet packet{};
    for (std::size_t i = 0; i < hex.size() / 2; ++i)
        packet[i] = static_cast<unsigned char>(value(hex[2 * i]) * 16 + value(hex[2 * i + 1]));
    return packet;
}

struct Talker {
    Decoder decoder{nullptr, &opus_decoder_destroy};
    std::deque<Frame> audio;
};
}

struct Voice::State {
    Audio input{nullptr, &SDL_DestroyAudioStream};
    Audio output{nullptr, &SDL_DestroyAudioStream};
    Encoder encoder{nullptr, &opus_encoder_destroy};
    std::map<std::uint32_t, Talker> talkers;
    std::string message = "Voice off";
    bool initialized = false;
    bool attemptedAudio = false;
    bool attemptedCapture = false;

    ~State() { shutdown(); }

    void shutdown() {
        input.reset();
        output.reset();
        encoder.reset();
        talkers.clear();
        if (initialized) SDL_QuitSubSystem(SDL_INIT_AUDIO);
        initialized = false;
        attemptedAudio = false;
        attemptedCapture = false;
    }

    bool playback() {
        if (attemptedAudio) return static_cast<bool>(output);
        attemptedAudio = true;
        initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (!initialized) {
            message = SDL_GetError();
            return false;
        }
        const SDL_AudioSpec format{SDL_AUDIO_S16, 1, sampleRate};
        output.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr));
        if (!output || !SDL_ResumeAudioStreamDevice(output.get())) {
            message = SDL_GetError();
            output.reset();
            return false;
        }
        message = "Voice ready";
        return true;
    }

    void capture(Client& client, bool global) {
        if (!attemptedCapture) {
            attemptedCapture = true;
            const SDL_AudioSpec format{SDL_AUDIO_S16, 1, sampleRate};
            input.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &format, nullptr, nullptr));
            if (!input || !SDL_ResumeAudioStreamDevice(input.get())) {
                message = SDL_GetError();
                input.reset();
                return;
            }
            int error = OPUS_OK;
            encoder.reset(opus_encoder_create(sampleRate, 1, OPUS_APPLICATION_VOIP, &error));
            if (!encoder || error != OPUS_OK || opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(16000)) != OPUS_OK) {
                message = "Voice encoder unavailable";
                input.reset();
                return;
            }
            message = global ? "Transmitting to server" : "Transmitting nearby";
        }
        if (!input) return;
        message = global ? "Transmitting to server" : "Transmitting nearby";
        int available = SDL_GetAudioStreamAvailable(input.get());
        if (available > 10 * frameBytes) {
            SDL_ClearAudioStream(input.get());
            return;
        }
        for (int pending = std::min(available / frameBytes, 4); pending > 0; --pending) {
            Frame frame{};
            if (SDL_GetAudioStreamData(input.get(), frame.data(), frameBytes) != frameBytes) break;
            Packet packet{};
            const int size = opus_encode(encoder.get(), frame.data(), samples, packet.data(), maxPacket);
            if (size > 0) client.send_voice(global, to_hex(packet, size));
        }
    }

    void play(Client& client, std::vector<VoicePacket> packets) {
        std::erase_if(talkers, [&client](const auto& entry) {
            return std::ranges::find(client.peers(), entry.first, &Peer::id) == client.peers().end();
        });
        for (const auto& packet : packets) {
            if (std::ranges::find(client.peers(), packet.peer, &Peer::id) == client.peers().end()) continue;
            auto& talker = talkers[packet.peer];
            if (!talker.decoder) talker.decoder.reset(opus_decoder_create(sampleRate, 1, nullptr));
            if (!talker.decoder) continue;
            const Packet encoded = from_hex(packet.hex);
            Frame frame{};
            const int count = opus_decode(talker.decoder.get(), encoded.data(),
                                          static_cast<int>(packet.hex.size() / 2), frame.data(), samples, 0);
            if (count != samples) continue;
            for (auto& sample : frame) sample = static_cast<opus_int16>(sample * packet.gain / 100);
            if (talker.audio.size() == 3) talker.audio.pop_front();
            talker.audio.push_back(frame);
        }
        const int queued = SDL_GetAudioStreamQueued(output.get());
        if (queued < 0) return;
        for (int room = 3 - queued / frameBytes; room > 0; --room) {
            std::array<int, samples> mixed{};
            bool present = false;
            for (auto& [id, talker] : talkers) {
                if (talker.audio.empty()) continue;
                present = true;
                for (std::size_t i = 0; i < mixed.size(); ++i) mixed[i] += talker.audio.front()[i];
                talker.audio.pop_front();
            }
            if (!present) break;
            Frame frame{};
            for (std::size_t i = 0; i < frame.size(); ++i)
                frame[i] = static_cast<opus_int16>(std::clamp(mixed[i], -32768, 32767));
            SDL_PutAudioStreamData(output.get(), frame.data(), frameBytes);
        }
    }
};

Voice::Voice() : state_(std::make_unique<State>()) {}
Voice::~Voice() = default;

void Voice::tick(Client& client, bool pushToTalk, bool global, bool enabled) {
    auto packets = client.receive_voice();
    auto& local = *state_;
    if (!enabled || !client.ready()) {
        local.shutdown();
        local.message = "Voice off";
        return;
    }
    if (!local.playback()) return;
    if (pushToTalk) local.capture(client, global);
    else if (local.attemptedCapture) {
        local.input.reset();
        local.encoder.reset();
        local.attemptedCapture = false;
        local.message = "Voice ready";
    }
    local.play(client, std::move(packets));
}

std::string Voice::status() const { return state_->message; }
}
